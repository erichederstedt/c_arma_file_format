#include "arma_test.h"

static bool vec_eq(const float* a, const float* b, size_t n)
{
    return memcmp(a, b, n * sizeof(float)) == 0;
}

static Arma_Error load_str(const char* s, Rvmat* m)
{
    return rvmat_load(TEST_ARENA, (const uint8_t*)s, strlen(s), m);
}

TEST_CASE(test_synthetic)
{
    const char* src = "\n"
                      "ambient[] = {0.5, 0.5, 0.5, 1};\n"
                      "diffuse[] = {1, 1, 1, 1};\n"
                      "specularPower = 70;\n"
                      "PixelShaderID = \"Super\";\n"
                      "VertexShaderID = \"Super\";\n"
                      "renderFlags[] = {\"NoZWrite\"};\n"
                      "class Stage2 { texture = \"a\\b_co.paa\"; uvSource = \"tex\"; class uvTransform { aside[] = {2, 0, 0}; "
                      "up[] = {0, 3, 0}; dir[] = {0, 0, 0}; pos[] = {0.5, 0, 0}; }; };\n"
                      "class Stage1 { texture = \"a\\b_nohq.paa\"; texGen = 1; };\n"
                      "class TexGen1 { uvSource = \"tex1\"; };\n"
                      "class Other { x = 1; };\n";
    Rvmat m;
    TEST_EXPECT_ERR(load_str(src, &m), ARMA_OK);
    const float ambient[4] = {0.5f, 0.5f, 0.5f, 1};
    const float zero[4] = {0};
    TEST_EXPECT(vec_eq(m.ambient, ambient, 4));
    TEST_EXPECT(vec_eq(m.forced_diffuse, zero, 4)); // default
    TEST_EXPECT_FLOAT(m.specular_power, 70);
    TEST_EXPECT_STR(m.pixel_shader, "Super");
    TEST_EXPECT_UINT(m.render_flag_count, 1);
    TEST_ASSERT(m.stage_count == 2);
    TEST_ASSERT(m.tex_gen_count == 1);
    // Stages come back sorted by index.
    TEST_EXPECT_INT(m.stages[0].index, 1);
    TEST_EXPECT_INT(m.stages[0].tex_gen, 1);
    TEST_EXPECT_STR(rvmat_stage_uv_source(&m, &m.stages[0]), "tex1"); // from TexGen1
    TEST_EXPECT_STR(rvmat_stage_uv_source(&m, &m.stages[1]), "tex");
    TEST_EXPECT(!m.stages[0].has_transform);
    TEST_EXPECT(memcmp(&m.stages[0].uv_transform, &RVMAT_IDENTITY_UV, sizeof(Rvmat_Uv_Transform)) == 0);
    Rvmat_Stage* s2 = rvmat_stage(&m, 2);
    if (TEST_EXPECT(s2 != NULL))
    {
        const float up[3] = {0, 3, 0}, pos[3] = {0.5f, 0, 0};
        TEST_EXPECT_STR(s2->texture, "a\\b_co.paa");
        TEST_EXPECT_INT(s2->tex_gen, -1);
        TEST_EXPECT(s2->has_transform);
        TEST_EXPECT(vec_eq(s2->uv_transform.up, up, 3));
        TEST_EXPECT(vec_eq(s2->uv_transform.pos, pos, 3));
    }
    TEST_EXPECT(rvmat_stage(&m, 7) == NULL);
    TEST_EXPECT_STR(m.tex_gens[0].uv_source, "tex1");
    TEST_PASS();
}

