#include "arma/common.h"

#include <string.h>

uint8_t* read_compressed(Reader* r, size_t expected_size, bool force, Arena* arena)
{
    if (r->err != ARMA_OK || expected_size == 0) return NULL;
    if (r->lzo)
    {
        bool compressed = expected_size >= 1024 || force;
        if (r->compression_flag) compressed = read_bool(r);
        if (!compressed) return reader_take(r, expected_size);
        if (r->err != ARMA_OK) return NULL;
        uint8_t* out = (uint8_t*)arena_alloc_raw(arena, expected_size);
        size_t used;
        Arma_Error e = lzo1x_decompress(r->data + r->pos, reader_remaining(r), out, expected_size, &used);
        if (e != ARMA_OK)
        {
            reader_fail(r, e);
            return NULL;
        }
        r->pos += used;
        return out;
    }

    if (expected_size < 1024 && !force) return reader_take(r, expected_size);
    // LZSS never shrinks below 1/9 of its output, so a size far above what is left must be corrupt.
    if (expected_size / 9 > reader_remaining(r))
    {
        reader_fail(r, ARMA_ERR_INVALID_DATA);
        return NULL;
    }
    uint8_t* out;
    size_t used;
    Arma_Error e = lzss_decompress(arena, r->data + r->pos, reader_remaining(r), expected_size, LZSS_CHECKSUM_UNSIGNED, &out, &used);
    if (e != ARMA_OK)
    {
        reader_fail(r, e);
        return NULL;
    }
    r->pos += used;
    return out;
}

void* read_compressed_array_n(Reader* r, size_t n, size_t elem_size, Arena* arena)
{
    if (n == 0 || r->err != ARMA_OK) return NULL;
    // Guards against absurd counts: compressed data cannot expand more than ~1:256 (LZO) here.
    if (n > (reader_remaining(r) + 1) * 256 / elem_size + 1024)
    {
        reader_fail(r, ARMA_ERR_INVALID_DATA);
        return NULL;
    }
    uint8_t* data = read_compressed(r, n * elem_size, false, arena);
    if (!data) return NULL;
    // A raw block points into the input: copy it so the result is always the caller's.
    if (data >= r->data && data < r->data + r->len) return arena_copy(arena, data, n * elem_size);
    return data;
}

void* read_compressed_array(Reader* r, size_t elem_size, Arena* arena, size_t* count)
{
    *count = 0;
    int32_t n = read_i32(r);
    if (n < 0)
    {
        reader_fail(r, ARMA_ERR_INVALID_DATA);
        return NULL;
    }
    void* out = read_compressed_array_n(r, (size_t)n, elem_size, arena);
    if (out) *count = (size_t)n;
    return out;
}

void* read_condensed_array(Reader* r, size_t elem_size, Arena* arena, size_t* count)
{
    *count = 0;
    int32_t n = read_i32(r);
    if (n < 0)
    {
        reader_fail(r, ARMA_ERR_INVALID_DATA);
        return NULL;
    }
    if (read_bool(r))
    {
        uint8_t* b = reader_take(r, elem_size);
        if (!b) return NULL;
        if (n > (1 << 28))
        {
            reader_fail(r, ARMA_ERR_INVALID_DATA);
            return NULL;
        }
        if (n == 0) return NULL;
        uint8_t* out = (uint8_t*)arena_alloc_raw(arena, (size_t)n * elem_size);
        for (int32_t i = 0; i < n; i++) memcpy(out + (size_t)i * elem_size, b, elem_size);
        *count = (size_t)n;
        return out;
    }
    void* out = read_compressed_array_n(r, (size_t)n, elem_size, arena);
    if (out) *count = (size_t)n;
    return out;
}
