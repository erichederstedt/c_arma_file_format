#include "arma/dskeys.h"

#include <stdlib.h>
#include <string.h>

#include "utils/bignum.h"
#include "utils/sha1.h"

// Version 2 hashes every file except these; version 3 only these.
static const char* const V2_SKIPPED[] = {"paa", "jpg", "p3d", "tga", "rvmat", "lip", "ogg",
                                         "wss", "png", "rtm", "pac", "fxy", "wrp"};
static const char* const V3_HASHED[] = {"sqf", "inc", "bikb", "ext", "fsm", "sqm", "hpp", "cfg", "sqs", "h", "sqfc"};

static bool in_list(String_View ext, const char* const* list, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (sv_eq_fold(ext, string_view_s((char*)list[i]))) return true;
    return false;
}

static bool signed_file(String_View name, uint32_t version)
{
    long long dot = sv_last_index_byte(name, '.');
    String_View ext = dot >= 0 ? sv_from(name, (size_t)dot + 1) : SV("");
    if (version == 2) return !in_list(ext, V2_SKIPPED, sizeof(V2_SKIPPED) / sizeof(V2_SKIPPED[0]));
    return in_list(ext, V3_HASHED, sizeof(V3_HASHED) / sizeof(V3_HASHED[0]));
}

static int compare_names(const void* a, const void* b)
{
    return sv_compare(*(const String_View*)a, *(const String_View*)b);
}

Arma_Error dskeys_pbo_hashes(const Pbo* p, uint32_t version, Arena* arena, uint8_t hashes[3][20])
{
    if (!p->has_hash) return ARMA_ERR_INVALID_DATA;

    String_View* names = ARENA_ARRAY(arena, String_View, p->entry_count ? p->entry_count : 1);
    size_t name_count = 0;
    for (size_t i = 0; i < p->entry_count; i++)
    {
        const Pbo_Entry* e = &p->entries[i];
        if (e->data_size == 0) continue;
        char* lower = arena_strndup(arena, e->name.buffer, e->name.length);
        for (size_t k = 0; k < e->name.length; k++) lower[k] = sv_lower_char(lower[k]);
        names[name_count++] = string_view(lower, e->name.length);
    }
    qsort(names, name_count, sizeof(String_View), compare_names);
    uint8_t name_hash[20];
    Sha1 ctx;
    sha1_init(&ctx);
    for (size_t i = 0; i < name_count; i++) sha1_update(&ctx, names[i].buffer, names[i].length);
    sha1_final(&ctx, name_hash);

    uint8_t file_hash[20];
    sha1_init(&ctx);
    bool any_file = false;
    for (size_t i = 0; i < p->entry_count; i++)
    {
        const Pbo_Entry* e = &p->entries[i];
        if (e->data_size == 0 || !signed_file(e->name, version)) continue;
        uint8_t* data;
        size_t size;
        TRY(pbo_read_entry(p, e, arena, &data, &size));
        sha1_update(&ctx, data, size);
        any_file = true;
    }
    if (!any_file)
    {
        const char* empty = version == 2 ? "nothing" : "gnihton";
        sha1_update(&ctx, empty, strlen(empty));
    }
    sha1_final(&ctx, file_hash);

    String_View prefix = pbo_prefix(p);
    bool backslash = prefix.length > 0 && prefix.buffer[prefix.length - 1] != '\\';
    memcpy(hashes[0], p->hash, 20);
    const uint8_t* firsts[2] = {p->hash, file_hash};
    for (int h = 0; h < 2; h++)
    {
        sha1_init(&ctx);
        sha1_update(&ctx, firsts[h], 20);
        sha1_update(&ctx, name_hash, 20);
        sha1_update(&ctx, prefix.buffer, prefix.length);
        if (backslash) sha1_update(&ctx, "\\", 1);
        sha1_final(&ctx, hashes[h + 1]);
    }
    return ARMA_OK;
}

// ---- RSA PKCS#1 v1.5 with SHA-1 ----

static const uint8_t SHA1_DIGEST_INFO[15] = {0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e,
                                             0x03, 0x02, 0x1a, 0x05, 0x00, 0x04, 0x14};

