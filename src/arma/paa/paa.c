#include "arma/paa.h"

#include <string.h>

const uint8_t PAA_DEFAULT_SWIZZLE[4] = {PAA_SWIZ_ALPHA, PAA_SWIZ_RED, PAA_SWIZ_GREEN, PAA_SWIZ_BLUE};

static void bgra_to_rgba(const uint8_t* b, uint8_t out[4])
{
    out[0] = b[2];
    out[1] = b[1];
    out[2] = b[0];
    out[3] = b[3];
}

// round(v * 255 / 31) and round(v * 255 / 63): what ImageToPAA uses (bit replication differs by 1 sometimes).
static uint8_t expand5(uint8_t v)
{
    return (uint8_t)(((int)v * 255 + 15) / 31);
}

Arma_Error paa_load(Arena* arena, const uint8_t* data, size_t size, bool is_pac, Paa* out)
{
    memset(out, 0, sizeof(*out));
    Paa p;
    memset(&p, 0, sizeof(p));
    if (size >= 8 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0) return ARMA_ERR_BAD_MAGIC; // some mods ship PNGs named .paa
    Reader r = reader_make((uint8_t*)data, size);
    uint16_t magic = read_u16(&r);
    if (r.err != ARMA_OK) return r.err;

    memset(p.max_color, 255, 4);
    memcpy(p.swizzle, PAA_DEFAULT_SWIZZLE, 4);
    switch (magic)
    {
    case PAA_DXT1:
    case PAA_DXT2:
    case PAA_DXT3:
    case PAA_DXT4:
    case PAA_DXT5:
    case PAA_ARGB4444:
    case PAA_ARGB1555:
    case PAA_AI88:
    case PAA_ARGB8888:
        p.type = (Paa_Type)magic;
        p.has_type = true;
        break;
    default:
        // No type word: OFP. .pac is palettised, .paa is ARGB4444.
        p.type = is_pac ? PAA_P8 : PAA_ARGB4444;
        reader_seek(&r, 0);
    }
    if (p.type == PAA_ARGB4444 || p.type == PAA_ARGB8888 || p.type == PAA_AI88)
    {
        const uint8_t c[4] = {0x20, 0x20, 0xC0, 0x80};
        memcpy(p.average_color, c, 4);
    }
    else
    {
        const uint8_t c[4] = {0x20, 0x20, 0x80, 0xFF};
        memcpy(p.average_color, c, 4);
    }

    while (reader_remaining(&r) >= 12 && memcmp(data + r.pos, "GGAT", 4) == 0)
    {
        reader_skip(&r, 4);
        const uint8_t* name = reader_take(&r, 4);
        size_t tsize = read_u32(&r);
        const uint8_t* body = reader_take(&r, tsize);
        if (r.err != ARMA_OK) return r.err;
        Paa_Tagg* t = ARRAY_PUSH(arena, p.taggs, p.tagg_count, p.tagg_cap);
        memcpy(t->name, name, 4);
        t->data = body;
        t->size = tsize;
        if (tsize != 4) continue;
        if (memcmp(name, "CGVA", 4) == 0)
        {
            bgra_to_rgba(body, p.average_color);
        }
        else if (memcmp(name, "CXAM", 4) == 0)
        {
            bgra_to_rgba(body, p.max_color);
        }
        else if (memcmp(name, "GALF", 4) == 0)
        {
            p.flags = (uint32_t)body[0] | (uint32_t)body[1] << 8 | (uint32_t)body[2] << 16 | (uint32_t)body[3] << 24;
        }
        else if (memcmp(name, "ZIWS", 4) == 0)
        {
            // Stored as A, R, G, B swizzle bytes: bits 0-1 the channel, bit 2 inverted, bit 3 constant (the low
            // bits then do not matter: 9 occurs as well as 8).
            for (int i = 0; i < 4; i++) p.swizzle[i] = (body[i] & 8) ? PAA_SWIZ_ONE : (uint8_t)(body[i] & 7);
        }
    }

    size_t palette_count = read_u16(&r);
    const uint8_t* pal = reader_take(&r, palette_count * 3);
    if (r.err != ARMA_OK) return r.err;
    if (palette_count > 0)
    {
        // Only palette-indexed files have a palette (and only they lack the type word).
        if (!p.has_type) p.type = PAA_P8;
        p.palette = (uint8_t(*)[3])arena_alloc(arena, palette_count * 3);
        p.palette_count = palette_count;
        for (size_t i = 0; i < palette_count; i++)
        {
            p.palette[i][0] = pal[i * 3 + 2];
            p.palette[i][1] = pal[i * 3 + 1];
            p.palette[i][2] = pal[i * 3];
        }
    }

    for (;;)
    {
        if (reader_remaining(&r) < 2) break; // some files stop right after the last mipmap
        size_t start = r.pos;
        int w = read_u16(&r);
        if (w == 0) break;
        Paa_Mipmap m;
        memset(&m, 0, sizeof(m));
        m.offset = start;
        int h = read_u16(&r);
        if (w == 1234 && h == 8765)
        {
            m.lzss_marker = true;
            w = read_u16(&r);
            h = read_u16(&r);
        }
        if (w & 0x8000)
        {
            w &= 0x7FFF;
            m.lzo = true;
        }
        m.width = w;
        m.height = h;
        size_t msize = read_u24(&r);
        // The size has 24 bits: an uncompressed 4096x4096 DXT5 mipmap (2^24 bytes) stores 0.
        if (!m.lzo)
        {
            size_t bs = paa_block_data_size(p.type, w, h);
            if (bs > 0 && (bs & 0xFFFFFF) == msize) msize = bs;
        }
        m.data = reader_take(&r, msize);
        m.size = msize;
        if (r.err != ARMA_OK) return r.err;
        if (w == 0 || h == 0) return ARMA_ERR_INVALID_DATA;
        *ARRAY_PUSH(arena, p.mipmaps, p.mipmap_count, p.mipmap_cap) = m;
    }
    if (p.mipmap_count == 0) return ARMA_ERR_INVALID_DATA;
    const Paa_Mipmap* last = &p.mipmaps[p.mipmap_count - 1];
    size_t end = last->offset + (last->lzss_marker ? 11 : 7) + last->size;
    p.trailer = data + end;
    p.trailer_size = size - end;
    *out = p;
    return ARMA_OK;
}

