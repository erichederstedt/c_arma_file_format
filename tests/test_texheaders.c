#include "arma_test.h"

// Compared as written, so every field counts; the path only up to case.
static bool same_texture(const Texheaders_Texture* a, const Texheaders_Texture* b)
{
    if (!sv_eq_fold(a->path, b->path)) return false;
    Texheaders_Texture x = *a, y = *b;
    y.path = x.path;
    Texheaders one = {0, &x, 1}, two = {0, &y, 1};
    uint8_t *p, *q;
    size_t pn, qn;
    texheaders_save(&one, TEST_ARENA, &p, &pn);
    texheaders_save(&two, TEST_ARENA, &q, &qn);
    return pn == qn && memcmp(p, q, pn) == 0;
}

static void print_texture(const char* label, const Texheaders_Texture* t)
{
    printf("  %s avg %.9g %.9g %.9g %.9g a %u.%u.%u.%u b %u.%u.%u.%u flags %d%d%d%d fmt %d paa %d type %u mips %u/%zu size %u\n",
           label, t->average_color[0], t->average_color[1], t->average_color[2], t->average_color[3], t->color_a[0],
           t->color_a[1], t->color_a[2], t->color_a[3], t->color_b[0], t->color_b[1], t->color_b[2], t->color_b[3],
           t->has_max_color, t->alpha, t->transparent, t->alpha_non_opaque, (int)t->format, t->is_paa,
           t->texture_type, t->stored_mipmap_count, t->mipmap_count, t->file_size);
}

/*
Every texHeaders.bin in Arma 3: read, written back byte for byte, and every entry rebuilt from the PAA it
names (in its PBO) exactly as Binarize wrote it.
*/
TEST_CASE(test_arma3_all)
{
    char* dir;
    REQUIRE_DATA(dir, DATA_ROOT_ARMA3, "");
    int files = 0, shown = 0;
    size_t entries = 0, rebuilt = 0;
    Fs_Walker w;
    fs_walker_open(&w, dir);
    Fs_Entry fe;
    while (fs_walker_next(&w, &fe))
    {
        if (fe.is_dir || !sv_ends_with_fold(string_view_s((char*)fe.name), SV(".pbo"))) continue;
        Arena arena = {0};
        Pbo p;
        if (pbo_open(&arena, fe.path, &p) != ARMA_OK)
        {
            arena_free(&arena);
            continue;
        }
        uint8_t* data;
        size_t size;
        if (pbo_read_file(&p, SV("texHeaders.bin"), &arena, &data, &size) == ARMA_OK)
        {
            Texheaders th;
            Arma_Error err = texheaders_load(&arena, data, size, &th);
            if (TEST_EXPECTF(err == ARMA_OK, "%s: %s", fe.path, arma_error_name(err)))
            {
                files++;
                uint8_t* out;
                size_t out_size;
                texheaders_save(&th, &arena, &out, &out_size);
                TEST_EXPECTF(out_size == size && memcmp(out, data, size) == 0, "%s: rewrite differs", fe.name);
                for (size_t i = 0; i < th.texture_count; i++)
                {
                    Texheaders_Texture* tx = &th.textures[i];
                    entries++;
                    Pbo_Entry* e = pbo_find(&p, tx->path);
                    if (!TEST_EXPECTF(e != NULL, "%s: " SV_FMT " not in the PBO", fe.name, SV_ARG(tx->path))) continue;
                    uint8_t* raw;
                    size_t raw_size;
                    if (!TEST_EXPECT_ERR(pbo_read_entry(&p, e, &arena, &raw, &raw_size), ARMA_OK)) continue;
                    Paa img;
                    err = paa_load(&arena, raw, raw_size, !tx->is_paa, &img);
                    if (!TEST_EXPECTF(err == ARMA_OK, SV_FMT ": %s", SV_ARG(tx->path), arma_error_name(err))) continue;
                    Texheaders_Texture b;
                    if (!TEST_EXPECT_ERR(texheaders_texture_from_paa(&arena, &img, tx->path, raw_size, tx->is_paa, &b), ARMA_OK))
                        continue;
                    if (same_texture(&b, tx))
                    {
                        rebuilt++;
                    }
                    else if (shown < 5)
                    {
                        shown++;
                        printf("%s " SV_FMT "\n", fe.name, SV_ARG(tx->path));
                        print_texture("stored", tx);
                        print_texture("built ", &b);
                    }
                }
            }
        }
        pbo_close(&p);
        arena_free(&arena);
    }
    fs_walker_close(&w);
    TEST_EXPECT_INT(files, 219);
    TEST_EXPECTF(rebuilt == entries, "%zu of %zu entries rebuilt", rebuilt, entries);
    TEST_PASS();
}

