#include "p3d_internal.h"

static Arma_Error read_mlod_lod(Reader* r, Arena* arena, P3d_Mlod_Lod* lod)
{
    const uint8_t* sig = reader_take(r, 4);
    TRY(r->err);
    if (memcmp(sig, "P3DM", 4) == 0) lod->sp3x = false;
    else if (memcmp(sig, "SP3X", 4) == 0) lod->sp3x = true;
    else return ARMA_ERR_BAD_MAGIC;
    uint32_t header = read_u32(r), version = read_u32(r);
    TRY(r->err);
    if (header != P3D_P3DM_HEADER_SIZE || version != (lod->sp3x ? P3D_SP3X_VERSION : P3D_P3DM_VERSION))
        return ARMA_ERR_UNSUPPORTED_VERSION;
    size_t npoints = read_count(r, 16);
    size_t nnormals = read_count(r, 12);
    size_t nfaces = read_count(r, 74);
    lod->flags = read_u32(r);
    TRY(r->err);

    lod->point_count = npoints;
    lod->points = ARENA_ARRAY(arena, P3d_Mlod_Point, npoints);
    for (size_t i = 0; i < npoints; i++)
    {
        read_vec3(r, lod->points[i].position);
        lod->points[i].flags = read_u32(r);
    }
    lod->normal_count = nnormals;
    lod->normals = (float(*)[3])ARENA_ARRAY(arena, float, nnormals * 3);
    for (size_t i = 0; i < nnormals; i++) read_vec3(r, lod->normals[i]);
    lod->face_count = nfaces;
    lod->faces = ARENA_ARRAY(arena, P3d_Mlod_Face, nfaces);
    size_t corners = 0;
    for (size_t i = 0; i < nfaces; i++)
    {
        P3d_Mlod_Face* f = &lod->faces[i];
        if (lod->sp3x)
        {
            f->texture_bytes = reader_take(r, P3D_SP3X_TEXTURE_SIZE);
            if (f->texture_bytes) f->texture = p3d_cut_nul(f->texture_bytes, P3D_SP3X_TEXTURE_SIZE);
        }
        f->sides = read_u32(r);
        for (int k = 0; k < 4; k++)
        {
            f->vertices[k].point = read_u32(r);
            f->vertices[k].normal = read_u32(r);
            f->vertices[k].u = read_f32(r);
            f->vertices[k].v = read_f32(r);
        }
        f->flags = read_u32(r);
        if (!lod->sp3x)
        {
            f->texture = read_cstring(r);
            f->material = read_cstring(r);
        }
        TRY(r->err);
        if (f->sides < 3 || f->sides > 4) return ARMA_ERR_INVALID_DATA;
        corners += f->sides;
    }
    reader_expect_magic(r, "TAGG");
    TRY(r->err);

    for (;;)
    {
        P3d_Mlod_Tagg t;
        memset(&t, 0, sizeof(t));
        if (lod->sp3x)
        {
            t.active = 1;
            t.name_bytes = reader_take(r, P3D_SP3X_TAGG_NAME_SIZE);
            if (t.name_bytes) t.name = p3d_cut_nul(t.name_bytes, P3D_SP3X_TAGG_NAME_SIZE);
        }
        else
        {
            t.active = read_u8(r);
            t.name = read_cstring(r);
        }
        size_t size = read_u32(r);
        // Object Builder ignores the stored size of #UVSet# (a few mod models store 4 less).
        if (t.active == 1 && sv_eq_c(t.name, "#UVSet#") && size != 4 + 8 * corners)
        {
            t.has_stored_size = true;
            t.stored_size = (uint32_t)size;
            size = 4 + 8 * corners;
        }
        t.data = reader_take(r, size);
        t.size = size;
        TRY(r->err);
        if (t.active == 1 && sv_eq_c(t.name, "#EndOfFile#") && size == 0)
        {
            lod->end_tagg = t.name_bytes;
            break;
        }
        t.kind = p3d_tagg_kind(t.active, t.name);
        *ARRAY_PUSH(arena, lod->taggs, lod->tagg_count, lod->tagg_cap) = t;
    }
    lod->resolution = read_f32(r);
    return r->err;
}

