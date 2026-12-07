#include "arma_test.h"

// ---- synthetic ----

static void put_u16s(Writer* w, const uint16_t* v, size_t n)
{
    for (size_t i = 0; i < n; i++) write_u16(w, v[i]);
}

static bool glyph_eq(const Fxy_Glyph* a, Fxy_Glyph b)
{
    return a && a->code == b.code && a->page == b.page && a->x == b.x && a->y == b.y && a->width == b.width &&
           a->height == b.height && a->x_offset == b.x_offset && a->y_offset == b.y_offset && a->advance == b.advance;
}

static Fxy_Glyph glyph(uint32_t code, uint16_t page, uint16_t x, uint16_t y, uint16_t w, uint16_t h, int32_t xo, int32_t yo,
                       int32_t adv)
{
    Fxy_Glyph g = {code, page, x, y, w, h, xo, yo, adv};
    return g;
}

TEST_CASE(test_v1)
{
    Writer b = writer_make(TEST_ARENA, 64);
    write_str(&b, "BIFo");
    write_i32(&b, FXY_VERSION_1);
    static const uint16_t space[7] = {0, 1, 1, 1, 0, 0, 3};
    static const uint16_t a[7] = {0x21, 2, 10, 20, 7, 9, 8};
    put_u16s(&b, space, 7);
    put_u16s(&b, a, 7);
    Fxy_Font f;
    TEST_EXPECT_ERR(fxy_load(TEST_ARENA, b.buf, b.len, &f), ARMA_OK);
    TEST_EXPECT_INT(f.version, FXY_V1);
    TEST_EXPECT_UINT(f.glyph_count, 2);
    TEST_EXPECT(glyph_eq(fxy_find(&f, 'A'), glyph('A', 2, 10, 20, 7, 9, 0, 0, 8)));
    TEST_EXPECT_INT(f.glyphs[0].advance, 3);
    TEST_EXPECT_INT(fxy_page_count(&f), 2);
    int32_t h, asc;
    TEST_EXPECT(!fxy_metrics(&f, &h, &asc));
    TEST_EXPECT_INT(fxy_kerning(&f, 'A', 'V'), 0);
    TEST_EXPECT(fxy_find(&f, 'B') == NULL);
    TEST_PASS();
}

TEST_CASE(test_v2)
{
    Writer b = writer_make(TEST_ARENA, 128);
    write_str(&b, "BIFo");
    write_i32(&b, FXY_VERSION_2);
    // page 1: one kerning pair, two glyphs
    write_u16(&b, 1);
    write_i32(&b, 17);
    write_i32(&b, 14);
    write_i32(&b, 1);
    write_u16(&b, 'A');
    write_u16(&b, 'V');
    write_i32(&b, -2);
    write_i32(&b, 2);
    static const uint16_t sp[5] = {' ', 2, 2, 0, 0};
    put_u16s(&b, sp, 5);
    write_i32(&b, FXY_EMPTY_GLYPH_OFFSET);
    write_i32(&b, FXY_EMPTY_GLYPH_OFFSET);
    write_i32(&b, 4);
    static const uint16_t ga[5] = {'A', 89, 30, 9, 9};
    put_u16s(&b, ga, 5);
    write_i32(&b, 0);
    write_i32(&b, 5);
    write_i32(&b, 8);
    // page 2: no kerning, one glyph
    write_u16(&b, 2);
    write_i32(&b, 17);
    write_i32(&b, 14);
    write_i32(&b, 0);
    write_i32(&b, 1);
    static const uint16_t tm[5] = {0x2122, 97, 17, 9, 5};
    put_u16s(&b, tm, 5);
    write_i32(&b, 0);
    write_i32(&b, 5);
    write_i32(&b, 10);

    Fxy_Font f;
    TEST_EXPECT_ERR(fxy_load(TEST_ARENA, b.buf, b.len, &f), ARMA_OK);
    TEST_EXPECT_INT(f.version, FXY_V2);
    TEST_EXPECT_UINT(f.page_count, 2);
    Fxy_Page p = f.pages[1];
    TEST_EXPECT(p.page == 2 && p.height == 17 && p.ascent == 14 && p.first_glyph == 2 && p.glyph_count == 1 &&
                p.first_kerning == 1 && p.kerning_count == 0);
    int32_t h, asc;
    TEST_EXPECT(fxy_metrics(&f, &h, &asc));
    TEST_EXPECT(h == 17 && asc == 14);
    TEST_EXPECT(glyph_eq(fxy_find(&f, 0x2122), glyph(0x2122, 2, 97, 17, 9, 5, 0, 5, 10)));
    TEST_EXPECT_INT(f.glyphs[0].x_offset, FXY_EMPTY_GLYPH_OFFSET);
    TEST_EXPECT_INT(fxy_kerning(&f, 'A', 'V'), -2);
    TEST_EXPECT_INT(fxy_kerning(&f, 'V', 'A'), 0);

    // FontToTGA without characters writes only the header.
    Fxy_Font empty;
    TEST_EXPECT_ERR(fxy_load(TEST_ARENA, (const uint8_t*)"BIFo\x02\x01\x00\x00", 8, &empty), ARMA_OK);
    TEST_EXPECT_UINT(empty.page_count, 0);
    TEST_PASS();
}