Arma_Error paa_load_file(Arena* arena, const char* path, Paa* out, uint8_t** data, size_t* size)
{
    memset(out, 0, sizeof(*out));
    TRY(arma_read_file(arena, path, data, size));
    size_t n = strlen(path);
    bool is_pac = n >= 4 && (strcmp(path + n - 4, ".pac") == 0 || strcmp(path + n - 4, ".PAC") == 0);
    return paa_load(arena, *data, *size, is_pac, out);
}

int paa_width(const Paa* p)
{
    return p->mipmaps[0].width;
}

int paa_height(const Paa* p)
{
    return p->mipmaps[0].height;
}

bool paa_is_dxt(Paa_Type t)
{
    return t >= PAA_DXT1 && t <= PAA_DXT5;
}

size_t paa_block_data_size(Paa_Type t, int w, int h)
{
    size_t blocks = (size_t)((w + 3) / 4) * (size_t)((h + 3) / 4);
    switch (t)
    {
    case PAA_DXT1: return blocks * 8;
    case PAA_DXT2:
    case PAA_DXT3:
    case PAA_DXT4:
    case PAA_DXT5: return blocks * 16;
    default: return 0;
    }
}

int paa_bytes_per_pixel(Paa_Type t)
{
    switch (t)
    {
    case PAA_ARGB4444:
    case PAA_ARGB1555:
    case PAA_AI88: return 2;
    case PAA_ARGB8888: return 4;
    case PAA_P8: return 1;
    default: return 0;
    }
}