TEST_CASE(test_texture_types)
{
    static const struct
    {
        const char* path;
        Texheaders_Texture_Type type;
    } cases[] = {
        {"a\\b_co.paa", TEXHEADERS_TYPE_COLOR},
        {"a\\b_CA.paa", TEXHEADERS_TYPE_COLOR},
        {"a\\rockets_ti_ca.paa", TEXHEADERS_TYPE_THERMAL},
        {"a\\ghillie_ti.paa", TEXHEADERS_TYPE_COLOR},
        {"a\\b_tinted_ca.paa", TEXHEADERS_TYPE_COLOR},
        {"a\\b_nohq.paa", TEXHEADERS_TYPE_NORMAL},
        {"a\\b_nofhq.paa", TEXHEADERS_TYPE_NORMAL},
        {"a\\b_nonq.paa", TEXHEADERS_TYPE_COLOR},
        {"a\\b_dtsmdi.paa", TEXHEADERS_TYPE_DETAIL_SPECULAR},
        {"a\\b_smdi.paa", TEXHEADERS_TYPE_SPECULAR},
        {"a\\b_as.paa", TEXHEADERS_TYPE_AMBIENT_SHADOW},
        {"a\\b_mc.paa", TEXHEADERS_TYPE_MACRO},
        {"a\\b_mco.paa", TEXHEADERS_TYPE_DETAIL},
        {"a\\b_mask.paa", TEXHEADERS_TYPE_MASK},
        {"a\\sky_almostclear_lco.paa", TEXHEADERS_TYPE_COLOR_LINEAR},
        {"s_004_024_lco.paa", TEXHEADERS_TYPE_COLOR},
        {"a\\b_lca.paa", TEXHEADERS_TYPE_COLOR},
        {"a\\b.paa", TEXHEADERS_TYPE_COLOR},
        {"noextension_sky", TEXHEADERS_TYPE_COLOR_LINEAR},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        Texheaders_Texture_Type got = texheaders_texture_type_of(string_view_s((char*)cases[i].path));
        TEST_EXPECTF(got == cases[i].type, "%s: %d, want %d", cases[i].path, (int)got, (int)cases[i].type);
    }
    TEST_PASS();
}

static Arma_Error load_bytes(const char* s, size_t n, Texheaders* th)
{
    uint8_t* copy = arena_copy(TEST_ARENA, s, n);
    return texheaders_load(TEST_ARENA, copy, n, th);
}

TEST_CASE(test_errors)
{
    Texheaders th;
    TEST_EXPECT(load_bytes("0DHT", 4, &th) != ARMA_OK);
    TEST_EXPECT_ERR(load_bytes("0DHT\x02\x00\x00\x00\x00\x00\x00\x00", 12, &th), ARMA_ERR_UNSUPPORTED_VERSION);
    TEST_EXPECT_ERR(load_bytes("0DHT\x01\x00\x00\x00\x00\x00\x00\x00", 12, &th), ARMA_OK);
    TEST_EXPECT_UINT(th.texture_count, 0);
    TEST_EXPECT_ERR(load_bytes("0DHT\x01\x00\x00\x00\x00\x00\x00\x00x", 13, &th), ARMA_ERR_INVALID_DATA);
    TEST_PASS();
}

