#include "wrp_internal.h"

#define OBJECT_SIZE 60

Wrp_Geography wrp_geography(uint32_t v)
{
    Wrp_Geography g;
    g.min_water_depth = (uint8_t)(v & 3);
    g.full = (v >> 2) & 1;
    g.forest = (v >> 3) & 1;
    g.road = (v >> 4) & 1;
    g.max_water_depth = (uint8_t)((v >> 5) & 3);
    g.how_many_objects = (uint8_t)((v >> 7) & 3);
    g.how_many_hard = (uint8_t)((v >> 9) & 3);
    g.gradient = (uint8_t)((v >> 11) & 7);
    g.some_roadway = (v >> 14) & 1;
    g.some_objects = (v >> 15) & 1;
    return g;
}

Wrp_Map_Layout wrp_map_layout(uint32_t type)
{
    switch (type)
    {
    case 0: case 1: case 2: case 10: case 11: case 12: case 13: case 14: case 15: case 16: case 17: case 22:
    case 23: case 26: case 27: case 30:
        return WRP_MAP_POINT;
    case 24: case 31: case 32:
        return WRP_MAP_BOX;
    case 25: case 33: case 41: case 42: case 43:
        return WRP_MAP_AREA;
    case 3: case 4: case 8: case 9: case 18: case 19: case 20: case 21: case 28: case 29: case 36: case 37: case 38:
    case 39: case 40:
        return WRP_MAP_BOX_COLOR;
    case 34:
        return WRP_MAP_RECT;
    case 35:
        return WRP_MAP_LINE;
    case 44:
        return WRP_MAP_POLYGON;
    default:
        return WRP_MAP_NONE;
    }
}

float wrp_elevation_at(const Wrp_Oprw* o, size_t x, size_t y)
{
    return o->elevation[y * o->map_x + x];
}

// Records the bytes from `start` to the reader's position as the stored form of a block.
static void keep(Wrp_Oprw* o, Wrp_Oprw_Block b, Reader* r, size_t start, const void* field, size_t field_size)
{
    if (r->err != ARMA_OK) return;
    o->stored[b].kept = true;
    o->stored[b].data = r->data + start;
    o->stored[b].size = r->pos - start;
    o->stored[b].hash = arma_fnv1a64(field, field_size);
}

static void read_corners(Reader* r, float c[4][2])
{
    for (int i = 0; i < 4; i++)
    {
        c[i][0] = read_f32(r);
        c[i][1] = read_f32(r);
    }
}

static Arma_Error read_map_info(Reader* r, Arena* arena, Wrp_Map_Info* m)
{
    memset(m, 0, sizeof(*m));
    m->type = read_u32(r);
    m->layout = wrp_map_layout(m->type);
    switch (m->layout)
    {
    case WRP_MAP_POINT:
        m->data.point.object_id = read_u32(r);
        m->data.point.x = read_f32(r);
        m->data.point.y = read_f32(r);
        break;
    case WRP_MAP_BOX:
        m->data.box.object_id = read_u32(r);
        read_corners(r, m->data.box.corners);
        break;
    case WRP_MAP_AREA:
        m->data.area.color = read_u32(r);
        m->data.area.indicator = read_u32(r);
        for (int i = 0; i < 4; i++) m->data.area.floats[i] = read_f32(r);
        break;
    case WRP_MAP_BOX_COLOR:
        m->data.box_color.object_id = read_u32(r);
        read_corners(r, m->data.box_color.corners);
        for (int i = 0; i < 4; i++) m->data.box_color.color[i] = read_u8(r);
        break;
    case WRP_MAP_RECT:
        m->data.rect.object_id = read_u32(r);
        for (int i = 0; i < 4; i++) m->data.rect.floats[i] = read_f32(r);
        break;
    case WRP_MAP_LINE:
        m->data.line.object_id = read_u32(r);
        for (int i = 0; i < 6; i++) m->data.line.line[i] = read_f32(r);
        m->data.line.unknown = read_u8(r);
        break;
    case WRP_MAP_POLYGON:
        m->data.polygon.object_id = read_u32(r);
        m->data.polygon.points = (float(*)[2])reader_read_counted_array(r, 8, arena, &m->data.polygon.point_count);
        break;
    case WRP_MAP_NONE:
        TRY(r->err);
        return ARMA_ERR_UNSUPPORTED_FEATURE;
    }
    return r->err;
}

