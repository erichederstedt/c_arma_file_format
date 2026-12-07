#include "wrp_internal.h"

#include <math.h>

// ---- 8WVR, 9VBW, 0WZD ----

const char* const WRP_WVR8_MAGICS[3] = {"8WVR", "9VBW", "0WZD"};

#define WVR8_OBJECT_HEADER (4 * 12 + 4 + 4) // transform, id, name length

bool wrp_wvr8_kind(const uint8_t* data, size_t size, Wrp_Wvr8_Kind* kind)
{
    *kind = WRP_WVR8;
    if (size < 4) return false;
    for (int k = 0; k < 3; k++)
    {
        if (memcmp(data, WRP_WVR8_MAGICS[k], 4) == 0)
        {
            *kind = (Wrp_Wvr8_Kind)k;
            return true;
        }
    }
    return false;
}

static bool is_zero(const uint8_t* b, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (b[i]) return false;
    return true;
}

// A u32 length and that many bytes.
static String_View read_str32(Reader* r)
{
    size_t n = read_count(r, 1);
    const uint8_t* b = reader_take(r, n);
    return b ? string_view((char*)b, n) : SV_NULL;
}

// A material count, then per material its names until a 0 length.
static Arma_Error read_material_layer(Reader* r, Arena* arena, Wrp_Names** out, size_t* count)
{
    size_t n = read_count(r, 4);
    TRY(r->err);
    *count = n;
    *out = ARENA_ARRAY(arena, Wrp_Names, n);
    for (size_t i = 0; i < n; i++)
    {
        Wrp_Names* m = &(*out)[i];
        size_t cap = 0;
        for (;;)
        {
            size_t l = read_count(r, 1);
            TRY(r->err);
            if (l == 0) break;
            const uint8_t* b = reader_take(r, l);
            TRY(r->err);
            *ARRAY_PUSH(arena, m->names, m->count, cap) = string_view((char*)b, l);
        }
    }
    return ARMA_OK;
}

Arma_Error wrp_load_wvr8(Arena* arena, const uint8_t* data, size_t size, Wrp_Wvr8* out)
{
    memset(out, 0, sizeof(*out));
    Wrp_Wvr8* w = out;
    if (!wrp_wvr8_kind(data, size, &w->kind)) return size < 4 ? ARMA_ERR_UNEXPECTED_EOF : ARMA_ERR_BAD_MAGIC;
    Reader rd = reader_make((uint8_t*)data, size);
    Reader* r = &rd;
    r->pos = 4;
    w->layer_x = read_u32(r);
    w->layer_y = read_u32(r);
    w->map_x = read_u32(r);
    w->map_y = read_u32(r);
    w->layer_cell_size = read_f32(r);
    TRY(r->err);
    size_t dims[4] = {w->layer_x, w->layer_y, w->map_x, w->map_y};
    for (int i = 0; i < 4; i++)
        if (dims[i] == 0 || dims[i] > (1u << 16)) return ARMA_ERR_INVALID_DATA;
    w->elevation = reader_read_array(r, w->map_x * w->map_y, 4, arena);
    w->material_index = reader_read_array(r, w->layer_x * w->layer_y, 2, arena);
    TRY(r->err);
    TRY(read_material_layer(r, arena, &w->materials, &w->material_count));
    if (w->kind == WRP_VBW9 && w->material_count > 0)
    {
        size_t cap = 0;
        for (;;)
        {
            Wrp_Material_Layer layer;
            TRY(read_material_layer(r, arena, &layer.materials, &layer.count));
            if (layer.count == 0) break;
            *ARRAY_PUSH(arena, w->extra_layers, w->extra_layer_count, cap) = layer;
        }
    }
    size_t cap = 0;
    while (!reader_at_end(r))
    {
        size_t rest = reader_remaining(r);
        if (rest < WVR8_OBJECT_HEADER && is_zero(data + r->pos, rest))
        {
            w->trailer = data + r->pos;
            w->trailer_size = rest;
            break;
        }
        Wrp_Wvr8_Object o;
        wrp_read_matrix(r, o.transform);
        o.id = read_u32(r);
        o.model = read_str32(r);
        TRY(r->err);
        *ARRAY_PUSH(arena, w->objects, w->object_count, cap) = o;
    }
    return ARMA_OK;
}

