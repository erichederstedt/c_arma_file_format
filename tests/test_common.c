#include "arma_test.h"

// xorshift32: the tests only need varied bytes, not good randomness.
static uint32_t rng_state = 0x9e3779b9u;
static uint32_t rng_next(void)
{
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return rng_state = x;
}

static int bytes_eq(const uint8_t* a, size_t a_len, const uint8_t* b, size_t b_len)
{
    return a_len == b_len && (a_len == 0 || memcmp(a, b, a_len) == 0);
}

TEST_CASE(test_reader_basics)
{
    uint8_t data[] = {0x01, 0x34, 0x12, 0x78, 0x56, 0x34, 0x12, 'h', 'i', 0, 0xFF};
    Reader r = reader_make(data, sizeof(data));
    TEST_EXPECT_UINT(read_u8(&r), 1);
    TEST_EXPECT_UINT(read_u16(&r), 0x1234);
    TEST_EXPECT_UINT(read_u32(&r), 0x12345678);
    TEST_EXPECT_STR(read_cstring(&r), "hi");
    TEST_EXPECT_UINT(reader_remaining(&r), 1);
    TEST_EXPECT_ERR(r.err, ARMA_OK);

    // Reading past the end records an error and returns zero, and later reads stay failed.
    TEST_EXPECT_UINT(read_u32(&r), 0);
    TEST_EXPECT_ERR(r.err, ARMA_ERR_UNEXPECTED_EOF);
    TEST_EXPECT_UINT(read_u8(&r), 0);
    TEST_EXPECT_UINT(r.pos, sizeof(data) - 1);
    TEST_PASS();
}

TEST_CASE(test_reader_unterminated_string)
{
    uint8_t data[] = {'a', 'b', 'c'};
    Reader r = reader_make(data, sizeof(data));
    TEST_EXPECT_STR(read_cstring(&r), "");
    TEST_EXPECT_ERR(r.err, ARMA_ERR_UNEXPECTED_EOF);
    TEST_PASS();
}

TEST_CASE(test_compact_int)
{
    struct { uint8_t bytes[4]; size_t len; uint32_t value; } cases[] = {
        {{0x7F}, 1, 127},
        {{0x80, 0x01}, 2, 128},
        {{0xA0, 0x03}, 2, 416},
        {{0xFF, 0xFF, 0x03}, 3, 0xFFFF},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++)
    {
        Reader r = reader_make(cases[i].bytes, cases[i].len);
        TEST_EXPECT_UINT(read_compact_int(&r), cases[i].value);
        TEST_EXPECT_ERR(r.err, ARMA_OK);
    }
    uint8_t too_long[] = {0x80, 0x80, 0x80, 0x80, 0x80, 0x80};
    Reader r = reader_make(too_long, sizeof(too_long));
    read_compact_int(&r);
    TEST_EXPECT_ERR(r.err, ARMA_ERR_INVALID_DATA);
    uint8_t cut[] = {0x80};
    r = reader_make(cut, sizeof(cut));
    read_compact_int(&r);
    TEST_EXPECT_ERR(r.err, ARMA_ERR_UNEXPECTED_EOF);
    TEST_PASS();
}

TEST_CASE(test_check_count)
{
    uint8_t huge[] = {0xFF, 0xFF, 0xFF, 0x7F, 1, 2, 3, 4};
    Reader r = reader_make(huge, sizeof(huge));
    TEST_EXPECT_UINT(read_count(&r, 4), 0);
    TEST_EXPECT_ERR(r.err, ARMA_ERR_INVALID_DATA);

    uint8_t two[] = {2, 0, 0, 0, 1, 0, 2, 0};
    r = reader_make(two, sizeof(two));
    size_t n;
    uint16_t* arr = READ_COUNTED_ARRAY(&r, uint16_t, TEST_ARENA, &n);
    TEST_ASSERT(n == 2 && arr);
    TEST_EXPECT_UINT(arr[1], 2);
    TEST_EXPECT_ERR(r.err, ARMA_OK);
    TEST_PASS();
}

