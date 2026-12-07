#include "arma_test.h"

#pragma warning(push, 0)
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"
#pragma warning(pop)

// ---- building synthetic files ----

static void put_u16(Writer* w, int v)
{
    write_u16(w, (uint16_t)v);
}

static void put_u24(Writer* w, int v)
{
    write_u24(w, (uint32_t)v);
}

static void put_tagg(Writer* w, const char* name, const uint8_t* data, size_t size)
{
    write_bytes(w, "GGAT", 4);
    write_bytes(w, name, 4);
    write_u32(w, (uint32_t)size);
    write_bytes(w, data, size);
}

typedef struct Synth_Mip
{
    int w, h;
    const uint8_t* data;
    size_t size;
    bool lzo;
} Synth_Mip;

// type, then the taggs, an empty palette, the given mipmaps and the end marker.
static uint8_t* build(Paa_Type type, const Synth_Mip* mips, size_t count, size_t* size)
{
    Writer w = writer_make(TEST_ARENA, 64);
    put_u16(&w, (int)type);
    static const uint8_t avg[4] = {0x10, 0x20, 0x30, 0x40}; // BGRA
    static const uint8_t flag[4] = {1, 0, 0, 0};
    put_tagg(&w, "CGVA", avg, 4);
    put_tagg(&w, "GALF", flag, 4);
    put_u16(&w, 0); // palette
    for (size_t i = 0; i < count; i++)
    {
        put_u16(&w, mips[i].w | (mips[i].lzo ? 0x8000 : 0));
        put_u16(&w, mips[i].h);
        put_u24(&w, (int)mips[i].size);
        write_bytes(&w, mips[i].data, mips[i].size);
    }
    put_u16(&w, 0);
    put_u16(&w, 0);
    put_u16(&w, 0);
    *size = w.len;
    return w.buf;
}