/*
OFP palette-index compression: a control byte with bit 7 set repeats the next byte (c - 127) times, otherwise
the next c + 1 bytes are literal.
*/
static Arma_Error rle_decompress(const uint8_t* src, size_t src_size, size_t size, Arena* arena, uint8_t** out)
{
    uint8_t* b = (uint8_t*)arena_alloc(arena, size);
    size_t o = 0, i = 0;
    while (i < src_size && o < size)
    {
        uint8_t c = src[i++];
        if (c & 0x80)
        {
            size_t n = (size_t)c - 127;
            if (i >= src_size) return ARMA_ERR_UNEXPECTED_EOF;
            uint8_t v = src[i++];
            for (size_t k = 0; k < n && o < size; k++) b[o++] = v;
        }
        else
        {
            size_t n = (size_t)c + 1;
            if (i + n > src_size) return ARMA_ERR_UNEXPECTED_EOF;
            size_t take = n < size - o ? n : size - o;
            memcpy(b + o, src + i, take);
            o += take;
            i += n;
        }
    }
    if (o != size) return ARMA_ERR_DECOMPRESSION_FAILED;
    *out = b;
    return ARMA_OK;
}

Arma_Error paa_mipmap_pixels(const Paa* p, size_t index, Arena* arena, const uint8_t** out, size_t* size)
{
    *out = NULL;
    *size = 0;
    if (index >= p->mipmap_count) return ARMA_ERR_NOT_FOUND;
    const Paa_Mipmap* m = &p->mipmaps[index];
    if (paa_is_dxt(p->type))
    {
        size_t n = paa_block_data_size(p->type, m->width, m->height);
        if (!m->lzo)
        {
            if (m->size < n) return ARMA_ERR_UNEXPECTED_EOF;
            *out = m->data;
            *size = n;
            return ARMA_OK;
        }
        uint8_t* b = (uint8_t*)arena_alloc_raw(arena, n);
        size_t consumed;
        TRY(lzo1x_decompress(m->data, m->size, b, n, &consumed));
        *out = b;
        *size = n;
        return ARMA_OK;
    }
    size_t n = (size_t)m->width * (size_t)m->height * (size_t)paa_bytes_per_pixel(p->type);
    if (p->type == PAA_P8 && !m->lzss_marker)
    {
        uint8_t* b;
        TRY(rle_decompress(m->data, m->size, n, arena, &b));
        *out = b;
        *size = n;
        return ARMA_OK;
    }
    if (m->size == n && !m->lzss_marker)
    {
        *out = m->data;
        *size = n;
        return ARMA_OK;
    }
    uint8_t* b;
    size_t consumed;
    TRY(lzss_decompress(arena, m->data, m->size, n, LZSS_CHECKSUM_SIGNED, &b, &consumed));
    *out = b;
    *size = n;
    return ARMA_OK;
}