TEST_CASE(test_lzss_hand_encoded)
{
    // "abc" as literals, then a match of 6 bytes at distance 3, then the checksum (882).
    uint8_t stream[] = {0x07, 'a', 'b', 'c', 3, 3, 0x72, 0x03, 0, 0};
    uint8_t* out;
    size_t consumed;
    TEST_EXPECT_ERR(lzss_decompress(TEST_ARENA, stream, sizeof(stream), 9, LZSS_CHECKSUM_UNSIGNED, &out, &consumed), ARMA_OK);
    TEST_ASSERT(out);
    TEST_EXPECT_SV(string_view((char*)out, 9), SV("abcabcabc"));
    TEST_EXPECT_UINT(consumed, sizeof(stream));

    // A match at the very start reads from the window, which begins filled with spaces.
    uint8_t spaces[] = {0x00, 18, 0, 0x60, 0, 0, 0};
    TEST_EXPECT_ERR(lzss_decompress(TEST_ARENA, spaces, sizeof(spaces), 3, LZSS_CHECKSUM_UNSIGNED, &out, &consumed), ARMA_OK);
    TEST_ASSERT(out);
    TEST_EXPECT_SV(string_view((char*)out, 3), SV("   "));
    TEST_PASS();
}

TEST_CASE(test_lzss_errors)
{
    uint8_t* out;
    size_t consumed;
    uint8_t bad_sum[] = {0x07, 'a', 'b', 'c', 3, 3, 0x73, 0x03, 0, 0};
    TEST_EXPECT_ERR(lzss_decompress(TEST_ARENA, bad_sum, sizeof(bad_sum), 9, LZSS_CHECKSUM_UNSIGNED, &out, &consumed),
                    ARMA_ERR_CHECKSUM_MISMATCH);

    uint8_t truncated[] = {0x07, 'a', 'b'};
    TEST_EXPECT_ERR(lzss_decompress(TEST_ARENA, truncated, sizeof(truncated), 9, LZSS_CHECKSUM_UNSIGNED, &out, &consumed),
                    ARMA_ERR_UNEXPECTED_EOF);

    // A match longer than the expected output is corrupt data.
    uint8_t overrun[] = {0x07, 'a', 'b', 'c', 3, 0x0F, 0, 0, 0, 0};
    TEST_EXPECT_ERR(lzss_decompress(TEST_ARENA, overrun, sizeof(overrun), 9, LZSS_CHECKSUM_UNSIGNED, &out, &consumed),
                    ARMA_ERR_DECOMPRESSION_FAILED);
    TEST_PASS();
}

TEST_CASE(test_lzss_round_trip)
{
    struct { const uint8_t* data; size_t len; } inputs[5];
    const char* hello = "hello hello hello hello world";
    inputs[0].data = (const uint8_t*)"";
    inputs[0].len = 0;
    inputs[1].data = (const uint8_t*)"x";
    inputs[1].len = 1;
    inputs[2].data = (const uint8_t*)hello;
    inputs[2].len = strlen(hello);

    uint8_t* random = ARENA_ARRAY(TEST_ARENA, uint8_t, 20000);
    for (size_t i = 0; i < 20000; i++) random[i] = (uint8_t)rng_next();
    inputs[3].data = random;
    inputs[3].len = 20000;

    uint8_t* repetitive = ARENA_ARRAY(TEST_ARENA, uint8_t, 50000);
    for (size_t i = 0; i < 50000; i++) repetitive[i] = (uint8_t)((i / 7) % 13 + 'a');
    inputs[4].data = repetitive;
    inputs[4].len = 50000;

    Lzss_Checksum sums[] = {LZSS_CHECKSUM_UNSIGNED, LZSS_CHECKSUM_SIGNED};
    for (int s = 0; s < 2; s++)
    {
        for (int i = 0; i < 5; i++)
        {
            uint8_t* packed;
            size_t packed_len;
            lzss_compress(TEST_ARENA, inputs[i].data, inputs[i].len, sums[s], &packed, &packed_len);
            uint8_t* out;
            size_t consumed;
            TEST_EXPECT_ERR(lzss_decompress(TEST_ARENA, packed, packed_len, inputs[i].len, sums[s], &out, &consumed), ARMA_OK);
            TEST_EXPECT_UINT(consumed, packed_len);
            TEST_EXPECTF(bytes_eq(out, inputs[i].len, inputs[i].data, inputs[i].len), "lzss round trip changed input %d", i);

            uint8_t* whole;
            size_t whole_len;
            TEST_EXPECT_ERR(lzss_decompress_unknown_size(TEST_ARENA, packed, packed_len, sums[s], &whole, &whole_len), ARMA_OK);
            TEST_EXPECTF(bytes_eq(whole, whole_len, inputs[i].data, inputs[i].len), "lzss unknown-size decode differs for %d", i);
        }
    }
    // Repetitive data must actually shrink.
    uint8_t* packed;
    size_t packed_len;
    lzss_compress(TEST_ARENA, repetitive, 50000, LZSS_CHECKSUM_UNSIGNED, &packed, &packed_len);
    TEST_EXPECTF(packed_len < 50000 / 4, "lzss did not compress repetitive data (%zu bytes)", packed_len);
    TEST_PASS();
}