static bool dims_ok(size_t a, size_t b, size_t c, size_t d, size_t limit)
{
    size_t n[4] = {a, b, c, d};
    for (int i = 0; i < 4; i++)
        if (n[i] == 0 || n[i] > limit) return false;
    return true;
}

static Arma_Error read_names(Reader* r, Arena* arena, Wrp_Oprw* o)
{
    size_t n = read_count(r, 2);
    TRY(r->err);
    o->material_count = n;
    o->materials = ARENA_ARRAY(arena, Wrp_Material, n);
    for (size_t i = 0; i < n; i++)
    {
        o->materials[i].name = read_cstring(r);
        o->materials[i].major = read_u8(r);
    }
    n = read_count(r, 1);
    TRY(r->err);
    o->model_count = n;
    o->models = ARENA_ARRAY(arena, String_View, n);
    for (size_t i = 0; i < n; i++) o->models[i] = read_cstring(r);
    return r->err;
}

// An LZSS block of n elements with no count before it, compressed whatever its size.
static void* ofp_block(Reader* r, Arena* arena, size_t elem, size_t n)
{
    if (r->err != ARMA_OK) return NULL;
    uint8_t* out;
    size_t used;
    Arma_Error e = lzss_decompress(arena, r->data + r->pos, reader_remaining(r), n * elem, LZSS_CHECKSUM_UNSIGNED, &out, &used);
    if (e != ARMA_OK)
    {
        reader_fail(r, e);
        return NULL;
    }
    r->pos += used;
    return out;
}

static Arma_Error load_oprw_ofp(Reader* r, Arena* arena, Wrp_Oprw* o)
{
    o->layer_x = o->layer_y = o->map_x = o->map_y = 256;
    o->layer_cell_size = 50; // not stored: OFP's cells are always 50 m (12.8 km islands)
    if (o->version >= 3)
    {
        o->layer_x = read_u32(r);
        o->layer_y = read_u32(r);
        o->map_x = read_u32(r);
        o->map_y = read_u32(r);
        TRY(r->err);
        if (!dims_ok(o->layer_x, o->layer_y, o->map_x, o->map_y, 1u << 14)) return ARMA_ERR_INVALID_DATA;
    }
    size_t layer = o->layer_x * o->layer_y, grid = o->map_x * o->map_y;
    r->lzo = false;
    size_t start = r->pos;
    o->geography = ofp_block(r, arena, 4, layer);
    keep(o, WRP_BLOCK_GEOGRAPHY, r, start, o->geography, layer * 4);
    start = r->pos;
    o->sound_map = ofp_block(r, arena, 1, layer);
    keep(o, WRP_BLOCK_SOUND_MAP, r, start, o->sound_map, layer);
    o->sound_map_side = o->layer_x;
    o->mountains = (float(*)[3])reader_read_counted_array(r, 12, arena, &o->mountain_count);
    start = r->pos;
    o->material_index = ofp_block(r, arena, 2, layer);
    keep(o, WRP_BLOCK_MATERIAL_INDEX, r, start, o->material_index, layer * 2);
    start = r->pos;
    o->random = ofp_block(r, arena, 1, layer * 4);
    keep(o, WRP_BLOCK_RANDOM, r, start, o->random, layer * 4);
    start = r->pos;
    o->elevation = ofp_block(r, arena, 4, grid);
    keep(o, WRP_BLOCK_ELEVATION, r, start, o->elevation, grid * 4);
    TRY(r->err);
    TRY(read_names(r, arena, o));

    size_t cap = 0;
    for (;;)
    {
        uint32_t id = read_u32(r);
        TRY(r->err);
        if (id == 0xFFFFFFFFu) break;
        Wrp_Object obj;
        memset(&obj, 0, sizeof(obj));
        obj.id = id;
        obj.model_index = read_u32(r);
        wrp_read_matrix(r, obj.transform);
        TRY(r->err);
        if (id > o->max_object_id) o->max_object_id = id;
        ARRAY_PUSH(arena, o->objects, o->object_count, cap);
        o->objects[o->object_count - 1] = obj;
    }
    if (!reader_at_end(r)) return ARMA_ERR_INVALID_DATA;
    return ARMA_OK;
}

