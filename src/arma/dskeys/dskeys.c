#include "arma/dskeys.h"

#include <string.h>

static Arma_Error read_blob_header(Reader* r, Dskeys_Public_Key* k, uint8_t type, const char* magic)
{
    uint8_t t = read_u8(r), v = read_u8(r);
    uint16_t reserved = read_u16(r);
    uint32_t alg = read_u32(r);
    TRY(r->err);
    if (t != type || v != DSKEYS_BLOB_VERSION || reserved != 0 || alg != DSKEYS_CALG_RSA_SIGN) return ARMA_ERR_BAD_MAGIC;
    if (!reader_expect_magic(r, magic)) return r->err ? r->err : ARMA_ERR_BAD_MAGIC;
    k->bits = read_u32(r);
    k->exponent = read_u32(r);
    TRY(r->err);
    if (k->bits < 512 || k->bits > 16384 || k->bits % 16 != 0) return ARMA_ERR_INVALID_DATA;
    return ARMA_OK;
}

static Arma_Error read_public(Reader* r, Dskeys_Public_Key* k)
{
    memset(k, 0, sizeof(*k));
    k->name = read_cstring(r);
    size_t size = read_u32(r);
    size_t start = r->pos;
    TRY(read_blob_header(r, k, DSKEYS_PUBLIC_BLOB, DSKEYS_PUBLIC_MAGIC));
    k->modulus_size = k->bits / 8;
    k->modulus = reader_take(r, k->modulus_size);
    TRY(r->err);
    if (r->pos - start != size) return ARMA_ERR_INVALID_DATA;
    return ARMA_OK;
}

Arma_Error dskeys_load_public_key(uint8_t* data, size_t size, Dskeys_Public_Key* out)
{
    Reader r = reader_make(data, size);
    TRY(read_public(&r, out));
    if (!reader_at_end(&r)) return ARMA_ERR_INVALID_DATA;
    return ARMA_OK;
}

Arma_Error dskeys_load_private_key(uint8_t* data, size_t size, Dskeys_Private_Key* out)
{
    memset(out, 0, sizeof(*out));
    Reader r = reader_make(data, size);
    out->pub.name = read_cstring(&r);
    size_t blob_size = read_u32(&r);
    size_t start = r.pos;
    TRY(read_blob_header(&r, &out->pub, DSKEYS_PRIVATE_BLOB, DSKEYS_PRIVATE_MAGIC));
    size_t half = out->pub.bits / 16;
    out->pub.modulus_size = 2 * half;
    out->pub.modulus = reader_take(&r, 2 * half);
    out->prime1 = reader_take(&r, half);
    out->prime2 = reader_take(&r, half);
    out->exponent1 = reader_take(&r, half);
    out->exponent2 = reader_take(&r, half);
    out->coefficient = reader_take(&r, half);
    out->private_exponent = reader_take(&r, 2 * half);
    TRY(r.err);
    if (r.pos - start != blob_size || !reader_at_end(&r)) return ARMA_ERR_INVALID_DATA;
    return ARMA_OK;
}

Arma_Error dskeys_load_signature(uint8_t* data, size_t size, Dskeys_Signature* out)
{
    memset(out, 0, sizeof(*out));
    Reader r = reader_make(data, size);
    TRY(read_public(&r, &out->key));
    size_t n = out->key.bits / 8;
    for (int i = 0; i < 3; i++)
    {
        size_t sig_size = read_u32(&r);
        TRY(r.err);
        if (sig_size != n) return ARMA_ERR_INVALID_DATA;
        out->sigs[i] = reader_take(&r, sig_size);
        if (i == 0) out->version = read_u32(&r);
    }
    TRY(r.err);
    if (!reader_at_end(&r)) return ARMA_ERR_INVALID_DATA;
    if (out->version != 2 && out->version != 3) return ARMA_ERR_UNSUPPORTED_VERSION;
    return ARMA_OK;
}

Arma_Error dskeys_load_public_key_file(Arena* arena, const char* path, Dskeys_Public_Key* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return dskeys_load_public_key(data, size, out);
}