TEST_CASE(test_lzo_hand_encoded)
{
    // 4 literals, then an M2 match of 8 bytes at distance 4, then the end marker.
    uint8_t stream[] = {21, 'a', 'b', 'c', 'd', 0xEC, 0x00, 0x11, 0, 0};
    uint8_t out[12];
    size_t consumed;
    TEST_EXPECT_ERR(lzo1x_decompress(stream, sizeof(stream), out, sizeof(out), &consumed), ARMA_OK);
    TEST_EXPECT_UINT(consumed, sizeof(stream));
    TEST_EXPECT_SV(string_view((char*)out, 12), SV("abcdabcdabcd"));

    // Output buffer too small.
    uint8_t small[6];
    TEST_EXPECT_ERR(lzo1x_decompress(stream, sizeof(stream), small, sizeof(small), &consumed), ARMA_ERR_DECOMPRESSION_FAILED);

    // Stream cut short.
    TEST_EXPECT_ERR(lzo1x_decompress(stream, 6, out, sizeof(out), &consumed), ARMA_ERR_UNEXPECTED_EOF);

    // Match pointing before the start of the output.
    uint8_t bad[] = {21, 'a', 'b', 'c', 'd', 0xFC, 0x10, 0x11, 0, 0};
    TEST_EXPECT_ERR(lzo1x_decompress(bad, sizeof(bad), out, sizeof(out), &consumed), ARMA_ERR_DECOMPRESSION_FAILED);
    TEST_PASS();
}

TEST_CASE(test_lzo_store_round_trip)
{
    size_t sizes[] = {0, 1, 2, 3, 4, 100, 238, 239, 240, 255 + 18, 256 + 18, 5000};
    for (size_t s = 0; s < sizeof(sizes) / sizeof(*sizes); s++)
    {
        size_t n = sizes[s];
        uint8_t* input = ARENA_ARRAY(TEST_ARENA, uint8_t, n + 1);
        for (size_t i = 0; i < n; i++) input[i] = (uint8_t)(i * 31);
        uint8_t* packed;
        size_t packed_len;
        lzo1x_store(TEST_ARENA, input, n, &packed, &packed_len);
        uint8_t* out = ARENA_ARRAY(TEST_ARENA, uint8_t, n + 1);
        size_t consumed = 0;
        Arma_Error err = lzo1x_decompress(packed, packed_len, out, n, &consumed);
        TEST_EXPECTF(err == ARMA_OK, "n=%zu: %s", n, arma_error_name(err));
        TEST_EXPECTF(consumed == packed_len, "n=%zu: consumed %zu of %zu", n, consumed, packed_len);
        TEST_EXPECTF(bytes_eq(out, n, input, n), "n=%zu: data differs", n);
    }
    TEST_PASS();
}

