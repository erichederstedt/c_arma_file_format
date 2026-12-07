/*
BC1 / BC2 / BC3 (DXT1 / DXT3 / DXT5) block decoding into RGBA8, and encoding.

Rounding follows ImageToPAA (checked against its PNG output): 565 endpoints expand with round(v * 255 / max),
thirds round, the BC1 3-colour midpoint truncates. Interpolated BC3 alpha is rounded here; ImageToPAA's differs by
1 for some values in a way no simple formula reproduces.
*/

#include "arma/paa.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <string.h>

static uint8_t expand5(int v)
{
    return (uint8_t)((v * 255 + 15) / 31);
}

static uint8_t expand6(int v)
{
    return (uint8_t)((v * 255 + 31) / 63);
}

static void rgb565(uint16_t c, uint8_t out[4])
{
    out[0] = expand5(c >> 11);
    out[1] = expand6((c >> 5) & 0x3F);
    out[2] = expand5(c & 0x1F);
    out[3] = 255;
}

// The four colours of a BC1 colour block. `alpha_mode` enables the 3-colour + transparent mode (BC1 only).
static void color_palette(const uint8_t* block, bool alpha_mode, uint8_t pal[4][4])
{
    uint16_t c0 = (uint16_t)(block[0] | block[1] << 8);
    uint16_t c1 = (uint16_t)(block[2] | block[3] << 8);
    rgb565(c0, pal[0]);
    rgb565(c1, pal[1]);
    const uint8_t* a = pal[0];
    const uint8_t* b = pal[1];
    if (c0 > c1 || !alpha_mode)
    {
        for (int i = 0; i < 3; i++)
        {
            pal[2][i] = (uint8_t)((2 * a[i] + b[i] + 1) / 3);
            pal[3][i] = (uint8_t)((a[i] + 2 * b[i] + 1) / 3);
        }
        pal[2][3] = 255;
        pal[3][3] = 255;
    }
    else
    {
        for (int i = 0; i < 3; i++) pal[2][i] = (uint8_t)((a[i] + b[i]) / 2);
        pal[2][3] = 255;
        memset(pal[3], 0, 4);
    }
}

static void write_color_block(const uint8_t* block, bool alpha_mode, int bx, int by, int w, int h, uint8_t* out)
{
    uint8_t pal[4][4];
    color_palette(block, alpha_mode, pal);
    uint32_t bits = (uint32_t)block[4] | (uint32_t)block[5] << 8 | (uint32_t)block[6] << 16 | (uint32_t)block[7] << 24;
    for (int py = 0; py < 4; py++)
    {
        for (int px = 0; px < 4; px++)
        {
            int x = bx * 4 + px, y = by * 4 + py;
            if (x >= w || y >= h) continue;
            uint32_t idx = (bits >> (2 * (py * 4 + px))) & 3;
            memcpy(out + ((size_t)y * (size_t)w + (size_t)x) * 4, pal[idx], 4);
        }
    }
}

void paa_decode_bc1(const uint8_t* src, size_t src_size, int w, int h, uint8_t* out)
{
    int bw = (w + 3) / 4, bh = (h + 3) / 4;
    for (int by = 0; by < bh; by++)
    {
        for (int bx = 0; bx < bw; bx++)
        {
            size_t o = ((size_t)by * (size_t)bw + (size_t)bx) * 8;
            if (o + 8 > src_size) return;
            write_color_block(src + o, true, bx, by, w, h, out);
        }
    }
}

void paa_decode_bc2(const uint8_t* src, size_t src_size, int w, int h, uint8_t* out)
{
    int bw = (w + 3) / 4, bh = (h + 3) / 4;
    for (int by = 0; by < bh; by++)
    {
        for (int bx = 0; bx < bw; bx++)
        {
            size_t o = ((size_t)by * (size_t)bw + (size_t)bx) * 16;
            if (o + 16 > src_size) return;
            write_color_block(src + o + 8, false, bx, by, w, h, out);
            for (int py = 0; py < 4; py++)
            {
                for (int px = 0; px < 4; px++)
                {
                    int x = bx * 4 + px, y = by * 4 + py;
                    if (x >= w || y >= h) continue;
                    int i = py * 4 + px;
                    int nib = (src[o + (size_t)(i / 2)] >> (4 * (i & 1))) & 0xF;
                    out[((size_t)y * (size_t)w + (size_t)x) * 4 + 3] = (uint8_t)(nib * 17);
                }
            }
        }
    }
}

