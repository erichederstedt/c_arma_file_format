#include "arma_test.h"
#include "utils/sha1.h"

static int bytes_eq(const uint8_t* a, size_t a_len, const uint8_t* b, size_t b_len)
{
    return a_len == b_len && (a_len == 0 || memcmp(a, b, a_len) == 0);
}

typedef struct Test_File
{
    const char* name;
    const char* data;
    bool compress;
} Test_File;

static const Test_File FILES[] = {
    {"config.cpp", "class CfgPatches {};", false},
    {"data\\Texture.paa", "not really a texture, but repeated repeated repeated repeated repeated", true},
    {"empty.txt", "", false},
};
#define FILE_COUNT 3

static void put_entry(Writer* w, const char* name, uint32_t method, uint32_t original, uint32_t timestamp, uint32_t size)
{
    write_cstring(w, string_view_s((char*)name));
    write_u32(w, method);
    write_u32(w, original);
    write_u32(w, 0);
    write_u32(w, timestamp);
    write_u32(w, size);
}

// Builds a PBO the way BI's tools lay it out. `arma` adds the product entry and the trailing SHA1.
static void build_pbo(const Test_File* files, size_t count, bool arma, const Pbo_Property* props, size_t prop_count,
                      uint8_t** out, size_t* size)
{
    Writer w = writer_make(TEST_ARENA, 256);
    if (arma)
    {
        put_entry(&w, "", PBO_METHOD_PRODUCT, 0, 0, 0);
        for (size_t i = 0; i < prop_count; i++)
        {
            write_cstring(&w, props[i].key);
            write_cstring(&w, props[i].value);
        }
        write_u8(&w, 0);
    }
    uint8_t* payloads[8];
    size_t payload_sizes[8];
    for (size_t i = 0; i < count; i++)
    {
        payloads[i] = (uint8_t*)files[i].data;
        payload_sizes[i] = strlen(files[i].data);
        uint32_t method = PBO_METHOD_STORED, original = 0;
        if (files[i].compress)
        {
            lzss_compress(TEST_ARENA, (const uint8_t*)files[i].data, payload_sizes[i], LZSS_CHECKSUM_UNSIGNED, &payloads[i],
                          &payload_sizes[i]);
            method = PBO_METHOD_COMPRESSED;
            original = (uint32_t)strlen(files[i].data);
        }
        put_entry(&w, files[i].name, method, original, 1234567, (uint32_t)payload_sizes[i]);
    }
    put_entry(&w, "", 0, 0, 0, 0);
    for (size_t i = 0; i < count; i++) write_bytes(&w, payloads[i], payload_sizes[i]);
    if (arma)
    {
        uint8_t digest[20];
        sha1(w.buf, w.len, digest);
        write_u8(&w, 0);
        write_bytes(&w, digest, 20);
    }
    *out = w.buf;
    *size = w.len;
}

static String_View file_sv(const uint8_t* data, size_t size)
{
    return string_view((char*)(data ? data : (const uint8_t*)""), size);
}

TEST_CASE(test_sha1)
{
    uint8_t d[20];
    sha1("abc", 3, d);
    const uint8_t want[20] = {0xa9, 0x99, 0x3e, 0x36, 0x47, 0x06, 0x81, 0x6a, 0xba, 0x3e,
                              0x25, 0x71, 0x78, 0x50, 0xc2, 0x6c, 0x9c, 0xd0, 0xd8, 0x9d};
    TEST_EXPECT(memcmp(d, want, 20) == 0);
    // Two blocks, fed in odd pieces.
    const char* msg = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    const uint8_t want2[20] = {0x84, 0x98, 0x3e, 0x44, 0x1c, 0x3b, 0xd2, 0x6e, 0xba, 0xae,
                               0x4a, 0xa1, 0xf9, 0x51, 0x29, 0xe5, 0xe5, 0x46, 0x70, 0xf1};
    Sha1 s;
    sha1_init(&s);
    sha1_update(&s, msg, 7);
    sha1_update(&s, msg + 7, strlen(msg) - 7);
    sha1_final(&s, d);
    TEST_EXPECT(memcmp(d, want2, 20) == 0);
    TEST_PASS();
}

