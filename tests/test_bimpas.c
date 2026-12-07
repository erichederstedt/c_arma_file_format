#include "arma_test.h"

// The second example on the wiki page (a four-pass transition).
static const char WIKI_TRANSITION[] = "class Pass0\n{\n\tmaterial = \"LandText\\az.rvmat\";\n\ttexture = \"LandText\\az.paa\";\n"
                                      "\ttrAlpha = 1.000000;\n};\n\n"
                                      "class Pass1\n{\n\tmaterial = \"LandText\\ba.rvmat\";\n\ttexture = \"LandText\\ba.paa\";\n"
                                      "\tblAlpha = 1.000000;\n};\n\n"
                                      "class Pass2\n{\n\tmaterial = \"LandText\\_N.rvmat\";\n\ttexture = \"LandText\\_N.paa\";\n"
                                      "\tbrAlpha = 1.000000;\n};\n\n"
                                      "class Pass3\n{\n\tmaterial = \"LandText\\Dl.rvmat\";\n\ttexture = \"LandText\\Dl.paa\";\n"
                                      "\ttlAlpha = 1.000000;\n};\n";

// The first example: one pass with every corner set, integer alphas.
static const char WIKI_SINGLE[] = "class Pass0\n{\n\tmaterial = \"ca\\introofp\\ps.rvmat\";\n\ttexture = \"ca\\introofp\\ps.paa\";\n"
                                  "\ttlAlpha = 1;\n\ttrAlpha = 1;\n\tblAlpha = 1;\n\tbrAlpha = 1;\n};\n";

static bool corners_are(const float a[4], float tl, float tr, float bl, float br)
{
    return a[0] == tl && a[1] == tr && a[2] == bl && a[3] == br;
}

static Arma_Error load_str(const char* s, Bimpas* b)
{
    return bimpas_load(TEST_ARENA, (const uint8_t*)s, strlen(s), b);
}

TEST_CASE(test_wiki_examples)
{
    Bimpas b;
    TEST_ASSERT(load_str(WIKI_TRANSITION, &b) == ARMA_OK);
    TEST_ASSERT(b.pass_count == 4);
    TEST_EXPECT_STR(b.passes[1].material, "LandText\\ba.rvmat");
    TEST_EXPECT_STR(b.passes[1].texture, "LandText\\ba.paa");
    TEST_EXPECT(corners_are(b.passes[0].alpha, 0, 1, 0, 0));
    TEST_EXPECT(corners_are(b.passes[1].alpha, 0, 0, 1, 0));
    TEST_EXPECT(corners_are(b.passes[2].alpha, 0, 0, 0, 1));
    TEST_EXPECT(corners_are(b.passes[3].alpha, 1, 0, 0, 0));

    Bimpas single;
    TEST_ASSERT(load_str(WIKI_SINGLE, &single) == ARMA_OK);
    TEST_ASSERT(single.pass_count == 1);
    TEST_EXPECT(corners_are(single.passes[0].alpha, 1, 1, 1, 1));

    // Saved unchanged, the text keeps its entries (and the integer alphas stay integers).
    uint8_t* out;
    size_t size;
    TEST_ASSERT(bimpas_save(&single, BIMPAS_SAVE_SAME, TEST_ARENA, &out, &size) == ARMA_OK);
    Config again;
    TEST_ASSERT(cfg_load(TEST_ARENA, out, size, &again) == ARMA_OK);
    TEST_EXPECTF(cfg_equal_class(again.root, single.config.root, 0), "text save changed the config");
    TEST_PASS();
}