TEST_CASE(test_ofp)
{
    Writer b = writer_make(TEST_ARENA, 64);
    static const uint16_t v[18] = {0, 1, 0, 0, 1, 1, 0x21, 1, 108, 0, 17, 23, 0xC8 - 0x20, 2, 5, 6, 7, 8};
    put_u16s(&b, v, 18);
    Fxy_Font f;
    TEST_EXPECT_ERR(fxy_load(TEST_ARENA, b.buf, b.len, &f), ARMA_OK);
    TEST_EXPECT_INT(f.version, FXY_OFP);
    TEST_EXPECT(glyph_eq(fxy_find(&f, 'A'), glyph('A', 1, 108, 0, 17, 23, 0, 0, 17)));
    // Codes are code-page bytes: 0xC8 is a C with caron in cp1250.
    TEST_EXPECT(fxy_find(&f, 0xC8) != NULL);
    TEST_PASS();
}

#define CHECK_LOAD(lit, want) \
    do { \
        Fxy_Font test__f; \
        TEST_EXPECT_ERR(fxy_load(TEST_ARENA, (const uint8_t*)(lit), sizeof(lit) - 1, &test__f), want); \
    } while (0)

TEST_CASE(test_errors)
{
    CHECK_LOAD("", ARMA_ERR_BAD_MAGIC);
    CHECK_LOAD("0DHT\x02\x01\x00\x00\x00\x00\x00\x00", ARMA_ERR_BAD_MAGIC); // 12 bytes, but not a valid OFP font
    CHECK_LOAD("BIFo\x03\x01\x00\x00", ARMA_ERR_UNSUPPORTED_VERSION);
    CHECK_LOAD("BIFo\x02\x01", ARMA_ERR_UNEXPECTED_EOF);
    CHECK_LOAD("BIFo\x01\x01\x00\x00\x00\x00\x01\x00", ARMA_ERR_UNEXPECTED_EOF);                 // cut V1 cell
    CHECK_LOAD("BIFo\x02\x01\x00\x00\x01\x00\x10\x00\x00\x00\x0d\x00", ARMA_ERR_UNEXPECTED_EOF); // cut V2 page
    // A huge count fails before allocating.
    CHECK_LOAD("BIFo\x02\x01\x00\x00\x01\x00\x10\x00\x00\x00\x0d\x00\x00\x00\xff\xff\xff\xff", ARMA_ERR_INVALID_DATA);
    // OFP codes must increase.
    CHECK_LOAD("\x01\x00\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x01\x00\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00",
               ARMA_ERR_BAD_MAGIC);
    TEST_PASS();
}

TEST_CASE(test_texture_path)
{
    TEST_EXPECT_STR(string_view_s(fxy_texture_path(TEST_ARENA, SV("Fonts\\Purista\\Purista10.fxy"), 1)),
                    "Fonts\\Purista\\Purista10-01.paa");
    TEST_EXPECT_STR(string_view_s(fxy_texture_path(TEST_ARENA, SV("NOTO6.FXY"), 23)), "NOTO6-23.paa");
    TEST_EXPECT_STR(string_view_s(fxy_texture_path(TEST_ARENA, SV("Purista10"), 4)), "Purista10-04.paa");
    TEST_EXPECT_STR(string_view_s(fxy_texture_path(TEST_ARENA, SV("a.fxyz"), 1)), "a.fxyz-01.paa");
    TEST_EXPECT_STR(string_view_s(fxy_texture_path(TEST_ARENA, SV("fxy"), 100)), "fxy-100.paa");
    TEST_EXPECT_STR(string_view_s(fxy_texture_path(TEST_ARENA, SV("\xC5\xBE.fxy"), 2)), "\xC5\xBE-02.paa");
    TEST_PASS();
}