TEST_CASE(test_arma_style)
{
    Pbo_Property props[] = {{SV("prefix"), SV("x\\test_addon")}, {SV("product"), SV("test")}};
    uint8_t* data;
    size_t size;
    build_pbo(FILES, FILE_COUNT, true, props, 2, &data, &size);
    Pbo p;
    TEST_EXPECT_ERR(pbo_load(TEST_ARENA, data, size, &p), ARMA_OK);
    TEST_EXPECT_UINT(p.entry_count, 3);
    TEST_EXPECT_STR(pbo_prefix(&p), "x\\test_addon");
    TEST_EXPECT(p.has_hash);
    TEST_EXPECT(pbo_verify_hash(&p));
    TEST_EXPECT(!p.encrypted);

    // Lookup ignores case, slash direction, and the prefix.
    const char* paths[] = {"data\\texture.paa", "DATA/TEXTURE.PAA", "x\\test_addon\\data\\Texture.paa", "\\x\\test_addon\\data\\texture.paa"};
    for (int i = 0; i < 4; i++)
    {
        uint8_t* contents;
        size_t n;
        Arma_Error err = pbo_read_file(&p, string_view_s((char*)paths[i]), TEST_ARENA, &contents, &n);
        TEST_EXPECTF(err == ARMA_OK, "%s: %s", paths[i], arma_error_name(err));
        TEST_EXPECT_STR(file_sv(contents, n), FILES[1].data);
    }
    uint8_t* contents;
    size_t n;
    pbo_read_file(&p, SV("config.cpp"), TEST_ARENA, &contents, &n);
    TEST_EXPECT_STR(file_sv(contents, n), FILES[0].data);
    pbo_read_file(&p, SV("empty.txt"), TEST_ARENA, &contents, &n);
    TEST_EXPECT_UINT(n, 0);
    TEST_EXPECT_ERR(pbo_read_file(&p, SV("missing.sqf"), TEST_ARENA, &contents, &n), ARMA_ERR_NOT_FOUND);

    // Flipping a data byte breaks the hash but not parsing.
    uint8_t* tampered = (uint8_t*)arena_copy(TEST_ARENA, data, size);
    tampered[p.entries[0].data_offset] ^= 0xff;
    Pbo q;
    TEST_EXPECT_ERR(pbo_load(TEST_ARENA, tampered, size, &q), ARMA_OK);
    TEST_EXPECT(!pbo_verify_hash(&q));
    TEST_PASS();
}

TEST_CASE(test_ofp_style)
{
    uint8_t* data;
    size_t size;
    build_pbo(FILES, FILE_COUNT, false, NULL, 0, &data, &size);
    Pbo p;
    TEST_EXPECT_ERR(pbo_load(TEST_ARENA, data, size, &p), ARMA_OK);
    TEST_EXPECT_UINT(p.entry_count, 3);
    TEST_EXPECT_UINT(p.property_count, 0);
    TEST_EXPECT(!p.has_hash);
    TEST_EXPECT_UINT(p.data_end, size);
    uint8_t* contents;
    size_t n;
    pbo_read_file(&p, SV("data\\texture.paa"), TEST_ARENA, &contents, &n);
    TEST_EXPECT_STR(file_sv(contents, n), FILES[1].data);
    TEST_PASS();
}

TEST_CASE(test_truncated)
{
    uint8_t* data;
    size_t size;
    build_pbo(FILES, FILE_COUNT, false, NULL, 0, &data, &size);
    // Cut inside the header, then inside the data.
    size_t cuts[] = {10, size - 5};
    for (int i = 0; i < 2; i++)
    {
        Pbo p;
        Arma_Error err = pbo_load(TEST_ARENA, data, cuts[i], &p);
        TEST_EXPECTF(err == ARMA_ERR_UNEXPECTED_EOF, "cut at %zu: %s", cuts[i], arma_error_name(err));
    }
    Pbo p;
    TEST_EXPECT_ERR(pbo_load(TEST_ARENA, NULL, 0, &p), ARMA_ERR_UNEXPECTED_EOF);
    TEST_PASS();
}