void paa_decode_bc3(const uint8_t* src, size_t src_size, int w, int h, uint8_t* out)
{
    int bw = (w + 3) / 4, bh = (h + 3) / 4;
    for (int by = 0; by < bh; by++)
    {
        for (int bx = 0; bx < bw; bx++)
        {
            size_t o = ((size_t)by * (size_t)bw + (size_t)bx) * 16;
            if (o + 16 > src_size) return;
            write_color_block(src + o + 8, false, bx, by, w, h, out);
            int a0 = src[o], a1 = src[o + 1];
            uint8_t alphas[8];
            alphas[0] = (uint8_t)a0;
            alphas[1] = (uint8_t)a1;
            if (a0 > a1)
            {
                for (int i = 1; i < 7; i++) alphas[i + 1] = (uint8_t)(((7 - i) * a0 + i * a1 + 3) / 7);
            }
            else
            {
                for (int i = 1; i < 5; i++) alphas[i + 1] = (uint8_t)(((5 - i) * a0 + i * a1 + 2) / 5);
                alphas[6] = 0;
                alphas[7] = 255;
            }
            uint64_t bits = 0;
            for (int i = 0; i < 6; i++) bits |= (uint64_t)src[o + 2 + (size_t)i] << (8 * i);
            for (int py = 0; py < 4; py++)
            {
                for (int px = 0; px < 4; px++)
                {
                    int x = bx * 4 + px, y = by * 4 + py;
                    if (x >= w || y >= h) continue;
                    int idx = (int)((bits >> (3 * (py * 4 + px))) & 7);
                    out[((size_t)y * (size_t)w + (size_t)x) * 4 + 3] = alphas[idx];
                }
            }
        }
    }
}

// ---- encoding ----

/*
Colour endpoints start from the principal axis of the block's colours and are refined by least squares against
the indices; indices are chosen against the palette the decoder above will build, so what is encoded is exactly
what decodes. BC1 blocks with pixels below alpha 128 use the 3-colour + transparent mode when `alpha_mode` is
set.
*/

