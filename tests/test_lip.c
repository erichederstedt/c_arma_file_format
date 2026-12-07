#include "arma_test.h"

#include <math.h>

static Arma_Error load_str(const char* s, Lip* l)
{
    return lip_load(TEST_ARENA, (const uint8_t*)s, strlen(s), l);
}

static bool saves_as(const Lip* l, const char* want)
{
    uint8_t* out;
    size_t size;
    if (lip_save(l, TEST_ARENA, &out, &size) != ARMA_OK) return false;
    return size == strlen(want) && memcmp(out, want, size) == 0;
}

TEST_CASE(test_parse)
{
    Lip l;
    TEST_ASSERT(load_str("frame = 0.040\n0.000, 0\n0.080, 2\n\n1.5, 7\n11.080, -1\n", &l) == ARMA_OK);
    TEST_EXPECT_STR(l.frame, "0.040");
    TEST_ASSERT(l.key_count == 4);
    TEST_EXPECT_INT(l.keys[2].time_ms, 1500);
    TEST_EXPECT_INT(l.keys[2].value, 7);
    TEST_EXPECT_FLOAT(lip_duration(&l), 11.08);
    TEST_EXPECT_INT(lip_value_at(&l, 0.05), 0);
    TEST_EXPECT_INT(lip_value_at(&l, 0.08), 2);
    TEST_EXPECT_INT(lip_value_at(&l, 2), 7);
    TEST_EXPECT_INT(lip_value_at(&l, 12), LIP_END);
    TEST_EXPECT(saves_as(&l, "frame = 0.040\n0.000, 0\n0.080, 2\n1.500, 7\n11.080, -1\n"));

    // No frame line, CRLF, extra spaces.
    TEST_EXPECT_ERR(load_str("0.000 ,0\r\n 0.120,  3 \r\n0.200, -1\r\n", &l), ARMA_OK);
    TEST_EXPECT_UINT(l.frame.length, 0);
    TEST_EXPECT(l.crlf);
    TEST_EXPECT(saves_as(&l, "0.000, 0\r\n0.120, 3\r\n0.200, -1\r\n"));

    static const char* const bad[] = {"0.000\n",      "x, 1\n",       "0.1234, 1\n", "1.000, 1\n0.500, 2\n",
                                      "0.000, -2\n", "frame 0.04\n", "-1.000, 0\n"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        TEST_EXPECTF(load_str(bad[i], &l) != ARMA_OK, "\"%s\" was accepted", bad[i]);
    TEST_PASS();
}

static void check_round_trip(const uint8_t* data, size_t size, const char* name, Arena* arena)
{
    Lip l;
    Arma_Error err = lip_load(arena, data, size, &l);
    if (!TEST_EXPECTF(err == ARMA_OK, "%s: %s", name, arma_error_name(err))) return;
    uint8_t* out;
    size_t out_size;
    TEST_EXPECTF(lip_save(&l, arena, &out, &out_size) == ARMA_OK && out_size == size && memcmp(out, data, size) == 0,
                 "%s: save differs", name);
    if (l.key_count > 0) TEST_EXPECTF(l.keys[l.key_count - 1].value == LIP_END, "%s: does not end with -1", name);
}

// Every .lip in CWA (loose and in PBOs) and Arma 3 (in PBOs) reads and saves byte for byte.
TEST_CASE(test_all_files)
{
    int count = 0, roots = 0;
    const Data_Root all[] = {DATA_ROOT_CWA, DATA_ROOT_ARMA3};
    for (int ri = 0; ri < 2; ri++)
    {
        char* dir;
        if (!data_root(TEST_ARENA, all[ri], &dir)) continue;
        roots++;
        Fs_Walker w;
        fs_walker_open(&w, dir);
        Fs_Entry fe;
        while (fs_walker_next(&w, &fe))
        {
            if (fe.is_dir) continue;
            String_View name = string_view_s((char*)fe.name);
            bool is_lip = sv_ends_with_fold(name, SV(".lip"));
            if (!is_lip && !sv_ends_with_fold(name, SV(".pbo"))) continue;
            Arena arena = {0};
            if (is_lip)
            {
                uint8_t* data;
                size_t size;
                if (TEST_EXPECTF(arma_read_file(&arena, fe.path, &data, &size) == ARMA_OK, "cannot read %s", fe.path))
                    check_round_trip(data, size, fe.path, &arena);
                count++;
                arena_free(&arena);
                continue;
            }
            Pbo p;
            if (pbo_open(&arena, fe.path, &p) == ARMA_OK)
            {
                for (size_t i = 0; i < p.entry_count; i++)
                {
                    Pbo_Entry* e = &p.entries[i];
                    if (!sv_ends_with_fold(e->name, SV(".lip"))) continue;
                    char* ename = arena_strndup(&arena, e->name.buffer, e->name.length);
                    uint8_t* data;
                    size_t size;
                    Arma_Error err = pbo_read_entry(&p, e, &arena, &data, &size);
                    if (!TEST_EXPECTF(err == ARMA_OK, "%s: %s", ename, arma_error_name(err))) continue;
                    check_round_trip(data, size, ename, &arena);
                    count++;
                }
                pbo_close(&p);
            }
            arena_free(&arena);
        }
        fs_walker_close(&w);
    }
    if (roots == 0) TEST_SKIP("neither CWA nor Arma3 data found");
    TEST_EXPECTF(count > 2000, "only %d lip files", count);
    TEST_PASS();
}

static void put_u16(uint8_t* p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t* p, uint32_t v)
{
    put_u16(p, (uint16_t)v);
    put_u16(p + 2, (uint16_t)(v >> 16));
}

// A mono 16-bit PCM WAV of `seconds`: bursts of tone with silences between them.
static uint8_t* make_wav(int rate, double seconds, size_t* size)
{
    const double pi = 3.14159265358979323846;
    size_t n = (size_t)((double)rate * seconds);
    *size = 44 + 2 * n;
    uint8_t* out = arena_alloc(TEST_ARENA, *size);
    memcpy(out, "RIFF", 4);
    put_u32(out + 4, (uint32_t)(36 + 2 * n));
    memcpy(out + 8, "WAVEfmt ", 8);
    put_u32(out + 16, 16);
    put_u16(out + 20, 1);
    put_u16(out + 22, 1);
    put_u32(out + 24, (uint32_t)rate);
    put_u32(out + 28, (uint32_t)(rate * 2));
    put_u16(out + 32, 2);
    put_u16(out + 34, 16);
    memcpy(out + 36, "data", 4);
    put_u32(out + 40, (uint32_t)(2 * n));
    for (size_t i = 0; i < n; i++)
    {
        double ts = (double)i / rate;
        double loud = 0.9 * fabs(sin(ts * 2.5 * pi)); // syllable-like envelope
        double s = loud * sin(ts * 2 * pi * 220);
        put_u16(out + 44 + 2 * i, (uint16_t)(int16_t)(s * 30000));
    }
    return out;
}

// WAVToLIP's output for a generated mono 16-bit WAV reads and saves byte for byte.
TEST_CASE(test_match_wavtolip)
{
    char* tool;
    REQUIRE_DATA(tool, DATA_ROOT_ARMA3_TOOLS, "Audio\\WAVToLIP.exe");
    char* base = fs_join(TEST_ARENA, fs_temp_dir(TEST_ARENA), "arma_c_lip_test");
    fs_remove_all(base);
    fs_make_dir_all(base);
    char* wav_path = fs_join(TEST_ARENA, base, "speech.wav");
    size_t wav_size;
    uint8_t* wav = make_wav(22050, 2.0, &wav_size);
    TEST_ASSERT(fs_write_file(wav_path, wav, wav_size) == 0);
    String_View tool_dir_sv = fs_dir(string_view_s(tool));
    char* tool_dir = arena_strndup(TEST_ARENA, tool_dir_sv.buffer, tool_dir_sv.length);
    const char* argv[] = {tool, wav_path};
    int exit_code;
    String_View output;
    unsigned long e = fs_run(TEST_ARENA, argv, 2, tool_dir, &exit_code, &output);
    TEST_ASSERTF(e == 0 && exit_code == 0, "WAVToLIP failed: %lu %d " SV_FMT, e, exit_code, SV_ARG(output));
    uint8_t* data;
    size_t size;
    TEST_ASSERTF(arma_read_file(TEST_ARENA, fs_join(TEST_ARENA, base, "speech.lip"), &data, &size) == ARMA_OK,
                 "no speech.lip");
    Lip l;
    TEST_ASSERT(lip_load(TEST_ARENA, data, size, &l) == ARMA_OK);
    TEST_EXPECT_STR(l.frame, "0.040");
    TEST_ASSERT(l.key_count > 3);
    TEST_EXPECT_INT(l.keys[0].time_ms, 0); // the value need not be 0, whatever the wiki says
    TEST_EXPECT_INT(l.keys[l.key_count - 1].value, LIP_END);
    TEST_EXPECT(fabs(lip_duration(&l) - 2.0) < 0.05);
    uint8_t* out;
    size_t out_size;
    TEST_ASSERT(lip_save(&l, TEST_ARENA, &out, &out_size) == ARMA_OK);
    TEST_EXPECTF(out_size == size && memcmp(out, data, size) == 0, "save differs from WAVToLIP's file");
    TEST_PASS();
}

TEST_SUITE(test_parse, test_all_files, test_match_wavtolip)
