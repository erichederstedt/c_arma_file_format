#include "arma_test.h"

#include <math.h>

// ---- synthetic ----

static void put_name(Writer* w, const char* name, uint8_t junk)
{
    uint8_t n[RTM_NAME_SIZE];
    memset(n, junk, sizeof(n));
    size_t len = strlen(name);
    memcpy(n, name, len);
    n[len] = 0;
    write_bytes(w, n, sizeof(n));
}

static void put_f32s(Writer* w, const float* v, int n)
{
    for (int i = 0; i < n; i++) write_f32(w, v[i]);
}

static void put_str8(Writer* w, const char* s)
{
    write_u8(w, (uint8_t)strlen(s));
    write_str(w, s);
}

static bool matrix_eq(const Rtm_Matrix a, const Rtm_Matrix b)
{
    return memcmp(a, b, sizeof(Rtm_Matrix)) == 0;
}

TEST_CASE(test_plain)
{
    Writer b = writer_make(TEST_ARENA, 256);
    write_str(&b, "RTM_MDAT");
    write_u32(&b, 1);
    put_str8(&b, "WalkCycles");
    put_str8(&b, "2");
    write_u32(&b, 1);
    write_f32(&b, 0.5f);
    put_str8(&b, "StepSound");
    write_u8(&b, 0);
    write_str(&b, "RTM_0101");
    float step[3] = {0, 0, 1.5f};
    put_f32s(&b, step, 3);
    write_u32(&b, 2); // frames
    write_u32(&b, 2); // bones
    put_name(&b, "pelvis", 0);
    put_name(&b, "Spine", 0xCD);
    for (int f = 0; f < 2; f++)
    {
        write_f32(&b, (float)f);
        put_name(&b, "pelvis", 0xAB);
        float m0[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, (float)f, 2, 3};
        put_f32s(&b, m0, 12);
        put_name(&b, "Spine", 0);
        float m1[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        put_f32s(&b, m1, 12);
    }
    Rtm_Animation a;
    TEST_ASSERT(rtm_load(TEST_ARENA, b.buf, b.len, &a) == ARMA_OK);
    TEST_ASSERT(!a.is_bmtr);
    Rtm* r = &a.rtm;
    TEST_EXPECT(r->has_metadata);
    TEST_EXPECT_STR(r->metadata[0].key, "WalkCycles");
    TEST_EXPECT_STR(r->metadata[0].value, "2");
    TEST_EXPECT_FLOAT(r->keystones[0].time, 0.5f);
    TEST_EXPECT_STR(r->keystones[0].name, "StepSound");
    TEST_EXPECT_UINT(r->keystones[0].value.length, 0);
    TEST_EXPECT(memcmp(r->step, step, sizeof(step)) == 0);
    TEST_EXPECT_UINT(rtm_frame_count(&a), 2);
    TEST_EXPECT_UINT(rtm_bone_count(&a), 2);
    TEST_EXPECT_STR(rtm_bone_name(&a, 1), "Spine");
    TEST_EXPECT_INT(rtm_bone_index(&a, SV("SPINE")), 1);
    TEST_EXPECT_INT(rtm_bone_index(&a, SV("nope")), -1);
    TEST_EXPECT_INT(r->bones[1][31], 0xCD); // junk after the NUL is kept
    TEST_EXPECT_FLOAT(rtm_frame_time(&a, 1), 1);
    Rtm_Matrix m;
    rtm_bone_matrix(&a, 1, 0, m);
    const Rtm_Matrix want = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 2, 3}};
    TEST_EXPECT(matrix_eq(m, want));

    // Written back byte for byte.
    uint8_t* out;
    size_t size;
    TEST_EXPECT_ERR(rtm_write(&a, TEST_ARENA, &out, &size), ARMA_OK);
    TEST_EXPECT(size == b.len && memcmp(out, b.buf, size) == 0);

    // RTM_0100: only z of the step.
    Writer old = writer_make(TEST_ARENA, 32);
    write_str(&old, "RTM_0100");
    write_f32(&old, -2);
    write_u32(&old, 0);
    write_u32(&old, 0);
    Rtm_Animation a2;
    TEST_EXPECT_ERR(rtm_load(TEST_ARENA, old.buf, old.len, &a2), ARMA_OK);
    TEST_EXPECT_INT(a2.rtm.version, RTM_0100);
    float s[3];
    rtm_step(&a2, s);
    TEST_EXPECT(s[0] == 0 && s[1] == 0 && s[2] == -2);
    TEST_PASS();
}