Arma_Error wrp_load_oprw(Arena* arena, const uint8_t* data, size_t size, Wrp_Oprw* out)
{
    memset(out, 0, sizeof(*out));
    Wrp_Oprw* o = out;
    uint8_t* bytes = (uint8_t*)data;
    if (size >= 4 && memcmp(data, "OPRW", 4) != 0)
    {
        TRY(lzss_decompress_unknown_size(arena, data, size, LZSS_CHECKSUM_UNSIGNED, &bytes, &size));
        o->lzss_packed = true;
    }
    o->data = bytes;
    o->size = size;
    Reader rd = reader_make(bytes, size);
    Reader* r = &rd;
    if (!reader_expect_magic(r, "OPRW")) return r->err;
    o->version = read_u32(r);
    TRY(r->err);
    uint32_t v = o->version;
    if (v == 2 || v == 3) return load_oprw_ofp(r, arena, o);
    if (v < WRP_OPRW_MIN_VERSION || v > WRP_OPRW_MAX_VERSION) return ARMA_ERR_UNSUPPORTED_VERSION;
    r->version = v;
    r->lzo = v >= 23;

    if (v >= 25) o->app_id = read_u32(r);
    o->layer_x = read_u32(r);
    o->layer_y = read_u32(r);
    o->map_x = read_u32(r);
    o->map_y = read_u32(r);
    o->layer_cell_size = read_f32(r);
    TRY(r->err);
    if (!dims_ok(o->layer_x, o->layer_y, o->map_x, o->map_y, 1u << 16)) return ARMA_ERR_INVALID_DATA;
    size_t layer = o->layer_x * o->layer_y, grid = o->map_x * o->map_y;

    size_t start = r->pos;
    uint16_t* geo = wrp_read_quad_tree(r, 2, o->layer_x, o->layer_y, arena);
    if (geo)
    {
        o->geography = ARENA_ARRAY(arena, uint32_t, layer);
        for (size_t i = 0; i < layer; i++) o->geography[i] = geo[i];
    }
    keep(o, WRP_BLOCK_GEOGRAPHY, r, start, o->geography, layer * 4);
    start = r->pos;
    o->sound_map = wrp_read_quad_tree_natural(r, arena, &o->sound_map_side);
    keep(o, WRP_BLOCK_SOUND_MAP, r, start, o->sound_map, o->sound_map_side * o->sound_map_side);
    o->mountains = (float(*)[3])reader_read_counted_array(r, 12, arena, &o->mountain_count);
    start = r->pos;
    o->material_index = wrp_read_quad_tree(r, 2, o->layer_x, o->layer_y, arena);
    keep(o, WRP_BLOCK_MATERIAL_INDEX, r, start, o->material_index, layer * 2);
    if (v < 21)
    {
        start = r->pos;
        o->random = read_compressed(r, layer * 2, false, arena);
        keep(o, WRP_BLOCK_RANDOM, r, start, o->random, layer * 2);
    }
    if (v >= 18)
    {
        start = r->pos;
        o->grass = read_compressed(r, grid, false, arena);
        keep(o, WRP_BLOCK_GRASS, r, start, o->grass, grid);
    }
    if (v >= 22)
    {
        start = r->pos;
        o->primary_texture = read_compressed(r, grid, false, arena);
        keep(o, WRP_BLOCK_PRIMARY_TEXTURE, r, start, o->primary_texture, grid);
    }
    start = r->pos;
    o->elevation = read_compressed_array_n(r, grid, 4, arena);
    keep(o, WRP_BLOCK_ELEVATION, r, start, o->elevation, grid * 4);
    TRY(r->err);

    TRY(read_names(r, arena, o));
    if (v >= 15)
    {
        size_t n = read_count(r, 18);
        TRY(r->err);
        o->entity_count = n;
        o->entities = ARENA_ARRAY(arena, Wrp_Entity, n);
        for (size_t i = 0; i < n; i++)
        {
            Wrp_Entity* e = &o->entities[i];
            e->class_name = read_cstring(r);
            e->model = read_cstring(r);
            read_vec3(r, e->position);
            e->object_id = read_u32(r);
        }
    }

    start = r->pos;
    o->object_offsets = wrp_read_quad_tree(r, 4, o->layer_x, o->layer_y, arena);
    keep(o, WRP_BLOCK_OBJECT_OFFSETS, r, start, o->object_offsets, layer * 4);
    o->objects_size = read_u32(r);
    start = r->pos;
    o->map_object_offsets = wrp_read_quad_tree(r, 4, o->layer_x, o->layer_y, arena);
    keep(o, WRP_BLOCK_MAP_OBJECT_OFFSETS, r, start, o->map_object_offsets, layer * 4);
    o->map_info_size = read_u32(r);
    start = r->pos;
    o->persistent = read_compressed(r, layer, false, arena);
    keep(o, WRP_BLOCK_PERSISTENT, r, start, o->persistent, layer);
    start = r->pos;
    o->subdivision_hints = read_compressed(r, grid, false, arena);
    keep(o, WRP_BLOCK_SUBDIVISION_HINTS, r, start, o->subdivision_hints, grid);
    o->max_object_id = read_u32(r);
    o->road_net_size = read_u32(r);
    TRY(r->err);

    size_t road_start = r->pos;
    o->road_net = ARENA_ARRAY(arena, Wrp_Road_Cell, layer);
    for (size_t c = 0; c < layer; c++)
    {
        size_t n = read_count(r, 6);
        TRY(r->err);
        if (n == 0) continue;
        Wrp_Road_Cell* cell = &o->road_net[c];
        cell->count = n;
        cell->links = ARENA_ARRAY(arena, Wrp_Road_Link, n);
        for (size_t i = 0; i < n; i++)
        {
            Wrp_Road_Link* l = &cell->links[i];
            size_t np = read_u16(r);
            l->position_count = np;
            l->positions = (float(*)[3])reader_read_array(r, np, 12, arena);
            if (v >= 24) l->types = reader_take(r, np);
            l->flags = read_u32(r);
            if (v >= 16)
            {
                l->model = read_cstring(r);
                wrp_read_matrix(r, l->transform);
            }
            TRY(r->err);
        }
    }
    // The road net size is the byte size of all of it.
    if ((uint32_t)(r->pos - road_start) != o->road_net_size) return ARMA_ERR_INVALID_DATA;

    size_t object_size = v >= 14 ? OBJECT_SIZE : OBJECT_SIZE - 4;
    if (o->objects_size % object_size != 0 || o->objects_size > reader_remaining(r)) return ARMA_ERR_INVALID_DATA;
    o->object_count = o->objects_size / object_size;
    o->objects = ARENA_ARRAY(arena, Wrp_Object, o->object_count);
    for (size_t i = 0; i < o->object_count; i++)
    {
        Wrp_Object* obj = &o->objects[i];
        obj->id = read_u32(r);
        obj->model_index = read_u32(r);
        wrp_read_matrix(r, obj->transform);
        if (v >= 14) obj->shape_params = read_u32(r);
    }
    TRY(r->err);

    size_t map_start = r->pos, cap = 0;
    while (!reader_at_end(r))
    {
        Wrp_Map_Info m;
        TRY(read_map_info(r, arena, &m));
        ARRAY_PUSH(arena, o->map_infos, o->map_info_count, cap);
        o->map_infos[o->map_info_count - 1] = m;
    }
    if ((uint32_t)(r->pos - map_start) != o->map_info_size) return ARMA_ERR_INVALID_DATA;
    return ARMA_OK;
}

