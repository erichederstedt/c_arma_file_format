#include "arma_test.h"

#include "utils/bignum.h"
#include "arma/utils/str_map.h"

static void bn_hex(Bn* a, const char* hex)
{
    uint8_t bytes[256];
    size_t n = strlen(hex) / 2;
    for (size_t i = 0; i < n; i++)
    {
        unsigned v;
        sscanf(hex + 2 * i, "%2x", &v);
        bytes[i] = (uint8_t)v;
    }
    bn_from_be(a, bytes, n);
}

TEST_CASE(test_bignum)
{
    Bn* a = ARENA_NEW(TEST_ARENA, Bn);
    Bn* b = ARENA_NEW(TEST_ARENA, Bn);
    Bn* m = ARENA_NEW(TEST_ARENA, Bn);
    Bn* r = ARENA_NEW(TEST_ARENA, Bn);
    Bn* want = ARENA_NEW(TEST_ARENA, Bn);
    bn_set_u32(a, 4);
    bn_set_u32(b, 13);
    bn_set_u32(m, 497);
    bn_mod_exp(r, a, b, m);
    TEST_EXPECT(r->n == 1 && r->d[0] == 445);

    // 2^127 - 1 is prime; 2^128 + 1 = 59649589127497217 * 5704689200685129054721 is not.
    bn_hex(a, "7fffffffffffffffffffffffffffffff");
    TEST_EXPECT(bn_is_probable_prime(a, 20));
    bn_hex(a, "0100000000000000000000000000000001");
    TEST_EXPECT(!bn_is_probable_prime(a, 20));
    bn_hex(b, "d3eafc3af14601"); // 59649589127497217
    bn_hex(m, "013540775b48cc32ba01"); // 5704689200685129054721
    bn_mul(r, b, m);
    TEST_EXPECT(bn_cmp(r, a) == 0);
    bn_mod(r, a, b);
    TEST_EXPECT(bn_is_zero(r));

    // Fermat: a^(p-1) = 1 mod p for the Mersenne prime, in a 4-limb modulus.
    bn_hex(m, "7fffffffffffffffffffffffffffffff");
    bn_sub_u32(b, m, 1);
    bn_hex(a, "123456789abcdef0fedcba9876543210");
    bn_mod_exp(r, a, b, m);
    bn_set_u32(want, 1);
    TEST_EXPECT(bn_cmp(r, want) == 0);

    // Byte order round trips.
    uint8_t le[16], be[16];
    bn_hex(a, "0102030405060708090a0b0c0d0e0f10");
    TEST_EXPECT(bn_to_le(a, le, 16) && le[0] == 0x10 && le[15] == 0x01);
    TEST_EXPECT(bn_to_be(a, be, 16) && be[0] == 0x01 && be[15] == 0x10);
    TEST_EXPECT(!bn_to_be(a, be, 15));
    TEST_PASS();
}