static void bmtr_header(Writer* b, uint32_t version, uint32_t frames, uint32_t bones)
{
    write_str(b, "BMTR");
    write_u32(b, version);
    write_u8(b, 1);
    float step[3] = {0, 0, 4};
    put_f32s(b, step, 3);
    write_u32(b, frames);
    write_u32(b, 0);
    write_u32(b, bones);
    write_u32(b, bones);
    for (uint32_t i = 0; i < bones; i++)
    {
        char name[16];
        snprintf(name, sizeof(name), "bone%u", i);
        write_cstring(b, string_view_s(name));
    }
}

static void put_transform(Writer* b, int16_t x, int16_t y, int16_t z, int16_t w, uint16_t tx, uint16_t ty, uint16_t tz)
{
    write_i16(b, x);
    write_i16(b, y);
    write_i16(b, z);
    write_i16(b, w);
    write_u16(b, tx);
    write_u16(b, ty);
    write_u16(b, tz);
}

TEST_CASE(test_bmtr)
{
    // Version 5, raw arrays, one metadata value and a keystone.
    Writer b2 = writer_make(TEST_ARENA, 256);
    bmtr_header(&b2, 5, 2, 1);
    write_u32(&b2, 2);
    write_bytes(&b2, "\0" "0.5\0", 5); // WalkCycles unset, AnimLength "0.5"
    write_u32(&b2, 1);
    write_i32(&b2, 0);
    write_bytes(&b2, "StepSound\0", 10);
    write_f32(&b2, 0.25f);
    write_u8(&b2, 0);
    write_u32(&b2, 2);
    write_u8(&b2, 0);
    write_f32(&b2, 0);
    write_f32(&b2, 1);
    // frame 0: identity; frame 1: 90 degrees around y (quaternion y = w = sqrt(0.5)), translation (1, 2, 3)
    write_u32(&b2, 1);
    write_u8(&b2, 0);
    put_transform(&b2, 0, 0, 0, 16384, 0, 0, 0);
    write_u32(&b2, 1);
    write_u8(&b2, 0);
    put_transform(&b2, 0, 11585, 0, 11585, 0x3C00, 0x4000, 0x4200);

    Rtm_Animation a;
    TEST_ASSERT(rtm_load(TEST_ARENA, b2.buf, b2.len, &a) == ARMA_OK);
    TEST_ASSERT(a.is_bmtr);
    Rtm_Bmtr* bm = &a.bmtr;
    TEST_EXPECT_UINT(bm->version, 5);
    TEST_EXPECT(bm->flipped_xz);
    TEST_EXPECT_STR(rtm_bmtr_metadata(bm, RTM_META_WALK_CYCLES), "");
    TEST_EXPECT_STR(rtm_bmtr_metadata(bm, RTM_META_ANIM_LENGTH), "0.5");
    size_t kc;
    const Rtm_Keystone* ks = rtm_keystones(&a, &kc);
    TEST_EXPECT_UINT(kc, 1);
    TEST_EXPECT_STR(ks[0].name, "StepSound");
    TEST_EXPECT_STR(rtm_bone_name(&a, 0), "bone0");
    Rtm_Matrix m;
    rtm_bone_matrix(&a, 0, 0, m);
    TEST_EXPECT(rtm_matrix_distance(m, RTM_IDENTITY) == 0);
    // Flipped: x and z of the translation negate; a rotation around y stays the same.
    const Rtm_Matrix want = {{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}, {-1, 2, -3}};
    rtm_bone_matrix(&a, 1, 0, m);
    TEST_EXPECTF(rtm_matrix_distance(m, want) < 1e-4f, "distance %g", rtm_matrix_distance(m, want));

    uint8_t* out;
    size_t size;
    TEST_EXPECT_ERR(rtm_write(&a, TEST_ARENA, &out, &size), ARMA_OK);
    TEST_EXPECT(size == b2.len && memcmp(out, b2.buf, size) == 0);

    // Version 3: no metadata, arrays >= 1024 bytes are LZO; here everything is small and raw.
    Writer v3 = writer_make(TEST_ARENA, 128);
    bmtr_header(&v3, 3, 1, 2);
    write_u32(&v3, 1);
    write_f32(&v3, 0);
    write_u32(&v3, 2);
    for (int i = 0; i < 2; i++) put_transform(&v3, 0, 0, 0, 16384, 0, 0, 0);
    Rtm_Animation a3;
    TEST_EXPECT_ERR(rtm_load(TEST_ARENA, v3.buf, v3.len, &a3), ARMA_OK);
    TEST_EXPECT_UINT(rtm_bone_count(&a3), 2);
    TEST_EXPECT_UINT(rtm_frame_count(&a3), 1);
    TEST_PASS();
}

