#include "arma_test.h"

// ---- synthetic ----

static void header(Writer* b, uint32_t compression, uint16_t channels, uint16_t bits)
{
    write_str(b, "WSS0");
    write_u32(b, compression);
    uint16_t block = (uint16_t)(channels * bits / 8);
    write_u16(b, 1);
    write_u16(b, channels);
    write_u32(b, 22050);
    write_u32(b, 22050u * block);
    write_u16(b, block);
    write_u16(b, bits);
    write_u16(b, 0);
}

static bool samples_eq(const int16_t* got, size_t n, const int16_t* want, size_t want_n)
{
    if (n != want_n) return false;
    for (size_t i = 0; i < n; i++)
    {
        if (got[i] != want[i])
        {
            fprintf(stderr, "    sample %zu: %d, want %d\n", i, got[i], want[i]);
            return false;
        }
    }
    return true;
}

TEST_CASE(test_delta8)
{
    Writer b = writer_make(TEST_ARENA, 64);
    header(&b, 8, 2, 16);
    // left: +32768 (clamps to 32767, sum stays 32768), right: -1; then left -1 -> 32767, right 0x80 -> -1
    static const uint8_t body[6] = {127, 255, 255, 128, 129, 1};
    write_bytes(&b, body, 6);
    Wss w;
    TEST_EXPECT_ERR(wss_load(b.buf, b.len, &w), ARMA_OK);
    TEST_EXPECT_INT(w.compression, WSS_DELTA8);
    TEST_EXPECT_INT(w.format.channels, 2);
    TEST_EXPECT_UINT(wss_sample_count(&w), 6);
    int16_t* s;
    size_t n;
    TEST_EXPECT_ERR(wss_decode(&w, TEST_ARENA, &s, &n), ARMA_OK);
    static const int16_t want[6] = {32767, -1, 32767, -1, -1, 0};
    TEST_EXPECT(samples_eq(s, n, want, 6));
    TEST_EXPECT(wss_duration(&w) == 3.0 / 22050);
    TEST_PASS();
}

TEST_CASE(test_delta4)
{
    Writer b = writer_make(TEST_ARENA, 64);
    header(&b, 4, 1, 16);
    static const uint8_t body[3] = {0xE7, 0x08, 0x00};
    write_bytes(&b, body, 3);
    Wss w;
    TEST_ASSERT(wss_load(b.buf, b.len, &w) == ARMA_OK);
    int16_t* s;
    size_t n;
    TEST_EXPECT_ERR(wss_decode(&w, TEST_ARENA, &s, &n), ARMA_OK);
    static const int16_t want[6] = {8192, 8192, 0, 64, -8128, -16320};
    TEST_EXPECT(samples_eq(s, n, want, 6));
    TEST_PASS();
}

TEST_CASE(test_pcm)
{
    Writer b = writer_make(TEST_ARENA, 64);
    header(&b, 0, 1, 8);
    static const uint8_t body[3] = {0, 128, 255};
    write_bytes(&b, body, 3);
    Wss w;
    TEST_ASSERT(wss_load(b.buf, b.len, &w) == ARMA_OK);
    int16_t* s;
    size_t n;
    TEST_EXPECT_ERR(wss_decode(&w, TEST_ARENA, &s, &n), ARMA_OK);
    static const int16_t want[3] = {-32768, 0, 32512};
    TEST_EXPECT(samples_eq(s, n, want, 3));
    uint8_t* wav;
    size_t wav_size;
    TEST_EXPECT_ERR(wss_to_wav(&w, TEST_ARENA, &wav, &wav_size), ARMA_OK);
    TEST_EXPECT_UINT(wav_size, 46 + 3);
    TEST_EXPECT(memcmp(wav, "RIFF", 4) == 0);
    TEST_EXPECT(memcmp(wav + 46, body, 3) == 0);

    Writer b24 = writer_make(TEST_ARENA, 64);
    header(&b24, 0, 1, 24);
    static const uint8_t body24[6] = {0xAA, 0x34, 0x12, 0xFF, 0xFF, 0xFF};
    write_bytes(&b24, body24, 6);
    TEST_ASSERT(wss_load(b24.buf, b24.len, &w) == ARMA_OK);
    TEST_ASSERT(wss_decode(&w, TEST_ARENA, &s, &n) == ARMA_OK);
    static const int16_t want24[2] = {0x1234, -1};
    TEST_EXPECT(samples_eq(s, n, want24, 2));
    TEST_PASS();
}