// The 16 pixels of a block; outside the image the edge pixels repeat.
static void gather_block(const uint8_t* rgba, int w, int h, int bx, int by, uint8_t px[16][4])
{
    for (int py = 0; py < 4; py++)
    {
        for (int qx = 0; qx < 4; qx++)
        {
            int x = bx * 4 + qx < w - 1 ? bx * 4 + qx : w - 1;
            int y = by * 4 + py < h - 1 ? by * 4 + py : h - 1;
            memcpy(px[py * 4 + qx], rgba + ((size_t)y * (size_t)w + (size_t)x) * 4, 4);
        }
    }
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static uint16_t to565(const float c[3])
{
    uint16_t r = (uint16_t)clampi((int)(c[0] * 31 / 255 + 0.5f), 0, 31);
    uint16_t g = (uint16_t)clampi((int)(c[1] * 63 / 255 + 0.5f), 0, 63);
    uint16_t b = (uint16_t)clampi((int)(c[2] * 31 / 255 + 0.5f), 0, 31);
    return (uint16_t)(r << 11 | g << 5 | b);
}

static int dist2(const uint8_t a[4], const uint8_t b[4])
{
    int dr = a[0] - b[0], dg = a[1] - b[1], db = a[2] - b[2];
    return dr * dr + dg * dg + db * db;
}

// Builds the block for two endpoints: orders them for the mode, picks indices. Returns the squared error.
static int fit_block(uint8_t px[16][4], const bool use[16], uint16_t c0, uint16_t c1, bool three, uint8_t block[8], uint8_t idx[16])
{
    uint16_t a = c0, b = c1;
    // 4-colour mode needs c0 > c1, 3-colour mode c0 <= c1.
    if ((!three && a < b) || (three && a > b))
    {
        uint16_t t = a;
        a = b;
        b = t;
    }
    block[0] = (uint8_t)a;
    block[1] = (uint8_t)(a >> 8);
    block[2] = (uint8_t)b;
    block[3] = (uint8_t)(b >> 8);
    uint8_t pal[4][4];
    color_palette(block, true, pal);
    int n = 4;
    if (a == b && !three) n = 1; // equal endpoints decode in 3-colour mode: use colour 0 only
    if (three) n = 3;
    int err = 0;
    uint32_t bits = 0;
    for (int i = 0; i < 16; i++)
    {
        int best = 0;
        if (use[i])
        {
            int bd = INT_MAX;
            for (int k = 0; k < n; k++)
            {
                int d = dist2(px[i], pal[k]);
                if (d < bd)
                {
                    bd = d;
                    best = k;
                }
            }
            err += bd;
        }
        else
        {
            best = 3; // transparent
        }
        idx[i] = (uint8_t)best;
        bits |= (uint32_t)best << (2 * i);
    }
    block[4] = (uint8_t)bits;
    block[5] = (uint8_t)(bits >> 8);
    block[6] = (uint8_t)(bits >> 16);
    block[7] = (uint8_t)(bits >> 24);
    return err;
}

static void encode_color_block(uint8_t px[16][4], bool alpha_mode, uint8_t* out)
{
    bool use[16];
    int count = 0;
    bool three = false;
    for (int i = 0; i < 16; i++)
    {
        use[i] = !alpha_mode || px[i][3] >= 128;
        if (use[i]) count++;
        else three = true;
    }
    if (count == 0)
    {
        // Fully transparent: equal endpoints (3-colour mode), every index transparent.
        memset(out, 0, 4);
        memset(out + 4, 0xFF, 4);
        return;
    }
    float mean[3] = {0, 0, 0};
    for (int i = 0; i < 16; i++)
    {
        if (!use[i]) continue;
        for (int c = 0; c < 3; c++) mean[c] += (float)px[i][c];
    }
    for (int c = 0; c < 3; c++) mean[c] /= (float)count;
    float cov[6] = {0, 0, 0, 0, 0, 0}; // rr rg rb gg gb bb
    for (int i = 0; i < 16; i++)
    {
        if (!use[i]) continue;
        float d[3] = {(float)px[i][0] - mean[0], (float)px[i][1] - mean[1], (float)px[i][2] - mean[2]};
        cov[0] += d[0] * d[0];
        cov[1] += d[0] * d[1];
        cov[2] += d[0] * d[2];
        cov[3] += d[1] * d[1];
        cov[4] += d[1] * d[2];
        cov[5] += d[2] * d[2];
    }
    float axis[3] = {1, 1, 1};
    for (int it = 0; it < 8; it++)
    {
        float n[3] = {
            cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2],
            cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2],
            cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2],
        };
        float m = fabsf(n[0]);
        if (fabsf(n[1]) > m) m = fabsf(n[1]);
        if (fabsf(n[2]) > m) m = fabsf(n[2]);
        if (m < 1e-6f) break;
        for (int c = 0; c < 3; c++) axis[c] = n[c] / m;
    }
    float lo = FLT_MAX, hi = -FLT_MAX;
    for (int i = 0; i < 16; i++)
    {
        if (!use[i]) continue;
        float t = ((float)px[i][0] - mean[0]) * axis[0] + ((float)px[i][1] - mean[1]) * axis[1] + ((float)px[i][2] - mean[2]) * axis[2];
        if (t < lo) lo = t;
        if (t > hi) hi = t;
    }
    float alen = axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2];
    float e0[3], e1[3];
    for (int c = 0; c < 3; c++)
    {
        e0[c] = alen > 0 ? mean[c] + axis[c] * (hi / alen) : mean[c];
        e1[c] = alen > 0 ? mean[c] + axis[c] * (lo / alen) : mean[c];
    }

    uint8_t best[8];
    uint8_t idx[16];
    int best_err = fit_block(px, use, to565(e0), to565(e1), three, best, idx);
    // Least-squares refinement: weights of endpoint 0 per index, as the decoder interpolates.
    static const float W4[4] = {1, 0, 2.0f / 3, 1.0f / 3};
    static const float W3[4] = {1, 0, 0.5f, 0};
    for (int it = 0; it < 2; it++)
    {
        float aa = 0, ab = 0, bb = 0;
        float ax[3] = {0, 0, 0}, bx[3] = {0, 0, 0};
        for (int i = 0; i < 16; i++)
        {
            if (!use[i]) continue;
            float al = three ? W3[idx[i]] : W4[idx[i]];
            float be = 1 - al;
            aa += al * al;
            ab += al * be;
            bb += be * be;
            for (int c = 0; c < 3; c++)
            {
                ax[c] += (float)px[i][c] * al;
                bx[c] += (float)px[i][c] * be;
            }
        }
        float det = aa * bb - ab * ab;
        if (fabsf(det) < 1e-6f) break;
        float n0[3], n1[3];
        for (int c = 0; c < 3; c++)
        {
            n0[c] = (ax[c] * bb - bx[c] * ab) / det;
            n1[c] = (bx[c] * aa - ax[c] * ab) / det;
        }
        // fit_block may have swapped the endpoints; the weights refer to the stored order.
        uint8_t trial[8];
        uint8_t tidx[16];
        int err = fit_block(px, use, to565(n0), to565(n1), three, trial, tidx);
        if (err >= best_err) break;
        memcpy(best, trial, 8);
        memcpy(idx, tidx, 16);
        best_err = err;
    }
    // Local search: nudge each endpoint channel by one step while that lowers the error.
    static const uint16_t STEPS[3] = {1 << 11, 1 << 5, 1};
    static const uint16_t MASKS[3] = {0xF800, 0x07E0, 0x001F};
    for (int it = 0; it < 16; it++)
    {
        if (best_err == 0) break;
        bool improved = false;
        for (int e = 0; e < 2; e++)
        {
            for (int ch = 0; ch < 3; ch++)
            {
                for (int dir = 1; dir >= -1; dir -= 2)
                {
                    uint16_t c[2] = {(uint16_t)(best[0] | best[1] << 8), (uint16_t)(best[2] | best[3] << 8)};
                    uint16_t field = c[e] & MASKS[ch];
                    if (dir > 0 && field == MASKS[ch]) continue;
                    if (dir < 0 && field == 0) continue;
                    c[e] = (uint16_t)((c[e] & ~MASKS[ch]) | (dir > 0 ? field + STEPS[ch] : field - STEPS[ch]));
                    uint8_t trial[8];
                    uint8_t tidx[16];
                    int err = fit_block(px, use, c[0], c[1], three, trial, tidx);
                    if (err < best_err)
                    {
                        memcpy(best, trial, 8);
                        memcpy(idx, tidx, 16);
                        best_err = err;
                        improved = true;
                    }
                }
            }
        }
        if (!improved) break;
    }
    memcpy(out, best, 8);
}