// ---- real data ----

typedef bool (*Load_Page)(int page, void* user, uint8_t** data, size_t* size);

/*
Every page the font uses exists, and every glyph rectangle lies inside its page, give or take the one pixel BI's
fonts often overshoot by.
*/
static bool check_pages(const Fxy_Font* f, String_View name, Load_Page load_page, void* user)
{
    int n = fxy_page_count(f);
    int* widths = ARENA_ARRAY(TEST_ARENA, int, n + 1);
    int* heights = ARENA_ARRAY(TEST_ARENA, int, n + 1);
    for (int page = 1; page <= n; page++)
    {
        uint8_t* data;
        size_t size;
        if (!load_page(page, user, &data, &size))
        {
            fprintf(stderr, "    " SV_FMT ": page %d missing\n", SV_ARG(name), page);
            return false;
        }
        Paa p;
        Arma_Error err = paa_load(TEST_ARENA, data, size, false, &p);
        if (err != ARMA_OK)
        {
            fprintf(stderr, "    " SV_FMT ": page %d: %s\n", SV_ARG(name), page, arma_error_name(err));
            return false;
        }
        widths[page] = paa_width(&p);
        heights[page] = paa_height(&p);
    }
    for (size_t i = 0; i < f->glyph_count; i++)
    {
        const Fxy_Glyph* g = &f->glyphs[i];
        if (g->page < 1)
        {
            fprintf(stderr, "    " SV_FMT ": glyph %x on page 0\n", SV_ARG(name), g->code);
            return false;
        }
        if (g->x + g->width > widths[g->page] + 1 || g->y + g->height > heights[g->page] + 1)
        {
            fprintf(stderr, "    " SV_FMT ": glyph %x (%d,%d %dx%d) outside page %d (%dx%d)\n", SV_ARG(name), g->code, g->x,
                    g->y, g->width, g->height, g->page, widths[g->page], heights[g->page]);
            return false;
        }
    }
    return true;
}

static bool file_page(int page, void* user, uint8_t** data, size_t* size)
{
    char* path = fxy_texture_path(TEST_ARENA, string_view_s((char*)user), page);
    return arma_read_file(TEST_ARENA, path, data, size) == ARMA_OK;
}

TEST_CASE(test_samples)
{
    char* dir;
    REQUIRE_DATA(dir, DATA_ROOT_ARMA3_SAMPLES, "Addons\\Test_Fonts\\Fonts\\Arial");
    int count = 0;
    Fs_Walker w;
    fs_walker_open(&w, dir);
    Fs_Entry e;
    while (fs_walker_next(&w, &e))
    {
        if (e.is_dir)
        {
            fs_walker_skip(&w);
            continue;
        }
        if (!sv_ends_with_fold(string_view_s((char*)e.name), SV(".fxy"))) continue;
        count++;
        Fxy_Font f;
        Arma_Error err = fxy_load_file(TEST_ARENA, e.path, &f);
        if (err != ARMA_OK)
        {
            TEST_EXPECTF(false, "%s: %s", e.name, arma_error_name(err));
            continue;
        }
        TEST_EXPECT_INT(f.version, FXY_V1);
        TEST_EXPECT_UINT(f.glyph_count, 464);
        TEST_EXPECT_INT(fxy_page_count(&f), 4);
        char* path = arena_strdup(TEST_ARENA, e.path);
        TEST_EXPECT(check_pages(&f, string_view_s((char*)e.name), file_page, path));
    }
    fs_walker_close(&w);
    TEST_EXPECT_INT(count, 30);

    Fxy_Font f;
    TEST_ASSERT(fxy_load_file(TEST_ARENA, fs_join(TEST_ARENA, dir, "Arial10.fxy"), &f) == ARMA_OK);
    TEST_EXPECT(glyph_eq(fxy_find(&f, 'A'), glyph('A', 1, 89, 21, 10, 14, 0, 0, 10)));
    TEST_EXPECT(glyph_eq(fxy_find(&f, 0x416), glyph(0x416, 3, 61, 61, 12, 14, 0, 0, 12))); // Zhe
    TEST_EXPECT(glyph_eq(&f.glyphs[0], glyph(' ', 1, 1, 1, 0, 0, 0, 0, 0)));
    TEST_PASS();
}