#define CHECK_LOAD(lit, want) \
    do { \
        Wss test__w; \
        TEST_EXPECT_ERR(wss_load((const uint8_t*)(lit), sizeof(lit) - 1, &test__w), want); \
    } while (0)

TEST_CASE(test_errors)
{
    CHECK_LOAD("RIFF", ARMA_ERR_BAD_MAGIC);
    CHECK_LOAD("WSS0\x08\x00", ARMA_ERR_UNEXPECTED_EOF);
    CHECK_LOAD("WSS0\x05\x00\x00\x00\x01\x00\x01\x00\x22\x56\x00\x00\x44\xac\x00\x00\x02\x00\x10\x00\x00\x00",
               ARMA_ERR_INVALID_DATA);
    TEST_PASS();
}

// ---- real data, against WAVToWSS (Arma 3 Tools) ----

typedef struct Converter
{
    char* tool;
    char* dir;
    int n;
} Converter;

static bool converter(const char* name, Converter* c)
{
    memset(c, 0, sizeof(*c));
    if (!data_path(TEST_ARENA, DATA_ROOT_ARMA3_TOOLS, "Audio\\WAVToWSS.exe", &c->tool)) return false;
    c->dir = fs_join(TEST_ARENA, fs_join(TEST_ARENA, fs_temp_dir(TEST_ARENA), "arma_c_wavtowss_test"), name);
    fs_make_dir_all(c->dir);
    return true;
}

#define REQUIRE_CONVERTER(c, name) \
    do { \
        if (!converter((name), &(c))) TEST_SKIP("Arma3_Tools file Audio\\WAVToWSS.exe not found"); \
    } while (0)

// Runs WAVToWSS with `args` on `input` (written to a temp file with extension `in_ext`); returns the output or NULL.
static uint8_t* run(Converter* c, const uint8_t* input, size_t input_size, const char* in_ext, const char* out_ext,
                    const char* arg1, const char* arg2, size_t* out_size)
{
    c->n++;
    char name[64];
    snprintf(name, sizeof(name), "in%d.%s", c->n, in_ext);
    char* src = fs_join(TEST_ARENA, c->dir, name);
    snprintf(name, sizeof(name), "out%d.%s", c->n, out_ext);
    char* dst = fs_join(TEST_ARENA, c->dir, name);
    fs_remove_all(dst);
    if (fs_write_file(src, input, input_size) != 0) return NULL;
    const char* argv[5];
    int argc = 0;
    argv[argc++] = c->tool;
    if (arg1) argv[argc++] = arg1;
    if (arg2) argv[argc++] = arg2;
    argv[argc++] = src;
    argv[argc++] = dst;
    String_View tool_dir = fs_dir(string_view_s(c->tool));
    int exit_code;
    String_View output;
    unsigned long e = fs_run(TEST_ARENA, argv, argc, arena_strndup(TEST_ARENA, tool_dir.buffer, tool_dir.length), &exit_code, &output);
    if (e != 0 || exit_code != 0)
    {
        fprintf(stderr, "    WAVToWSS %s %s failed: %lu %d " SV_FMT "\n", arg1 ? arg1 : "", arg2 ? arg2 : "", e, exit_code,
                SV_ARG(output));
        return NULL;
    }
    uint8_t* out;
    if (arma_read_file(TEST_ARENA, dst, &out, out_size) != ARMA_OK)
    {
        fprintf(stderr, "    WAVToWSS %s wrote nothing\n", arg1 ? arg1 : "");
        return NULL;
    }
    return out;
}

