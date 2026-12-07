#include "arma/paa.h"

#include <math.h>
#include <string.h>

Arma_Error paa_save(const Paa* p, Arena* arena, uint8_t** out, size_t* size)
{
    Writer w = writer_make(arena, 1024);
    if (p->has_type) write_u16(&w, (uint16_t)p->type);
    // Where the mipmaps will land, for OFFS.
    size_t pos = w.len + 2 + 3 * p->palette_count;
    for (size_t i = 0; i < p->tagg_count; i++) pos += 12 + p->taggs[i].size;
    uint32_t offsets[16] = {0};
    for (size_t i = 0; i < p->mipmap_count; i++)
    {
        if (i < 16) offsets[i] = (uint32_t)pos;
        pos += (p->mipmaps[i].lzss_marker ? 11 : 7) + p->mipmaps[i].size;
    }
    for (size_t i = 0; i < p->tagg_count; i++)
    {
        const Paa_Tagg* t = &p->taggs[i];
        write_bytes(&w, "GGAT", 4);
        write_bytes(&w, t->name, 4);
        write_u32(&w, (uint32_t)t->size);
        if (memcmp(t->name, "SFFO", 4) == 0 && t->size == 64)
        {
            for (int k = 0; k < 16; k++) write_u32(&w, offsets[k]);
        }
        else
        {
            write_bytes(&w, t->data, t->size);
        }
    }
    write_u16(&w, (uint16_t)p->palette_count);
    for (size_t i = 0; i < p->palette_count; i++)
    {
        write_u8(&w, p->palette[i][2]);
        write_u8(&w, p->palette[i][1]);
        write_u8(&w, p->palette[i][0]);
    }
    for (size_t i = 0; i < p->mipmap_count; i++)
    {
        const Paa_Mipmap* m = &p->mipmaps[i];
        if (m->lzss_marker)
        {
            write_u16(&w, 1234);
            write_u16(&w, 8765);
        }
        write_u16(&w, (uint16_t)(m->width | (m->lzo ? 0x8000 : 0)));
        write_u16(&w, (uint16_t)m->height);
        write_u24(&w, (uint32_t)m->size & 0xFFFFFF);
        write_bytes(&w, m->data, m->size);
    }
    write_bytes(&w, p->trailer, p->trailer_size);
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

// round(v * max / 255)
static int q(uint8_t v, int max)
{
    return (v * max + 127) / 255;
}

static float to_linear(uint8_t v)
{
    float c = (float)v / 255;
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

static uint8_t to_srgb(float l)
{
    float c = l <= 0.0031308f ? l * 12.92f : 1.055f * powf(l, 1 / 2.4f) - 0.055f;
    float v = c * 255 + 0.5f;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return (uint8_t)v;
}

static void linear_table(float t[256])
{
    for (int i = 0; i < 256; i++) t[i] = to_linear((uint8_t)i);
}

void paa_average_color(const uint8_t* rgba, size_t size, uint8_t out[4])
{
    float lin[256];
    linear_table(lin);
    double sum[3] = {0, 0, 0};
    double alpha_sum = 0;
    size_t n = size / 4;
    memset(out, 0, 4);
    for (size_t i = 0; i < n; i++)
    {
        double a = rgba[i * 4 + 3];
        for (int c = 0; c < 3; c++) sum[c] += (double)lin[rgba[i * 4 + (size_t)c]] * a;
        alpha_sum += a;
    }
    if (n == 0) return;
    for (int c = 0; c < 3; c++) out[c] = alpha_sum > 0 ? to_srgb((float)(sum[c] / alpha_sum)) : 0;
    out[3] = (uint8_t)round(alpha_sum / (double)n);
}

// Halves an image with a 2x2 box filter in linear light (alpha averaged as is).
static uint8_t* downsample(const uint8_t* rgba, int w, int h, Arena* arena)
{
    float lin[256];
    linear_table(lin);
    int nw = w / 2 > 1 ? w / 2 : 1, nh = h / 2 > 1 ? h / 2 : 1;
    uint8_t* out = (uint8_t*)arena_alloc(arena, (size_t)nw * (size_t)nh * 4);
    for (int y = 0; y < nh; y++)
    {
        for (int x = 0; x < nw; x++)
        {
            float sum[3] = {0, 0, 0};
            int asum = 0;
            for (int dy = 0; dy < 2; dy++)
            {
                for (int dx = 0; dx < 2; dx++)
                {
                    int sy = y * 2 + dy < h - 1 ? y * 2 + dy : h - 1;
                    int sx = x * 2 + dx < w - 1 ? x * 2 + dx : w - 1;
                    size_t o = ((size_t)sy * (size_t)w + (size_t)sx) * 4;
                    for (int c = 0; c < 3; c++) sum[c] += lin[rgba[o + (size_t)c]];
                    asum += rgba[o + 3];
                }
            }
            size_t o = ((size_t)y * (size_t)nw + (size_t)x) * 4;
            for (int c = 0; c < 3; c++) out[o + (size_t)c] = to_srgb(sum[c] / 4);
            out[o + 3] = (uint8_t)((asum + 2) / 4);
        }
    }
    return out;
}

// Pixel data of one level, compressed as ImageToPAA does.
static void encode_level(Paa_Type t, const uint8_t* rgba, int w, int h, Arena* arena, Paa_Mipmap* m)
{
    if (paa_is_dxt(t))
    {
        size_t n = paa_block_data_size(t, w, h);
        uint8_t* raw = (uint8_t*)arena_alloc(arena, n);
        if (t == PAA_DXT1) paa_encode_bc1(rgba, w, h, true, raw);
        else if (t == PAA_DXT3) paa_encode_bc2(rgba, w, h, raw);
        else paa_encode_bc3(rgba, w, h, raw);
        if ((w > h ? w : h) >= 256)
        {
            uint8_t* packed;
            size_t packed_size;
            lzo1x_compress(arena, raw, n, &packed, &packed_size);
            if (packed_size < n)
            {
                m->data = packed;
                m->size = packed_size;
                m->lzo = true;
                return;
            }
        }
        m->data = raw;
        m->size = n;
        return;
    }
    size_t n = (size_t)w * (size_t)h;
    size_t raw_size = n * (size_t)paa_bytes_per_pixel(t);
    uint8_t* raw = (uint8_t*)arena_alloc(arena, raw_size);
    for (size_t i = 0; i < n; i++)
    {
        uint8_t r = rgba[i * 4], g = rgba[i * 4 + 1], b = rgba[i * 4 + 2], a = rgba[i * 4 + 3];
        uint16_t v;
        switch (t)
        {
        case PAA_ARGB4444:
            v = (uint16_t)(q(a, 15) << 12 | q(r, 15) << 8 | q(g, 15) << 4 | q(b, 15));
            raw[i * 2] = (uint8_t)v;
            raw[i * 2 + 1] = (uint8_t)(v >> 8);
            break;
        case PAA_ARGB1555:
            v = (uint16_t)((a >= 128 ? 0x8000 : 0) | q(r, 31) << 10 | q(g, 31) << 5 | q(b, 31));
            raw[i * 2] = (uint8_t)v;
            raw[i * 2 + 1] = (uint8_t)(v >> 8);
            break;
        case PAA_AI88:
            raw[i * 2] = (uint8_t)((r + g + b + 1) / 3);
            raw[i * 2 + 1] = a;
            break;
        case PAA_ARGB8888:
            raw[i * 4] = b;
            raw[i * 4 + 1] = g;
            raw[i * 4 + 2] = r;
            raw[i * 4 + 3] = a;
            break;
        default: break;
        }
    }
    // Stored raw when compression does not help (the reader tells the two apart by size).
    uint8_t* packed;
    size_t packed_size;
    lzss_compress(arena, raw, raw_size, LZSS_CHECKSUM_SIGNED, &packed, &packed_size);
    if (packed_size < raw_size)
    {
        m->data = packed;
        m->size = packed_size;
    }
    else
    {
        m->data = raw;
        m->size = raw_size;
    }
}

static void add_tagg(Arena* arena, Paa* p, const char* name, const uint8_t* data, size_t size)
{
    Paa_Tagg* t = ARRAY_PUSH(arena, p->taggs, p->tagg_count, p->tagg_cap);
    memcpy(t->name, name, 4);
    t->data = (const uint8_t*)arena_copy(arena, data, size);
    t->size = size;
}

Arma_Error paa_encode(const uint8_t* rgba, int width, int height, const Paa_Encode_Options* options, Arena* arena, Paa* out)
{
    memset(out, 0, sizeof(*out));
    Paa_Encode_Options defaults = {PAA_UNKNOWN, true};
    if (!options) options = &defaults;
    if (width <= 0 || height <= 0 || width > 0x7FFF || height > 0x7FFF) return ARMA_ERR_INVALID_DATA;
    if ((width & (width - 1)) != 0 || (height & (height - 1)) != 0) return ARMA_ERR_UNSUPPORTED_FEATURE;
    size_t size = (size_t)width * (size_t)height * 4;
    bool has_alpha = false;
    for (size_t i = 3; i < size; i += 4)
    {
        if (rgba[i] != 255)
        {
            has_alpha = true;
            break;
        }
    }
    Paa p;
    memset(&p, 0, sizeof(p));
    p.type = options->type;
    if (p.type == PAA_UNKNOWN) p.type = has_alpha ? PAA_DXT5 : PAA_DXT1;
    if (p.type == PAA_DXT2 || p.type == PAA_DXT4 || p.type == PAA_P8) return ARMA_ERR_UNSUPPORTED_FEATURE;
    p.has_type = true;
    memcpy(p.swizzle, PAA_DEFAULT_SWIZZLE, 4);
    paa_average_color(rgba, size, p.average_color);
    memset(p.max_color, 255, 4);
    p.flags = has_alpha ? PAA_FLAG_ALPHA : 0;

    uint8_t bgra[4] = {p.average_color[2], p.average_color[1], p.average_color[0], p.average_color[3]};
    add_tagg(arena, &p, "CGVA", bgra, 4);
    uint8_t white[4] = {255, 255, 255, 255};
    add_tagg(arena, &p, "CXAM", white, 4);
    if (has_alpha)
    {
        uint8_t flag[4] = {(uint8_t)p.flags, 0, 0, 0};
        add_tagg(arena, &p, "GALF", flag, 4);
    }
    uint8_t offs[64] = {0};
    add_tagg(arena, &p, "SFFO", offs, 64);

    Arena scratch = {0};
    int min_side = paa_is_dxt(p.type) ? 4 : 1;
    const uint8_t* level = rgba;
    int w = width, h = height;
    for (;;)
    {
        Paa_Mipmap* m = ARRAY_PUSH(arena, p.mipmaps, p.mipmap_count, p.mipmap_cap);
        m->width = w;
        m->height = h;
        encode_level(p.type, level, w, h, arena, m);
        if (!options->mipmaps || w / 2 < min_side || h / 2 < min_side) break;
        level = downsample(level, w, h, &scratch);
        w /= 2;
        h /= 2;
    }
    arena_free(&scratch);
    p.trailer = (const uint8_t*)arena_alloc(arena, 6);
    p.trailer_size = 6;
    *out = p;
    return ARMA_OK;
}