typedef struct Pbo_Pages
{
    Pbo* p;
    String_View path;
} Pbo_Pages;

static bool pbo_page(int page, void* user, uint8_t** data, size_t* size)
{
    Pbo_Pages* pp = (Pbo_Pages*)user;
    char* path = fxy_texture_path(TEST_ARENA, pp->path, page);
    return pbo_read_file(pp->p, string_view_s(path), TEST_ARENA, data, size) == ARMA_OK;
}

typedef struct Named_Font
{
    String_View name; // lowercase entry name
    Fxy_Font font;
} Named_Font;

// Loads every font of a PBO and checks its pages.
static bool check_pbo(Pbo* p, Named_Font** fonts, size_t* count)
{
    size_t cap = 0;
    *fonts = NULL;
    *count = 0;
    bool ok = true;
    for (size_t i = 0; i < p->entry_count; i++)
    {
        Pbo_Entry* e = &p->entries[i];
        if (!sv_ends_with_fold(e->name, SV(".fxy"))) continue;
        uint8_t* data;
        size_t size;
        if (pbo_read_entry(p, e, TEST_ARENA, &data, &size) != ARMA_OK)
        {
            ok = false;
            continue;
        }
        Named_Font* nf = ARRAY_PUSH(TEST_ARENA, *fonts, *count, cap);
        Arma_Error err = fxy_load(TEST_ARENA, data, size, &nf->font);
        if (err != ARMA_OK)
        {
            fprintf(stderr, "    " SV_FMT ": %s\n", SV_ARG(e->name), arma_error_name(err));
            ok = false;
            continue;
        }
        Pbo_Pages pp = {p, e->name};
        if (!check_pages(&nf->font, e->name, pbo_page, &pp)) ok = false;
        char* lower = arena_strndup(TEST_ARENA, e->name.buffer, e->name.length);
        for (size_t k = 0; k < e->name.length; k++) lower[k] = sv_lower_char(lower[k]);
        nf->name = string_view(lower, e->name.length);
    }
    return ok;
}

static Fxy_Font* font_named(Named_Font* fonts, size_t count, const char* name)
{
    for (size_t i = 0; i < count; i++)
    {
        if (sv_eq_c(fonts[i].name, name)) return &fonts[i].font;
    }
    return NULL;
}

TEST_CASE(test_arma3)
{
    char* path;
    REQUIRE_DATA(path, DATA_ROOT_ARMA3, "Addons\\uifonts_f_data.pbo");
    Pbo p;
    TEST_ASSERT(pbo_open(TEST_ARENA, path, &p) == ARMA_OK);
    Named_Font* fonts;
    size_t count;
    TEST_EXPECT(check_pbo(&p, &fonts, &count));
    TEST_EXPECT_UINT(count, 448);

    Fxy_Font* purista = font_named(fonts, count, "fonts\\purista\\purista10.fxy");
    TEST_ASSERT(purista != NULL);
    TEST_EXPECT_INT(purista->version, FXY_V1);
    TEST_EXPECT_UINT(purista->glyph_count, 464);
    TEST_EXPECT(glyph_eq(fxy_find(purista, 'A'), glyph('A', 1, 97, 37, 9, 15, 0, 0, 9)));
    Fxy_Glyph* zhe = fxy_find(purista, 0x416);
    TEST_EXPECT(zhe && zhe->page == 3 && zhe->width == 0);
    TEST_EXPECT(fxy_find(purista, 0x2122) == NULL);

    Fxy_Font* bold = font_named(fonts, count, "fonts\\purista-bold\\purista-bold10.fxy");
    TEST_ASSERT(bold != NULL);
    TEST_EXPECT_INT(bold->version, FXY_V2);
    int32_t h, asc;
    fxy_metrics(bold, &h, &asc);
    TEST_EXPECT(h == 17 && asc == 14);
    static const size_t want[4][3] = {{1, 501, 224}, {2, 81, 146}, {3, 0, 96}, {4, 60, 52}};
    TEST_EXPECT_UINT(bold->page_count, 4);
    for (size_t i = 0; i < bold->page_count && i < 4; i++)
    {
        Fxy_Page* pg = &bold->pages[i];
        TEST_EXPECTF(pg->page == want[i][0] && pg->kerning_count == want[i][1] && pg->glyph_count == want[i][2],
                     "page %zu: %d %zu %zu", i, pg->page, pg->kerning_count, pg->glyph_count);
    }
    TEST_EXPECT_INT(fxy_kerning(bold, ',', '1'), -1);
    TEST_EXPECT_INT(fxy_kerning(bold, 0x141, 'T'), -1);
    TEST_EXPECT_INT(fxy_kerning(bold, '1', ','), 0);
    TEST_EXPECT(glyph_eq(fxy_find(bold, 0x2122), glyph(0x2122, 4, 97, 17, 9, 5, 0, 5, 10)));

    Fxy_Font* noto = font_named(fonts, count, "fonts\\notosanscjk-light\\notosanscjk-light6.fxy");
    TEST_ASSERT(noto != NULL);
    TEST_EXPECT_UINT(noto->page_count, 23);
    TEST_EXPECT_UINT(noto->glyph_count, 15856);
    Fxy_Glyph* yi = fxy_find(noto, 0x4E00);
    TEST_EXPECT(yi && yi->page == 1 && yi->x == 140 && yi->y == 2);
    pbo_close(&p);
    TEST_PASS();
}