TEST_CASE(test_ebo_like)
{
    Pbo_Property props[] = {{SV("prefix"), SV("x\\enc")}};
    uint8_t* header;
    size_t header_size;
    build_pbo(NULL, 0, true, props, 1, &header, &header_size);
    // Keep the product entry and properties, then append "ciphertext".
    size_t cut = 0;
    for (size_t i = 21; i + 1 < header_size; i++)
    {
        if (header[i] == 0 && header[i + 1] == 0)
        {
            cut = i + 2;
            break;
        }
    }
    uint8_t* data = ARENA_ARRAY(TEST_ARENA, uint8_t, cut + 500);
    memcpy(data, header, cut);
    for (int i = 0; i < 500; i++) data[cut + (size_t)i] = (uint8_t)(i * 97 + 13);

    Pbo p;
    TEST_EXPECT_ERR(pbo_load(TEST_ARENA, data, cut + 500, &p), ARMA_OK);
    TEST_EXPECT(p.encrypted);
    TEST_EXPECT_STR(pbo_prefix(&p), "x\\enc");
    TEST_EXPECT_UINT(p.entry_count, 0);

    // Ciphertext that starts with a 0 byte looks like an empty header; the size check still catches it.
    data[cut] = 0;
    Pbo q;
    TEST_EXPECT_ERR(pbo_load(TEST_ARENA, data, cut + 500, &q), ARMA_OK);
    TEST_EXPECT(q.encrypted);
    TEST_PASS();
}

TEST_CASE(test_real_arma3)
{
    char* path;
    REQUIRE_DATA(path, DATA_ROOT_ARMA3, "Addons\\3den_language.pbo");
    Pbo p;
    TEST_ASSERT(pbo_open(TEST_ARENA, path, &p) == ARMA_OK);
    TEST_EXPECT_STR(pbo_prefix(&p), "a3\\3den_language");
    String_View product;
    TEST_EXPECT(pbo_property(&p, "product", &product));
    TEST_EXPECT_STR(product, "Arma 3");
    TEST_EXPECT(pbo_verify_hash(&p));

    uint8_t* cfg;
    size_t n;
    TEST_EXPECT_ERR(pbo_read_file(&p, SV("a3\\3den_language\\config.bin"), TEST_ARENA, &cfg, &n), ARMA_OK);
    TEST_EXPECT(n >= 4 && memcmp(cfg, "\0raP", 4) == 0);
    TEST_EXPECT(pbo_find(&p, SV("stringtable.xml")) != NULL);
    pbo_close(&p);
    TEST_PASS();
}

TEST_CASE(test_real_cwa)
{
    char* path;
    REQUIRE_DATA(path, DATA_ROOT_CWA, "DTA\\scripts.pbo");
    Pbo p;
    TEST_ASSERT(pbo_open(TEST_ARENA, path, &p) == ARMA_OK);
    TEST_EXPECT_UINT(p.entry_count, 8);
    TEST_EXPECT(!p.has_hash);

    Pbo_Entry* e = pbo_find(&p, SV("onplayerrespawnotherunit.sqs"));
    TEST_ASSERT(e);
    TEST_EXPECT(pbo_is_compressed(e));
    uint8_t* contents;
    size_t n;
    TEST_EXPECT_ERR(pbo_read_entry(&p, e, TEST_ARENA, &contents, &n), ARMA_OK);
    TEST_EXPECT_UINT(n, 892);
    TEST_EXPECT_STR(file_sv(contents, 24), "_player = _this select 0");
    pbo_close(&p);
    TEST_PASS();
}

TEST_CASE(test_real_ebo)
{
    char* path;
    REQUIRE_DATA(path, DATA_ROOT_ARMA3, "vn\\addons\\sounds_f_vietnam_04_c.ebo");
    Pbo p;
    TEST_ASSERT(pbo_open(TEST_ARENA, path, &p) == ARMA_OK);
    TEST_EXPECT(p.encrypted);
    TEST_EXPECT_STR(pbo_prefix(&p), "vn\\sounds_f_vietnam_04_c");
    pbo_close(&p);
    TEST_PASS();
}

// OFP: Elite: properties, then a 0 byte and a u32 checksum instead of the SHA1. Saved back as it was.
TEST_CASE(test_elite_style)
{
    Pbo_Property props[] = {{SV("prefix"), SV("Addon\\Folder\\Name")}};
    uint8_t* data;
    size_t size;
    build_pbo(FILES, FILE_COUNT, true, props, 1, &data, &size);
    size -= 21;
    uint8_t* elite = ARENA_ARRAY(TEST_ARENA, uint8_t, size + 5);
    memcpy(elite, data, size);
    const uint8_t trailer[5] = {0, 0x78, 0x56, 0x34, 0x12};
    memcpy(elite + size, trailer, 5);
    Pbo p;
    TEST_ASSERT(pbo_load(TEST_ARENA, elite, size + 5, &p) == ARMA_OK);
    TEST_EXPECT(!p.encrypted);
    TEST_EXPECT(!p.has_hash);
    TEST_EXPECT(p.has_elite_checksum);
    TEST_EXPECT_UINT(p.elite_checksum, 0x12345678);
    TEST_EXPECT_UINT(p.entry_count, 3);
    uint8_t* contents;
    size_t n;
    pbo_read_file(&p, SV("data\\texture.paa"), TEST_ARENA, &contents, &n);
    TEST_EXPECT_STR(file_sv(contents, n), FILES[1].data);
    uint8_t* out;
    size_t out_size;
    TEST_EXPECT_ERR(pbo_save(&p, TEST_ARENA, &out, &out_size), ARMA_OK);
    TEST_EXPECT(bytes_eq(out, out_size, elite, size + 5));
    TEST_PASS();
}