static size_t first_difference(const uint8_t* a, size_t an, const uint8_t* b, size_t bn)
{
    size_t n = an < bn ? an : bn;
    for (size_t i = 0; i < n; i++)
    {
        if (a[i] != b[i]) return i;
    }
    return n;
}

static bool bytes_eq(const uint8_t* a, size_t an, const uint8_t* b, size_t bn)
{
    return an == bn && memcmp(a, b, an) == 0;
}

/*
`wss_to_wav` equals `WAVToWSS -convert` byte for byte, for each kind of file the games have: 8-bit deltapacks
(mono, stereo, OFP) and PCM of 8, 16 and 24 bits.
*/
TEST_CASE(test_match_wavtowss)
{
    Converter c;
    REQUIRE_CONVERTER(c, "decode");
    typedef struct Case
    {
        Data_Root root;
        const char* archive;
        const char* entry;
        Wss_Compression compression;
        uint16_t bits, channels;
    } Case;
    static const Case cases[] = {
        {DATA_ROOT_CWA, "DTA\\Sound.pbo", "Animals\\birdsing01.wss", WSS_DELTA8, 16, 1},
        {DATA_ROOT_ARMA3, "Addons\\3den.pbo", "a3\\3den\\Data\\Sound\\CfgSound\\notificationDefault.wss", WSS_DELTA8, 16, 2},
        {DATA_ROOT_ARMA3, "Addons\\animals_f_beta.pbo", "a3\\animals_f_beta\\Sheep\\Data\\sound\\danger.wss", WSS_NONE, 8, 1},
        {DATA_ROOT_ARMA3, "Expansion\\Addons\\dubbing_f_oldman.pbo",
         "a3\\dubbing_f_oldman\\Barks\\Civilain_MarketExit_Merchant_A_01_Vincent.wss", WSS_NONE, 16, 1},
        {DATA_ROOT_ARMA3, "Addons\\sounds_f.pbo", "a3\\sounds_f\\weapons\\Shells\\9mm\\asphalt_9mm_01.wss", WSS_NONE, 24, 1},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        const Case* k = &cases[i];
        char* path;
        if (!data_path(TEST_ARENA, k->root, k->archive, &path)) continue;
        uint8_t* data;
        size_t size;
        if (!test_read_from_pbo(k->root, k->archive, k->entry, &data, &size))
        {
            TEST_EXPECTF(false, "cannot read %s", k->entry);
            continue;
        }
        Wss w;
        if (wss_load(data, size, &w) != ARMA_OK)
        {
            TEST_EXPECTF(false, "%s: load failed", k->entry);
            continue;
        }
        TEST_EXPECT_INT(w.compression, k->compression);
        TEST_EXPECT(w.format.bits_per_sample == k->bits && w.format.channels == k->channels);
        uint8_t* mine;
        size_t mine_size;
        wss_to_wav(&w, TEST_ARENA, &mine, &mine_size);
        size_t theirs_size;
        uint8_t* theirs = run(&c, data, size, "wss", "wav", "-convert", NULL, &theirs_size);
        if (!theirs)
        {
            TEST_EXPECTF(false, "%s: WAVToWSS failed", k->entry);
            continue;
        }
        TEST_EXPECTF(bytes_eq(mine, mine_size, theirs, theirs_size), "%s: %zu bytes vs WAVToWSS %zu, first difference at %zu",
                     k->entry, mine_size, theirs_size, first_difference(mine, mine_size, theirs, theirs_size));
    }
    TEST_PASS();
}