Arma_Error p3d_load_mlod(Arena* arena, const uint8_t* data, size_t size, P3d_Mlod* out)
{
    memset(out, 0, sizeof(*out));
    Reader r = reader_make((uint8_t*)data, size);
    reader_expect_magic(&r, "MLOD");
    TRY(r.err);
    if (read_u32(&r) != P3D_MLOD_VERSION)
    {
        TRY(r.err);
        return ARMA_ERR_UNSUPPORTED_VERSION;
    }
    size_t count = read_count(&r, 49);
    TRY(r.err);
    P3d_Mlod m;
    memset(&m, 0, sizeof(m));
    m.lod_count = count;
    m.lods = ARENA_ARRAY(arena, P3d_Mlod_Lod, count);
    for (size_t i = 0; i < count; i++) TRY(read_mlod_lod(&r, arena, &m.lods[i]));
    if (reader_remaining(&r) == P3D_SP3X_DEFAULT_PATH_SIZE) m.default_path = reader_take(&r, P3D_SP3X_DEFAULT_PATH_SIZE);
    if (!reader_at_end(&r)) return ARMA_ERR_INVALID_DATA;
    *out = m;
    return ARMA_OK;
}

P3d_Tagg_Kind p3d_tagg_kind(uint8_t active, String_View name)
{
    if (active != 1) return P3D_TAGG_UNKNOWN;
    static const struct
    {
        const char* name;
        P3d_Tagg_Kind kind;
    } NAMES[] = {
        {"#SharpEdges#", P3D_TAGG_SHARP_EDGES}, {"#Property#", P3D_TAGG_PROPERTY}, {"#Mass#", P3D_TAGG_MASS},
        {"#UVSet#", P3D_TAGG_UV_SET},           {"#Animation#", P3D_TAGG_ANIMATION}, {"#Selected#", P3D_TAGG_SELECTED},
        {"#Hide#", P3D_TAGG_HIDDEN},            {"#Lock#", P3D_TAGG_LOCK},
    };
    for (size_t i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); i++)
    {
        if (sv_eq_c(name, NAMES[i].name)) return NAMES[i].kind;
    }
    if (name.length > 0 && name.buffer[0] != '#') return P3D_TAGG_NAMED_SELECTION;
    return P3D_TAGG_UNKNOWN;
}

P3d_Mlod_Lod* p3d_mlod_lod(const P3d_Mlod* m, float resolution)
{
    for (size_t i = 0; i < m->lod_count; i++)
    {
        if (m->lods[i].resolution == resolution) return &m->lods[i];
    }
    return NULL;
}

size_t p3d_corners(const P3d_Mlod_Lod* lod)
{
    size_t n = 0;
    for (size_t i = 0; i < lod->face_count; i++) n += lod->faces[i].sides;
    return n;
}

bool p3d_tagg_selection(const P3d_Mlod_Lod* lod, const P3d_Mlod_Tagg* t, P3d_Selection* out)
{
    memset(out, 0, sizeof(*out));
    size_t np = lod->point_count;
    if (t->size != np + lod->face_count) return false;
    out->points = t->data;
    out->point_count = np;
    out->faces = t->data + np;
    out->face_count = lod->face_count;
    return true;
}

bool p3d_named_selection(const P3d_Mlod_Lod* lod, String_View name, P3d_Selection* out)
{
    memset(out, 0, sizeof(*out));
    for (size_t i = 0; i < lod->tagg_count; i++)
    {
        const P3d_Mlod_Tagg* t = &lod->taggs[i];
        if (t->kind == P3D_TAGG_NAMED_SELECTION && sv_eq_fold(t->name, name)) return p3d_tagg_selection(lod, t, out);
    }
    return false;
}

float p3d_weight_from_byte(uint8_t b)
{
    return b == 0 ? 0 : (float)(256 - (int)b) / 255;
}

uint8_t p3d_weight_to_byte(float w)
{
    if (w <= 0) return 0;
    if (w >= 1) return 1;
    int v = (int)(w * 255 + 0.5f);
    if (v < 1) v = 1;
    if (v > 255) v = 255;
    return (uint8_t)(256 - v);
}

bool p3d_tagg_property(const P3d_Mlod_Tagg* t, String_View* name, String_View* value)
{
    if (t->kind != P3D_TAGG_PROPERTY || t->size != 2 * P3D_PROPERTY_LEN) return false;
    *name = p3d_cut_nul(t->data, P3D_PROPERTY_LEN);
    *value = p3d_cut_nul(t->data + P3D_PROPERTY_LEN, P3D_PROPERTY_LEN);
    return true;
}