Arma_Error dskeys_load_private_key_file(Arena* arena, const char* path, Dskeys_Private_Key* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return dskeys_load_private_key(data, size, out);
}

Arma_Error dskeys_load_signature_file(Arena* arena, const char* path, Dskeys_Signature* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return dskeys_load_signature(data, size, out);
}

static void write_blob_header(Writer* w, const Dskeys_Public_Key* k, uint8_t type, const char* magic)
{
    write_u8(w, type);
    write_u8(w, DSKEYS_BLOB_VERSION);
    write_u16(w, 0);
    write_u32(w, DSKEYS_CALG_RSA_SIGN);
    write_str(w, magic);
    write_u32(w, k->bits);
    write_u32(w, k->exponent);
}

static Arma_Error write_public(Writer* w, const Dskeys_Public_Key* k)
{
    if (k->bits == 0 || k->bits / 8 != k->modulus_size || !k->modulus) return ARMA_ERR_INVALID_DATA;
    write_cstring(w, k->name);
    write_u32(w, (uint32_t)(DSKEYS_BLOB_HEADER_SIZE + k->modulus_size));
    write_blob_header(w, k, DSKEYS_PUBLIC_BLOB, DSKEYS_PUBLIC_MAGIC);
    write_bytes(w, k->modulus, k->modulus_size);
    return ARMA_OK;
}

Arma_Error dskeys_save_public_key(const Dskeys_Public_Key* k, Arena* arena, uint8_t** out, size_t* size)
{
    Writer w = writer_make(arena, 32 + k->modulus_size + k->name.length);
    TRY(write_public(&w, k));
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

Arma_Error dskeys_save_private_key(const Dskeys_Private_Key* k, Arena* arena, uint8_t** out, size_t* size)
{
    size_t half = k->pub.bits / 16;
    if (half == 0 || k->pub.modulus_size != 2 * half) return ARMA_ERR_INVALID_DATA;
    const uint8_t* parts[7] = {k->pub.modulus, k->prime1,      k->prime2,          k->exponent1,
                               k->exponent2,   k->coefficient, k->private_exponent};
    const size_t sizes[7] = {2 * half, half, half, half, half, half, 2 * half};
    for (int i = 0; i < 7; i++)
        if (!parts[i]) return ARMA_ERR_INVALID_DATA;
    Writer w = writer_make(arena, 32 + 9 * half + k->pub.name.length);
    write_cstring(&w, k->pub.name);
    write_u32(&w, (uint32_t)(DSKEYS_BLOB_HEADER_SIZE + 9 * half));
    write_blob_header(&w, &k->pub, DSKEYS_PRIVATE_BLOB, DSKEYS_PRIVATE_MAGIC);
    for (int i = 0; i < 7; i++) write_bytes(&w, parts[i], sizes[i]);
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

Arma_Error dskeys_save_signature(const Dskeys_Signature* s, Arena* arena, uint8_t** out, size_t* size)
{
    Writer w = writer_make(arena, 64 + 4 * s->key.modulus_size + s->key.name.length);
    TRY(write_public(&w, &s->key));
    for (int i = 0; i < 3; i++)
    {
        if (!s->sigs[i]) return ARMA_ERR_INVALID_DATA;
        write_u32(&w, (uint32_t)s->key.modulus_size);
        write_bytes(&w, s->sigs[i], s->key.modulus_size);
        if (i == 0) write_u32(&w, s->version);
    }
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

char* dskeys_key_file_name(Arena* arena, String_View authority)
{
    return arena_printf(arena, SV_FMT ".bikey", SV_ARG(authority));
}

char* dskeys_signature_file_name(Arena* arena, String_View pbo_file_name, String_View authority)
{
    return arena_printf(arena, SV_FMT "." SV_FMT ".bisign", SV_ARG(pbo_file_name), SV_ARG(authority));
}

bool dskeys_same_key(const Dskeys_Public_Key* a, const Dskeys_Public_Key* b)
{
    return sv_eq(a->name, b->name) && a->bits == b->bits && a->exponent == b->exponent &&
           a->modulus_size == b->modulus_size && memcmp(a->modulus, b->modulus, a->modulus_size) == 0;
}
