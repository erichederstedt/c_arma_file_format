#include "p3d_internal.h"

#define ODOL7_COMPRESS_MIN 1024

// u32 count and the elements; LZSS-packed (unsigned checksum) when `compressed` and they take 1024 bytes or more.
static void* odol7_array(Reader* r, Arena* arena, size_t elem_size, bool compressed, size_t* count)
{
    *count = 0;
    size_t n = read_count(r, 0);
    if (n == 0 || r->err != ARMA_OK) return NULL;
    size_t size = n * elem_size;
    if (!compressed || size < ODOL7_COMPRESS_MIN)
    {
        void* out = reader_read_array(r, n, elem_size, arena);
        if (out) *count = n;
        return out;
    }
    if (n > reader_remaining(r) * 9 / elem_size + 1)
    {
        reader_fail(r, ARMA_ERR_INVALID_DATA);
        return NULL;
    }
    uint8_t* data;
    size_t used;
    Arma_Error e = lzss_decompress(arena, r->data + r->pos, reader_remaining(r), size, LZSS_CHECKSUM_UNSIGNED, &data, &used);
    if (e != ARMA_OK)
    {
        reader_fail(r, e);
        return NULL;
    }
    r->pos += used;
    *count = n;
    return data;
}

static Arma_Error read_odol7_lod(Reader* r, Arena* arena, P3d_Odol7_Lod* l)
{
    l->vertex_flags = (uint32_t*)odol7_array(r, arena, 4, true, &l->vertex_flag_count);
    l->uvs = (float(*)[2])odol7_array(r, arena, 8, true, &l->uv_count);
    l->points = (float(*)[3])odol7_array(r, arena, 12, false, &l->point_count);
    l->normals = (float(*)[3])odol7_array(r, arena, 12, false, &l->normal_count);
    l->or_hints = read_u32(r);
    l->and_hints = read_u32(r);
    read_vec3(r, l->bbox_min);
    read_vec3(r, l->bbox_max);
    read_vec3(r, l->center);
    l->radius = read_f32(r);
    size_t n = read_count(r, 1);
    TRY(r->err);
    l->texture_count = n;
    l->textures = ARENA_ARRAY(arena, String_View, n);
    for (size_t i = 0; i < n; i++) l->textures[i] = read_cstring(r);
    l->edges_mlod = (uint16_t*)odol7_array(r, arena, 2, true, &l->edges_mlod_count);
    l->edges_vertex = (uint16_t*)odol7_array(r, arena, 2, true, &l->edges_vertex_count);

    n = read_count(r, 13);
    l->faces_size = read_u32(r);
    TRY(r->err);
    l->face_count = n;
    l->faces = ARENA_ARRAY(arena, P3d_Odol7_Face, n);
    for (size_t i = 0; i < n; i++)
    {
        P3d_Odol7_Face* f = &l->faces[i];
        f->flags = read_u32(r);
        f->texture = read_i16(r);
        f->count = read_u8(r);
        if (f->count < 3 || f->count > 4)
        {
            TRY(r->err);
            return ARMA_ERR_INVALID_DATA;
        }
        for (int k = 0; k < f->count; k++) f->indices[k] = read_u16(r);
    }

    n = read_count(r, 18);
    TRY(r->err);
    l->section_count = n;
    l->sections = ARENA_ARRAY(arena, P3d_Odol7_Section, n);
    for (size_t i = 0; i < n; i++)
    {
        P3d_Odol7_Section* s = &l->sections[i];
        s->face_start = read_u32(r);
        s->face_end = read_u32(r);
        s->point_flags = read_u32(r);
        s->texture = read_i16(r);
        s->flags = read_u32(r);
    }

    n = read_count(r, 22);
    TRY(r->err);
    l->selection_count = n;
    l->selections = ARENA_ARRAY(arena, P3d_Odol7_Selection, n);
    for (size_t i = 0; i < n; i++)
    {
        P3d_Odol7_Selection* s = &l->selections[i];
        s->name = read_cstring(r);
        s->faces = (uint16_t*)odol7_array(r, arena, 2, true, &s->face_count);
        s->unknown = read_u32(r);
        s->face_offsets = (uint32_t*)odol7_array(r, arena, 4, true, &s->face_offset_count);
        s->sectional = read_bool(r);
        s->sections = (uint32_t*)odol7_array(r, arena, 4, true, &s->section_count);
        s->vertices = (uint16_t*)odol7_array(r, arena, 2, true, &s->vertex_count);
        s->weights = (uint8_t*)odol7_array(r, arena, 1, true, &s->weight_count);
        TRY(r->err);
    }

    TRY(p3d_read_properties(r, arena, &l->properties, &l->property_count));
    TRY(p3d_read_frames(r, arena, &l->frames, &l->frame_count));

    l->icon_color = read_u32(r);
    l->selected_color = read_u32(r);
    l->special = read_u32(r);

    n = read_count(r, 57);
    TRY(r->err);
    l->proxy_count = n;
    l->proxies = ARENA_ARRAY(arena, P3d_Odol7_Proxy, n);
    for (size_t i = 0; i < n; i++)
    {
        P3d_Odol7_Proxy* p = &l->proxies[i];
        p->model = read_cstring(r);
        p3d_read_matrix(r, p->transform);
        p->sequence_id = read_i32(r);
        p->named_selection = read_i32(r);
    }
    return r->err;
}