// EMSA-PKCS1-v1_5: 00 01 FF .. FF 00 DigestInfo hash, `k` bytes, as a number.
static bool encode_pkcs1(const uint8_t hash[20], size_t k, Arena* arena, Bn* out)
{
    size_t t = sizeof(SHA1_DIGEST_INFO) + 20;
    if (k < t + 11) return false;
    uint8_t* em = arena_alloc(arena, k);
    em[0] = 0;
    em[1] = 1;
    memset(em + 2, 0xFF, k - t - 3);
    em[k - t - 1] = 0;
    memcpy(em + k - t, SHA1_DIGEST_INFO, sizeof(SHA1_DIGEST_INFO));
    memcpy(em + k - 20, hash, 20);
    return bn_from_be(out, em, k);
}

static bool verify_pkcs1(const Bn* n, const Bn* e, const uint8_t hash[20], const uint8_t* sig_le, size_t k, Arena* arena)
{
    Bn* s = ARENA_NEW(arena, Bn);
    Bn* m = ARENA_NEW(arena, Bn);
    Bn* want = ARENA_NEW(arena, Bn);
    if (!bn_from_le(s, sig_le, k) || bn_cmp(s, n) >= 0) return false;
    if (!encode_pkcs1(hash, k, arena, want)) return false;
    bn_mod_exp(m, s, e, n);
    return bn_cmp(m, want) == 0;
}

Arma_Error dskeys_verify(const Pbo* p, const Dskeys_Signature* s, const Dskeys_Public_Key* key, bool check_contents,
                         Arena* arena, Dskeys_Verify_Result* result)
{
    *result = DSKEYS_NOT_CHECKED;
    if (!dskeys_same_key(&s->key, key))
    {
        *result = DSKEYS_WRONG_KEY;
        return ARMA_OK;
    }
    if (check_contents && !p->encrypted && !pbo_verify_hash(p))
    {
        *result = DSKEYS_BAD_CHECKSUM;
        return ARMA_OK;
    }
    Bn* n = ARENA_NEW(arena, Bn);
    Bn* e = ARENA_NEW(arena, Bn);
    if (!bn_from_le(n, key->modulus, key->modulus_size) || !bn_is_odd(n) || key->exponent == 0)
    {
        *result = DSKEYS_WRONG_KEY;
        return ARMA_ERR_INVALID_DATA;
    }
    bn_set_u32(e, key->exponent);
    size_t k = key->modulus_size;
    if (p->encrypted)
    {
        // The last 20 bytes of an EBO are its checksum (no 0 byte before them).
        if (p->size < 20) return ARMA_ERR_INVALID_DATA;
        *result = verify_pkcs1(n, e, p->data + p->size - 20, s->sigs[0], k, arena) ? DSKEYS_OK_CHECKSUM_ONLY
                                                                                    : DSKEYS_BAD_SIGNATURE_1;
        return ARMA_OK;
    }
    uint8_t hashes[3][20];
    TRY(dskeys_pbo_hashes(p, s->version, arena, hashes));
    for (int i = 0; i < 3; i++)
    {
        if (!verify_pkcs1(n, e, hashes[i], s->sigs[i], k, arena))
        {
            *result = (Dskeys_Verify_Result)(DSKEYS_BAD_SIGNATURE_1 + i);
            return ARMA_OK;
        }
    }
    *result = DSKEYS_OK;
    return ARMA_OK;
}

Arma_Error dskeys_sign(const Pbo* p, const Dskeys_Private_Key* key, uint32_t version, Arena* arena, Dskeys_Signature* out)
{
    memset(out, 0, sizeof(*out));
    if (version != 2 && version != 3) return ARMA_ERR_UNSUPPORTED_VERSION;
    size_t k = key->pub.modulus_size;
    Bn* n = ARENA_NEW(arena, Bn);
    Bn* d = ARENA_NEW(arena, Bn);
    Bn* m = ARENA_NEW(arena, Bn);
    Bn* s = ARENA_NEW(arena, Bn);
    if (!key->pub.modulus || !key->private_exponent || k == 0) return ARMA_ERR_INVALID_DATA;
    if (!bn_from_le(n, key->pub.modulus, k) || !bn_from_le(d, key->private_exponent, k) || !bn_is_odd(n))
        return ARMA_ERR_INVALID_DATA;
    uint8_t hashes[3][20];
    TRY(dskeys_pbo_hashes(p, version, arena, hashes));
    out->key = key->pub;
    out->version = version;
    for (int i = 0; i < 3; i++)
    {
        if (!encode_pkcs1(hashes[i], k, arena, m)) return ARMA_ERR_INVALID_DATA;
        bn_mod_exp(s, m, d, n);
        out->sigs[i] = arena_alloc(arena, k);
        if (!bn_to_le(s, out->sigs[i], k)) return ARMA_ERR_INVALID_DATA;
    }
    return ARMA_OK;
}