TEST_CASE(test_read_compressed_modes)
{
    size_t n = 3000;
    uint8_t* input = ARENA_ARRAY(TEST_ARENA, uint8_t, n);
    for (size_t i = 0; i < n; i++) input[i] = (uint8_t)(i % 10);

    // LZSS, >= 1024 bytes: compressed.
    uint8_t* packed;
    size_t packed_len;
    lzss_compress(TEST_ARENA, input, n, LZSS_CHECKSUM_UNSIGNED, &packed, &packed_len);
    Reader r = reader_make(packed, packed_len);
    uint8_t* out = read_compressed(&r, n, false, TEST_ARENA);
    TEST_EXPECT_ERR(r.err, ARMA_OK);
    TEST_EXPECT(out && bytes_eq(out, n, input, n));
    TEST_EXPECT(reader_at_end(&r));

    // LZO with the compression flag set to false: stored raw.
    uint8_t* raw = ARENA_ARRAY(TEST_ARENA, uint8_t, n + 1);
    raw[0] = 0;
    memcpy(raw + 1, input, n);
    r = reader_make(raw, n + 1);
    r.lzo = r.compression_flag = true;
    out = read_compressed(&r, n, false, TEST_ARENA);
    TEST_EXPECT_ERR(r.err, ARMA_OK);
    TEST_EXPECT(out && bytes_eq(out, n, input, n));

    // LZO with the flag set to true.
    uint8_t* stored;
    size_t stored_len;
    lzo1x_store(TEST_ARENA, input, n, &stored, &stored_len);
    uint8_t* flagged = ARENA_ARRAY(TEST_ARENA, uint8_t, stored_len + 1);
    flagged[0] = 1;
    memcpy(flagged + 1, stored, stored_len);
    r = reader_make(flagged, stored_len + 1);
    r.lzo = r.compression_flag = true;
    out = read_compressed(&r, n, false, TEST_ARENA);
    TEST_EXPECT_ERR(r.err, ARMA_OK);
    TEST_EXPECT(out && bytes_eq(out, n, input, n));
    TEST_EXPECT(reader_at_end(&r));
    TEST_PASS();
}

TEST_CASE(test_lzo_compress_round_trip)
{
    struct { uint8_t* data; size_t len; } inputs[16];
    int count = 0;
    size_t small_sizes[] = {0, 1, 3, 4, 20, 21, 25, 238, 239, 300};
    for (size_t s = 0; s < sizeof(small_sizes) / sizeof(*small_sizes); s++)
    {
        size_t n = small_sizes[s];
        uint8_t* b = ARENA_ARRAY(TEST_ARENA, uint8_t, n + 1);
        for (size_t i = 0; i < n; i++) b[i] = (uint8_t)(i % 5);
        inputs[count].data = b;
        inputs[count++].len = n;
    }
    uint8_t* random = ARENA_ARRAY(TEST_ARENA, uint8_t, 70000);
    for (size_t i = 0; i < 70000; i++) random[i] = (uint8_t)rng_next();
    inputs[count].data = random;
    inputs[count++].len = 70000;

    uint8_t* repetitive = ARENA_ARRAY(TEST_ARENA, uint8_t, 200000);
    for (size_t i = 0; i < 200000; i++) repetitive[i] = (uint8_t)((i / 7) % 13 + 'a');
    inputs[count].data = repetitive;
    inputs[count++].len = 200000;

    // Long matches at every distance class (M2, M3, M4) and long literal runs between them.
    uint8_t* mixed = ARENA_ARRAY(TEST_ARENA, uint8_t, 300000);
    for (size_t i = 0; i < 300000; i++)
    {
        mixed[i] = (i / 3000) % 2 == 0 ? (uint8_t)rng_next() : mixed[i < 60000 ? i - 3000 : i - 50000];
    }
    inputs[count].data = mixed;
    inputs[count++].len = 300000;

    uint8_t* zeros = ARENA_ARRAY(TEST_ARENA, uint8_t, 100000);
    inputs[count].data = zeros;
    inputs[count++].len = 100000;

    for (int k = 0; k < count; k++)
    {
        size_t n = inputs[k].len;
        uint8_t* packed;
        size_t packed_len;
        lzo1x_compress(TEST_ARENA, inputs[k].data, n, &packed, &packed_len);
        uint8_t* out = ARENA_ARRAY(TEST_ARENA, uint8_t, n + 1);
        size_t consumed = 0;
        Arma_Error err = lzo1x_decompress(packed, packed_len, out, n, &consumed);
        TEST_EXPECTF(err == ARMA_OK, "n=%zu: %s", n, arma_error_name(err));
        TEST_EXPECTF(consumed == packed_len, "n=%zu: consumed %zu of %zu", n, consumed, packed_len);
        TEST_EXPECTF(bytes_eq(out, n, inputs[k].data, n), "n=%zu: data differs", n);
    }
    uint8_t* packed;
    size_t packed_len;
    lzo1x_compress(TEST_ARENA, repetitive, 200000, &packed, &packed_len);
    TEST_EXPECTF(packed_len < 200000 / 10, "lzo did not compress repetitive data (%zu bytes)", packed_len);
    lzo1x_compress(TEST_ARENA, zeros, 100000, &packed, &packed_len);
    TEST_EXPECTF(packed_len < 1000, "lzo did not compress zeros (%zu bytes)", packed_len);
    TEST_PASS();
}