Arma_Error paa_decode(const Paa* p, size_t index, bool apply_swizzle, Arena* arena, uint8_t** rgba_out)
{
    *rgba_out = NULL;
    Arena scratch = {0};
    const uint8_t* pixels;
    size_t pixel_size;
    Arma_Error err = paa_mipmap_pixels(p, index, &scratch, &pixels, &pixel_size);
    if (err != ARMA_OK)
    {
        arena_free(&scratch);
        return err;
    }
    const Paa_Mipmap* m = &p->mipmaps[index];
    size_t n = (size_t)m->width * (size_t)m->height;
    uint8_t* rgba = (uint8_t*)arena_alloc(arena, n * 4);
    switch (p->type)
    {
    case PAA_DXT1: paa_decode_bc1(pixels, pixel_size, m->width, m->height, rgba); break;
    case PAA_DXT2:
    case PAA_DXT3: paa_decode_bc2(pixels, pixel_size, m->width, m->height, rgba); break;
    case PAA_DXT4:
    case PAA_DXT5: paa_decode_bc3(pixels, pixel_size, m->width, m->height, rgba); break;
    case PAA_ARGB4444:
        for (size_t i = 0; i < n; i++)
        {
            uint16_t v = (uint16_t)(pixels[i * 2] | pixels[i * 2 + 1] << 8);
            rgba[i * 4 + 0] = (uint8_t)(((v >> 8) & 0xF) * 17);
            rgba[i * 4 + 1] = (uint8_t)(((v >> 4) & 0xF) * 17);
            rgba[i * 4 + 2] = (uint8_t)((v & 0xF) * 17);
            rgba[i * 4 + 3] = (uint8_t)((v >> 12) * 17);
        }
        break;
    case PAA_ARGB1555:
        for (size_t i = 0; i < n; i++)
        {
            uint16_t v = (uint16_t)(pixels[i * 2] | pixels[i * 2 + 1] << 8);
            rgba[i * 4 + 0] = expand5((uint8_t)((v >> 10) & 0x1F));
            rgba[i * 4 + 1] = expand5((uint8_t)((v >> 5) & 0x1F));
            rgba[i * 4 + 2] = expand5((uint8_t)(v & 0x1F));
            rgba[i * 4 + 3] = (v & 0x8000) ? 255 : 0;
        }
        break;
    case PAA_AI88:
        for (size_t i = 0; i < n; i++)
        {
            uint8_t g = pixels[i * 2];
            rgba[i * 4 + 0] = g;
            rgba[i * 4 + 1] = g;
            rgba[i * 4 + 2] = g;
            rgba[i * 4 + 3] = pixels[i * 2 + 1];
        }
        break;
    case PAA_ARGB8888:
        for (size_t i = 0; i < n; i++)
        {
            rgba[i * 4 + 0] = pixels[i * 4 + 2];
            rgba[i * 4 + 1] = pixels[i * 4 + 1];
            rgba[i * 4 + 2] = pixels[i * 4 + 0];
            rgba[i * 4 + 3] = pixels[i * 4 + 3];
        }
        break;
    case PAA_P8:
        for (size_t i = 0; i < n; i++)
        {
            size_t idx = pixels[i];
            if (idx < p->palette_count)
            {
                rgba[i * 4 + 0] = p->palette[idx][0];
                rgba[i * 4 + 1] = p->palette[idx][1];
                rgba[i * 4 + 2] = p->palette[idx][2];
            }
            rgba[i * 4 + 3] = 255;
        }
        break;
    default:
        arena_free(&scratch);
        return ARMA_ERR_UNSUPPORTED_VERSION;
    }
    arena_free(&scratch);
    if (apply_swizzle) paa_unswizzle(rgba, n * 4, p->swizzle);
    *rgba_out = rgba;
    return ARMA_OK;
}

void paa_unswizzle(uint8_t* rgba, size_t size, const uint8_t swizzle[4])
{
    if (memcmp(swizzle, PAA_DEFAULT_SWIZZLE, 4) == 0) return;
    // swizzle[stored] = source channel (A, R, G, B order). Build the inverse: for each source channel, which
    // stored channel (and whether inverted) it comes from.
    static const int ARGB_TO_RGBA[4] = {3, 0, 1, 2};
    int from[4] = {3, 0, 1, 2}; // RGBA index of the stored channel, indexed by source channel ARGB
    bool invert[4] = {false, false, false, false};
    for (int stored = 0; stored < 4; stored++)
    {
        int s = swizzle[stored];
        if (s <= PAA_SWIZ_BLUE)
        {
            from[s] = ARGB_TO_RGBA[stored];
            invert[s] = false;
        }
        else if (s <= PAA_SWIZ_INV_BLUE)
        {
            from[s - PAA_SWIZ_INV_ALPHA] = ARGB_TO_RGBA[stored];
            invert[s - PAA_SWIZ_INV_ALPHA] = true;
        }
    }
    for (size_t i = 0; i + 3 < size; i += 4)
    {
        uint8_t px[4] = {rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]};
        for (int c = 0; c < 4; c++)
        {
            uint8_t v = px[from[c]];
            if (invert[c]) v = (uint8_t)(255 - v);
            rgba[i + (size_t)ARGB_TO_RGBA[c]] = v;
        }
    }
}