static Arma_Error load_bytes(const char* data, size_t size)
{
    Rtm_Animation a;
    return rtm_load(TEST_ARENA, (const uint8_t*)data, size, &a);
}

#define CHECK_LOAD(lit, want) TEST_EXPECT_ERR(load_bytes(lit, sizeof(lit) - 1), want)

TEST_CASE(test_errors)
{
    CHECK_LOAD("0DHT0000", ARMA_ERR_BAD_MAGIC);
    CHECK_LOAD("RTM", ARMA_ERR_BAD_MAGIC);
    CHECK_LOAD("RTM_MDAT", ARMA_ERR_UNEXPECTED_EOF);
    CHECK_LOAD("RTM_0101\x00\x00", ARMA_ERR_UNEXPECTED_EOF);
    CHECK_LOAD("BMTR\x06\x00\x00\x00", ARMA_ERR_UNSUPPORTED_VERSION);
    CHECK_LOAD("BMTR\x05\x00", ARMA_ERR_UNEXPECTED_EOF);

    // A huge frame count fails before allocating.
    Writer huge = writer_make(TEST_ARENA, 64);
    write_str(&huge, "RTM_0101");
    float zero[3] = {0, 0, 0};
    put_f32s(&huge, zero, 3);
    write_u32(&huge, 0xFFFFFFFF);
    write_u32(&huge, 1);
    TEST_EXPECT_ERR(load_bytes((const char*)huge.buf, huge.len), ARMA_ERR_INVALID_DATA);

    // Unknown compression flag.
    Writer bad = writer_make(TEST_ARENA, 64);
    bmtr_header(&bad, 5, 1, 1);
    write_u32(&bad, 0);
    write_u32(&bad, 0);
    write_u32(&bad, 1);
    write_u8(&bad, 1);
    write_f32(&bad, 0);
    TEST_EXPECT_ERR(load_bytes((const char*)bad.buf, bad.len), ARMA_ERR_INVALID_DATA);

    // Frame times and frame count disagree.
    Writer mismatch = writer_make(TEST_ARENA, 64);
    bmtr_header(&mismatch, 5, 2, 1);
    write_u32(&mismatch, 0);
    write_u32(&mismatch, 0);
    write_u32(&mismatch, 1);
    write_u8(&mismatch, 0);
    write_f32(&mismatch, 0);
    TEST_EXPECT_ERR(load_bytes((const char*)mismatch.buf, mismatch.len), ARMA_ERR_INVALID_DATA);
    TEST_PASS();
}

// ---- real data ----

static float quat_length(Rtm_Bmtr_Transform t)
{
    float q[4];
    rtm_bmtr_rotation(t, q);
    return sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
}

TEST_CASE(test_samples)
{
    char* dir;
    REQUIRE_DATA(dir, DATA_ROOT_ARMA3_SAMPLES, "");
    int count = 0;
    Fs_Walker w;
    fs_walker_open(&w, dir);
    Fs_Entry e;
    while (fs_walker_next(&w, &e))
    {
        if (e.is_dir || !sv_ends_with_fold(string_view_s((char*)e.name), SV(".rtm"))) continue;
        count++;
        Rtm_Animation a;
        Arma_Error err = rtm_load_file(TEST_ARENA, e.path, &a);
        if (err != ARMA_OK)
        {
            TEST_EXPECTF(false, "%s: %s", e.path, arma_error_name(err));
            continue;
        }
        TEST_EXPECT(!a.is_bmtr && a.rtm.version == RTM_0101);
        TEST_EXPECT(a.rtm.frame_count > 0);
        for (size_t f = 0; f < a.rtm.frame_count; f++)
        {
            for (size_t i = 0; i < a.rtm.bone_count; i++)
            {
                TEST_EXPECT(sv_eq(rtm_name_string(a.rtm.frames[f].transforms[i].bone), rtm_name_string(a.rtm.bones[i])));
            }
        }
        // Written back byte for byte.
        uint8_t* data;
        size_t size;
        READ_TEST_FILE(e.path, data, size);
        uint8_t* out;
        size_t out_size;
        TEST_EXPECT_ERR(rtm_write(&a, TEST_ARENA, &out, &out_size), ARMA_OK);
        TEST_EXPECTF(out_size == size && memcmp(out, data, size) == 0, "%s: written file differs", e.path);
    }
    fs_walker_close(&w);
    TEST_EXPECT_INT(count, 35);

    char* path = fs_join(TEST_ARENA, dir, "Addons\\Test_Anims\\AmovPercMstpSrasWrflDnon.rtm");
    Rtm_Animation a;
    TEST_ASSERT(rtm_load_file(TEST_ARENA, path, &a) == ARMA_OK);
    TEST_EXPECT_UINT(rtm_frame_count(&a), 3);
    TEST_EXPECT_UINT(rtm_bone_count(&a), 166);
    TEST_EXPECT_STR(rtm_bone_name(&a, 2), "RightArm");
    TEST_EXPECT_STR(rtm_bone_name(&a, 165), "EyeRight");
    Rtm_Matrix m;
    rtm_bone_matrix(&a, 0, 0, m);
    const Rtm_Matrix want = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0.7775459f, 1.3496791f, -0.6118551f}};
    TEST_EXPECT(rtm_matrix_distance(m, want) < 1e-4f);
    TEST_PASS();
}