Arma_Error p3d_load_odol7(Arena* arena, const uint8_t* data, size_t size, P3d_Odol7* out)
{
    memset(out, 0, sizeof(*out));
    Reader r = reader_make((uint8_t*)data, size);
    reader_expect_magic(&r, "ODOL");
    TRY(r.err);
    P3d_Odol7 o;
    memset(&o, 0, sizeof(o));
    o.version = read_u32(&r);
    r.version = o.version;
    if (o.version != 7)
    {
        TRY(r.err);
        return ARMA_ERR_UNSUPPORTED_VERSION;
    }
    size_t nlods = read_count(&r, 40);
    TRY(r.err);
    o.lod_count = nlods;
    o.lods = ARENA_ARRAY(arena, P3d_Odol7_Lod, nlods);
    for (size_t i = 0; i < nlods; i++) TRY(read_odol7_lod(&r, arena, &o.lods[i]));
    for (size_t i = 0; i < nlods; i++) o.lods[i].resolution = read_f32(&r);

    P3d_Odol7_Info* m = &o.info;
    m->index = read_u32(&r);
    m->mem_lod_sphere = read_f32(&r);
    m->geo_lod_sphere = read_f32(&r);
    m->remarks = read_u32(&r);
    m->and_hints = read_u32(&r);
    m->or_hints = read_u32(&r);
    read_vec3(&r, m->aiming_center);
    p3d_read_color(&r, m->map_icon_color);
    p3d_read_color(&r, m->map_selected_color);
    m->view_density = read_f32(&r);
    read_vec3(&r, m->bbox_min);
    read_vec3(&r, m->bbox_max);
    read_vec3(&r, m->bounding_center);
    read_vec3(&r, m->geometry_center);
    read_vec3(&r, m->center_of_mass);
    for (int i = 0; i < 3; i++) read_vec3(&r, m->inv_inertia[i]);
    m->auto_center = read_bool(&r);
    m->lock_auto_center = read_bool(&r);
    m->can_occlude = read_bool(&r);
    m->can_be_occluded = read_bool(&r);
    m->allow_animation = read_bool(&r);
    m->map_type = read_u8(&r);
    m->mass_array = (float*)odol7_array(&r, arena, 4, true, &m->mass_array_count);
    m->mass = read_f32(&r);
    m->inv_mass = read_f32(&r);
    m->armor = read_f32(&r);
    m->inv_armor = read_f32(&r);
    m->memory = read_u8(&r);
    m->geometry = read_u8(&r);
    m->geometry_fire = read_u8(&r);
    m->geometry_view = read_u8(&r);
    m->geometry_view_pilot = read_u8(&r);
    m->geometry_view_gunner = read_u8(&r);
    m->unknown_i8 = read_i8(&r);
    m->geometry_view_cargo = read_u8(&r);
    m->land_contact = read_u8(&r);
    m->roadway = read_u8(&r);
    m->paths = read_u8(&r);
    m->hitpoints = read_u8(&r);
    TRY(r.err);
    if (!reader_at_end(&r)) return ARMA_ERR_INVALID_DATA;
    *out = o;
    return ARMA_OK;
}