// Binarize -texheader on a folder of textures (taken from data_f.pbo) against texheaders_build_from_folder.
TEST_CASE(test_match_binarize)
{
    char *tool, *path;
    REQUIRE_DATA(tool, DATA_ROOT_ARMA3_TOOLS, "Binarize\\binarize_x64.exe");
    REQUIRE_DATA(path, DATA_ROOT_ARMA3, "Addons\\data_f.pbo");
    Pbo p;
    TEST_ASSERT(pbo_open(TEST_ARENA, path, &p) == ARMA_OK);
    char* base = fs_join(TEST_ARENA, fs_temp_dir(TEST_ARENA), "arma_c_texheaders_test");
    char* in_dir = fs_join(TEST_ARENA, base, "in");
    char* out_dir = fs_join(TEST_ARENA, base, "out");
    fs_remove_all(base);
    fs_make_dir_all(out_dir);
    static const char* const wanted[] = {
        "obloha.pac",
        "destruct\\destruct_wall_metal_dtsmdi.paa",
        "destruct\\destr_glass_plexi_half_nohq.paa",
        "env_interier_cargo_ca.paa",
        "detailmaps\\metalint01_512_dt.paa",
        "proxies\\muzzle_flash\\data\\muzzle_flash1_front.03.paa",
    };
    const size_t wanted_count = sizeof(wanted) / sizeof(wanted[0]);
    bool copied = true;
    for (size_t i = 0; i < wanted_count; i++)
    {
        uint8_t* data;
        size_t size;
        Arma_Error err = pbo_read_file(&p, string_view_s((char*)wanted[i]), TEST_ARENA, &data, &size);
        if (!TEST_EXPECTF(err == ARMA_OK, "%s: %s", wanted[i], arma_error_name(err)))
        {
            copied = false;
            break;
        }
        char* file = fs_join(TEST_ARENA, in_dir, wanted[i]);
        String_View d = fs_dir(string_view_s(file));
        fs_make_dir_all(arena_strndup(TEST_ARENA, d.buffer, d.length));
        if (!TEST_EXPECT(fs_write_file(file, data, size) == 0)) copied = false;
    }
    pbo_close(&p);
    TEST_ASSERT(copied);

    String_View tool_dir_sv = fs_dir(string_view_s(tool));
    char* tool_dir = arena_strndup(TEST_ARENA, tool_dir_sv.buffer, tool_dir_sv.length);
    const char* argv[] = {tool, "-silent", "-texheader", in_dir, out_dir};
    int exit_code;
    String_View output;
    unsigned long e = fs_run(TEST_ARENA, argv, 5, tool_dir, &exit_code, &output);
    TEST_ASSERTF(e == 0 && exit_code == 0, "Binarize failed: %lu %d " SV_FMT, e, exit_code, SV_ARG(output));

    Texheaders theirs, ours;
    TEST_ASSERT(texheaders_load_file(TEST_ARENA, fs_join(TEST_ARENA, out_dir, "texHeaders.bin"), &theirs) == ARMA_OK);
    TEST_ASSERT(texheaders_build_from_folder(TEST_ARENA, in_dir, &ours) == ARMA_OK);
    TEST_EXPECT_UINT(ours.texture_count, wanted_count);
    TEST_EXPECT_UINT(theirs.texture_count, ours.texture_count);
    for (size_t i = 0; i < theirs.texture_count; i++)
    {
        Texheaders_Texture* b = &theirs.textures[i];
        Texheaders_Texture* a = texheaders_find(&ours, b->path);
        if (!TEST_EXPECTF(a != NULL, SV_FMT " missing", SV_ARG(b->path))) continue;
        if (!TEST_EXPECTF(same_texture(a, b), SV_FMT " differs", SV_ARG(b->path)))
        {
            print_texture("ours  ", a);
            print_texture("theirs", b);
        }
    }
    TEST_PASS();
}

TEST_SUITE(test_arma3_all, test_texture_types, test_errors, test_match_binarize)