TEST_CASE(test_cwa)
{
    char* path;
    REQUIRE_DATA(path, DATA_ROOT_CWA, "DTA\\Fonts.pbo");
    Pbo p;
    TEST_ASSERT(pbo_open(TEST_ARENA, path, &p) == ARMA_OK);
    Named_Font* fonts;
    size_t count;
    TEST_EXPECT(check_pbo(&p, &fonts, &count));
    TEST_EXPECT_UINT(count, 21);
    for (size_t i = 0; i < count; i++)
    {
        TEST_EXPECTF(fonts[i].font.version == FXY_OFP && fonts[i].font.glyph_count == 224, SV_FMT ": %d, %zu glyphs",
                     SV_ARG(fonts[i].name), fonts[i].font.version, fonts[i].font.glyph_count);
    }
    Fxy_Font* courier = font_named(fonts, count, "couriernewb64.fxy");
    TEST_ASSERT(courier != NULL);
    TEST_EXPECT(glyph_eq(fxy_find(courier, 'A'), glyph('A', 1, 108, 0, 17, 23, 0, 0, 17)));
    TEST_EXPECT_INT(fxy_page_count(courier), 2);
    Fxy_Font* steel = font_named(fonts, count, "steelfishb128.fxy");
    TEST_ASSERT(steel != NULL);
    TEST_EXPECT_INT(fxy_page_count(steel), 4);
    pbo_close(&p);
    TEST_PASS();
}

// ---- writing ----