bool p3d_mlod_property(const P3d_Mlod_Lod* lod, String_View name, String_View* value)
{
    for (size_t i = 0; i < lod->tagg_count; i++)
    {
        String_View n, v;
        if (p3d_tagg_property(&lod->taggs[i], &n, &v) && sv_eq_fold(n, name))
        {
            *value = v;
            return true;
        }
    }
    *value = SV_NULL;
    return false;
}

bool p3d_tagg_mass(const P3d_Mlod_Lod* lod, const P3d_Mlod_Tagg* t, Arena* arena, float** masses, size_t* count)
{
    if (t->kind != P3D_TAGG_MASS || t->size != 4 * lod->point_count) return false;
    *masses = (float*)arena_copy(arena, t->data, t->size);
    *count = lod->point_count;
    return true;
}

bool p3d_tagg_uv_set(const P3d_Mlod_Tagg* t, Arena* arena, uint32_t* id, float (**uvs)[2], size_t* count)
{
    if (t->kind != P3D_TAGG_UV_SET || t->size < 4 || (t->size - 4) % 8 != 0) return false;
    memcpy(id, t->data, 4);
    *count = (t->size - 4) / 8;
    *uvs = (float(*)[2])arena_copy(arena, t->data + 4, t->size - 4);
    return true;
}

bool p3d_tagg_sharp_edges(const P3d_Mlod_Tagg* t, Arena* arena, uint32_t (**edges)[2], size_t* count)
{
    if (t->kind != P3D_TAGG_SHARP_EDGES || t->size % 8 != 0) return false;
    *count = t->size / 8;
    *edges = (uint32_t(*)[2])arena_copy(arena, t->data, t->size);
    return true;
}

bool p3d_tagg_animation(const P3d_Mlod_Lod* lod, const P3d_Mlod_Tagg* t, Arena* arena, float* time, float (**positions)[3])
{
    if (t->kind != P3D_TAGG_ANIMATION || t->size != 4 + 12 * lod->point_count) return false;
    memcpy(time, t->data, 4);
    *positions = (float(*)[3])arena_copy(arena, t->data + 4, 12 * lod->point_count);
    return true;
}

// ---- writing ----

static void write_tagg_name(Writer* w, bool sp3x, uint8_t active, String_View name, const uint8_t* stored)
{
    if (!sp3x)
    {
        write_u8(w, active);
        write_cstring(w, name);
        return;
    }
    if (stored && sv_eq(p3d_cut_nul(stored, P3D_SP3X_TAGG_NAME_SIZE), name)) write_bytes(w, stored, P3D_SP3X_TAGG_NAME_SIZE);
    else write_fixed_string(w, name, P3D_SP3X_TAGG_NAME_SIZE);
}

static Arma_Error write_mlod_lod(Writer* w, const P3d_Mlod_Lod* lod)
{
    write_str(w, lod->sp3x ? "SP3X" : "P3DM");
    write_u32(w, P3D_P3DM_HEADER_SIZE);
    write_u32(w, lod->sp3x ? P3D_SP3X_VERSION : P3D_P3DM_VERSION);
    write_u32(w, (uint32_t)lod->point_count);
    write_u32(w, (uint32_t)lod->normal_count);
    write_u32(w, (uint32_t)lod->face_count);
    write_u32(w, lod->flags);
    for (size_t i = 0; i < lod->point_count; i++)
    {
        write_vec3(w, lod->points[i].position);
        write_u32(w, lod->points[i].flags);
    }
    for (size_t i = 0; i < lod->normal_count; i++) write_vec3(w, lod->normals[i]);
    for (size_t i = 0; i < lod->face_count; i++)
    {
        const P3d_Mlod_Face* f = &lod->faces[i];
        if (f->sides < 3 || f->sides > 4) return ARMA_ERR_INVALID_DATA;
        if (lod->sp3x)
        {
            if (f->material.length > 0 || f->texture.length >= P3D_SP3X_TEXTURE_SIZE) return ARMA_ERR_INVALID_DATA;
            if (f->texture_bytes && sv_eq(p3d_cut_nul(f->texture_bytes, P3D_SP3X_TEXTURE_SIZE), f->texture))
                write_bytes(w, f->texture_bytes, P3D_SP3X_TEXTURE_SIZE);
            else write_fixed_string(w, f->texture, P3D_SP3X_TEXTURE_SIZE);
        }
        write_u32(w, f->sides);
        for (int k = 0; k < 4; k++)
        {
            write_u32(w, f->vertices[k].point);
            write_u32(w, f->vertices[k].normal);
            write_f32(w, f->vertices[k].u);
            write_f32(w, f->vertices[k].v);
        }
        write_u32(w, f->flags);
        if (!lod->sp3x)
        {
            write_cstring(w, f->texture);
            write_cstring(w, f->material);
        }
    }
    write_str(w, "TAGG");
    for (size_t i = 0; i < lod->tagg_count; i++)
    {
        const P3d_Mlod_Tagg* t = &lod->taggs[i];
        write_tagg_name(w, lod->sp3x, t->active, t->name, t->name_bytes);
        write_u32(w, t->has_stored_size ? t->stored_size : (uint32_t)t->size);
        write_bytes(w, t->data, t->size);
    }
    write_tagg_name(w, lod->sp3x, 1, SV("#EndOfFile#"), lod->end_tagg);
    write_u32(w, 0);
    write_f32(w, lod->resolution);
    return ARMA_OK;
}