// ---- key generation ----

// The inverse of a mod m (gcd 1), for small values.
static uint32_t inverse_u32(uint32_t a, uint32_t m)
{
    int64_t t = 0, new_t = 1, r = m, new_r = a;
    while (new_r != 0)
    {
        int64_t q = r / new_r, tmp;
        tmp = t - q * new_t;
        t = new_t;
        new_t = tmp;
        tmp = r - q * new_r;
        r = new_r;
        new_r = tmp;
    }
    if (t < 0) t += m;
    return (uint32_t)t;
}

static uint8_t* to_le(Arena* arena, const Bn* a, size_t size)
{
    uint8_t* out = arena_alloc(arena, size);
    if (!bn_to_le(a, out, size)) return NULL;
    return out;
}

Arma_Error dskeys_create_key(Arena* arena, String_View authority, uint32_t bits, Dskeys_Private_Key* out)
{
    memset(out, 0, sizeof(*out));
    if (bits < 512 || bits > 16384 || bits % 16 != 0) return ARMA_ERR_INVALID_DATA;
    const uint32_t e = 65537;
    Bn* p = ARENA_NEW(arena, Bn);
    Bn* q = ARENA_NEW(arena, Bn);
    Bn* n = ARENA_NEW(arena, Bn);
    Bn* p1 = ARENA_NEW(arena, Bn);
    Bn* q1 = ARENA_NEW(arena, Bn);
    Bn* phi = ARENA_NEW(arena, Bn);
    Bn* d = ARENA_NEW(arena, Bn);
    Bn* t = ARENA_NEW(arena, Bn);
    Bn* coefficient = ARENA_NEW(arena, Bn);
    int half_bits = (int)bits / 2;
    do
    {
        if (!bn_random_prime(p, half_bits, e) || !bn_random_prime(q, half_bits, e)) return ARMA_ERR_IO;
    } while (bn_cmp(p, q) == 0);
    if (bn_cmp(p, q) < 0) // p > q, as most tools write them
    {
        Bn* swap = p;
        p = q;
        q = swap;
    }
    bn_mul(n, p, q);
    bn_sub_u32(p1, p, 1);
    bn_sub_u32(q1, q, 1);
    bn_mul(phi, p1, q1);

    // d = e^-1 mod phi = (1 + k phi) / e with k = -phi^-1 mod e (e is prime and divides neither p - 1 nor q - 1).
    uint32_t phi_mod_e = bn_mod_u32(phi, e);
    if (phi_mod_e == 0) return ARMA_ERR_INVALID_DATA;
    uint32_t k = (e - inverse_u32(phi_mod_e, e)) % e;
    bn_mul_u32(t, phi, k);
    bn_add_u32(t, t, 1);
    if (bn_div_u32(d, t, e) != 0) return ARMA_ERR_INVALID_DATA;

    // CRT parts: d mod (p - 1), d mod (q - 1), q^-1 mod p = q^(p - 2) mod p.
    Bn* dp = ARENA_NEW(arena, Bn);
    Bn* dq = ARENA_NEW(arena, Bn);
    bn_mod(dp, d, p1);
    bn_mod(dq, d, q1);
    bn_sub_u32(t, p, 2);
    bn_mod_exp(coefficient, q, t, p);

    size_t full = bits / 8, half = bits / 16;
    out->pub.name = string_view(arena_strndup(arena, authority.buffer, authority.length), authority.length);
    out->pub.bits = bits;
    out->pub.exponent = e;
    out->pub.modulus_size = full;
    out->pub.modulus = to_le(arena, n, full);
    out->prime1 = to_le(arena, p, half);
    out->prime2 = to_le(arena, q, half);
    out->exponent1 = to_le(arena, dp, half);
    out->exponent2 = to_le(arena, dq, half);
    out->coefficient = to_le(arena, coefficient, half);
    out->private_exponent = to_le(arena, d, full);
    if (!out->pub.modulus || !out->prime1 || !out->prime2 || !out->exponent1 || !out->exponent2 || !out->coefficient ||
        !out->private_exponent)
        return ARMA_ERR_INVALID_DATA;
    return ARMA_OK;
}