TEST_CASE(test_write)
{
    // A version 2 font built in code: glyphs out of page order, kerning on the first character's page.
    Fxy_Font f;
    memset(&f, 0, sizeof(f));
    f.arena = TEST_ARENA;
    f.version = FXY_V2;
    *ARRAY_PUSH(f.arena, f.glyphs, f.glyph_count, f.glyph_cap) = glyph('B', 2, 1, 2, 5, 9, 0, 0, 6);
    *ARRAY_PUSH(f.arena, f.glyphs, f.glyph_count, f.glyph_cap) = glyph('A', 1, 3, 4, 6, 9, 1, 0, 7);
    *ARRAY_PUSH(f.arena, f.glyphs, f.glyph_count, f.glyph_cap) =
        glyph(' ', 1, 0, 0, 0, 0, FXY_EMPTY_GLYPH_OFFSET, FXY_EMPTY_GLYPH_OFFSET, 3);
    Fxy_Kerning k1 = {'B', 'A', -1}, k2 = {'A', 'B', -2};
    *ARRAY_PUSH(f.arena, f.kerning, f.kerning_count, f.kerning_cap) = k1;
    *ARRAY_PUSH(f.arena, f.kerning, f.kerning_count, f.kerning_cap) = k2;
    TEST_EXPECT_ERR(fxy_rebuild_pages(&f, 12, 9), ARMA_OK);
    TEST_EXPECT_UINT(f.page_count, 2);
    uint8_t* data;
    size_t size;
    TEST_ASSERT(fxy_save(&f, TEST_ARENA, &data, &size) == ARMA_OK);
    Fxy_Font back;
    TEST_ASSERT(fxy_load(TEST_ARENA, data, size, &back) == ARMA_OK);
    TEST_EXPECT_UINT(back.page_count, 2);
    TEST_EXPECT(back.pages[0].glyph_count == 2 && back.pages[0].kerning_count == 1);
    TEST_EXPECT_INT(fxy_kerning(&back, 'A', 'B'), -2);
    TEST_EXPECT_INT(fxy_kerning(&back, 'B', 'A'), -1);
    int32_t h, asc;
    fxy_metrics(&back, &h, &asc);
    TEST_EXPECT(h == 12 && asc == 9);
    TEST_EXPECT(glyph_eq(fxy_find(&back, 'A'), glyph('A', 1, 3, 4, 6, 9, 1, 0, 7)));

    // The other layouts; an OFP code below 0x20 cannot be stored.
    static const Fxy_Version versions[2] = {FXY_V1, FXY_OFP};
    for (int vi = 0; vi < 2; vi++)
    {
        Fxy_Font g;
        memset(&g, 0, sizeof(g));
        g.arena = TEST_ARENA;
        g.version = versions[vi];
        *ARRAY_PUSH(g.arena, g.glyphs, g.glyph_count, g.glyph_cap) = glyph('A', 1, 3, 4, 6, 9, 0, 0, versions[vi] == FXY_OFP ? 6 : 7);
        *ARRAY_PUSH(g.arena, g.glyphs, g.glyph_count, g.glyph_cap) = glyph('C', 2, 0, 0, 2, 2, 0, 0, 2);
        TEST_EXPECT_ERR(fxy_save(&g, TEST_ARENA, &data, &size), ARMA_OK);
        Fxy_Font b;
        TEST_EXPECT_ERR(fxy_load(TEST_ARENA, data, size, &b), ARMA_OK);
        TEST_EXPECT_INT(b.version, versions[vi]);
        TEST_EXPECT(glyph_eq(&b.glyphs[0], g.glyphs[0]));
    }
    Fxy_Font bad;
    memset(&bad, 0, sizeof(bad));
    bad.arena = TEST_ARENA;
    *ARRAY_PUSH(bad.arena, bad.glyphs, bad.glyph_count, bad.glyph_cap) = glyph(5, 1, 0, 0, 0, 0, 0, 0, 0);
    TEST_EXPECT_ERR(fxy_save(&bad, TEST_ARENA, &data, &size), ARMA_ERR_INVALID_DATA);
    TEST_PASS();
}

// Every font of the games, loaded and saved, comes back byte for byte.
TEST_CASE(test_save_real)
{
    static const struct
    {
        Data_Root root;
        const char* archive;
    } cases[] = {{DATA_ROOT_ARMA3, "Addons\\uifonts_f_data.pbo"}, {DATA_ROOT_CWA, "DTA\\Fonts.pbo"}};
    int done = 0;
    for (size_t ci = 0; ci < 2; ci++)
    {
        char* path;
        if (!data_path(TEST_ARENA, cases[ci].root, cases[ci].archive, &path)) continue;
        Pbo p;
        if (pbo_open(TEST_ARENA, path, &p) != ARMA_OK)
        {
            TEST_EXPECTF(false, "cannot open %s", path);
            continue;
        }
        int n = 0;
        for (size_t i = 0; i < p.entry_count; i++)
        {
            Pbo_Entry* e = &p.entries[i];
            if (!sv_ends_with_fold(e->name, SV(".fxy"))) continue;
            uint8_t* data;
            size_t size;
            pbo_read_entry(&p, e, TEST_ARENA, &data, &size);
            Fxy_Font f;
            if (fxy_load(TEST_ARENA, data, size, &f) != ARMA_OK)
            {
                TEST_EXPECTF(false, SV_FMT ": load failed", SV_ARG(e->name));
                continue;
            }
            uint8_t* out;
            size_t out_size;
            fxy_save(&f, TEST_ARENA, &out, &out_size);
            TEST_EXPECTF(out_size == size && memcmp(out, data, size) == 0, SV_FMT ": saved font differs", SV_ARG(e->name));
            n++;
        }
        TEST_EXPECT(n > 0);
        pbo_close(&p);
        done++;
    }
    if (done == 0) TEST_SKIP("no game data");
    TEST_PASS();
}

TEST_SUITE(test_v1, test_v2, test_ofp, test_errors, test_texture_path, test_samples, test_arma3, test_cwa, test_write,
           test_save_real)