// ---- writing ----

// Writes the stored bytes of a block whose content is unchanged; false if it changed (or was not loaded).
static bool write_stored(Writer* w, const Wrp_Oprw* o, Wrp_Oprw_Block b, const void* field, size_t field_size)
{
    const Wrp_Stored_Block* s = &o->stored[b];
    if (!s->kept || arma_fnv1a64(field, field_size) != s->hash) return false;
    write_bytes(w, s->data, s->size);
    return true;
}

static void write_grid(Writer* w, const Wrp_Oprw* o, Wrp_Oprw_Block b, const void* field, size_t field_size)
{
    if (!write_stored(w, o, b, field, field_size)) write_compressed(w, field, field_size, false);
}

static void write_ofp_block(Writer* w, const Wrp_Oprw* o, Wrp_Oprw_Block b, const void* field, size_t field_size)
{
    if (write_stored(w, o, b, field, field_size)) return;
    uint8_t* packed;
    size_t n;
    lzss_compress(w->arena, field, field_size, LZSS_CHECKSUM_UNSIGNED, &packed, &n);
    write_bytes(w, packed, n);
}

static void write_names(Writer* w, const Wrp_Oprw* o)
{
    write_u32(w, (uint32_t)o->material_count);
    for (size_t i = 0; i < o->material_count; i++)
    {
        write_cstring(w, o->materials[i].name);
        write_u8(w, o->materials[i].major);
    }
    write_u32(w, (uint32_t)o->model_count);
    for (size_t i = 0; i < o->model_count; i++) write_cstring(w, o->models[i]);
}