TEST_CASE(test_samples_holoreticle)
{
    char* path;
    REQUIRE_DATA(path, DATA_ROOT_ARMA3_SAMPLES, "Addons\\Test_scope3D_01\\Data\\holoreticle.rvmat");
    Rvmat m;
    TEST_EXPECT_ERR(rvmat_load_file(TEST_ARENA, path, &m), ARMA_OK);
    TEST_EXPECT_STR(m.pixel_shader, "Collimator");
    TEST_EXPECT_STR(m.vertex_shader, "Basic");
    const float ambient[4] = {50, 50, 50, 1}, emissive[4] = {10, 10, 10, 0};
    TEST_EXPECT(vec_eq(m.ambient, ambient, 4));
    TEST_EXPECT(vec_eq(m.emissive, emissive, 4));
    TEST_EXPECT_FLOAT(m.specular_power, 8);
    TEST_ASSERT(m.render_flag_count == 3); // spelled "RenderFlags" in the file
    TEST_EXPECT_STR(m.render_flags[1], "AddBlend");
    TEST_ASSERT(m.stage_count == 1);
    TEST_EXPECT_INT(m.stages[0].index, 0);
    TEST_EXPECT_STR(m.stages[0].uv_source, "texCollimator");
    TEST_PASS();
}

TEST_CASE(test_arma3_binarised)
{
    uint8_t* data;
    size_t size;
    READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\data_f.pbo", "a3\\data_f\\default.rvmat", data, size);
    Rvmat m;
    TEST_EXPECT_ERR(rvmat_load(TEST_ARENA, data, size, &m), ARMA_OK);
    TEST_EXPECT_STR(m.pixel_shader, "Normal");
    TEST_EXPECT_STR(m.vertex_shader, "Basic");
    TEST_EXPECT_UINT(m.stage_count, 0);

    READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\data_f.pbo", "a3\\data_f\\default_super.rvmat", data, size);
    TEST_EXPECT_ERR(rvmat_load(TEST_ARENA, data, size, &m), ARMA_OK);
    TEST_EXPECT_INT(m.config.source, CFG_SOURCE_RAP);
    TEST_EXPECT_STR(m.pixel_shader, "Super");
    TEST_EXPECT_FLOAT(m.specular_power, 30);
    TEST_EXPECT_UINT(m.stage_count, 7);
    Rvmat_Stage* s = rvmat_stage(&m, 7);
    if (TEST_EXPECTF(s != NULL, "Stage7 missing"))
    {
        TEST_EXPECT_STR(s->texture, "a3\\data_f\\env_land_co.paa");
        TEST_EXPECT_STR(s->uv_source, "tex");
    }
    TEST_PASS();
}