TEST_CASE(test_arma3_bmtr)
{
    uint8_t* data;
    size_t size;
    {
        READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\air_f_beta.pbo", "a3\\air_f_beta\\Parachute_01\\Data\\Anim\\para_flight.rtm", data, size);
        Rtm_Animation a;
        TEST_ASSERT(rtm_load(TEST_ARENA, data, size, &a) == ARMA_OK);
        TEST_ASSERT(a.is_bmtr);
        Rtm_Bmtr* b = &a.bmtr;
        TEST_EXPECT_UINT(b->version, 5);
        TEST_EXPECT(b->flipped_xz && b->preload);
        TEST_EXPECT_UINT(b->bone_count, 8);
        TEST_EXPECT_STR(b->bones[1], "striska");
        TEST_EXPECT_INT(rtm_bone_index(&a, SV("STRISKA")), 1);
        TEST_EXPECT_UINT(b->frame_count, 2);
        TEST_EXPECT_FLOAT(b->frames[1].time, 0.1f);
        for (size_t f = 0; f < b->frame_count; f++)
        {
            for (size_t i = 0; i < b->frames[f].transform_count; i++)
            {
                Rtm_Bmtr_Transform t = b->frames[f].transforms[i];
                TEST_EXPECT(t.rotation[0] == 0 && t.rotation[1] == 0 && t.rotation[2] == 0 && t.rotation[3] == 16384);
                TEST_EXPECT(t.translation[0] == 0 && t.translation[1] == 0 && t.translation[2] == 0);
            }
        }
        uint8_t* out;
        size_t out_size;
        TEST_EXPECT_ERR(rtm_write(&a, TEST_ARENA, &out, &out_size), ARMA_OK);
        TEST_EXPECT(out_size == size && memcmp(out, data, size) == 0);
    }
    {
        READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\anims_f_data.pbo",
                      "a3\\anims_f\\data\\Anim\\sdr\\mov\\erc\\run\\low\\lnr\\AmovPercMrunSlowWlnrDb.rtm", data, size);
        Rtm_Animation a;
        TEST_ASSERT(rtm_load(TEST_ARENA, data, size, &a) == ARMA_OK);
        Rtm_Bmtr* b = &a.bmtr;
        TEST_EXPECT(b->step[0] == 0 && b->step[1] == 0 && b->step[2] == 4.207155f);
        TEST_EXPECT(!b->preload);
        TEST_EXPECT_UINT(b->bone_count, 103);
        TEST_EXPECT_STR(b->bones[2], "rightarm");
        TEST_EXPECT_STR(b->bones[102], "eyeright");
        TEST_EXPECT_UINT(b->keystone_count, 4);
        TEST_EXPECT_INT(b->keystones[0].kind, 0);
        TEST_EXPECT_STR(b->keystones[0].name, "StepSound");
        TEST_EXPECT_FLOAT(b->keystones[0].time, 0.212f);
        TEST_EXPECT_STR(b->keystones[0].value, "");
        TEST_EXPECT_FLOAT(b->keystones[3].time, 0.909f);
        TEST_EXPECT_UINT(b->frame_count, 34);
        TEST_EXPECT_FLOAT(b->frames[1].time, 1.0f / 33.0f);
        TEST_EXPECT_FLOAT(b->frames[33].time, 1);
        Rtm_Bmtr_Transform t = b->frames[0].transforms[0];
        TEST_EXPECT(t.rotation[0] == 6751 && t.rotation[1] == 10182 && t.rotation[2] == 9112 && t.rotation[3] == 6013);
        TEST_EXPECT_FLOAT(rtm_f16_to_f32(t.translation[0]), 0.5415039f);
        TEST_EXPECT_FLOAT(rtm_f16_to_f32(t.translation[1]), 0.26293945f);
        TEST_EXPECT_FLOAT(rtm_f16_to_f32(t.translation[2]), -1.1064453f);
        for (size_t f = 0; f < b->frame_count; f++)
        {
            for (size_t i = 0; i < b->frames[f].transform_count; i++)
            {
                TEST_EXPECT(fabsf(quat_length(b->frames[f].transforms[i]) - 1) < 2e-3f);
            }
        }
        uint8_t* out;
        size_t out_size;
        TEST_EXPECT_ERR(rtm_write(&a, TEST_ARENA, &out, &out_size), ARMA_OK);
        TEST_EXPECT(out_size == size && memcmp(out, data, size) == 0);
    }
    {
        READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\animals_f.pbo", "a3\\animals_f\\Fishes\\Data\\Anim\\catshark_swimcycle_long.rtm",
                      data, size);
        Rtm_Animation a;
        TEST_ASSERT(rtm_load(TEST_ARENA, data, size, &a) == ARMA_OK);
        TEST_ASSERT(!a.is_bmtr);
        Rtm* r = &a.rtm;
        TEST_EXPECT(r->step[1] == 0 && r->step[2] == -2);
        TEST_EXPECT_UINT(r->frame_count, 21);
        TEST_EXPECT_FLOAT(r->frames[20].time, 1);
        TEST_EXPECT_INT(rtm_bone_index(&a, SV("FISH_BODY")), 3);
        TEST_EXPECT(memcmp(r->bones[0], r->frames[0].transforms[0].bone, RTM_NAME_SIZE) != 0); // junk after the NUL differs
    }
    TEST_PASS();
}

