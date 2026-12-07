#include "arma/texheaders.h"

#include <stdlib.h>
#include <string.h>

#include "utils/fs.h"

Arma_Error texheaders_load(Arena* arena, uint8_t* data, size_t size, Texheaders* out)
{
    memset(out, 0, sizeof(*out));
    Reader r = reader_make(data, size);
    if (!reader_expect_magic(&r, TEXHEADERS_MAGIC)) return r.err ? r.err : ARMA_ERR_BAD_MAGIC;
    out->version = read_u32(&r);
    TRY(r.err);
    if (out->version != TEXHEADERS_VERSION) return ARMA_ERR_UNSUPPORTED_VERSION;
    size_t n = read_count(&r, 70);
    TRY(r.err);
    out->textures = ARENA_ARRAY(arena, Texheaders_Texture, n);
    out->texture_count = n;
    for (size_t i = 0; i < n; i++)
    {
        Texheaders_Texture* t = &out->textures[i];
        t->palettes = read_u32(&r);
        t->palette_pointer = read_u32(&r);
        for (int k = 0; k < 4; k++) t->average_color[k] = read_f32(&r);
        for (int k = 0; k < 4; k++) t->color_a[k] = read_u8(&r);
        for (int k = 0; k < 4; k++) t->color_b[k] = read_u8(&r);
        t->clamp_flags = read_u32(&r);
        t->transparent_color = read_u32(&r);
        t->has_max_color = read_bool(&r);
        t->alpha = read_bool(&r);
        t->transparent = read_bool(&r);
        t->alpha_non_opaque = read_bool(&r);
        t->stored_mipmap_count = read_u32(&r);
        t->format = (Texheaders_Format)read_u32(&r);
        t->little_endian = read_bool(&r);
        t->is_paa = read_bool(&r);
        t->path = read_cstring(&r);
        t->texture_type = read_u32(&r);
        size_t nm = read_count(&r, 12);
        TRY(r.err);
        t->mipmaps = ARENA_ARRAY(arena, Texheaders_Mipmap, nm);
        t->mipmap_count = nm;
        for (size_t j = 0; j < nm; j++)
        {
            Texheaders_Mipmap* m = &t->mipmaps[j];
            m->width = read_u16(&r);
            m->height = read_u16(&r);
            m->zero = read_u16(&r);
            m->format = read_u8(&r);
            m->three = read_u8(&r);
            m->offset = read_u32(&r);
        }
        t->file_size = read_u32(&r);
        TRY(r.err);
        if ((uint32_t)t->format > (uint32_t)TEXHEADERS_DXT5) return ARMA_ERR_INVALID_DATA;
    }
    if (!reader_at_end(&r)) return ARMA_ERR_INVALID_DATA;
    return ARMA_OK;
}

Arma_Error texheaders_load_file(Arena* arena, const char* path, Texheaders* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return texheaders_load(arena, data, size, out);
}

static char path_char(char c)
{
    if (c == '/') return '\\';
    return sv_lower_char(c);
}

static bool same_path(String_View a, String_View b)
{
    if (a.length != b.length) return false;
    for (size_t i = 0; i < a.length; i++)
        if (path_char(a.buffer[i]) != path_char(b.buffer[i])) return false;
    return true;
}

Texheaders_Texture* texheaders_find(const Texheaders* th, String_View path)
{
    for (size_t i = 0; i < th->texture_count; i++)
        if (same_path(th->textures[i].path, path)) return &th->textures[i];
    return NULL;
}