static void write_corners(Writer* w, const float c[4][2])
{
    for (int i = 0; i < 4; i++)
    {
        write_f32(w, c[i][0]);
        write_f32(w, c[i][1]);
    }
}

static Arma_Error write_map_info(Writer* w, const Wrp_Map_Info* m)
{
    // The layout must be the one the reader expects for the type.
    Wrp_Map_Layout want = wrp_map_layout(m->type);
    if (want == WRP_MAP_NONE) return ARMA_ERR_UNSUPPORTED_FEATURE;
    if (m->layout != want) return ARMA_ERR_INVALID_DATA;
    write_u32(w, m->type);
    switch (m->layout)
    {
    case WRP_MAP_POINT:
        write_u32(w, m->data.point.object_id);
        write_f32(w, m->data.point.x);
        write_f32(w, m->data.point.y);
        break;
    case WRP_MAP_BOX:
        write_u32(w, m->data.box.object_id);
        write_corners(w, m->data.box.corners);
        break;
    case WRP_MAP_BOX_COLOR:
        write_u32(w, m->data.box_color.object_id);
        write_corners(w, m->data.box_color.corners);
        write_bytes(w, m->data.box_color.color, 4);
        break;
    case WRP_MAP_AREA:
        write_u32(w, m->data.area.color);
        write_u32(w, m->data.area.indicator);
        for (int i = 0; i < 4; i++) write_f32(w, m->data.area.floats[i]);
        break;
    case WRP_MAP_RECT:
        write_u32(w, m->data.rect.object_id);
        for (int i = 0; i < 4; i++) write_f32(w, m->data.rect.floats[i]);
        break;
    case WRP_MAP_LINE:
        write_u32(w, m->data.line.object_id);
        for (int i = 0; i < 6; i++) write_f32(w, m->data.line.line[i]);
        write_u8(w, m->data.line.unknown);
        break;
    case WRP_MAP_POLYGON:
        write_u32(w, m->data.polygon.object_id);
        write_u32(w, (uint32_t)m->data.polygon.point_count);
        write_bytes(w, m->data.polygon.points, m->data.polygon.point_count * 8);
        break;
    case WRP_MAP_NONE:
        break;
    }
    return ARMA_OK;
}

// The written file, LZSS-packed as a whole if it was loaded that way.
static Arma_Error finish(Writer* w, const Wrp_Oprw* o, uint8_t** out, size_t* size)
{
    if (!o->lzss_packed)
    {
        *out = w->buf;
        *size = w->len;
        return ARMA_OK;
    }
    lzss_compress(w->arena, w->buf, w->len, LZSS_CHECKSUM_UNSIGNED, out, size);
    return ARMA_OK;
}