TEST_CASE(test_writer_round_trip)
{
    uint32_t* big = ARENA_ARRAY(TEST_ARENA, uint32_t, 2000);
    for (uint32_t i = 0; i < 2000; i++) big[i] = i / 10;
    for (int mode = 0; mode < 3; mode++)
    {
        Writer w = writer_make(TEST_ARENA, 0);
        w.lzo = mode > 0;
        w.compression_flag = mode == 2;
        write_u8(&w, 7);
        write_i16(&w, -2);
        write_u24(&w, 0x123456);
        write_f32(&w, 1.5f);
        write_cstring(&w, SV("abc"));
        write_fixed_string(&w, SV("toolong"), 4);
        write_compact_int(&w, 300);
        float v[3] = {1, 2, 3};
        write_vec3(&w, v);
        size_t at = w.len;
        write_u32(&w, 0);
        write_counted_compressed_array(&w, big, 2000, sizeof(uint32_t));
        write_counted_compressed_array(&w, big, 10, sizeof(uint32_t));
        writer_patch_u32(&w, at, 99);

        Reader r = reader_make(w.buf, w.len);
        r.lzo = w.lzo;
        r.compression_flag = w.compression_flag;
        TEST_EXPECT_UINT(read_u8(&r), 7);
        TEST_EXPECT_INT(read_i16(&r), -2);
        TEST_EXPECT_UINT(read_u24(&r), 0x123456);
        TEST_EXPECT_FLOAT(read_f32(&r), 1.5);
        TEST_EXPECT_STR(read_cstring(&r), "abc");
        TEST_EXPECT_STR(read_fixed_string(&r, 4), "tool");
        TEST_EXPECT_UINT(read_compact_int(&r), 300);
        float got[3];
        read_vec3(&r, got);
        TEST_EXPECT(got[0] == 1 && got[1] == 2 && got[2] == 3);
        TEST_EXPECT_UINT(read_u32(&r), 99);
        size_t na, nb;
        uint32_t* a = (uint32_t*)read_compressed_array(&r, sizeof(uint32_t), TEST_ARENA, &na);
        TEST_EXPECTF(na == 2000 && a && a[1999] == 199, "mode %d: big array", mode);
        uint32_t* b = (uint32_t*)read_compressed_array(&r, sizeof(uint32_t), TEST_ARENA, &nb);
        TEST_EXPECTF(nb == 10 && b, "mode %d: small array", mode);
        TEST_EXPECT_ERR(r.err, ARMA_OK);
        TEST_EXPECT(reader_at_end(&r));
    }
    TEST_PASS();
}

TEST_CASE(test_arena)
{
    Arena arena = {0};
    // Large allocations get their own block and grow in place.
    uint8_t* big = (uint8_t*)arena_alloc(&arena, 1 << 20);
    big[(1 << 20) - 1] = 7;
    big = (uint8_t*)arena_realloc(&arena, big, 1 << 20, 4 << 20);
    TEST_EXPECT_UINT(big[(1 << 20) - 1], 7);
    TEST_EXPECT_UINT(big[(4 << 20) - 1], 0);

    // Growable arrays keep their contents.
    int* items = NULL;
    size_t count = 0, cap = 0;
    for (int i = 0; i < 10000; i++) *ARRAY_PUSH(&arena, items, count, cap) = i;
    TEST_EXPECT_UINT(count, 10000);
    TEST_EXPECT_INT(items[9999], 9999);
    TEST_EXPECT_INT(items[1234], 1234);

    char* s = arena_printf(&arena, "%d-%s", 42, "x");
    TEST_EXPECT_STR(string_view_s(s), "42-x");
    arena_free(&arena);
    TEST_EXPECT(arena.first == NULL);
    TEST_PASS();
}