static void encode_alpha_block(uint8_t px[16][4], uint8_t* out)
{
    int lo = 255, hi = 0;
    for (int i = 0; i < 16; i++)
    {
        int a = px[i][3];
        if (a < lo) lo = a;
        if (a > hi) hi = a;
    }
    out[0] = (uint8_t)hi;
    out[1] = (uint8_t)lo;
    memset(out + 2, 0, 6);
    if (hi == lo) return;
    int alphas[8];
    alphas[0] = hi;
    alphas[1] = lo;
    for (int i = 1; i < 7; i++) alphas[i + 1] = ((7 - i) * hi + i * lo + 3) / 7;
    uint64_t bits = 0;
    for (int i = 0; i < 16; i++)
    {
        int a = px[i][3];
        int best = 0, bd = 256;
        for (int k = 0; k < 8; k++)
        {
            int d = alphas[k] - a < 0 ? a - alphas[k] : alphas[k] - a;
            if (d < bd)
            {
                bd = d;
                best = k;
            }
        }
        bits |= (uint64_t)best << (3 * i);
    }
    for (int i = 0; i < 6; i++) out[2 + i] = (uint8_t)(bits >> (8 * i));
}

void paa_encode_bc1(const uint8_t* rgba, int w, int h, bool alpha_mode, uint8_t* out)
{
    int bw = (w + 3) / 4, bh = (h + 3) / 4;
    for (int by = 0; by < bh; by++)
    {
        for (int bx = 0; bx < bw; bx++)
        {
            uint8_t px[16][4];
            gather_block(rgba, w, h, bx, by, px);
            encode_color_block(px, alpha_mode, out + ((size_t)by * (size_t)bw + (size_t)bx) * 8);
        }
    }
}

void paa_encode_bc2(const uint8_t* rgba, int w, int h, uint8_t* out)
{
    int bw = (w + 3) / 4, bh = (h + 3) / 4;
    for (int by = 0; by < bh; by++)
    {
        for (int bx = 0; bx < bw; bx++)
        {
            uint8_t px[16][4];
            gather_block(rgba, w, h, bx, by, px);
            uint8_t* o = out + ((size_t)by * (size_t)bw + (size_t)bx) * 16;
            memset(o, 0, 8);
            for (int i = 0; i < 16; i++)
            {
                int nib = (px[i][3] * 15 + 127) / 255;
                o[i / 2] |= (uint8_t)(nib << (4 * (i & 1)));
            }
            encode_color_block(px, false, o + 8);
        }
    }
}

void paa_encode_bc3(const uint8_t* rgba, int w, int h, uint8_t* out)
{
    int bw = (w + 3) / 4, bh = (h + 3) / 4;
    for (int by = 0; by < bh; by++)
    {
        for (int bx = 0; bx < bw; bx++)
        {
            uint8_t px[16][4];
            gather_block(rgba, w, h, bx, by, px);
            uint8_t* o = out + ((size_t)by * (size_t)bw + (size_t)bx) * 16;
            encode_alpha_block(px, o);
            encode_color_block(px, false, o + 8);
        }
    }
}