// Every .bisign in Arma 3 verifies against its key in Keys\, and every key and signature saves byte for byte.
TEST_CASE(test_arma3_signatures)
{
    char* dir;
    REQUIRE_DATA(dir, DATA_ROOT_ARMA3, "");
    Dskeys_Public_Key keys[64];
    size_t key_count = 0;
    Str_Map by_name = {TEST_ARENA};
    char* keys_dir = fs_join(TEST_ARENA, dir, "Keys");
    Fs_Walker w;
    fs_walker_open(&w, keys_dir);
    Fs_Entry fe;
    while (fs_walker_next(&w, &fe))
    {
        if (fe.is_dir || !sv_ends_with(string_view_s((char*)fe.name), SV(".bikey"))) continue;
        uint8_t* data;
        size_t size;
        if (!TEST_EXPECTF(arma_read_file(TEST_ARENA, fe.path, &data, &size) == ARMA_OK, "cannot read %s", fe.path)) continue;
        Dskeys_Public_Key k;
        Arma_Error err = dskeys_load_public_key(data, size, &k);
        if (!TEST_EXPECTF(err == ARMA_OK, "%s: %s", fe.name, arma_error_name(err))) continue;
        uint8_t* out;
        size_t out_size;
        TEST_EXPECTF(dskeys_save_public_key(&k, TEST_ARENA, &out, &out_size) == ARMA_OK && out_size == size &&
                         memcmp(out, data, size) == 0,
                     "%s: save differs", fe.name);
        size_t existing;
        if (str_map_get(&by_name, k.name, &existing)) printf("duplicate key name " SV_FMT " %s\n", SV_ARG(k.name), fe.name);
        if (key_count == 64) break;
        str_map_set(&by_name, k.name, key_count);
        keys[key_count++] = k;
    }
    fs_walker_close(&w);
    TEST_EXPECT_UINT(by_name.count, 9);

    int counts[DSKEYS_VERIFY_RESULT_COUNT] = {0};
    int shown = 0, total = 0;
    fs_walker_open(&w, dir);
    while (fs_walker_next(&w, &fe))
    {
        if (fe.is_dir || !sv_ends_with(string_view_s((char*)fe.name), SV(".bisign"))) continue;
        Arena arena = {0};
        total++;
        uint8_t* data;
        size_t size;
        Dskeys_Signature s;
        Arma_Error err = arma_read_file(&arena, fe.path, &data, &size);
        if (err == ARMA_OK) err = dskeys_load_signature(data, size, &s);
        if (!TEST_EXPECTF(err == ARMA_OK, "%s: %s", fe.name, arma_error_name(err)))
        {
            arena_free(&arena);
            continue;
        }
        uint8_t* out;
        size_t out_size;
        TEST_EXPECTF(dskeys_save_signature(&s, &arena, &out, &out_size) == ARMA_OK && out_size == size &&
                         memcmp(out, data, size) == 0,
                     "%s: save differs", fe.name);
        size_t ki;
        if (TEST_EXPECTF(str_map_get(&by_name, s.key.name, &ki), "%s: no key " SV_FMT, fe.name, SV_ARG(s.key.name)))
        {
            // "x.pbo.a3.bisign" signs "x.pbo"
            size_t path_len = strlen(fe.path) - strlen(".bisign") - s.key.name.length - 1;
            char* pbo_path = arena_strndup(&arena, fe.path, path_len);
            Pbo p;
            err = pbo_open(&arena, pbo_path, &p);
            if (TEST_EXPECTF(err == ARMA_OK, "%s: %s", pbo_path, arma_error_name(err)))
            {
                Dskeys_Verify_Result result;
                // The PBO checksums are checked by the pbo tests.
                err = dskeys_verify(&p, &s, &keys[ki], false, &arena, &result);
                TEST_EXPECTF(err == ARMA_OK, "%s: %s (has hash %d)", fe.name, arma_error_name(err), p.has_hash);
                counts[result]++;
                if (result >= DSKEYS_BAD_SIGNATURE_1 && shown < 5)
                {
                    shown++;
                    printf("%s %d v%u " SV_FMT "\n", fe.name, (int)result, s.version, SV_ARG(pbo_prefix(&p)));
                }
                pbo_close(&p);
            }
        }
        arena_free(&arena);
    }
    fs_walker_close(&w);
    TEST_EXPECT_INT(total, 732);
    TEST_EXPECT_INT(counts[DSKEYS_OK], 507);
    TEST_EXPECT_INT(counts[DSKEYS_OK_CHECKSUM_ONLY], 225); // EBOs
    TEST_PASS();
}

static bool run_tool(const char* const* argv, int argc, const char* cwd, String_View* output)
{
    int exit_code;
    String_View out;
    unsigned long e = fs_run(TEST_ARENA, argv, argc, cwd, &exit_code, &out);
    if (output) *output = out;
    return TEST_EXPECTF(e == 0 && exit_code == 0, "%s failed: %lu %d " SV_FMT, argv[0], e, exit_code, SV_ARG(out));
}