static void write_str32(Writer* w, String_View s)
{
    write_u32(w, (uint32_t)s.length);
    write_sv(w, s);
}

static Arma_Error write_material_layer(Writer* w, const Wrp_Names* materials, size_t count)
{
    write_u32(w, (uint32_t)count);
    for (size_t i = 0; i < count; i++)
    {
        for (size_t k = 0; k < materials[i].count; k++)
        {
            if (materials[i].names[k].length == 0) return ARMA_ERR_INVALID_DATA; // a 0 length ends the list
            write_str32(w, materials[i].names[k]);
        }
        write_u32(w, 0);
    }
    return ARMA_OK;
}

Arma_Error wrp_write_wvr8(const Wrp_Wvr8* e, Arena* arena, uint8_t** out, size_t* size)
{
    size_t grid = e->map_x * e->map_y, layer = e->layer_x * e->layer_y;
    if (grid == 0 || layer == 0 || !e->elevation || !e->material_index || (unsigned)e->kind > WRP_WZD0)
        return ARMA_ERR_INVALID_DATA;
    Writer w = writer_make(arena, 24 + grid * 4 + layer * 2 + e->object_count * 100);
    write_str(&w, WRP_WVR8_MAGICS[e->kind]);
    write_u32(&w, (uint32_t)e->layer_x);
    write_u32(&w, (uint32_t)e->layer_y);
    write_u32(&w, (uint32_t)e->map_x);
    write_u32(&w, (uint32_t)e->map_y);
    write_f32(&w, e->layer_cell_size);
    write_bytes(&w, e->elevation, grid * 4);
    write_bytes(&w, e->material_index, layer * 2);
    TRY(write_material_layer(&w, e->materials, e->material_count));
    if (e->kind == WRP_VBW9)
    {
        // Layers end with an empty one (which a first empty layer already is).
        if (e->material_count == 0 && e->extra_layer_count > 0) return ARMA_ERR_INVALID_DATA;
        for (size_t i = 0; i < e->extra_layer_count; i++)
        {
            if (e->extra_layers[i].count == 0) return ARMA_ERR_INVALID_DATA;
            TRY(write_material_layer(&w, e->extra_layers[i].materials, e->extra_layers[i].count));
        }
        if (e->material_count > 0) write_u32(&w, 0);
    }
    else if (e->extra_layer_count > 0)
    {
        return ARMA_ERR_INVALID_DATA; // only 9VBW has more than one layer
    }
    for (size_t i = 0; i < e->object_count; i++)
    {
        wrp_write_matrix(&w, e->objects[i].transform);
        write_u32(&w, e->objects[i].id);
        write_str32(&w, e->objects[i].model);
    }
    if (e->trailer_size && (!e->trailer || !is_zero(e->trailer, e->trailer_size))) return ARMA_ERR_INVALID_DATA;
    write_bytes(&w, e->trailer, e->trailer_size);
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

// ---- 4WVR, 1WVR ----

// The text before the first 0 byte, if there is one and the text is printable.
static bool asciiz(const uint8_t* b, size_t n, String_View* out)
{
    for (size_t i = 0; i < n; i++)
    {
        if (b[i] == 0)
        {
            if (out) *out = string_view((char*)b, i);
            return true;
        }
        if (b[i] < 0x20 || b[i] > 0x7E) return false;
    }
    return false;
}

static bool is_model_name(String_View s)
{
    return s.length > 4 && sv_ends_with_fold(s, SV(".p3d"));
}

// A 64-byte 1WVR record is an object when bytes 16.. hold a model name (a net header has the end of its name
// there, which is not a .p3d).
static bool is_wvr1_object(const uint8_t* rec)
{
    String_View name;
    return asciiz(rec + 16, WRP_WVR1_MODEL_SIZE, &name) && is_model_name(name);
}

/*
The 4WVR layout whose texture table and object names read as text. With 16-bit elevations the table starts at
12 + 4n, with f32 ones at 12 + 6n; the bytes the other reading would take for names are grid values, which rarely
look like a table of ASCIIZ names. When both read (or neither), I16.
*/
static int wvr4_score(const uint8_t* data, size_t size, size_t n, size_t elevation_size)
{
    size_t table = 12 + n * (elevation_size + 2);
    size_t objects = table + WRP_WVR4_TEXTURES * WRP_WVR_NAME_SIZE;
    if (objects > size || (size - objects) % WRP_WVR4_OBJECT_SIZE != 0) return -1;
    int named = 0;
    for (size_t i = 0; i < WRP_WVR4_TEXTURES; i++)
    {
        String_View name;
        if (!asciiz(data + table + i * WRP_WVR_NAME_SIZE, WRP_WVR_NAME_SIZE, &name)) return -1;
        if (sv_index_byte(name, '.') >= 0) named++;
    }
    for (size_t at = objects; at < size; at += WRP_WVR4_OBJECT_SIZE)
    {
        if (!asciiz(data + at + 52, WRP_WVR4_MODEL_SIZE, NULL)) return -1;
    }
    return named;
}

static Arma_Error detect_wvr4_encoding(const uint8_t* data, size_t size, size_t n, Wrp_Elevation_Encoding* out)
{
    int s16 = wvr4_score(data, size, n, 2), s32 = wvr4_score(data, size, n, 4);
    *out = WRP_ELEVATION_I16;
    if (s16 < 0 && s32 < 0)
        return size < 12 + n * 4 + WRP_WVR4_TEXTURES * WRP_WVR_NAME_SIZE ? ARMA_ERR_UNEXPECTED_EOF : ARMA_ERR_INVALID_DATA;
    if (s32 > s16) *out = WRP_ELEVATION_F32;
    return ARMA_OK;
}

static float* read_elevation(Reader* r, Arena* arena, size_t n, Wrp_Elevation_Encoding encoding)
{
    if (encoding == WRP_ELEVATION_F32) return reader_read_array(r, n, 4, arena);
    const uint8_t* raw = reader_take(r, n * 2);
    if (!raw) return NULL;
    float* out = ARENA_ARRAY(arena, float, n);
    for (size_t i = 0; i < n; i++)
    {
        int16_t v = (int16_t)(raw[2 * i] | raw[2 * i + 1] << 8);
        out[i] = (float)v * WRP_WVR_ELEVATION_STEP;
    }
    return out;
}

static Arma_Error write_elevation(Writer* w, const float* elevation, size_t n, Wrp_Elevation_Encoding encoding)
{
    if (encoding == WRP_ELEVATION_F32)
    {
        write_bytes(w, elevation, n * 4);
        return ARMA_OK;
    }
    for (size_t i = 0; i < n; i++)
    {
        float units = roundf(elevation[i] / WRP_WVR_ELEVATION_STEP);
        if (!(units >= -32768 && units <= 32767)) return ARMA_ERR_INVALID_DATA;
        write_i16(w, (int16_t)units);
    }
    return ARMA_OK;
}

static String_View* read_names(Reader* r, Arena* arena, size_t count, size_t size)
{
    String_View* names = ARENA_ARRAY(arena, String_View, count);
    for (size_t i = 0; i < count; i++) names[i] = read_fixed_string(r, size);
    return names;
}

static Arma_Error write_names(Writer* w, const String_View* names, size_t n, size_t count, size_t size)
{
    if (n > count) return ARMA_ERR_INVALID_DATA;
    for (size_t i = 0; i < n; i++)
    {
        if (names[i].length >= size || sv_index_byte(names[i], 0) >= 0) return ARMA_ERR_INVALID_DATA;
        write_fixed_string(w, names[i], size);
    }
    write_zeros(w, (count - n) * size);
    return ARMA_OK;
}

static bool grid_ok(size_t x, size_t y)
{
    return x > 0 && y > 0 && x <= (1u << 14) && y <= (1u << 14);
}

Arma_Error wrp_load_wvr4(Arena* arena, const uint8_t* data, size_t size, Wrp_Wvr4* out)
{
    memset(out, 0, sizeof(*out));
    Wrp_Wvr4* w = out;
    Reader rd = reader_make((uint8_t*)data, size);
    Reader* r = &rd;
    if (!reader_expect_magic(r, "4WVR")) return r->err;
    w->size_x = read_u32(r);
    w->size_y = read_u32(r);
    TRY(r->err);
    if (!grid_ok(w->size_x, w->size_y)) return ARMA_ERR_INVALID_DATA;
    size_t n = w->size_x * w->size_y;
    TRY(detect_wvr4_encoding(data, size, n, &w->encoding));
    w->elevation = read_elevation(r, arena, n, w->encoding);
    w->texture_index = reader_read_array(r, n, 2, arena);
    w->textures = read_names(r, arena, WRP_WVR4_TEXTURES, WRP_WVR_NAME_SIZE);
    w->texture_count = WRP_WVR4_TEXTURES;
    TRY(r->err);
    if (reader_remaining(r) % WRP_WVR4_OBJECT_SIZE != 0) return ARMA_ERR_INVALID_DATA;
    w->object_count = reader_remaining(r) / WRP_WVR4_OBJECT_SIZE;
    w->objects = ARENA_ARRAY(arena, Wrp_Wvr4_Object, w->object_count);
    for (size_t i = 0; i < w->object_count; i++)
    {
        Wrp_Wvr4_Object* o = &w->objects[i];
        wrp_read_matrix(r, o->transform);
        o->id = read_u32(r);
        o->model = read_fixed_string(r, WRP_WVR4_MODEL_SIZE);
    }
    return r->err;
}

Arma_Error wrp_load_wvr1(Arena* arena, const uint8_t* data, size_t size, Wrp_Wvr1* out)
{
    memset(out, 0, sizeof(*out));
    Wrp_Wvr1* w = out;
    Reader rd = reader_make((uint8_t*)data, size);
    Reader* r = &rd;
    if (!reader_expect_magic(r, "1WVR")) return r->err;
    w->size_x = read_u32(r);
    w->size_y = read_u32(r);
    TRY(r->err);
    if (!grid_ok(w->size_x, w->size_y)) return ARMA_ERR_INVALID_DATA;
    size_t n = w->size_x * w->size_y;
    w->elevation = read_elevation(r, arena, n, WRP_ELEVATION_I16);
    w->texture_index = reader_read_array(r, n, 2, arena);
    w->textures = read_names(r, arena, WRP_WVR1_TEXTURES, WRP_WVR_NAME_SIZE);
    w->texture_count = WRP_WVR1_TEXTURES;
    TRY(r->err);

    size_t cap = 0;
    while (r->pos + WRP_WVR1_RECORD_SIZE <= size && is_wvr1_object(data + r->pos))
    {
        Wrp_Wvr1_Object* o = ARRAY_PUSH(arena, w->objects, w->object_count, cap);
        read_vec3(r, o->position);
        o->heading = read_f32(r);
        o->model = read_fixed_string(r, WRP_WVR1_MODEL_SIZE);
    }

    cap = 0;
    for (;;)
    {
        Wrp_Wvr1_Net net;
        memset(&net, 0, sizeof(net));
        net.name = read_fixed_string(r, WRP_WVR1_NET_NAME_SIZE);
        for (int i = 0; i < 5; i++) net.unknown[i] = read_u32(r);
        net.type = read_u32(r);
        read_vec3(r, net.point);
        net.scale = read_f32(r);
        TRY(r->err);
        if (net.name.length == 0) return ARMA_ERR_INVALID_DATA;
        if (sv_eq_c(net.name, WRP_WVR1_END_OF_NETS))
        {
            *ARRAY_PUSH(arena, w->nets, w->net_count, cap) = net;
            break;
        }
        size_t scap = 0;
        for (;;)
        {
            Wrp_Wvr1_Subnet s;
            s.x = read_f32(r);
            s.y = read_f32(r);
            TRY(r->err);
            if (s.x == 0 && s.y == 0) break;
            read_vec3(r, s.point);
            s.stepping = read_f32(r);
            s.unknown[0] = read_u32(r);
            s.unknown[1] = read_u32(r);
            TRY(r->err);
            *ARRAY_PUSH(arena, net.subnets, net.subnet_count, scap) = s;
        }
        *ARRAY_PUSH(arena, w->nets, w->net_count, cap) = net;
    }
    if (!reader_at_end(r)) return ARMA_ERR_INVALID_DATA;
    return ARMA_OK;
}

Arma_Error wrp_write_wvr4(const Wrp_Wvr4* e, Arena* arena, uint8_t** out, size_t* size)
{
    size_t n = e->size_x * e->size_y;
    if (n == 0 || !e->elevation || !e->texture_index || e->texture_count > WRP_WVR4_TEXTURES) return ARMA_ERR_INVALID_DATA;
    Writer w = writer_make(arena, 12 + n * 6 + WRP_WVR4_TEXTURES * WRP_WVR_NAME_SIZE + e->object_count * WRP_WVR4_OBJECT_SIZE);
    write_str(&w, "4WVR");
    write_u32(&w, (uint32_t)e->size_x);
    write_u32(&w, (uint32_t)e->size_y);
    TRY(write_elevation(&w, e->elevation, n, e->encoding));
    write_bytes(&w, e->texture_index, n * 2);
    TRY(write_names(&w, e->textures, e->texture_count, WRP_WVR4_TEXTURES, WRP_WVR_NAME_SIZE));
    for (size_t i = 0; i < e->object_count; i++)
    {
        const Wrp_Wvr4_Object* o = &e->objects[i];
        if (o->model.length >= WRP_WVR4_MODEL_SIZE) return ARMA_ERR_INVALID_DATA;
        wrp_write_matrix(&w, o->transform);
        write_u32(&w, o->id);
        write_fixed_string(&w, o->model, WRP_WVR4_MODEL_SIZE);
    }
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

static void write_net_header(Writer* w, const Wrp_Wvr1_Net* n)
{
    write_fixed_string(w, n->name, WRP_WVR1_NET_NAME_SIZE);
    for (int i = 0; i < 5; i++) write_u32(w, n->unknown[i]);
    write_u32(w, n->type);
    write_vec3(w, n->point);
    write_f32(w, n->scale);
}

Arma_Error wrp_write_wvr1(const Wrp_Wvr1* e, Arena* arena, uint8_t** out, size_t* size)
{
    size_t n = e->size_x * e->size_y;
    if (n == 0 || !e->elevation || !e->texture_index || e->texture_count > WRP_WVR1_TEXTURES) return ARMA_ERR_INVALID_DATA;
    Writer w = writer_make(arena, 12 + n * 4 + WRP_WVR1_TEXTURES * WRP_WVR_NAME_SIZE +
                                      (e->object_count + e->net_count + 1) * WRP_WVR1_RECORD_SIZE);
    write_str(&w, "1WVR");
    write_u32(&w, (uint32_t)e->size_x);
    write_u32(&w, (uint32_t)e->size_y);
    TRY(write_elevation(&w, e->elevation, n, WRP_ELEVATION_I16));
    write_bytes(&w, e->texture_index, n * 2);
    TRY(write_names(&w, e->textures, e->texture_count, WRP_WVR1_TEXTURES, WRP_WVR_NAME_SIZE));
    for (size_t i = 0; i < e->object_count; i++)
    {
        const Wrp_Wvr1_Object* o = &e->objects[i];
        if (!is_model_name(o->model) || o->model.length >= WRP_WVR1_MODEL_SIZE) return ARMA_ERR_INVALID_DATA;
        write_vec3(&w, o->position);
        write_f32(&w, o->heading);
        write_fixed_string(&w, o->model, WRP_WVR1_MODEL_SIZE);
    }
    bool ended = false;
    for (size_t i = 0; i < e->net_count; i++)
    {
        const Wrp_Wvr1_Net* net = &e->nets[i];
        if (net->name.length == 0 || net->name.length >= WRP_WVR1_NET_NAME_SIZE) return ARMA_ERR_INVALID_DATA;
        bool end = sv_eq_c(net->name, WRP_WVR1_END_OF_NETS);
        if (end && (i != e->net_count - 1 || net->subnet_count > 0)) return ARMA_ERR_INVALID_DATA;
        write_net_header(&w, net);
        if (end)
        {
            ended = true;
            break;
        }
        for (size_t k = 0; k < net->subnet_count; k++)
        {
            const Wrp_Wvr1_Subnet* s = &net->subnets[k];
            if (s->x == 0 && s->y == 0) return ARMA_ERR_INVALID_DATA; // would end the list
            write_f32(&w, s->x);
            write_f32(&w, s->y);
            write_vec3(&w, s->point);
            write_f32(&w, s->stepping);
            write_u32(&w, s->unknown[0]);
            write_u32(&w, s->unknown[1]);
        }
        write_f32(&w, 0);
        write_f32(&w, 0);
    }
    if (!ended)
    {
        Wrp_Wvr1_Net end;
        memset(&end, 0, sizeof(end));
        end.name = SV(WRP_WVR1_END_OF_NETS);
        write_net_header(&w, &end);
    }
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

Arma_Error wrp_wvr4_from_oprw(const Wrp_Oprw* o, Wrp_Elevation_Encoding encoding, Arena* arena, Wrp_Wvr4* out)
{
    memset(out, 0, sizeof(*out));
    if (o->layer_x != o->map_x || o->layer_y != o->map_y || o->material_count > WRP_WVR4_TEXTURES)
        return ARMA_ERR_INVALID_DATA;
    size_t n = o->map_x * o->map_y;
    out->size_x = o->map_x;
    out->size_y = o->map_y;
    out->encoding = encoding;
    out->elevation = arena_copy(arena, o->elevation, n * 4);
    out->texture_index = arena_copy(arena, o->material_index, n * 2);
    out->texture_count = o->material_count;
    out->textures = ARENA_ARRAY(arena, String_View, o->material_count);
    for (size_t i = 0; i < o->material_count; i++)
    {
        if (o->materials[i].name.length >= WRP_WVR_NAME_SIZE) return ARMA_ERR_INVALID_DATA;
        out->textures[i] = o->materials[i].name;
    }
    out->object_count = o->object_count;
    out->objects = ARENA_ARRAY(arena, Wrp_Wvr4_Object, o->object_count);
    for (size_t i = 0; i < o->object_count; i++)
    {
        const Wrp_Object* obj = &o->objects[i];
        if (obj->model_index >= o->model_count) return ARMA_ERR_INVALID_DATA;
        memcpy(out->objects[i].transform, obj->transform, sizeof(Wrp_Matrix));
        out->objects[i].id = obj->id;
        out->objects[i].model = o->models[obj->model_index];
    }
    return ARMA_OK;
}

float wrp_wvr4_elevation_at(const Wrp_Wvr4* w, size_t x, size_t y)
{
    return w->elevation[y * w->size_x + x];
}