TEST_CASE(test_string_view)
{
    String_View s = SV("  Hello.PAA \t");
    String_View t = sv_trim_space(s);
    TEST_EXPECT_STR(t, "Hello.PAA");
    TEST_EXPECT(sv_ends_with_fold(t, SV(".paa")));
    TEST_EXPECT(!sv_ends_with(t, SV(".paa")));
    TEST_EXPECT(sv_starts_with_fold(t, SV("hello")));
    TEST_EXPECT_INT(sv_index_byte(t, '.'), 5);
    TEST_EXPECT_INT(sv_last_index_byte(t, 'l'), 3);
    TEST_EXPECT_INT(sv_index(t, SV("lo")), 3);
    TEST_EXPECT(sv_eq_fold(SV("ABC"), SV("abc")));
    TEST_EXPECT(sv_compare(SV("abc"), SV("abd")) < 0);
    TEST_EXPECT_STR(sv_slice(t, 1, 3), "el");
    TEST_PASS();
}

TEST_CASE(test_fs_paths)
{
    TEST_EXPECT_STR(fs_base(SV("a\\b\\c.txt")), "c.txt");
    TEST_EXPECT_STR(fs_stem(SV("a/b/c.txt")), "c");
    TEST_EXPECT_STR(fs_ext(SV("a/b.d/c")), "");
    TEST_EXPECT_STR(fs_ext(SV("c.tar.gz")), ".gz");
    TEST_EXPECT_STR(fs_dir(SV("a\\b\\c.txt")), "a\\b");

    char* dir = fs_join(TEST_ARENA, fs_temp_dir(TEST_ARENA), "arma_test_common");
    fs_remove_all(dir);
    TEST_ASSERT(fs_make_dir_all(fs_join(TEST_ARENA, dir, "x/y")));
    char* file = fs_join(TEST_ARENA, dir, "x/y/f.bin");
    TEST_ASSERT(fs_write_file(file, "abc", 3) == 0);
    uint8_t* data;
    size_t size;
    TEST_EXPECT_ERR(arma_read_file(TEST_ARENA, file, &data, &size), ARMA_OK);
    TEST_EXPECT_UINT(size, 3);

    Fs_Walker w;
    fs_walker_open(&w, dir);
    Fs_Entry e;
    int files = 0, dirs = 0;
    while (fs_walker_next(&w, &e))
    {
        if (e.is_dir) dirs++;
        else files++;
    }
    fs_walker_close(&w);
    TEST_EXPECT_INT(files, 1);
    TEST_EXPECT_INT(dirs, 2);

    TEST_EXPECT_ERR(arma_read_file(TEST_ARENA, fs_join(TEST_ARENA, dir, "missing"), &data, &size), ARMA_ERR_NOT_FOUND);
    fs_remove_all(dir);
    TEST_EXPECT(!fs_exists(dir));
    TEST_PASS();
}

// string_view.c once missed <limits.h>, and its fallback LLONG_MAX was -1: every parse gave -1.
TEST_CASE(test_string_view_integers)
{
    TEST_EXPECT_INT(string_view_to_long_long(SV("2"), 10), 2);
    TEST_EXPECT_INT(string_view_to_long_long(SV("-45"), 10), -45);
    TEST_EXPECT_INT(string_view_to_long_long(SV("0x1F"), 0), 31);
    TEST_EXPECT_INT(string_view_to_long_long(SV("9223372036854775807"), 10), 9223372036854775807LL);
    TEST_EXPECT(string_view_is_integer(SV("12"), 10) && !string_view_is_integer(SV("1a"), 10));
    TEST_PASS();
}

TEST_SUITE(test_reader_basics, test_reader_unterminated_string, test_compact_int, test_check_count, test_lzss_hand_encoded,
           test_lzss_errors, test_lzss_round_trip, test_lzo_hand_encoded, test_lzo_store_round_trip,
           test_read_compressed_modes, test_lzo_compress_round_trip, test_writer_round_trip, test_arena,
           test_string_view, test_string_view_integers, test_fs_paths)