/*
WAVToWSS encodes a game sound's PCM as 8- and 4-bit deltapacks (`-d8`, `-d4`, `-stereo`); decoding them
must equal its own `-convert`. No game file uses the 4-bit deltapack, so this is its real-data check.
*/
TEST_CASE(test_match_wavtowss_encoded)
{
    Converter c;
    REQUIRE_CONVERTER(c, "encoded");
    static const char* sources[][2] = {
        {"Expansion\\Addons\\dubbing_f_oldman.pbo", "a3\\dubbing_f_oldman\\Barks\\Civilain_MarketExit_Merchant_A_01_Vincent.wss"},
        {"Expansion\\Addons\\dubbing_f_oldman.pbo",
         "a3\\dubbing_f_oldman\\Barks\\OM_QRF_CSAT_report_Soldier_A_03_Chinese01_Processed.wss"},
    };
    for (size_t si = 0; si < 2; si++)
    {
        uint8_t* data;
        size_t size;
        READ_FROM_PBO(DATA_ROOT_ARMA3, sources[si][0], sources[si][1], data, size);
        Wss w;
        TEST_ASSERT(wss_load(data, size, &w) == ARMA_OK);
        uint8_t* wav;
        size_t wav_size;
        TEST_ASSERT(wss_to_wav(&w, TEST_ARENA, &wav, &wav_size) == ARMA_OK);
        static const char* modes[2] = {"-d8", "-d4"};
        for (int mi = 0; mi < 2; mi++)
        {
            size_t enc_size;
            uint8_t* encoded = run(&c, wav, wav_size, "wav", "wss", modes[mi], w.format.channels == 2 ? "-stereo" : NULL, &enc_size);
            if (!encoded)
            {
                TEST_EXPECTF(false, "%s %s: WAVToWSS failed", sources[si][1], modes[mi]);
                continue;
            }
            Wss e;
            if (wss_load(encoded, enc_size, &e) != ARMA_OK)
            {
                TEST_EXPECTF(false, "%s %s: cannot load", sources[si][1], modes[mi]);
                continue;
            }
            TEST_EXPECT_INT(e.compression, mi == 1 ? WSS_DELTA4 : WSS_DELTA8);
            TEST_EXPECT_INT(e.format.channels, w.format.channels);
            uint8_t* mine;
            size_t mine_size;
            wss_to_wav(&e, TEST_ARENA, &mine, &mine_size);
            size_t theirs_size;
            uint8_t* theirs = run(&c, encoded, enc_size, "wss", "wav", "-convert", NULL, &theirs_size);
            if (!theirs)
            {
                TEST_EXPECTF(false, "%s %s: WAVToWSS -convert failed", sources[si][1], modes[mi]);
                continue;
            }
            TEST_EXPECTF(bytes_eq(mine, mine_size, theirs, theirs_size), "%s %s: first difference at %zu", sources[si][1],
                         modes[mi], first_difference(mine, mine_size, theirs, theirs_size));
        }
    }
    TEST_PASS();
}