// 'Cprs' with equal sizes is stored data.
TEST_CASE(test_cprs_equal_sizes)
{
    Pbo_Entry e = {0};
    e.method = PBO_METHOD_COMPRESSED;
    e.original_size = 10;
    e.data_size = 10;
    TEST_EXPECT(!pbo_is_compressed(&e));
    e.original_size = 30;
    TEST_EXPECT(pbo_is_compressed(&e));
    TEST_PASS();
}

static Pbo_Pack_File* sample_files(void)
{
    uint8_t* big = ARENA_ARRAY(TEST_ARENA, uint8_t, 5000);
    for (int i = 0; i < 5000; i++) big[i] = (uint8_t)('a' + (i / 3) % 7);
    uint8_t* small = ARENA_ARRAY(TEST_ARENA, uint8_t, 3);
    small[0] = 1;
    small[1] = 2;
    small[2] = 3;
    Pbo_Pack_File* files = ARENA_ARRAY(TEST_ARENA, Pbo_Pack_File, 4);
    const char* cfg = "class CfgPatches {};\n";
    files[0].name = SV("config.cpp");
    files[0].data = (const uint8_t*)cfg;
    files[0].size = strlen(cfg);
    files[0].timestamp = 1700000000;
    files[1].name = SV("data\\big.txt");
    files[1].data = big;
    files[1].size = 5000;
    files[1].compress = true;
    files[2].name = SV("data\\empty.txt");
    files[3].name = SV("data\\small.bin");
    files[3].data = small;
    files[3].size = 3;
    files[3].compress = true;
    return files;
}

TEST_CASE(test_pack_round_trip)
{
    Pbo_Pack_File* files = sample_files();
    Pbo_Property props[] = {{SV("prefix"), SV("x\\test")}, {SV("product"), SV("test")}};
    for (int hash = 1; hash >= 0; hash--)
    {
        Pbo_Pack_Options options = {props, 2, hash != 0};
        uint8_t* data;
        size_t size;
        TEST_ASSERT(pbo_pack(files, 4, &options, TEST_ARENA, &data, &size) == ARMA_OK);
        Pbo p;
        TEST_ASSERT(pbo_load(TEST_ARENA, data, size, &p) == ARMA_OK);
        TEST_EXPECT_INT(p.has_hash, hash);
        if (hash) TEST_EXPECT(pbo_verify_hash(&p));
        TEST_EXPECT_STR(pbo_prefix(&p), "x\\test");
        TEST_EXPECT_UINT(p.entry_count, 4);
        for (int i = 0; i < 4; i++)
        {
            uint8_t* got;
            size_t n;
            TEST_EXPECT_ERR(pbo_read_file(&p, files[i].name, TEST_ARENA, &got, &n), ARMA_OK);
            TEST_EXPECTF(bytes_eq(got, n, files[i].data, files[i].size), SV_FMT " differs", SV_ARG(files[i].name));
        }
        Pbo_Entry* e = pbo_find(&p, SV("DATA/BIG.TXT"));
        TEST_EXPECT(e && pbo_is_compressed(e) && e->data_size < files[1].size);
        TEST_EXPECT_UINT(p.entries[0].timestamp, 1700000000);

        // Saving the loaded PBO gives the same bytes.
        uint8_t* again;
        size_t again_size;
        TEST_EXPECT_ERR(pbo_save(&p, TEST_ARENA, &again, &again_size), ARMA_OK);
        TEST_EXPECTF(bytes_eq(again, again_size, data, size), "save changed the PBO");
    }
    // No properties: no product entry (OFP style).
    uint8_t* data;
    size_t size;
    pbo_pack(files, 1, NULL, TEST_ARENA, &data, &size);
    Pbo p;
    TEST_EXPECT_ERR(pbo_load(TEST_ARENA, data, size, &p), ARMA_OK);
    TEST_EXPECT(!p.has_product_entry && !p.has_hash);
    Pbo_Pack_File unnamed = {0};
    TEST_EXPECT_ERR(pbo_pack(&unnamed, 1, NULL, TEST_ARENA, &data, &size), ARMA_ERR_INVALID_DATA);
    TEST_PASS();
}