Arma_Error p3d_write_mlod(const P3d_Mlod* m, Arena* arena, uint8_t** out, size_t* size)
{
    Writer w = writer_make(arena, 4096);
    write_str(&w, "MLOD");
    write_u32(&w, P3D_MLOD_VERSION);
    write_u32(&w, (uint32_t)m->lod_count);
    for (size_t i = 0; i < m->lod_count; i++) TRY(write_mlod_lod(&w, &m->lods[i]));
    if (m->default_path) write_bytes(&w, m->default_path, P3D_SP3X_DEFAULT_PATH_SIZE);
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

static P3d_Mlod_Tagg make_tagg(Arena* arena, P3d_Tagg_Kind kind, String_View name, uint8_t* data, size_t size)
{
    P3d_Mlod_Tagg t;
    memset(&t, 0, sizeof(t));
    t.kind = kind;
    t.active = 1;
    t.name = string_view(arena_strndup(arena, name.buffer, name.length), name.length);
    t.data = data;
    t.size = size;
    return t;
}

P3d_Mlod_Tagg p3d_make_selection_tagg(Arena* arena, String_View name, const float* point_weights, size_t point_count,
                                      const bool* faces, size_t face_count)
{
    uint8_t* data = (uint8_t*)arena_alloc(arena, point_count + face_count + 1);
    for (size_t i = 0; i < point_count; i++) data[i] = p3d_weight_to_byte(point_weights[i]);
    for (size_t i = 0; i < face_count; i++) data[point_count + i] = faces[i] ? 1 : 0;
    return make_tagg(arena, p3d_tagg_kind(1, name), name, data, point_count + face_count);
}

Arma_Error p3d_make_property_tagg(Arena* arena, String_View name, String_View value, P3d_Mlod_Tagg* out)
{
    if (name.length >= P3D_PROPERTY_LEN || value.length >= P3D_PROPERTY_LEN) return ARMA_ERR_INVALID_DATA;
    uint8_t* data = (uint8_t*)arena_alloc(arena, 2 * P3D_PROPERTY_LEN);
    if (name.length) memcpy(data, name.buffer, name.length);
    if (value.length) memcpy(data + P3D_PROPERTY_LEN, value.buffer, value.length);
    *out = make_tagg(arena, P3D_TAGG_PROPERTY, SV("#Property#"), data, 2 * P3D_PROPERTY_LEN);
    return ARMA_OK;
}

P3d_Mlod_Tagg p3d_make_mass_tagg(Arena* arena, const float* masses, size_t count)
{
    uint8_t* data = (uint8_t*)arena_copy(arena, masses, 4 * count);
    return make_tagg(arena, P3D_TAGG_MASS, SV("#Mass#"), data, 4 * count);
}

P3d_Mlod_Tagg p3d_make_uv_set_tagg(Arena* arena, uint32_t id, const float (*uvs)[2], size_t count)
{
    uint8_t* data = (uint8_t*)arena_alloc(arena, 4 + 8 * count);
    memcpy(data, &id, 4);
    if (count) memcpy(data + 4, uvs, 8 * count);
    return make_tagg(arena, P3D_TAGG_UV_SET, SV("#UVSet#"), data, 4 + 8 * count);
}

P3d_Mlod_Tagg p3d_make_sharp_edges_tagg(Arena* arena, const uint32_t (*edges)[2], size_t count)
{
    uint8_t* data = (uint8_t*)arena_copy(arena, edges, 8 * count);
    return make_tagg(arena, P3D_TAGG_SHARP_EDGES, SV("#SharpEdges#"), data, 8 * count);
}