/*
OFP's v2 and v3: grids as LZSS blocks with no count, objects ended by an id of 0xFFFFFFFF. v2 terrains are always
256 x 256.
*/
static Arma_Error write_oprw_ofp(const Wrp_Oprw* o, Arena* arena, uint8_t** out, size_t* size)
{
    size_t layer = o->layer_x * o->layer_y, grid = o->map_x * o->map_y;
    if (o->version == 2 && (o->layer_x != 256 || o->layer_y != 256 || o->map_x != 256 || o->map_y != 256))
        return ARMA_ERR_INVALID_DATA;
    if (layer == 0 || grid == 0 || !o->geography || !o->sound_map || o->sound_map_side != o->layer_x ||
        !o->material_index || !o->random || !o->elevation)
        return ARMA_ERR_INVALID_DATA;
    Writer w = writer_make(arena, 1 << 20);
    write_str(&w, "OPRW");
    write_u32(&w, o->version);
    if (o->version >= 3)
    {
        write_u32(&w, (uint32_t)o->layer_x);
        write_u32(&w, (uint32_t)o->layer_y);
        write_u32(&w, (uint32_t)o->map_x);
        write_u32(&w, (uint32_t)o->map_y);
    }
    write_ofp_block(&w, o, WRP_BLOCK_GEOGRAPHY, o->geography, layer * 4);
    write_ofp_block(&w, o, WRP_BLOCK_SOUND_MAP, o->sound_map, layer);
    write_u32(&w, (uint32_t)o->mountain_count);
    write_bytes(&w, o->mountains, o->mountain_count * 12);
    write_ofp_block(&w, o, WRP_BLOCK_MATERIAL_INDEX, o->material_index, layer * 2);
    write_ofp_block(&w, o, WRP_BLOCK_RANDOM, o->random, layer * 4);
    write_ofp_block(&w, o, WRP_BLOCK_ELEVATION, o->elevation, grid * 4);
    write_names(&w, o);
    for (size_t i = 0; i < o->object_count; i++)
    {
        const Wrp_Object* obj = &o->objects[i];
        if (obj->id == 0xFFFFFFFFu) return ARMA_ERR_INVALID_DATA;
        write_u32(&w, obj->id);
        write_u32(&w, obj->model_index);
        wrp_write_matrix(&w, obj->transform);
    }
    write_u32(&w, 0xFFFFFFFFu);
    return finish(&w, o, out, size);
}