// Text -> raP (our writer) -> passes, and raP saved unchanged comes back byte for byte.
TEST_CASE(test_rap_round_trip)
{
    Bimpas b;
    TEST_ASSERT(load_str(WIKI_TRANSITION, &b) == ARMA_OK);
    uint8_t* rap;
    size_t rap_size;
    TEST_ASSERT(bimpas_save(&b, BIMPAS_SAVE_RAP, TEST_ARENA, &rap, &rap_size) == ARMA_OK);
    TEST_EXPECT(cfg_is_rap(rap, rap_size));
    Bimpas r;
    TEST_ASSERT(bimpas_load(TEST_ARENA, rap, rap_size, &r) == ARMA_OK);
    TEST_ASSERT(r.pass_count == 4);
    for (size_t i = 0; i < 4; i++)
    {
        TEST_EXPECT_INT(r.passes[i].index, b.passes[i].index);
        TEST_EXPECT(sv_eq(r.passes[i].material, b.passes[i].material));
        TEST_EXPECT(sv_eq(r.passes[i].texture, b.passes[i].texture));
        TEST_EXPECT(memcmp(r.passes[i].alpha, b.passes[i].alpha, sizeof(r.passes[i].alpha)) == 0);
    }
    uint8_t* again;
    size_t again_size;
    TEST_ASSERT(bimpas_save(&r, BIMPAS_SAVE_SAME, TEST_ARENA, &again, &again_size) == ARMA_OK);
    TEST_EXPECTF(again_size == rap_size && memcmp(again, rap, rap_size) == 0, "raP save differs");
    TEST_PASS();
}

// Passes out of order, edits, a new pass and a removed alpha.
TEST_CASE(test_edit)
{
    const char* src = "class Pass2 { material = \"b.rvmat\"; texture = \"b.paa\"; brAlpha = 0.5; };\n"
                      "class Pass0 { material = \"a.rvmat\"; texture = \"a.paa\"; tlAlpha = 1; };\n"
                      "class Other { x = 1; };\n";
    Bimpas b;
    TEST_ASSERT(load_str(src, &b) == ARMA_OK);
    TEST_ASSERT(b.pass_count == 2);
    TEST_EXPECT_INT(b.passes[0].index, 0);
    TEST_EXPECT_FLOAT(b.passes[1].alpha[BIMPAS_BOTTOM_RIGHT], 0.5f);
    TEST_EXPECT(bimpas_pass(&b, 1) == NULL);

    Bimpas_Pass* p2 = bimpas_pass(&b, 2);
    TEST_ASSERT(p2 != NULL);
    p2->texture = SV("c.paa");
    p2->alpha[BIMPAS_BOTTOM_RIGHT] = 0;
    p2->alpha[BIMPAS_TOP_RIGHT] = 0.25f;
    Bimpas_Pass* np = ARRAY_PUSH(TEST_ARENA, b.passes, b.pass_count, b.pass_cap);
    np->index = 5;
    np->material = SV("d.rvmat");
    np->texture = SV("d.paa");
    np->alpha[BIMPAS_BOTTOM_LEFT] = 1;

    uint8_t* out;
    size_t size;
    TEST_ASSERT(bimpas_save(&b, BIMPAS_SAVE_RAP, TEST_ARENA, &out, &size) == ARMA_OK);
    Bimpas r;
    TEST_ASSERT(bimpas_load(TEST_ARENA, out, size, &r) == ARMA_OK);
    TEST_ASSERT(r.pass_count == 3);
    TEST_EXPECT_STR(r.passes[1].texture, "c.paa");
    TEST_EXPECT(corners_are(r.passes[1].alpha, 0, 0.25f, 0, 0));
    TEST_EXPECT_STR(r.passes[2].name, "Pass5");
    TEST_EXPECT_STR(r.passes[2].material, "d.rvmat");
    TEST_EXPECT(corners_are(r.passes[2].alpha, 0, 0, 1, 0));
    TEST_EXPECTF(cfg_find_class(r.config.root, SV("Other")) != NULL, "unrelated class lost");

    // A file built from scratch.
    Bimpas n;
    memset(&n, 0, sizeof(n));
    Bimpas_Pass* p = ARRAY_PUSH(TEST_ARENA, n.passes, n.pass_count, n.pass_cap);
    p->material = SV("x.rvmat");
    p->texture = SV("x.paa");
    for (int k = 0; k < 4; k++) p->alpha[k] = 1;
    TEST_ASSERT(bimpas_save(&n, BIMPAS_SAVE_SAME, TEST_ARENA, &out, &size) == ARMA_OK);
    Bimpas back;
    TEST_EXPECT_ERR(bimpas_load(TEST_ARENA, out, size, &back), ARMA_OK);
    TEST_ASSERT(back.pass_count == 1);
    TEST_EXPECT(corners_are(back.passes[0].alpha, 1, 1, 1, 1));
    TEST_PASS();
}

TEST_SUITE(test_wiki_examples, test_rap_round_trip, test_edit)