static uint8_t* read_all(const char* path, size_t* size)
{
    uint8_t* data;
    if (arma_read_file(TEST_ARENA, path, &data, size) != ARMA_OK) return NULL;
    return data;
}

static bool same_bytes(const uint8_t* a, size_t an, const uint8_t* b, size_t bn)
{
    return a && b && an == bn && memcmp(a, b, an) == 0;
}

/*
Against BI's tools: keys made by DSCreateKey load and save byte for byte; signing a PBO with such a key gives
exactly DSSignFile's .bisign (v3 and v2); our own keys and signatures pass DSCheckSignatures.
*/
TEST_CASE(test_match_dssignfile)
{
    char *create_tool, *sign_tool, *check_tool;
    REQUIRE_DATA(create_tool, DATA_ROOT_ARMA3_TOOLS, "DSSignFile\\DSCreateKey.exe");
    REQUIRE_DATA(sign_tool, DATA_ROOT_ARMA3_TOOLS, "DSSignFile\\DSSignFile.exe");
    REQUIRE_DATA(check_tool, DATA_ROOT_ARMA3_TOOLS, "DSSignFile\\DSCheckSignatures.exe");
    char* base = fs_join(TEST_ARENA, fs_temp_dir(TEST_ARENA), "arma_c_dskeys_test");
    fs_remove_all(base);
    char* keys_dir = fs_join(TEST_ARENA, base, "keys");
    char* addons_dir = fs_join(TEST_ARENA, base, "addons");
    fs_make_dir_all(keys_dir);
    fs_make_dir_all(addons_dir);

    // DSCreateKey's key pair.
    const char* create_argv[] = {create_tool, "bi_test"};
    TEST_ASSERT(run_tool(create_argv, 2, keys_dir, NULL));
    char* priv_path = fs_join(TEST_ARENA, keys_dir, "bi_test.biprivatekey");
    size_t priv_size, pub_size;
    uint8_t* priv_data = read_all(priv_path, &priv_size);
    uint8_t* pub_data = read_all(fs_join(TEST_ARENA, keys_dir, "bi_test.bikey"), &pub_size);
    TEST_ASSERT(priv_data && pub_data);
    Dskeys_Private_Key priv;
    Dskeys_Public_Key pub;
    TEST_ASSERT(dskeys_load_private_key(priv_data, priv_size, &priv) == ARMA_OK);
    TEST_ASSERT(dskeys_load_public_key(pub_data, pub_size, &pub) == ARMA_OK);
    TEST_EXPECT_STR(priv.pub.name, "bi_test");
    TEST_EXPECT_UINT(priv.pub.bits, 1024);
    TEST_EXPECT_UINT(priv.pub.exponent, 65537);
    TEST_EXPECTF(dskeys_same_key(&priv.pub, &pub), "private and public key differ");
    uint8_t* out;
    size_t out_size;
    TEST_EXPECTF(dskeys_save_private_key(&priv, TEST_ARENA, &out, &out_size) == ARMA_OK &&
                     same_bytes(out, out_size, priv_data, priv_size),
                 "private key save differs");

    // A PBO, signed by DSSignFile (v3 and v2) and by us with the same key.
    static const char* const texts[] = {"class CfgPatches { class arma_test { units[] = {}; }; };\n",
                                        "hint \"x\";\n",
                                        "",
                                        "not really a texture",
                                        "read me",
                                        "compiled"};
    static const char* const names[] = {"config.cpp",     "Scripts\\Fn_Test.SQF", "scripts\\empty.sqf",
                                        "data\\tex_co.paa", "Readme.TXT",          "functions\\fn.sqfc"};
    Pbo_Pack_File files[6];
    memset(files, 0, sizeof(files));
    for (int i = 0; i < 6; i++)
    {
        files[i].name = string_view_s((char*)names[i]);
        files[i].data = (const uint8_t*)texts[i];
        files[i].size = strlen(texts[i]);
    }
    Pbo_Property props[1] = {{SV("prefix"), SV("arma\\test")}};
    Pbo_Pack_Options options = {props, 1, true};
    uint8_t* data;
    size_t size;
    TEST_ASSERT(pbo_pack(files, 6, &options, TEST_ARENA, &data, &size) == ARMA_OK);
    char* pbo_path = fs_join(TEST_ARENA, addons_dir, "arma_test.pbo");
    TEST_ASSERT(fs_write_file(pbo_path, data, size) == 0);
    Pbo p;
    TEST_ASSERT(pbo_load(TEST_ARENA, data, size, &p) == ARMA_OK);
    char* sig_path = fs_join(TEST_ARENA, addons_dir, "arma_test.pbo.bi_test.bisign");
    for (uint32_t version = 2; version <= 3; version++)
    {
        fs_remove_all(sig_path);
        const char* sign_argv[] = {sign_tool, priv_path, pbo_path, "-v2"};
        TEST_ASSERT(run_tool(sign_argv, version == 2 ? 4 : 3, base, NULL));
        size_t theirs_size;
        uint8_t* theirs_data = read_all(sig_path, &theirs_size);
        TEST_ASSERTF(theirs_data != NULL, "no .bisign from DSSignFile");
        Dskeys_Signature theirs;
        TEST_ASSERT(dskeys_load_signature(theirs_data, theirs_size, &theirs) == ARMA_OK);
        TEST_EXPECT_UINT(theirs.version, version);
        Dskeys_Verify_Result result;
        TEST_EXPECT_ERR(dskeys_verify(&p, &theirs, &pub, true, TEST_ARENA, &result), ARMA_OK);
        TEST_EXPECTF(result == DSKEYS_OK, "v%u: DSSignFile's signature: %d", version, (int)result);
        Dskeys_Signature ours;
        TEST_ASSERT(dskeys_sign(&p, &priv, version, TEST_ARENA, &ours) == ARMA_OK);
        TEST_ASSERT(dskeys_save_signature(&ours, TEST_ARENA, &out, &out_size) == ARMA_OK);
        TEST_EXPECTF(same_bytes(out, out_size, theirs_data, theirs_size), "v%u: our signature differs from DSSignFile's",
                     version);
    }

    // Our own key and signature, checked by DSCheckSignatures (which reads every key in keys_dir).
    fs_remove_all(keys_dir);
    fs_make_dir_all(keys_dir);
    fs_remove_all(sig_path);
    Dskeys_Private_Key mine;
    TEST_ASSERT(dskeys_create_key(TEST_ARENA, SV("arma_test_ours"), 1024, &mine) == ARMA_OK);
    TEST_ASSERT(dskeys_save_public_key(&mine.pub, TEST_ARENA, &out, &out_size) == ARMA_OK);
    TEST_ASSERT(fs_write_file(fs_join(TEST_ARENA, keys_dir, dskeys_key_file_name(TEST_ARENA, SV("arma_test_ours"))), out,
                              out_size) == 0);
    Dskeys_Signature s;
    TEST_ASSERT(dskeys_sign(&p, &mine, 3, TEST_ARENA, &s) == ARMA_OK);
    TEST_ASSERT(dskeys_save_signature(&s, TEST_ARENA, &out, &out_size) == ARMA_OK);
    char* our_sig_name = dskeys_signature_file_name(TEST_ARENA, SV("arma_test.pbo"), SV("arma_test_ours"));
    TEST_ASSERT(fs_write_file(fs_join(TEST_ARENA, addons_dir, our_sig_name), out, out_size) == 0);
    Dskeys_Verify_Result result;
    TEST_EXPECT_ERR(dskeys_verify(&p, &s, &mine.pub, true, TEST_ARENA, &result), ARMA_OK);
    TEST_EXPECT_INT(result, DSKEYS_OK);
    // Our private key file loads back and signs the same.
    TEST_ASSERT(dskeys_save_private_key(&mine, TEST_ARENA, &out, &out_size) == ARMA_OK);
    Dskeys_Private_Key mine_back;
    TEST_ASSERT(dskeys_load_private_key(out, out_size, &mine_back) == ARMA_OK);
    TEST_EXPECT(dskeys_same_key(&mine_back.pub, &mine.pub));

    const char* check_argv[] = {check_tool, "-deep", addons_dir, keys_dir};
    String_View report;
    bool ran = run_tool(check_argv, 4, base, &report);
    char* lower = arena_strndup(TEST_ARENA, report.buffer, report.length);
    for (char* c = lower; *c; c++) *c = sv_lower_char(*c);
    TEST_EXPECTF(ran && !strstr(lower, "not signed") && !strstr(lower, "wrong"), "DSCheckSignatures: " SV_FMT,
                 SV_ARG(report));

    // A tampered PBO fails.
    uint8_t* bad = arena_copy(TEST_ARENA, data, size);
    bad[size - 30] ^= 1;
    Pbo q;
    TEST_ASSERT(pbo_load(TEST_ARENA, bad, size, &q) == ARMA_OK);
    TEST_EXPECT_ERR(dskeys_verify(&q, &s, &mine.pub, true, TEST_ARENA, &result), ARMA_OK);
    TEST_EXPECT_INT(result, DSKEYS_BAD_CHECKSUM);
    TEST_EXPECT_ERR(dskeys_verify(&q, &s, &mine.pub, false, TEST_ARENA, &result), ARMA_OK);
    TEST_EXPECT_INT(result, DSKEYS_OK); // the change is in a .txt, which v3 does not hash
    TEST_PASS();
}