// Real PBOs, loaded and saved, come back byte for byte.
TEST_CASE(test_save_real)
{
    struct { Data_Root root; const char* rel; } cases[] = {
        {DATA_ROOT_ARMA3, "Addons\\map_vr.pbo"},
        {DATA_ROOT_ARMA3, "Addons\\map_vr_scenes_f.pbo"},
        {DATA_ROOT_CWA, "AddOns\\ABox.pbo"},
        {DATA_ROOT_CWA, "Dta\\Fonts.pbo"},
    };
    int ran = 0;
    for (int i = 0; i < 4; i++)
    {
        char* path;
        if (!data_path(TEST_ARENA, cases[i].root, cases[i].rel, &path)) continue;
        ran++;
        uint8_t* original;
        size_t size;
        TEST_ASSERT(arma_read_file(TEST_ARENA, path, &original, &size) == ARMA_OK);
        Pbo p;
        TEST_ASSERT(pbo_load(TEST_ARENA, original, size, &p) == ARMA_OK);
        uint8_t* saved;
        size_t saved_size;
        TEST_EXPECT_ERR(pbo_save(&p, TEST_ARENA, &saved, &saved_size), ARMA_OK);
        TEST_EXPECTF(bytes_eq(saved, saved_size, original, size), "%s: saved PBO differs", cases[i].rel);
    }
    if (ran == 0) TEST_SKIP("no Arma 3 or CWA PBOs found");
    TEST_PASS();
}

/*
BI's BankRev must extract a PBO we packed and find the same files and properties.
*/
TEST_CASE(test_match_bankrev)
{
    char* tool;
    REQUIRE_DATA(tool, DATA_ROOT_ARMA3_TOOLS, "BankRev\\BankRev.exe");
    char* base = fs_join(TEST_ARENA, fs_temp_dir(TEST_ARENA), "arma_c_pbo_write_test");
    char* out_dir = fs_join(TEST_ARENA, base, "out");
    fs_remove_all(out_dir);
    fs_make_dir_all(out_dir);
    Pbo_Pack_File* files = sample_files();
    for (int i = 0; i < 4; i++) files[i].compress = false; // BankRev handles stored files; compressed ones are OFP
    Pbo_Property props[] = {{SV("prefix"), SV("x\\test")}};
    Pbo_Pack_Options options = {props, 1, true};
    uint8_t* data;
    size_t size;
    TEST_ASSERT(pbo_pack(files, 4, &options, TEST_ARENA, &data, &size) == ARMA_OK);
    char* pbo_path = fs_join(TEST_ARENA, base, "test.pbo");
    TEST_ASSERT(fs_write_file(pbo_path, data, size) == 0);

    char* tool_dir = arena_strndup(TEST_ARENA, fs_dir(string_view_s(tool)).buffer, fs_dir(string_view_s(tool)).length);
    const char* extract[] = {tool, "-f", out_dir, pbo_path};
    int exit_code;
    String_View output;
    unsigned long e = fs_run(TEST_ARENA, extract, 4, tool_dir, &exit_code, &output);
    TEST_ASSERTF(e == 0 && exit_code == 0, "BankRev failed: %lu %d " SV_FMT, e, exit_code, SV_ARG(output));
    for (int i = 0; i < 4; i++)
    {
        char* name = arena_strndup(TEST_ARENA, files[i].name.buffer, files[i].name.length);
        char* p = fs_join(TEST_ARENA, fs_join(TEST_ARENA, out_dir, "test"), name);
        uint8_t* got;
        size_t n;
        Arma_Error err = arma_read_file(TEST_ARENA, p, &got, &n);
        TEST_EXPECTF(err == ARMA_OK && bytes_eq(got, n, files[i].data, files[i].size), "BankRev's %s differs (%s)", name,
                     arma_error_name(err));
    }
    const char* props_cmd[] = {tool, "-p", pbo_path};
    e = fs_run(TEST_ARENA, props_cmd, 3, tool_dir, &exit_code, &output);
    TEST_EXPECTF(e == 0 && sv_index(output, SV("x\\test")) >= 0, "BankRev does not see the prefix");
    TEST_PASS();
}