Arma_Error texheaders_save(const Texheaders* th, Arena* arena, uint8_t** out, size_t* size)
{
    Writer w = writer_make(arena, 64 + 128 * th->texture_count);
    write_str(&w, TEXHEADERS_MAGIC);
    write_u32(&w, th->version ? th->version : TEXHEADERS_VERSION);
    write_u32(&w, (uint32_t)th->texture_count);
    for (size_t i = 0; i < th->texture_count; i++)
    {
        const Texheaders_Texture* t = &th->textures[i];
        write_u32(&w, t->palettes);
        write_u32(&w, t->palette_pointer);
        for (int k = 0; k < 4; k++) write_f32(&w, t->average_color[k]);
        write_bytes(&w, t->color_a, 4);
        write_bytes(&w, t->color_b, 4);
        write_u32(&w, t->clamp_flags);
        write_u32(&w, t->transparent_color);
        write_bool(&w, t->has_max_color);
        write_bool(&w, t->alpha);
        write_bool(&w, t->transparent);
        write_bool(&w, t->alpha_non_opaque);
        write_u32(&w, t->stored_mipmap_count);
        write_u32(&w, (uint32_t)t->format);
        write_bool(&w, t->little_endian);
        write_bool(&w, t->is_paa);
        write_cstring(&w, t->path);
        write_u32(&w, t->texture_type);
        write_u32(&w, (uint32_t)t->mipmap_count);
        for (size_t j = 0; j < t->mipmap_count; j++)
        {
            const Texheaders_Mipmap* m = &t->mipmaps[j];
            write_u16(&w, m->width);
            write_u16(&w, m->height);
            write_u16(&w, m->zero);
            write_u8(&w, m->format);
            write_u8(&w, m->three);
            write_u32(&w, m->offset);
        }
        write_u32(&w, t->file_size);
    }
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

bool texheaders_format_of(Paa_Type t, Texheaders_Format* out)
{
    switch (t)
    {
    case PAA_P8: *out = TEXHEADERS_P8; return true;
    case PAA_AI88: *out = TEXHEADERS_AI88; return true;
    case PAA_ARGB1555: *out = TEXHEADERS_ARGB1555; return true;
    case PAA_ARGB4444: *out = TEXHEADERS_ARGB4444; return true;
    case PAA_ARGB8888: *out = TEXHEADERS_ARGB8888; return true;
    case PAA_DXT1: *out = TEXHEADERS_DXT1; return true;
    case PAA_DXT2: *out = TEXHEADERS_DXT2; return true;
    case PAA_DXT3: *out = TEXHEADERS_DXT3; return true;
    case PAA_DXT4: *out = TEXHEADERS_DXT4; return true;
    case PAA_DXT5: *out = TEXHEADERS_DXT5; return true;
    default: *out = TEXHEADERS_P8; return false;
    }
}

static const struct
{
    const char* suffix;
    Texheaders_Texture_Type type;
} SUFFIX_TYPES[] = {
    {"_ti_ca", TEXHEADERS_TYPE_THERMAL},
    {"_co", TEXHEADERS_TYPE_COLOR},
    {"_ca", TEXHEADERS_TYPE_COLOR},
    {"_detail", TEXHEADERS_TYPE_DETAIL},
    {"_cdt", TEXHEADERS_TYPE_DETAIL},
    {"_dt", TEXHEADERS_TYPE_DETAIL},
    {"_mco", TEXHEADERS_TYPE_DETAIL},
    {"_no", TEXHEADERS_TYPE_NORMAL},
    {"_non", TEXHEADERS_TYPE_NORMAL},
    {"_nopx", TEXHEADERS_TYPE_NORMAL},
    {"_noex", TEXHEADERS_TYPE_NORMAL},
    {"_nohq", TEXHEADERS_TYPE_NORMAL},
    {"_novhq", TEXHEADERS_TYPE_NORMAL},
    {"_nofhq", TEXHEADERS_TYPE_NORMAL},
    {"_nof", TEXHEADERS_TYPE_NORMAL},
    {"_nofex", TEXHEADERS_TYPE_NORMAL},
    {"_ns", TEXHEADERS_TYPE_NORMAL},
    {"_nsex", TEXHEADERS_TYPE_NORMAL},
    {"_nshq", TEXHEADERS_TYPE_NORMAL},
    {"_normalmap", TEXHEADERS_TYPE_NORMAL},
    {"_mask", TEXHEADERS_TYPE_MASK},
    {"_mc", TEXHEADERS_TYPE_MACRO},
    {"_as", TEXHEADERS_TYPE_AMBIENT_SHADOW},
    {"_sm", TEXHEADERS_TYPE_SPECULAR},
    {"_smdi", TEXHEADERS_TYPE_SPECULAR},
    {"_dtsmdi", TEXHEADERS_TYPE_DETAIL_SPECULAR},
    {"_sky", TEXHEADERS_TYPE_COLOR_LINEAR},
    {"_lco", TEXHEADERS_TYPE_COLOR_LINEAR},
};

// "s_<digits>_<digits>_lco" (`name` is lowercase, without extension)
static bool is_satellite_tile(String_View name)
{
    String_View parts[5];
    size_t n = 0, start = 0;
    for (size_t i = 0; i <= name.length; i++)
    {
        if (i < name.length && name.buffer[i] != '_') continue;
        if (n == 5) return false;
        parts[n++] = sv_slice(name, start, i);
        start = i + 1;
    }
    if (n != 4 || !sv_eq_c(parts[0], "s")) return false;
    for (int p = 1; p <= 2; p++)
    {
        if (parts[p].length == 0) return false;
        for (size_t i = 0; i < parts[p].length; i++)
            if (parts[p].buffer[i] < '0' || parts[p].buffer[i] > '9') return false;
    }
    return true;
}

Texheaders_Texture_Type texheaders_texture_type_of(String_View path)
{
    size_t start = 0;
    for (size_t i = 0; i < path.length; i++)
        if (path.buffer[i] == '\\' || path.buffer[i] == '/') start = i + 1;
    char buf[512];
    size_t len = path.length - start;
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    for (size_t i = 0; i < len; i++) buf[i] = sv_lower_char(path.buffer[start + i]);
    String_View name = string_view(buf, len);
    long long dot = sv_last_index_byte(name, '.');
    if (dot >= 0) name.length = (size_t)dot;
    for (size_t i = 0; i < sizeof(SUFFIX_TYPES) / sizeof(SUFFIX_TYPES[0]); i++)
    {
        if (!sv_ends_with(name, string_view_s((char*)SUFFIX_TYPES[i].suffix))) continue;
        if (strcmp(SUFFIX_TYPES[i].suffix, "_lco") == 0 && is_satellite_tile(name)) return TEXHEADERS_TYPE_COLOR;
        return SUFFIX_TYPES[i].type;
    }
    return TEXHEADERS_TYPE_COLOR;
}

Arma_Error texheaders_texture_from_paa(Arena* arena, const Paa* p, String_View path, size_t file_size, bool is_paa,
                                       Texheaders_Texture* out)
{
    memset(out, 0, sizeof(*out));
    Texheaders_Format format;
    if (!texheaders_format_of(p->type, &format) || p->mipmap_count == 0) return ARMA_ERR_UNSUPPORTED_FEATURE;
    out->palettes = 1;
    out->palette_pointer = 0;
    for (int i = 0; i < 4; i++) out->average_color[i] = (float)p->average_color[i] * (1.0f / 255.0f);
    const uint8_t* mx = p->max_color; // RGBA, white when the PAA has no MAXC
    out->color_b[0] = mx[2];
    out->color_b[1] = mx[1];
    out->color_b[2] = mx[0];
    out->color_b[3] = mx[3];
    out->clamp_flags = 0;
    out->transparent_color = 0xFFFFFFFFu;
    for (size_t i = 0; i < p->tagg_count; i++)
        if (memcmp(p->taggs[i].name, "CXAM", 4) == 0) out->has_max_color = true;
    out->alpha = (p->flags & PAA_FLAG_ALPHA) != 0;
    out->transparent = (p->flags & PAA_FLAG_TRANSPARENT) != 0;
    out->alpha_non_opaque = out->alpha && p->average_color[3] < 0x80;
    out->stored_mipmap_count = (uint32_t)p->mipmap_count;
    out->format = format;
    out->little_endian = true;
    out->is_paa = is_paa;
    out->path = string_view(arena_strndup(arena, path.buffer, path.length), path.length);
    out->texture_type = (uint32_t)texheaders_texture_type_of(path);
    out->mipmaps = ARENA_ARRAY(arena, Texheaders_Mipmap, p->mipmap_count);
    out->mipmap_count = p->mipmap_count;
    for (size_t i = 0; i < p->mipmap_count; i++)
    {
        const Paa_Mipmap* m = &p->mipmaps[i];
        Texheaders_Mipmap* o = &out->mipmaps[i];
        o->width = (uint16_t)m->width;
        o->height = (uint16_t)m->height;
        o->format = (uint8_t)format;
        o->three = 3;
        o->offset = (uint32_t)m->offset;
    }
    out->file_size = (uint32_t)file_size;
    return ARMA_OK;
}

static int compare_lower_path(const void* a, const void* b)
{
    String_View x = ((const Texheaders_Texture*)a)->path, y = ((const Texheaders_Texture*)b)->path;
    size_t n = x.length < y.length ? x.length : y.length;
    for (size_t i = 0; i < n; i++)
    {
        unsigned char cx = (unsigned char)sv_lower_char(x.buffer[i]), cy = (unsigned char)sv_lower_char(y.buffer[i]);
        if (cx != cy) return cx < cy ? -1 : 1;
    }
    return x.length < y.length ? -1 : x.length > y.length ? 1 : 0;
}

Arma_Error texheaders_build_from_folder(Arena* arena, const char* dir, Texheaders* out)
{
    memset(out, 0, sizeof(*out));
    out->version = TEXHEADERS_VERSION;
    size_t cap = 0;
    size_t dir_len = strlen(dir);
    while (dir_len > 0 && (dir[dir_len - 1] == '\\' || dir[dir_len - 1] == '/')) dir_len--;
    Arena scratch = {0}; // file contents, dropped at the end
    Arma_Error err = ARMA_OK;
    Fs_Walker w;
    fs_walker_open(&w, dir);
    Fs_Entry e;
    while (fs_walker_next(&w, &e))
    {
        if (e.is_dir) continue;
        String_View ext = fs_ext(string_view_s((char*)e.name));
        bool is_paa = sv_eq_fold(ext, SV(".paa"));
        if (!is_paa && !sv_eq_fold(ext, SV(".pac"))) continue;
        uint8_t* data;
        size_t size;
        err = arma_read_file(&scratch, e.path, &data, &size);
        if (err) break;
        Paa p;
        err = paa_load(&scratch, data, size, !is_paa, &p);
        if (err) break;
        // The path relative to `dir`, with backslashes.
        size_t full_len = strlen(e.path);
        size_t start = dir_len;
        while (start < full_len && (e.path[start] == '\\' || e.path[start] == '/')) start++;
        char* rel = arena_strndup(&scratch, e.path + start, full_len - start);
        for (char* c = rel; *c; c++)
            if (*c == '/') *c = '\\';
        Texheaders_Texture* t = ARRAY_PUSH(arena, out->textures, out->texture_count, cap);
        err = texheaders_texture_from_paa(arena, &p, string_view_s(rel), size, is_paa, t);
        if (err) break;
    }
    fs_walker_close(&w);
    arena_free(&scratch);
    if (err) return err;
    if (out->texture_count > 1) qsort(out->textures, out->texture_count, sizeof(Texheaders_Texture), compare_lower_path);
    return ARMA_OK;
}
