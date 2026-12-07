#include "arma/common.h"

#include <string.h>

Reader reader_make(uint8_t* data, size_t len)
{
    Reader r;
    memset(&r, 0, sizeof(r));
    r.data = data;
    r.len = data ? len : 0;
    return r;
}

void reader_fail(Reader* r, Arma_Error e)
{
    if (r->err == ARMA_OK) r->err = e;
}

size_t reader_remaining(Reader* r)
{
    return r->len - r->pos;
}

bool reader_at_end(Reader* r)
{
    return r->pos >= r->len;
}

uint8_t* reader_take(Reader* r, size_t n)
{
    if (r->err != ARMA_OK) return NULL;
    if (n > r->len - r->pos)
    {
        reader_fail(r, ARMA_ERR_UNEXPECTED_EOF);
        return NULL;
    }
    uint8_t* p = r->data + r->pos;
    r->pos += n;
    return p;
}

void reader_skip(Reader* r, size_t n)
{
    (void)reader_take(r, n);
}

void reader_seek(Reader* r, size_t pos)
{
    if (r->err != ARMA_OK) return;
    if (pos > r->len)
    {
        reader_fail(r, ARMA_ERR_UNEXPECTED_EOF);
        return;
    }
    r->pos = pos;
}

// Little-endian loads (x86 is little endian; memcpy keeps unaligned reads defined).
static uint64_t load_le(Reader* r, size_t n)
{
    uint8_t* b = reader_take(r, n);
    if (!b) return 0;
    uint64_t v = 0;
    memcpy(&v, b, n);
    return v;
}

uint8_t read_u8(Reader* r) { return (uint8_t)load_le(r, 1); }
int8_t read_i8(Reader* r) { return (int8_t)load_le(r, 1); }
uint16_t read_u16(Reader* r) { return (uint16_t)load_le(r, 2); }
int16_t read_i16(Reader* r) { return (int16_t)load_le(r, 2); }
uint32_t read_u24(Reader* r) { return (uint32_t)load_le(r, 3); }
uint32_t read_u32(Reader* r) { return (uint32_t)load_le(r, 4); }
int32_t read_i32(Reader* r) { return (int32_t)load_le(r, 4); }
uint64_t read_u64(Reader* r) { return load_le(r, 8); }
int64_t read_i64(Reader* r) { return (int64_t)load_le(r, 8); }
bool read_bool(Reader* r) { return read_u8(r) != 0; }

float read_f32(Reader* r)
{
    uint32_t bits = read_u32(r);
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

double read_f64(Reader* r)
{
    uint64_t bits = read_u64(r);
    double f;
    memcpy(&f, &bits, 8);
    return f;
}

void read_vec3(Reader* r, float out[3])
{
    out[0] = read_f32(r);
    out[1] = read_f32(r);
    out[2] = read_f32(r);
}

String_View read_cstring(Reader* r)
{
    if (r->err != ARMA_OK) return string_view(NULL, 0);
    size_t start = r->pos;
    uint8_t* nul = (uint8_t*)memchr(r->data + start, 0, r->len - start);
    if (!nul)
    {
        reader_fail(r, ARMA_ERR_UNEXPECTED_EOF);
        return string_view(NULL, 0);
    }
    size_t end = (size_t)(nul - r->data);
    r->pos = end + 1;
    return string_view((char*)r->data + start, end - start);
}

String_View read_fixed_string(Reader* r, size_t n)
{
    uint8_t* b = reader_take(r, n);
    if (!b) return string_view(NULL, 0);
    uint8_t* nul = (uint8_t*)memchr(b, 0, n);
    return string_view((char*)b, nul ? (size_t)(nul - b) : n);
}

bool reader_expect_magic(Reader* r, const char* magic)
{
    size_t n = strlen(magic);
    uint8_t* b = reader_take(r, n);
    if (!b) return false;
    if (memcmp(b, magic, n) != 0)
    {
        reader_fail(r, ARMA_ERR_BAD_MAGIC);
        return false;
    }
    return true;
}

bool reader_peek_magic(Reader* r, const char* magic)
{
    size_t n = strlen(magic);
    if (r->err != ARMA_OK || n > reader_remaining(r)) return false;
    return memcmp(r->data + r->pos, magic, n) == 0;
}

uint32_t read_compact_int(Reader* r)
{
    uint32_t result = 0;
    for (uint32_t shift = 0; shift < 35; shift += 7)
    {
        uint8_t b = read_u8(r);
        if (r->err != ARMA_OK) return 0;
        result |= (uint32_t)(b & 0x7f) << shift;
        if ((b & 0x80) == 0) return result;
    }
    reader_fail(r, ARMA_ERR_INVALID_DATA);
    return 0;
}

size_t reader_check_count(Reader* r, int64_t count, size_t min_elem_size)
{
    if (r->err != ARMA_OK) return 0;
    if (count < 0 || (min_elem_size > 0 && (uint64_t)count > reader_remaining(r) / min_elem_size))
    {
        reader_fail(r, ARMA_ERR_INVALID_DATA);
        return 0;
    }
    return (size_t)count;
}

size_t read_count(Reader* r, size_t min_elem_size)
{
    return reader_check_count(r, (int64_t)read_u32(r), min_elem_size);
}

void* reader_read_array(Reader* r, size_t n, size_t elem_size, Arena* arena)
{
    if (n == 0) return NULL;
    if (elem_size && n > reader_remaining(r) / elem_size)
    {
        reader_fail(r, ARMA_ERR_UNEXPECTED_EOF);
        return NULL;
    }
    uint8_t* b = reader_take(r, n * elem_size);
    if (!b) return NULL;
    return arena_copy(arena, b, n * elem_size);
}

void* reader_read_counted_array(Reader* r, size_t elem_size, Arena* arena, size_t* count)
{
    size_t n = read_count(r, elem_size);
    void* out = reader_read_array(r, n, elem_size, arena);
    *count = out ? n : 0;
    return out;
}