TEST_CASE(test_join_game_path)
{
    TEST_EXPECT_STR(pbo_join_game_path(TEST_ARENA, SV("\\a3\\x.hpp"), SV("b\\c\\config.cpp")), "a3\\x.hpp");
    TEST_EXPECT_STR(pbo_join_game_path(TEST_ARENA, SV("x.hpp"), SV("b\\c\\config.cpp")), "b\\c\\x.hpp");
    TEST_EXPECT_STR(pbo_join_game_path(TEST_ARENA, SV("..\\x.hpp"), SV("b/c/config.cpp")), "b\\x.hpp");
    TEST_EXPECT_STR(pbo_join_game_path(TEST_ARENA, SV("./d/x.hpp"), SV("\\b\\config.cpp")), "b\\d\\x.hpp");
    TEST_EXPECT_STR(pbo_join_game_path(TEST_ARENA, SV("x.hpp"), SV("")), "x.hpp");
    TEST_PASS();
}

TEST_CASE(test_vfs)
{
    // Two packed PBOs and a loose directory, mounted and read by game path.
    char* base = fs_join(TEST_ARENA, fs_temp_dir(TEST_ARENA), "arma_c_vfs_test");
    fs_remove_all(base);
    TEST_ASSERT(fs_make_dir_all(fs_join(TEST_ARENA, base, "loose\\sub")));
    TEST_ASSERT(fs_write_file(fs_join(TEST_ARENA, base, "loose\\sub\\l.txt"), "loose", 5) == 0);

    Pbo_Pack_File* files = sample_files();
    Pbo_Property outer[] = {{SV("prefix"), SV("x\\test")}};
    Pbo_Property inner[] = {{SV("prefix"), SV("x\\test\\data")}};
    Pbo_Pack_Options o1 = {outer, 1, true}, o2 = {inner, 1, true};
    uint8_t* d1;
    uint8_t* d2;
    size_t s1, s2;
    pbo_pack(files, 2, &o1, TEST_ARENA, &d1, &s1);
    Pbo_Pack_File only = files[3];
    only.name = SV("small.bin");
    pbo_pack(&only, 1, &o2, TEST_ARENA, &d2, &s2);
    TEST_ASSERT(fs_write_file(fs_join(TEST_ARENA, base, "a.pbo"), d1, s1) == 0);
    TEST_ASSERT(fs_write_file(fs_join(TEST_ARENA, base, "b.pbo"), d2, s2) == 0);

    Vfs v = {0};
    v.arena = TEST_ARENA;
    TEST_EXPECT_INT(vfs_mount_dir(&v, base), 2);
    vfs_mount_loose(&v, fs_join(TEST_ARENA, base, "loose"), "\\p\\");
    uint8_t* got;
    size_t n;
    TEST_EXPECT_ERR(vfs_read(&v, SV("\\X\\Test\\config.cpp"), TEST_ARENA, &got, &n), ARMA_OK);
    TEST_EXPECT(bytes_eq(got, n, files[0].data, files[0].size));
    TEST_EXPECT_ERR(vfs_read(&v, SV("x/test/data/small.bin"), TEST_ARENA, &got, &n), ARMA_OK);
    TEST_EXPECT(bytes_eq(got, n, files[3].data, 3));
    TEST_EXPECT_ERR(vfs_read(&v, SV("x\\test\\data\\big.txt"), TEST_ARENA, &got, &n), ARMA_OK);
    TEST_EXPECT_UINT(n, 5000);
    TEST_EXPECT_ERR(vfs_read(&v, SV("p\\sub\\l.txt"), TEST_ARENA, &got, &n), ARMA_OK);
    TEST_EXPECT_STR(file_sv(got, n), "loose");
    TEST_EXPECT(vfs_exists(&v, SV("p\\sub\\L.TXT")));
    TEST_EXPECT(!vfs_exists(&v, SV("x\\test\\nothing")));
    Pbo* a;
    Pbo_Entry* e;
    TEST_EXPECT(vfs_find(&v, SV("x\\test\\data\\small.bin"), &a, &e) && e->data_size == 3);
    TEST_EXPECT(!vfs_find(&v, SV("p\\sub\\l.txt"), &a, &e));
    vfs_destroy(&v);
    fs_remove_all(base);
    TEST_PASS();
}

TEST_SUITE(test_sha1, test_arma_style, test_ofp_style, test_truncated, test_ebo_like, test_real_arma3, test_real_cwa,
           test_real_ebo, test_elite_style, test_cprs_equal_sizes, test_pack_round_trip, test_save_real,
           test_match_bankrev, test_join_game_path, test_vfs)