static uint32_t pixel(const uint8_t* rgba, int w, int x, int y)
{
    const uint8_t* p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4;
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

#define RGBA(r, g, b, a) ((uint32_t)(r) << 24 | (uint32_t)(g) << 16 | (uint32_t)(b) << 8 | (uint32_t)(a))
#define TEST_EXPECT_PIXEL(_ACTUAL_, _EXPECTED_) \
    TEST_EXPECTF((_ACTUAL_) == (_EXPECTED_), "%s: got %08X, want %08X", #_ACTUAL_, (_ACTUAL_), (_EXPECTED_))

// ---- synthetic ----

TEST_CASE(test_dxt1)
{
    // One 4x4 block: c0 = pure red (0xF800), c1 = pure blue (0x001F); rows use indices 0, 1, 2, 3.
    static const uint8_t block[8] = {0x00, 0xF8, 0x1F, 0x00, 0xE4, 0xE4, 0xE4, 0xE4};
    // A second 2x2 mip with the 3-colour mode (c0 <= c1): index 3 is transparent black.
    static const uint8_t block2[8] = {0x1F, 0x00, 0x00, 0xF8, 0xE4, 0xE4, 0, 0};
    uint8_t* lzo;
    size_t lzo_size;
    lzo1x_store(TEST_ARENA, block, 8, &lzo, &lzo_size);
    Synth_Mip mips[] = {{4, 4, lzo, lzo_size, true}, {2, 2, block2, 8, false}};
    size_t size;
    uint8_t* data = build(PAA_DXT1, mips, 2, &size);

    Paa p;
    TEST_ASSERT(paa_load(TEST_ARENA, data, size, false, &p) == ARMA_OK);
    TEST_EXPECT_INT(p.type, PAA_DXT1);
    TEST_EXPECT_UINT(p.mipmap_count, 2);
    TEST_EXPECT(p.mipmaps[0].lzo);
    TEST_EXPECT_INT(paa_width(&p), 4);
    TEST_EXPECT(memcmp(p.average_color, "\x30\x20\x10\x40", 4) == 0);
    TEST_EXPECT_UINT(p.flags, PAA_FLAG_ALPHA);

    uint8_t* rgba;
    TEST_EXPECT_ERR(paa_decode(&p, 0, false, TEST_ARENA, &rgba), ARMA_OK);
    TEST_EXPECT_PIXEL(pixel(rgba, 4, 0, 0), RGBA(255, 0, 0, 255));
    TEST_EXPECT_PIXEL(pixel(rgba, 4, 1, 0), RGBA(0, 0, 255, 255));
    TEST_EXPECT_PIXEL(pixel(rgba, 4, 2, 3), RGBA(170, 0, 85, 255));
    TEST_EXPECT_PIXEL(pixel(rgba, 4, 3, 3), RGBA(85, 0, 170, 255));

    uint8_t* small;
    TEST_EXPECT_ERR(paa_decode(&p, 1, false, TEST_ARENA, &small), ARMA_OK);
    TEST_EXPECT_PIXEL(pixel(small, 2, 0, 0), RGBA(0, 0, 255, 255));
    TEST_EXPECT_PIXEL(pixel(small, 2, 1, 0), RGBA(255, 0, 0, 255));
    TEST_EXPECT_ERR(paa_decode(&p, 2, false, TEST_ARENA, &small), ARMA_ERR_NOT_FOUND);
    TEST_PASS();
}

TEST_CASE(test_dxt5)
{
    // Alpha endpoints 255 and 0 (8-value mode), indices 0..7 along the first two rows; white colour.
    uint64_t alpha_bits = 0;
    for (int i = 0; i < 8; i++) alpha_bits |= (uint64_t)i << (3 * i);
    uint8_t block[16] = {0};
    block[0] = 255;
    block[1] = 0;
    for (int i = 0; i < 6; i++) block[2 + i] = (uint8_t)(alpha_bits >> (8 * i));
    memset(block + 8, 0xFF, 4);
    Synth_Mip mips[] = {{4, 4, block, 16, false}};
    size_t size;
    uint8_t* data = build(PAA_DXT5, mips, 1, &size);
    Paa p;
    TEST_ASSERT(paa_load(TEST_ARENA, data, size, false, &p) == ARMA_OK);
    uint8_t* rgba;
    TEST_ASSERT(paa_decode(&p, 0, false, TEST_ARENA, &rgba) == ARMA_OK);
    static const uint8_t want[8] = {255, 0, 219, 182, 146, 109, 73, 36};
    for (int i = 0; i < 8; i++) TEST_EXPECT_INT(rgba[((i / 4) * 4 + i % 4) * 4 + 3], want[i]);
    TEST_EXPECT_PIXEL(pixel(rgba, 4, 0, 0) & 0xFFFFFF00u, RGBA(255, 255, 255, 0));
    TEST_PASS();
}

TEST_CASE(test_uncompressed_types)
{
    // ARGB4444, LZSS-compressed: 0xF84C = a 15, r 8, g 4, b 12.
    static const uint8_t px4444[8] = {0x4C, 0xF8, 0x4C, 0xF8, 0x4C, 0xF8, 0x00, 0x00};
    uint8_t* lz;
    size_t lz_size;
    lzss_compress(TEST_ARENA, px4444, 8, LZSS_CHECKSUM_SIGNED, &lz, &lz_size);
    Synth_Mip m1[] = {{2, 2, lz, lz_size, false}};
    size_t size;
    uint8_t* data = build(PAA_ARGB4444, m1, 1, &size);
    Paa p;
    uint8_t* rgba;
    TEST_ASSERT(paa_load(TEST_ARENA, data, size, false, &p) == ARMA_OK);
    TEST_EXPECT_ERR(paa_decode(&p, 0, false, TEST_ARENA, &rgba), ARMA_OK);
    TEST_EXPECT_PIXEL(pixel(rgba, 2, 0, 0), RGBA(136, 68, 204, 255));
    TEST_EXPECT_PIXEL(pixel(rgba, 2, 1, 1), RGBA(0, 0, 0, 0));

    // ARGB1555 stored raw (size == raw size): 0x83E0 = a 1, r 0, g 31, b 0.
    static const uint8_t px1555[2] = {0xE0, 0x83};
    Synth_Mip m2[] = {{1, 1, px1555, 2, false}};
    data = build(PAA_ARGB1555, m2, 1, &size);
    TEST_ASSERT(paa_load(TEST_ARENA, data, size, false, &p) == ARMA_OK);
    TEST_ASSERT(paa_decode(&p, 0, false, TEST_ARENA, &rgba) == ARMA_OK);
    TEST_EXPECT_PIXEL(pixel(rgba, 1, 0, 0), RGBA(0, 255, 0, 255));

    // AI88: grey 0x40, alpha 0x80.
    static const uint8_t ai88[2] = {0x40, 0x80};
    Synth_Mip m3[] = {{1, 1, ai88, 2, false}};
    data = build(PAA_AI88, m3, 1, &size);
    TEST_ASSERT(paa_load(TEST_ARENA, data, size, false, &p) == ARMA_OK);
    TEST_ASSERT(paa_decode(&p, 0, false, TEST_ARENA, &rgba) == ARMA_OK);
    TEST_EXPECT_PIXEL(pixel(rgba, 1, 0, 0), RGBA(0x40, 0x40, 0x40, 0x80));

    // ARGB8888 is stored BGRA.
    static const uint8_t px8888[4] = {1, 2, 3, 4};
    Synth_Mip m4[] = {{1, 1, px8888, 4, false}};
    data = build(PAA_ARGB8888, m4, 1, &size);
    TEST_ASSERT(paa_load(TEST_ARENA, data, size, false, &p) == ARMA_OK);
    TEST_ASSERT(paa_decode(&p, 0, false, TEST_ARENA, &rgba) == ARMA_OK);
    TEST_EXPECT_PIXEL(pixel(rgba, 1, 0, 0), RGBA(3, 2, 1, 4));
    TEST_PASS();
}

TEST_CASE(test_pac)
{
    // No type word; palette of 2 (BGR); one 4x2 mipmap, RLE: 3x index 1, then literals 0, 1, 0, 0, 1.
    Writer w = writer_make(TEST_ARENA, 64);
    put_u16(&w, 2);
    static const uint8_t pal[6] = {0, 0, 255, 255, 0, 0}; // red, blue
    write_bytes(&w, pal, 6);
    put_u16(&w, 4);
    put_u16(&w, 2);
    static const uint8_t rle[8] = {0x82, 1, 4, 0, 1, 0, 0, 1};
    put_u24(&w, 8);
    write_bytes(&w, rle, 8);
    put_u16(&w, 0);

    Paa p;
    TEST_ASSERT(paa_load(TEST_ARENA, w.buf, w.len, true, &p) == ARMA_OK);
    TEST_EXPECT_INT(p.type, PAA_P8);
    TEST_EXPECT(!p.has_type);
    TEST_EXPECT_UINT(p.palette_count, 2);
    uint8_t* rgba;
    TEST_EXPECT_ERR(paa_decode(&p, 0, false, TEST_ARENA, &rgba), ARMA_OK);
    TEST_EXPECT_PIXEL(pixel(rgba, 4, 0, 0), RGBA(0, 0, 255, 255));
    TEST_EXPECT_PIXEL(pixel(rgba, 4, 3, 0), RGBA(255, 0, 0, 255));
    TEST_EXPECT_PIXEL(pixel(rgba, 4, 3, 1), RGBA(0, 0, 255, 255));

    // Truncated RLE data fails.
    uint8_t* bad = (uint8_t*)arena_copy(TEST_ARENA, w.buf, w.len);
    bad[2 + 6 + 4] = 3; // u24 size: 3 bytes
    Paa p2;
    if (paa_load(TEST_ARENA, bad, w.len, true, &p2) == ARMA_OK)
    {
        TEST_EXPECT(paa_decode(&p2, 0, false, TEST_ARENA, &rgba) != ARMA_OK);
    }
    TEST_PASS();
}

TEST_CASE(test_errors)
{
    Paa p;
    uint8_t* rgba;
    TEST_EXPECT_ERR(paa_load(TEST_ARENA, (const uint8_t*)"\x89PNG\r\n\x1a\nxxxx", 12, false, &p), ARMA_ERR_BAD_MAGIC);

    static const uint8_t block[8] = {0x00, 0xF8, 0x1F, 0x00, 0, 0, 0, 0};
    Synth_Mip mips[] = {{4, 4, block, 8, false}};
    size_t size;
    uint8_t* data = build(PAA_DXT1, mips, 1, &size);
    // Every truncation inside the header or mipmap data fails cleanly.
    for (size_t n = 0; n < size - 6; n++)
    {
        if (paa_load(TEST_ARENA, data, n, false, &p) == ARMA_OK)
        {
            TEST_EXPECTF(paa_decode(&p, 0, false, TEST_ARENA, &rgba) != ARMA_OK, "truncated to %zu bytes decoded", n);
        }
    }
    // LZSS data with a bad checksum.
    static const uint8_t raw[4] = {1, 2, 3, 4};
    uint8_t* lz;
    size_t lz_size;
    lzss_compress(TEST_ARENA, raw, 4, LZSS_CHECKSUM_SIGNED, &lz, &lz_size);
    lz[lz_size - 1] ^= 0xFF;
    Synth_Mip m2[] = {{1, 2, lz, lz_size, false}};
    data = build(PAA_AI88, m2, 1, &size);
    TEST_ASSERT(paa_load(TEST_ARENA, data, size, false, &p) == ARMA_OK);
    TEST_EXPECT(paa_decode(&p, 0, false, TEST_ARENA, &rgba) != ARMA_OK);
    TEST_PASS();
}

TEST_CASE(test_unswizzle)
{
    // _nohq: stored A = inverted red, stored R = inverted alpha (A, R, G, B order).
    uint8_t px[4] = {10, 20, 30, 40};
    static const uint8_t nohq[4] = {PAA_SWIZ_INV_RED, PAA_SWIZ_INV_ALPHA, PAA_SWIZ_GREEN, PAA_SWIZ_BLUE};
    paa_unswizzle(px, 4, nohq);
    TEST_EXPECT(memcmp(px, "\xD7\x14\x1E\xF5", 4) == 0);
    uint8_t same[4] = {1, 2, 3, 4};
    paa_unswizzle(same, 4, PAA_DEFAULT_SWIZZLE);
    TEST_EXPECT(memcmp(same, "\x01\x02\x03\x04", 4) == 0);
    TEST_PASS();
}

// ---- real data ----

// SWIZ bytes with bit 3 set are constants whatever their low bits (9 occurs in _ADSHQ textures).
TEST_CASE(test_swizzle_tagg)
{
    uint8_t* data;
    size_t size;
    READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\armor_f_beta.pbo", "APC_Tracked_01\\Data\\cargo_color_palette_02_aa_ADSHQ.paa", data, size);
    Paa p;
    TEST_ASSERT(paa_load(TEST_ARENA, data, size, false, &p) == ARMA_OK);
    static const uint8_t want[4] = {PAA_SWIZ_GREEN, PAA_SWIZ_ONE, PAA_SWIZ_BLUE, PAA_SWIZ_ONE};
    TEST_EXPECT(memcmp(p.swizzle, want, 4) == 0);
    TEST_PASS();
}

TEST_CASE(test_arma3_paa)
{
    uint8_t* data;
    size_t size;
    READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\ui_f.pbo", "a3\\ui_f\\objects\\data\\compass_body_CO.paa", data, size);
    Paa p;
    TEST_ASSERT(paa_load(TEST_ARENA, data, size, false, &p) == ARMA_OK);
    TEST_EXPECT_INT(p.type, PAA_DXT1);
    TEST_EXPECT_INT(paa_width(&p), 512);
    TEST_EXPECT_INT(paa_height(&p), 512);
    TEST_EXPECT(p.mipmaps[0].lzo);
    TEST_EXPECT(p.mipmap_count >= 8);
    for (size_t i = 0; i < p.mipmap_count; i++)
    {
        int want = 512 >> i;
        TEST_EXPECT_INT(p.mipmaps[i].width, want > 1 ? want : 1);
        uint8_t* rgba;
        TEST_EXPECT_ERR(paa_decode(&p, i, false, TEST_ARENA, &rgba), ARMA_OK);
    }
    TEST_PASS();
}

TEST_CASE(test_cwa_pac)
{
    uint8_t* data;
    size_t size;
    READ_FROM_PBO(DATA_ROOT_CWA, "DTA\\data.pbo", "jasno.pac", data, size);
    Paa p;
    TEST_ASSERT(paa_load(TEST_ARENA, data, size, true, &p) == ARMA_OK);
    TEST_EXPECT_INT(p.type, PAA_P8);
    TEST_EXPECT_UINT(p.palette_count, 197);
    TEST_EXPECT_INT(paa_width(&p), 256);
    TEST_EXPECT(p.mipmaps[0].lzss_marker);
    uint8_t* rgba;
    TEST_EXPECT_ERR(paa_decode(&p, 0, false, TEST_ARENA, &rgba), ARMA_OK);
    TEST_PASS();
}

static bool run_tool(const char* tool, const char* src, const char* dst)
{
    fs_remove_all(dst);
    const char* argv[] = {tool, src, dst};
    int exit_code;
    String_View output;
    return fs_run(TEST_ARENA, argv, 3, NULL, &exit_code, &output) == 0 && exit_code == 0 && fs_exists(dst);
}

static uint8_t* load_png(const char* path, int* w, int* h)
{
    int n;
    uint8_t* px = stbi_load(path, w, h, &n, 4);
    if (!px) return NULL;
    uint8_t* copy = (uint8_t*)arena_copy(TEST_ARENA, px, (size_t)*w * (size_t)*h * 4);
    stbi_image_free(px);
    return copy;
}

static char* temp_test_dir(const char* name)
{
    char* dir = fs_join(TEST_ARENA, fs_temp_dir(TEST_ARENA), name);
    fs_make_dir_all(dir);
    return dir;
}

/*
Decoded mip 0 must equal what ImageToPAA (Arma 3 Tools) converts the same files to, one file per type.
ImageToPAA undoes channel swizzles, so these are compared with `apply_swizzle`. Interpolated DXT5 alpha may
differ by 1 (see paa_bc.c).
*/
TEST_CASE(test_match_imagetopaa)
{
    char* tool;
    REQUIRE_DATA(tool, DATA_ROOT_ARMA3_TOOLS, "ImageToPAA\\ImageToPAA.exe");
    typedef struct Case
    {
        Data_Root root;
        const char* archive;
        const char* entry;
        Paa_Type type;
    } Case;
    static const Case cases[] = {
        {DATA_ROOT_ARMA3, "Addons\\data_f.pbo", "a3\\data_f\\black_sum.paa", PAA_DXT1},
        {DATA_ROOT_ARMA3, "Addons\\ui_f.pbo", "a3\\ui_f\\objects\\data\\compass_body_CO.paa", PAA_DXT1},
        {DATA_ROOT_ARMA3, "Addons\\data_f.pbo", "a3\\data_f\\raindrop3_smdi.paa", PAA_DXT1},
        {DATA_ROOT_ARMA3, "Addons\\data_f.pbo", "a3\\data_f\\alfaprechod.paa", PAA_DXT5},
        {DATA_ROOT_ARMA3, "Addons\\ui_f.pbo", "a3\\ui_f\\objects\\data\\compass_emisive_CA.paa", PAA_DXT5},
        {DATA_ROOT_ARMA3, "Addons\\data_f.pbo", "a3\\data_f\\ParticleEffects\\Pstone\\Data\\PStone_NOHQ.paa", PAA_DXT5},
        {DATA_ROOT_ARMA3, "Addons\\data_f.pbo", "a3\\data_f\\GaussNoise64_4444.paa", PAA_ARGB4444},
        {DATA_ROOT_ARMA3, "Addons\\data_f.pbo", "a3\\data_f\\noise_small_raw.paa", PAA_ARGB1555},
        {DATA_ROOT_CWA, "DTA\\data.pbo", "!eagle.paa", PAA_AI88},
        {DATA_ROOT_CWA, "DTA\\data.pbo", "jasno.pac", PAA_P8},
    };
    size_t case_count = sizeof(cases) / sizeof(cases[0]);
    char* dir = temp_test_dir("arma_c_imagetopaa_test");
    size_t compared = 0;
    for (size_t ci = 0; ci < case_count; ci++)
    {
        const Case* c = &cases[ci];
        uint8_t* data;
        size_t size;
        if (!test_read_from_pbo(c->root, c->archive, c->entry, &data, &size))
        {
            TEST_EXPECTF(false, "cannot read %s", c->entry);
            continue;
        }
        bool is_pac = strstr(c->entry, ".pac") != NULL;
        char name[64];
        snprintf(name, sizeof(name), "case%zu%s", ci, is_pac ? ".pac" : ".paa");
        char* src = fs_join(TEST_ARENA, dir, name);
        snprintf(name, sizeof(name), "case%zu.png", ci);
        char* dst = fs_join(TEST_ARENA, dir, name);
        fs_write_file(src, data, size);
        if (!run_tool(tool, src, dst))
        {
            TEST_EXPECTF(false, "ImageToPAA failed on %s", c->entry);
            continue;
        }
        int iw, ih;
        uint8_t* img = load_png(dst, &iw, &ih);
        if (!img)
        {
            TEST_EXPECTF(false, "%s: cannot load png", c->entry);
            continue;
        }
        Paa p;
        Arma_Error err = paa_load(TEST_ARENA, data, size, is_pac, &p);
        if (err != ARMA_OK)
        {
            TEST_EXPECTF(false, "%s: %s", c->entry, arma_error_name(err));
            continue;
        }
        TEST_EXPECTF(p.type == c->type, "%s: type %X, want %X", c->entry, p.type, c->type);
        uint8_t* rgba;
        err = paa_decode(&p, 0, true, TEST_ARENA, &rgba);
        if (err != ARMA_OK)
        {
            TEST_EXPECTF(false, "%s: %s", c->entry, arma_error_name(err));
            continue;
        }
        TEST_EXPECT_INT(iw, paa_width(&p));
        TEST_EXPECT_INT(ih, paa_height(&p));
        if (iw != paa_width(&p) || ih != paa_height(&p)) continue;

        // Channels that come from interpolated DXT5 alpha may be off by one.
        int tolerance[4] = {0, 0, 0, 0};
        if (p.type == PAA_DXT5)
        {
            tolerance[3] = 1;
            int s = p.swizzle[0];
            if (s >= PAA_SWIZ_RED && s <= PAA_SWIZ_BLUE) tolerance[s - 1] = 1;
            if (s >= PAA_SWIZ_INV_RED && s <= PAA_SWIZ_INV_BLUE) tolerance[s - 5] = 1;
        }
        size_t n = (size_t)iw * (size_t)ih * 4, bad = 0;
        for (size_t i = 0; i < n; i++)
        {
            int d = (int)rgba[i] - (int)img[i];
            if (d < 0) d = -d;
            if (d > tolerance[i % 4]) bad++;
        }
        TEST_EXPECTF(bad == 0, "%s: %zu channel values differ from ImageToPAA", c->entry, bad);
        compared++;
    }
    TEST_EXPECTF(compared == case_count, "compared %zu of %zu", compared, case_count);
    TEST_PASS();
}

// ---- writing ----

// A test image: colour gradients, a checker pattern and (with `alpha`) a right half with an alpha ramp.
static uint8_t* test_image(int w, int h, bool alpha)
{
    uint8_t* rgba = (uint8_t*)arena_alloc(TEST_ARENA, (size_t)w * (size_t)h * 4);
    int wm = w - 1 > 1 ? w - 1 : 1, hm = h - 1 > 1 ? h - 1 : 1;
    for (int y = 0; y < h; y++)
    {
        for (int x = 0; x < w; x++)
        {
            size_t o = ((size_t)y * (size_t)w + (size_t)x) * 4;
            rgba[o] = (uint8_t)(x * 255 / wm);
            rgba[o + 1] = (uint8_t)(y * 255 / hm);
            rgba[o + 2] = (x / 8 + y / 8) % 2 == 0 ? 200 : 40;
            rgba[o + 3] = !alpha || x < w / 2 ? 255 : (uint8_t)(y * 255 / hm);
        }
    }
    return rgba;
}

// Mean squared error per channel value, and the largest difference.
static double image_error(const uint8_t* a, const uint8_t* b, size_t n, int* worst)
{
    double mse = 0;
    *worst = 0;
    for (size_t i = 0; i < n; i++)
    {
        int d = (int)a[i] - (int)b[i];
        mse += (double)(d * d);
        if (d < 0) d = -d;
        if (d > *worst) *worst = d;
    }
    return mse / (double)n;
}

TEST_CASE(test_encode_types)
{
    typedef struct Case
    {
        Paa_Type type;
        bool alpha;
        double max_mse;
        int max_diff;
    } Case;
    static const Case cases[] = {
        {PAA_ARGB8888, true, 0, 0},
        {PAA_ARGB4444, true, 30, 9},
        {PAA_ARGB1555, false, 8, 5},
        {PAA_DXT1, false, 12, 40},
        {PAA_DXT3, true, 12, 40},
        {PAA_DXT5, true, 12, 40},
    };
    for (size_t ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++)
    {
        const Case* c = &cases[ci];
        uint8_t* src = test_image(64, 32, c->alpha);
        Paa_Encode_Options o = {c->type, true};
        Paa p;
        Arma_Error err = paa_encode(src, 64, 32, &o, TEST_ARENA, &p);
        if (err != ARMA_OK)
        {
            TEST_EXPECTF(false, "%X: %s", c->type, arma_error_name(err));
            continue;
        }
        uint8_t* data;
        size_t size;
        TEST_EXPECT_ERR(paa_save(&p, TEST_ARENA, &data, &size), ARMA_OK);
        Paa back;
        err = paa_load(TEST_ARENA, data, size, false, &back);
        if (err != ARMA_OK)
        {
            TEST_EXPECTF(false, "%X: reload %s", c->type, arma_error_name(err));
            continue;
        }
        TEST_EXPECT_INT(back.type, c->type);
        // DXT stops at a 4-pixel side, the others go down to 1.
        TEST_EXPECT_UINT(back.mipmap_count, paa_is_dxt(c->type) ? 4 : 6);
        TEST_EXPECT_UINT(back.flags, c->alpha ? PAA_FLAG_ALPHA : 0);
        uint8_t* rgba;
        if (paa_decode(&back, 0, false, TEST_ARENA, &rgba) != ARMA_OK)
        {
            TEST_EXPECTF(false, "%X: decode failed", c->type);
            continue;
        }
        int worst;
        double mse = image_error(src, rgba, 64 * 32 * 4, &worst);
        TEST_EXPECTF(mse <= c->max_mse && worst <= c->max_diff, "%X: mse %.2f, worst %d", c->type, mse, worst);
        for (size_t i = 1; i < back.mipmap_count; i++)
        {
            TEST_EXPECT_ERR(paa_decode(&back, i, false, TEST_ARENA, &rgba), ARMA_OK);
        }
        // Saving the loaded texture gives the same bytes.
        uint8_t* again;
        size_t again_size;
        paa_save(&back, TEST_ARENA, &again, &again_size);
        TEST_EXPECTF(again_size == size && memcmp(again, data, size) == 0, "%X: save changed the texture", c->type);
    }
    // AI88 keeps grey and alpha.
    uint8_t* grey = (uint8_t*)arena_alloc(TEST_ARENA, 16 * 16 * 4);
    for (int i = 0; i < 256; i++)
    {
        grey[i * 4] = grey[i * 4 + 1] = grey[i * 4 + 2] = (uint8_t)i;
        grey[i * 4 + 3] = (uint8_t)(255 - i);
    }
    Paa_Encode_Options ai = {PAA_AI88, false};
    Paa p;
    TEST_ASSERT(paa_encode(grey, 16, 16, &ai, TEST_ARENA, &p) == ARMA_OK);
    uint8_t* data;
    size_t size;
    paa_save(&p, TEST_ARENA, &data, &size);
    Paa back;
    TEST_ASSERT(paa_load(TEST_ARENA, data, size, false, &back) == ARMA_OK);
    uint8_t* rgba;
    TEST_ASSERT(paa_decode(&back, 0, false, TEST_ARENA, &rgba) == ARMA_OK);
    TEST_EXPECTF(memcmp(rgba, grey, 16 * 16 * 4) == 0, "AI88 differs");

    // A 1-bit-alpha image forced to DXT1 keeps its holes.
    uint8_t* cut = test_image(16, 16, false);
    for (int i = 0; i < 16 * 8; i++) cut[i * 4 + 3] = 0;
    Paa_Encode_Options d1 = {PAA_DXT1, false};
    TEST_ASSERT(paa_encode(cut, 16, 16, &d1, TEST_ARENA, &p) == ARMA_OK);
    TEST_ASSERT(paa_decode(&p, 0, false, TEST_ARENA, &rgba) == ARMA_OK);
    for (int i = 0; i < 256; i++) TEST_ASSERTF((rgba[i * 4 + 3] == 0) == (i < 128), "DXT1 alpha mask wrong at %d", i);

    TEST_EXPECT_ERR(paa_encode(cut, 0, 16, NULL, TEST_ARENA, &p), ARMA_ERR_INVALID_DATA);
    uint8_t* odd = (uint8_t*)arena_alloc(TEST_ARENA, 12 * 16 * 4);
    TEST_EXPECT_ERR(paa_encode(odd, 12, 16, NULL, TEST_ARENA, &p), ARMA_ERR_UNSUPPORTED_FEATURE);
    TEST_PASS();
}

// Real textures, loaded and saved, come back byte for byte.
TEST_CASE(test_save_real)
{
    typedef struct Case
    {
        Data_Root root;
        const char* archive;
        const char* entry;
    } Case;
    static const Case cases[] = {
        {DATA_ROOT_ARMA3, "Addons\\ui_f.pbo", "a3\\ui_f\\objects\\data\\compass_body_CO.paa"},
        {DATA_ROOT_ARMA3, "Addons\\data_f.pbo", "a3\\data_f\\GaussNoise64_4444.paa"},
        {DATA_ROOT_ARMA3, "Addons\\data_f.pbo", "a3\\data_f\\ParticleEffects\\Pstone\\Data\\PStone_NOHQ.paa"},
        {DATA_ROOT_CWA, "DTA\\data.pbo", "jasno.pac"},
        {DATA_ROOT_CWA, "DTA\\data.pbo", "!eagle.paa"},
    };
    int done = 0;
    for (size_t ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++)
    {
        const Case* c = &cases[ci];
        char* path;
        if (!data_path(TEST_ARENA, c->root, c->archive, &path)) continue;
        uint8_t* data;
        size_t size;
        if (!test_read_from_pbo(c->root, c->archive, c->entry, &data, &size))
        {
            TEST_EXPECTF(false, "cannot read %s", c->entry);
            continue;
        }
        Paa p;
        Arma_Error err = paa_load(TEST_ARENA, data, size, strstr(c->entry, ".pac") != NULL, &p);
        if (err != ARMA_OK)
        {
            TEST_EXPECTF(false, "%s: %s", c->entry, arma_error_name(err));
            continue;
        }
        uint8_t* out;
        size_t out_size;
        paa_save(&p, TEST_ARENA, &out, &out_size);
        TEST_EXPECTF(out_size == size && memcmp(out, data, size) == 0, "%s: saved texture differs", c->entry);
        done++;
    }
    if (done == 0) TEST_SKIP("no game data");
    TEST_PASS();
}

static bool write_tga(const char* path, const uint8_t* rgba, int w, int h)
{
    size_t n = 18 + (size_t)w * (size_t)h * 4;
    uint8_t* b = (uint8_t*)arena_alloc(TEST_ARENA, n);
    b[2] = 2; // uncompressed true colour
    b[12] = (uint8_t)w;
    b[13] = (uint8_t)(w >> 8);
    b[14] = (uint8_t)h;
    b[15] = (uint8_t)(h >> 8);
    b[16] = 32;
    b[17] = 0x28; // top-left origin, 8 alpha bits
    for (int i = 0; i < w * h; i++)
    {
        b[18 + i * 4] = rgba[i * 4 + 2];
        b[19 + i * 4] = rgba[i * 4 + 1];
        b[20 + i * 4] = rgba[i * 4];
        b[21 + i * 4] = rgba[i * 4 + 3];
    }
    return fs_write_file(path, b, n) == 0;
}

/*
ImageToPAA as the oracle: it must convert our texture back to the image we decode, and its own texture of the
same image must have our layout (type, mipmaps, which levels are LZO, taggs and their values) and a quality
ours is close to.
*/
TEST_CASE(test_encode_matches_imagetopaa)
{
    char* tool;
    REQUIRE_DATA(tool, DATA_ROOT_ARMA3_TOOLS, "ImageToPAA\\ImageToPAA.exe");
    char* dir = temp_test_dir("arma_c_paa_write_test");
    static const char* names[] = {"opaque_co", "alpha_ca", "big_co"};
    for (int ni = 0; ni < 3; ni++)
    {
        const char* name = names[ni];
        int w = 256, h = 128;
        if (ni == 2) w = h = 512;
        uint8_t* src = test_image(w, h, ni == 1);
        size_t n = (size_t)w * (size_t)h * 4;
        char buf[128];
        snprintf(buf, sizeof(buf), "%s.tga", name);
        char* tga = fs_join(TEST_ARENA, dir, buf);
        snprintf(buf, sizeof(buf), "%s.theirs.paa", name);
        char* theirs_path = fs_join(TEST_ARENA, dir, buf);
        snprintf(buf, sizeof(buf), "%s.ours.paa", name);
        char* ours_path = fs_join(TEST_ARENA, dir, buf);
        snprintf(buf, sizeof(buf), "%s.back.png", name);
        char* back_path = fs_join(TEST_ARENA, dir, buf);
        TEST_EXPECT(write_tga(tga, src, w, h));
        if (!run_tool(tool, tga, theirs_path))
        {
            TEST_EXPECTF(false, "ImageToPAA %s failed", tga);
            continue;
        }
        uint8_t* theirs_data;
        size_t theirs_size;
        READ_TEST_FILE(theirs_path, theirs_data, theirs_size);
        Paa theirs;
        if (paa_load(TEST_ARENA, theirs_data, theirs_size, false, &theirs) != ARMA_OK)
        {
            TEST_EXPECTF(false, "%s: cannot load ImageToPAA's texture", name);
            continue;
        }
        Paa p;
        TEST_ASSERT(paa_encode(src, w, h, NULL, TEST_ARENA, &p) == ARMA_OK);
        uint8_t* data;
        size_t size;
        paa_save(&p, TEST_ARENA, &data, &size);
        TEST_EXPECT(fs_write_file(ours_path, data, size) == 0);
        Paa ours;
        TEST_ASSERT(paa_load(TEST_ARENA, data, size, false, &ours) == ARMA_OK);

        // Layout.
        TEST_EXPECTF(ours.type == theirs.type, "%s: type %X, ImageToPAA %X", name, ours.type, theirs.type);
        TEST_EXPECT_UINT(ours.tagg_count, theirs.tagg_count);
        for (size_t i = 0; i < theirs.tagg_count && i < ours.tagg_count; i++)
        {
            TEST_EXPECTF(memcmp(ours.taggs[i].name, theirs.taggs[i].name, 4) == 0, "%s: tagg %zu is %.4s, want %.4s", name, i,
                         ours.taggs[i].name, theirs.taggs[i].name);
        }
        TEST_EXPECT_UINT(ours.flags, theirs.flags);
        TEST_EXPECT(memcmp(ours.max_color, theirs.max_color, 4) == 0);
        // The average colour matches for opaque images. With alpha ImageToPAA weighs colours in a way not worked
        // out; ours is alpha-weighted.
        if (theirs.flags == 0)
        {
            for (int c = 0; c < 4; c++)
            {
                int d = (int)ours.average_color[c] - (int)theirs.average_color[c];
                TEST_EXPECTF(d >= -1 && d <= 1, "%s: average colour channel %d is %d, ImageToPAA %d", name, c,
                             ours.average_color[c], theirs.average_color[c]);
            }
        }
        else
        {
            TEST_EXPECT_INT(ours.average_color[3], theirs.average_color[3]);
        }
        TEST_EXPECT_UINT(ours.mipmap_count, theirs.mipmap_count);
        for (size_t i = 0; i < theirs.mipmap_count && i < ours.mipmap_count; i++)
        {
            const Paa_Mipmap* o = &ours.mipmaps[i];
            const Paa_Mipmap* m = &theirs.mipmaps[i];
            TEST_EXPECTF(o->width == m->width && o->height == m->height && o->lzo == m->lzo,
                         "%s: mip %zu is %dx%d lzo=%d, ImageToPAA %dx%d lzo=%d", name, i, o->width, o->height, o->lzo,
                         m->width, m->height, m->lzo);
        }
        TEST_EXPECT_UINT(ours.trailer_size, theirs.trailer_size);

        // Quality: no worse than ImageToPAA's by much.
        uint8_t* ours_rgba;
        uint8_t* theirs_rgba;
        TEST_ASSERT(paa_decode(&ours, 0, false, TEST_ARENA, &ours_rgba) == ARMA_OK);
        TEST_ASSERT(paa_decode(&theirs, 0, false, TEST_ARENA, &theirs_rgba) == ARMA_OK);
        int worst;
        double ours_mse = image_error(src, ours_rgba, n, &worst);
        double theirs_mse = image_error(src, theirs_rgba, n, &worst);
        TEST_EXPECTF(ours_mse <= theirs_mse * 1.5 + 1, "%s: mse %.2f, ImageToPAA %.2f", name, ours_mse, theirs_mse);

        // ImageToPAA reads our texture as we do.
        if (!run_tool(tool, ours_path, back_path))
        {
            TEST_EXPECTF(false, "ImageToPAA %s failed", ours_path);
            continue;
        }
        int iw, ih;
        uint8_t* img = load_png(back_path, &iw, &ih);
        if (!img || iw != w || ih != h)
        {
            TEST_EXPECTF(false, "%s: cannot load png", back_path);
            continue;
        }
        image_error(img, ours_rgba, n, &worst);
        TEST_EXPECTF(worst <= 1, "%s: ImageToPAA decodes our texture differently (worst %d)", name, worst);
    }
    TEST_PASS();
}

TEST_SUITE(test_dxt1, test_dxt5, test_uncompressed_types, test_pac, test_errors, test_unswizzle, test_swizzle_tagg,
           test_arma3_paa, test_cwa_pac, test_match_imagetopaa, test_encode_types, test_save_real,
           test_encode_matches_imagetopaa)