/*
Binarize (Arma 3 Tools) turns a sample RTM into BMTR; both must give the same matrices, up to the
quantisation (f16 translations, quaternions in steps of 1/16384). The skeleton Binarize wants is written to
a model.cfg next to the copy, listing the sample's bones.
*/
TEST_CASE(test_match_binarize)
{
    char* tool;
    REQUIRE_DATA(tool, DATA_ROOT_ARMA3_TOOLS, "Binarize\\binarize_x64.exe");
    char* src_path;
    REQUIRE_DATA(src_path, DATA_ROOT_ARMA3_SAMPLES, "Addons\\Test_Anims\\AmovPercMstpSrasWrflDnon.rtm");
    uint8_t* data;
    size_t size;
    READ_TEST_FILE(src_path, data, size);
    Rtm_Animation src;
    TEST_ASSERT(rtm_load(TEST_ARENA, data, size, &src) == ARMA_OK);

    char* base = fs_join(TEST_ARENA, fs_temp_dir(TEST_ARENA), "arma_c_binarize_rtm_test");
    char* in_dir = fs_join(TEST_ARENA, base, "in");
    char* out_dir = fs_join(TEST_ARENA, base, "out");
    fs_make_dir_all(in_dir);
    fs_make_dir_all(out_dir);
    char* in_file = fs_join(TEST_ARENA, in_dir, "anim.rtm");
    char* out_file = fs_join(TEST_ARENA, out_dir, "anim.rtm");
    fs_remove_all(out_file);
    TEST_EXPECT(fs_write_file(in_file, data, size) == 0);
    Writer cfg = writer_make(TEST_ARENA, 4096);
    write_str(&cfg, "class CfgSkeletons { class OFP2_ManSkeleton { isDiscrete = 0; skeletonInherit = \"\"; skeletonBones[] = {");
    for (size_t i = 0; i < rtm_bone_count(&src); i++)
    {
        write_str(&cfg, i == 0 ? "\"" : ", \"");
        write_sv(&cfg, rtm_bone_name(&src, i));
        write_str(&cfg, "\", \"\"");
    }
    write_str(&cfg, "}; }; };\n");
    TEST_EXPECT(fs_write_file(fs_join(TEST_ARENA, in_dir, "model.cfg"), cfg.buf, cfg.len) == 0);

    String_View tool_dir_sv = fs_dir(string_view_s(tool));
    char* tool_dir = arena_strndup(TEST_ARENA, tool_dir_sv.buffer, tool_dir_sv.length);
    const char* argv[] = {tool, "-silent", "-always", in_dir, out_dir};
    int exit_code;
    String_View output;
    unsigned long e = fs_run(TEST_ARENA, argv, 5, tool_dir, &exit_code, &output);
    TEST_ASSERTF(e == 0 && exit_code == 0, "Binarize failed: %lu %d " SV_FMT, e, exit_code, SV_ARG(output));
    Rtm_Animation bin;
    TEST_ASSERT(rtm_load_file(TEST_ARENA, out_file, &bin) == ARMA_OK);
    TEST_ASSERT(bin.is_bmtr);
    Rtm_Bmtr* b = &bin.bmtr;
    TEST_EXPECT_UINT(b->version, 5);
    TEST_EXPECT(b->flipped_xz);
    TEST_EXPECT_UINT(rtm_frame_count(&bin), rtm_frame_count(&src));
    TEST_EXPECT_UINT(rtm_bone_count(&bin), rtm_bone_count(&src));
    float worst = 0;
    for (size_t i = 0; i < rtm_bone_count(&bin); i++)
    {
        int64_t s = rtm_bone_index(&src, rtm_bone_name(&bin, i));
        if (s < 0)
        {
            TEST_EXPECTF(false, "bone " SV_FMT " not in the source", SV_ARG(rtm_bone_name(&bin, i)));
            continue;
        }
        for (size_t f = 0; f < rtm_frame_count(&bin); f++)
        {
            TEST_EXPECT(rtm_frame_time(&bin, f) == rtm_frame_time(&src, f));
            Rtm_Matrix mb, ms;
            rtm_bone_matrix(&bin, f, i, mb);
            rtm_bone_matrix(&src, f, (size_t)s, ms);
            float d = rtm_matrix_distance(mb, ms);
            if (d > worst) worst = d;
        }
    }
    TEST_EXPECTF(worst < 0.005f, "largest difference %g", worst);

    // Our conversion against Binarize's: same header, names and keystones, translations exact, quaternions
    // within 3/16384 (Binarize's rounding of them is not reproduced exactly).
    Rtm_Bmtr ours;
    TEST_ASSERT(rtm_to_bmtr(&src.rtm, TEST_ARENA, &ours) == ARMA_OK);
    TEST_EXPECT(memcmp(ours.step, b->step, sizeof(ours.step)) == 0);
    TEST_EXPECT(ours.metadata_count == b->metadata_count && ours.preload == b->preload);
    TEST_EXPECT_UINT(ours.keystone_count, b->keystone_count);
    int rot_diff = 0, trans_diff = 0;
    for (size_t i = 0; i < b->bone_count; i++)
    {
        int64_t j = -1;
        for (size_t k = 0; k < ours.bone_count; k++)
        {
            if (sv_eq(ours.bones[k], b->bones[i])) j = (int64_t)k;
        }
        if (j < 0)
        {
            TEST_EXPECTF(false, "bone " SV_FMT " missing", SV_ARG(b->bones[i]));
            continue;
        }
        for (size_t f = 0; f < b->frame_count; f++)
        {
            Rtm_Bmtr_Transform x = ours.frames[f].transforms[j], y = b->frames[f].transforms[i];
            for (int c = 0; c < 4; c++)
            {
                int d = abs((int)x.rotation[c] - (int)y.rotation[c]);
                if (d > rot_diff) rot_diff = d;
            }
            for (int c = 0; c < 3; c++)
            {
                if (rtm_f16_to_f32(x.translation[c]) != rtm_f16_to_f32(y.translation[c])) trans_diff++; // as numbers: -0 == 0
            }
        }
    }
    TEST_EXPECTF(rot_diff <= 3 && trans_diff == 0, "quaternions differ by up to %d, %d translations differ", rot_diff, trans_diff);
    uint8_t* out;
    size_t out_size;
    TEST_EXPECT_ERR(rtm_write_bmtr(&ours, TEST_ARENA, &out, &out_size), ARMA_OK);
    Rtm_Animation back;
    TEST_EXPECT_ERR(rtm_load(TEST_ARENA, out, out_size, &back), ARMA_OK);
    TEST_EXPECT_UINT(rtm_frame_count(&back), rtm_frame_count(&bin));
    TEST_PASS();
}

TEST_SUITE(test_plain, test_bmtr, test_errors, test_samples, test_arma3_bmtr, test_match_binarize)