TEST_CASE(test_write)
{
    const char* src = "ambient[] = {0.5, 0.5, 0.5, 1};\n"
                      "specularPower = 70;\n"
                      "class Stage1 { texture = \"a\\b_nohq.paa\"; texGen = 1; };\n"
                      "class TexGen1 { uvSource = \"tex1\"; };\n"
                      "class Other { x = 1; };\n";
    Rvmat m;
    TEST_ASSERT(load_str(src, &m) == ARMA_OK);
    Config original;
    TEST_ASSERT(cfg_parse(TEST_ARENA, string_view_s((char*)src), &original, NULL) == ARMA_OK);

    // Unchanged: the config is left exactly as it was.
    uint8_t* text;
    size_t text_size;
    TEST_EXPECT_ERR(rvmat_save(&m, RVMAT_SAVE_SAME, TEST_ARENA, &text, &text_size), ARMA_OK);
    Config same;
    TEST_ASSERT(cfg_parse(TEST_ARENA, string_view((char*)text, text_size), &same, NULL) == ARMA_OK);
    TEST_EXPECTF(cfg_equal_class(same.root, original.root, 0), "unchanged material was rewritten");

    // Changed fields, a new stage and a new flag.
    const float diffuse[4] = {0.2f, 0.3f, 0.4f, 1};
    memcpy(m.diffuse, diffuse, sizeof(diffuse));
    m.stages[0].texture = SV("x\\y_nohq.paa");
    Rvmat_Uv_Transform tg = {{4, 0, 0}, {0, 4, 0}, {0, 0, 0}, {0, 0, 0}};
    m.tex_gens[0].uv_transform = tg;
    m.tex_gens[0].has_transform = true;
    Rvmat_Stage* s = ARRAY_PUSH(TEST_ARENA, m.stages, m.stage_count, m.stage_cap);
    s->index = 2;
    s->texture = SV("x\\y_co.paa");
    s->uv_source = SV("tex");
    s->tex_gen = -1;
    Rvmat_Uv_Transform st = {{1, 0, 0}, {0, 2, 0}, {0, 0, 0}, {0, 0, 0}};
    s->uv_transform = st;
    s->has_transform = true;
    static String_View flags[1];
    flags[0] = SV("NoZWrite");
    m.render_flags = flags;
    m.render_flag_count = 1;
    const Rvmat_Save_Format formats[] = {RVMAT_SAVE_TEXT, RVMAT_SAVE_RAP, RVMAT_SAVE_RAP_OFP};
    for (int i = 0; i < 3; i++)
    {
        uint8_t* data;
        size_t size;
        if (!TEST_EXPECT_ERR(rvmat_save(&m, formats[i], TEST_ARENA, &data, &size), ARMA_OK)) continue;
        Rvmat back;
        if (!TEST_EXPECT_ERR(rvmat_load(TEST_ARENA, data, size, &back), ARMA_OK)) continue;
        const float ambient[4] = {0.5f, 0.5f, 0.5f, 1};
        const float up[3] = {0, 2, 0}, aside[3] = {4, 0, 0};
        TEST_EXPECT((back.config.source == CFG_SOURCE_TEXT) == (formats[i] == RVMAT_SAVE_TEXT));
        TEST_EXPECT(vec_eq(back.ambient, ambient, 4));
        TEST_EXPECT(vec_eq(back.diffuse, diffuse, 4));
        TEST_EXPECT_FLOAT(back.specular_power, 70);
        TEST_ASSERT(back.stage_count == 2);
        TEST_EXPECT_STR(back.stages[0].texture, "x\\y_nohq.paa");
        TEST_EXPECT_INT(back.stages[0].tex_gen, 1);
        TEST_EXPECT_STR(back.stages[1].name, "Stage2");
        TEST_EXPECT(vec_eq(back.stages[1].uv_transform.up, up, 3));
        TEST_EXPECT(vec_eq(back.tex_gens[0].uv_transform.aside, aside, 3));
        TEST_EXPECT_UINT(back.render_flag_count, 1);
        TEST_EXPECT(cfg_find_class(back.config.root, SV("Other")) != NULL);
    }

    // From scratch.
    Rvmat n;
    memset(&n, 0, sizeof(n));
    memcpy(n.ambient, (float[4]){1, 1, 1, 1}, sizeof(n.ambient));
    memcpy(n.diffuse, (float[4]){1, 1, 1, 1}, sizeof(n.diffuse));
    n.pixel_shader = SV("NormalMap");
    Rvmat_Stage* ns = ARRAY_PUSH(TEST_ARENA, n.stages, n.stage_count, n.stage_cap);
    ns->index = 1;
    ns->texture = SV("x\\z_nohq.paa");
    ns->uv_source = SV("tex");
    ns->tex_gen = -1;
    uint8_t* data;
    size_t size;
    TEST_ASSERT(rvmat_save(&n, RVMAT_SAVE_SAME, TEST_ARENA, &data, &size) == ARMA_OK);
    Rvmat back;
    TEST_EXPECT_ERR(rvmat_load(TEST_ARENA, data, size, &back), ARMA_OK);
    TEST_EXPECT_STR(back.pixel_shader, "NormalMap");
    TEST_ASSERT(back.stage_count == 1);
    TEST_EXPECT_STR(back.stages[0].texture, "x\\z_nohq.paa");
    TEST_EXPECTF(cfg_find_entry(back.config.root, SV("ambient")) == NULL, "a default colour was written");
    TEST_PASS();
}

TEST_SUITE(test_synthetic, test_samples_holoreticle, test_arma3_binarised, test_write)