/*
Writing: our deltapacks of a game sound's PCM against WAVToWSS's (`-d8`, `-d4`), and PCM through
`wss_from_wav` / `wss_save` against WAVToWSS's plain conversion.
*/
TEST_CASE(test_encode_matches_wavtowss)
{
    Converter c;
    REQUIRE_CONVERTER(c, "encode");
    static const char* sources[][2] = {
        {"Expansion\\Addons\\dubbing_f_oldman.pbo", "a3\\dubbing_f_oldman\\Barks\\Civilain_MarketExit_Merchant_A_01_Vincent.wss"},
        {"Addons\\3den.pbo", "a3\\3den\\Data\\Sound\\CfgSound\\notificationDefault.wss"}, // stereo
    };
    for (size_t si = 0; si < 2; si++)
    {
        const char* name = sources[si][1];
        uint8_t* data;
        size_t size;
        READ_FROM_PBO(DATA_ROOT_ARMA3, sources[si][0], name, data, size);
        Wss w;
        TEST_ASSERT(wss_load(data, size, &w) == ARMA_OK);
        // A loaded sound saves back unchanged.
        uint8_t* again;
        size_t again_size;
        wss_save(&w, TEST_ARENA, &again, &again_size);
        TEST_EXPECTF(bytes_eq(again, again_size, data, size), "%s: save changed the sound", name);

        uint8_t* wav;
        size_t wav_size;
        TEST_ASSERT(wss_to_wav(&w, TEST_ARENA, &wav, &wav_size) == ARMA_OK);
        Wss pcm_w;
        TEST_ASSERT(wss_from_wav(wav, wav_size, &pcm_w) == ARMA_OK);
        int16_t* samples;
        size_t count;
        TEST_ASSERT(wss_decode(&pcm_w, TEST_ARENA, &samples, &count) == ARMA_OK);
        bool stereo = w.format.channels == 2;

        size_t plain_size;
        uint8_t* plain = run(&c, wav, wav_size, "wav", "wss", NULL, NULL, &plain_size);
        uint8_t* ours_plain;
        size_t ours_plain_size;
        wss_save(&pcm_w, TEST_ARENA, &ours_plain, &ours_plain_size);
        TEST_EXPECTF(plain && bytes_eq(ours_plain, ours_plain_size, plain, plain_size), "%s PCM: first difference at %zu", name,
                     plain ? first_difference(ours_plain, ours_plain_size, plain, plain_size) : 0);

        static const Wss_Compression modes[2] = {WSS_DELTA8, WSS_DELTA4};
        for (int mi = 0; mi < 2; mi++)
        {
            size_t theirs_size;
            uint8_t* theirs = run(&c, wav, wav_size, "wav", "wss", mi == 0 ? "-d8" : "-d4", stereo ? "-stereo" : NULL, &theirs_size);
            if (!theirs)
            {
                TEST_EXPECTF(false, "%s: WAVToWSS failed", name);
                continue;
            }
            Wss e;
            TEST_ASSERT(wss_encode(samples, count, w.format.channels, (int)w.format.sample_rate, modes[mi], TEST_ARENA, &e) == ARMA_OK);
            uint8_t* ours;
            size_t ours_size;
            wss_save(&e, TEST_ARENA, &ours, &ours_size);
            TEST_EXPECTF(bytes_eq(ours, ours_size, theirs, theirs_size), "%s mode %d: first difference at %zu of %zu/%zu", name,
                         modes[mi], first_difference(ours, ours_size, theirs, theirs_size), ours_size, theirs_size);
        }
    }
    Wss bad;
    TEST_EXPECT(wss_from_wav((const uint8_t*)"RIFF\x00\x00\x00\x00WAVEdata", 16, &bad) != ARMA_OK);
    TEST_PASS();
}

/*
Edge cases where the BI wiki's decoder differs from ours: byte 0x80 (the wiki decodes it as -2^(128*15/127))
and a running sum that leaves the i16 range (the wiki clamps the sum, we clamp only the output).
WAVToWSS -convert is BI's decoder: ours must equal it.
*/
TEST_CASE(test_delta8_edges_match_wavtowss)
{
    Converter c;
    REQUIRE_CONVERTER(c, "edges");
    Writer b = writer_make(TEST_ARENA, 64);
    header(&b, 8, 1, 16);
    static const uint8_t body[18] = {0x7F, 0x7F, 0x7F, 0x05, 0x80, 0x10, 0x80, 0x80, 0x81,
                                     0x81, 0x81, 0x81, 0x81, 0x7F, 0x00, 0x01, 0x80, 0x7F};
    write_bytes(&b, body, sizeof(body));
    Wss w;
    TEST_ASSERT(wss_load(b.buf, b.len, &w) == ARMA_OK);
    uint8_t* mine;
    size_t mine_size;
    wss_to_wav(&w, TEST_ARENA, &mine, &mine_size);
    size_t theirs_size;
    uint8_t* theirs = run(&c, b.buf, b.len, "wss", "wav", "-convert", NULL, &theirs_size);
    TEST_ASSERT(theirs != NULL);
    TEST_EXPECTF(bytes_eq(mine, mine_size, theirs, theirs_size), "%zu bytes vs WAVToWSS %zu, first difference at %zu", mine_size,
                 theirs_size, first_difference(mine, mine_size, theirs, theirs_size));
    TEST_PASS();
}

TEST_SUITE(test_delta8, test_delta4, test_pcm, test_errors, test_match_wavtowss, test_match_wavtowss_encoded,
           test_encode_matches_wavtowss, test_delta8_edges_match_wavtowss)