// Key generation for the sizes the tools offer: valid keys, quickly.
TEST_CASE(test_create_key)
{
    const uint32_t sizes[] = {1024, 2048};
    for (int i = 0; i < 2; i++)
    {
        Dskeys_Private_Key k;
        TEST_ASSERT(dskeys_create_key(TEST_ARENA, SV("x"), sizes[i], &k) == ARMA_OK);
        Bn* n = ARENA_NEW(TEST_ARENA, Bn);
        Bn* p = ARENA_NEW(TEST_ARENA, Bn);
        Bn* q = ARENA_NEW(TEST_ARENA, Bn);
        Bn* pq = ARENA_NEW(TEST_ARENA, Bn);
        bn_from_le(n, k.pub.modulus, k.pub.modulus_size);
        bn_from_le(p, k.prime1, k.pub.modulus_size / 2);
        bn_from_le(q, k.prime2, k.pub.modulus_size / 2);
        bn_mul(pq, p, q);
        TEST_EXPECT(bn_cmp(pq, n) == 0);
        TEST_EXPECT_INT(bn_bits(n), sizes[i]);
        // m^(e d) = m mod n
        Bn* m = ARENA_NEW(TEST_ARENA, Bn);
        Bn* c = ARENA_NEW(TEST_ARENA, Bn);
        Bn* e = ARENA_NEW(TEST_ARENA, Bn);
        Bn* d = ARENA_NEW(TEST_ARENA, Bn);
        bn_set_u32(e, k.pub.exponent);
        bn_from_le(d, k.private_exponent, k.pub.modulus_size);
        bn_set_u32(m, 0x12345678);
        bn_mod_exp(c, m, e, n);
        bn_mod_exp(c, c, d, n);
        TEST_EXPECT(bn_cmp(c, m) == 0);
        // coefficient * q = 1 mod p
        Bn* coef = ARENA_NEW(TEST_ARENA, Bn);
        bn_from_le(coef, k.coefficient, k.pub.modulus_size / 2);
        bn_mul(c, coef, q);
        bn_mod(c, c, p);
        TEST_EXPECT(c->n == 1 && c->d[0] == 1);
    }
    TEST_PASS();
}

TEST_SUITE(test_bignum, test_arma3_signatures, test_match_dssignfile, test_create_key)