Arma_Error wrp_write_oprw(const Wrp_Oprw* o, Arena* arena, uint8_t** out, size_t* size)
{
    uint32_t v = o->version;
    if (v == 2 || v == 3) return write_oprw_ofp(o, arena, out, size);
    if (v < WRP_OPRW_MIN_VERSION || v > WRP_OPRW_MAX_VERSION) return ARMA_ERR_UNSUPPORTED_VERSION;
    size_t layer = o->layer_x * o->layer_y, grid = o->map_x * o->map_y;
    // C arrays carry no length: the grids must be there, sized by the dimensions.
    if (layer == 0 || grid == 0 || !o->geography || !o->material_index || !o->object_offsets ||
        !o->map_object_offsets || !o->road_net || !o->elevation || !o->persistent || !o->subdivision_hints ||
        !o->sound_map || o->sound_map_side == 0 || (v < 21 && !o->random) || (v >= 18 && !o->grass) ||
        (v >= 22 && !o->primary_texture))
        return ARMA_ERR_INVALID_DATA;
    Writer w = writer_make(arena, 1 << 20);
    w.lzo = v >= 23;
    write_str(&w, "OPRW");
    write_u32(&w, v);
    if (v >= 25) write_u32(&w, o->app_id);
    write_u32(&w, (uint32_t)o->layer_x);
    write_u32(&w, (uint32_t)o->layer_y);
    write_u32(&w, (uint32_t)o->map_x);
    write_u32(&w, (uint32_t)o->map_y);
    write_f32(&w, o->layer_cell_size);

    if (!write_stored(&w, o, WRP_BLOCK_GEOGRAPHY, o->geography, layer * 4))
    {
        uint16_t* geo = ARENA_ARRAY(arena, uint16_t, layer);
        for (size_t i = 0; i < layer; i++)
        {
            if (o->geography[i] > 0xFFFF) return ARMA_ERR_INVALID_DATA;
            geo[i] = (uint16_t)o->geography[i];
        }
        TRY(wrp_write_quad_tree(&w, geo, 2, o->layer_x, o->layer_y, 0));
    }
    size_t sound = o->sound_map_side * o->sound_map_side;
    if (!write_stored(&w, o, WRP_BLOCK_SOUND_MAP, o->sound_map, sound))
        TRY(wrp_write_quad_tree(&w, o->sound_map, 1, o->sound_map_side, o->sound_map_side, 0));
    write_u32(&w, (uint32_t)o->mountain_count);
    write_bytes(&w, o->mountains, o->mountain_count * 12);
    if (!write_stored(&w, o, WRP_BLOCK_MATERIAL_INDEX, o->material_index, layer * 2))
        TRY(wrp_write_quad_tree(&w, o->material_index, 2, o->layer_x, o->layer_y, 0));
    if (v < 21) write_grid(&w, o, WRP_BLOCK_RANDOM, o->random, layer * 2);
    if (v >= 18) write_grid(&w, o, WRP_BLOCK_GRASS, o->grass, grid);
    if (v >= 22) write_grid(&w, o, WRP_BLOCK_PRIMARY_TEXTURE, o->primary_texture, grid);
    write_grid(&w, o, WRP_BLOCK_ELEVATION, o->elevation, grid * 4);

    write_names(&w, o);
    if (v >= 15)
    {
        write_u32(&w, (uint32_t)o->entity_count);
        for (size_t i = 0; i < o->entity_count; i++)
        {
            const Wrp_Entity* e = &o->entities[i];
            write_cstring(&w, e->class_name);
            write_cstring(&w, e->model);
            write_vec3(&w, e->position);
            write_u32(&w, e->object_id);
        }
    }

    size_t object_size = v >= 14 ? OBJECT_SIZE : OBJECT_SIZE - 4;
    if (!write_stored(&w, o, WRP_BLOCK_OBJECT_OFFSETS, o->object_offsets, layer * 4))
        TRY(wrp_write_quad_tree(&w, o->object_offsets, 4, o->layer_x, o->layer_y, 0xFFFFFFFFu));
    write_u32(&w, (uint32_t)(o->object_count * object_size));
    if (!write_stored(&w, o, WRP_BLOCK_MAP_OBJECT_OFFSETS, o->map_object_offsets, layer * 4))
        TRY(wrp_write_quad_tree(&w, o->map_object_offsets, 4, o->layer_x, o->layer_y, 0xFFFFFFFFu));
    size_t map_info_size_at = w.len;
    write_u32(&w, 0);
    write_grid(&w, o, WRP_BLOCK_PERSISTENT, o->persistent, layer);
    write_grid(&w, o, WRP_BLOCK_SUBDIVISION_HINTS, o->subdivision_hints, grid);
    write_u32(&w, o->max_object_id);

    size_t road_size_at = w.len;
    write_u32(&w, 0);
    size_t road_start = w.len;
    for (size_t c = 0; c < layer; c++)
    {
        const Wrp_Road_Cell* cell = &o->road_net[c];
        write_u32(&w, (uint32_t)cell->count);
        for (size_t i = 0; i < cell->count; i++)
        {
            const Wrp_Road_Link* l = &cell->links[i];
            if (l->position_count > 0xFFFF || (v >= 24 && l->position_count && !l->types)) return ARMA_ERR_INVALID_DATA;
            write_u16(&w, (uint16_t)l->position_count);
            write_bytes(&w, l->positions, l->position_count * 12);
            if (v >= 24) write_bytes(&w, l->types, l->position_count);
            write_u32(&w, l->flags);
            if (v >= 16)
            {
                write_cstring(&w, l->model);
                wrp_write_matrix(&w, l->transform);
            }
        }
    }
    writer_patch_u32(&w, road_size_at, (uint32_t)(w.len - road_start));

    for (size_t i = 0; i < o->object_count; i++)
    {
        const Wrp_Object* obj = &o->objects[i];
        write_u32(&w, obj->id);
        write_u32(&w, obj->model_index);
        wrp_write_matrix(&w, obj->transform);
        if (v >= 14) write_u32(&w, obj->shape_params);
    }

    size_t map_start = w.len;
    for (size_t i = 0; i < o->map_info_count; i++) TRY(write_map_info(&w, &o->map_infos[i]));
    writer_patch_u32(&w, map_info_size_at, (uint32_t)(w.len - map_start));
    return finish(&w, o, out, size);
}
