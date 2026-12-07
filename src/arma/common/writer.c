#include "arma/common.h"

#include <string.h>

Writer writer_make(Arena* arena, size_t capacity)
{
    Writer w;
    memset(&w, 0, sizeof(w));
    w.arena = arena;
    if (capacity) ARRAY_RESERVE(arena, w.buf, w.cap, capacity);
    return w;
}

void write_bytes(Writer* w, const void* data, size_t n)
{
    if (n == 0) return;
    ARRAY_RESERVE(w->arena, w->buf, w->cap, w->len + n);
    memcpy(w->buf + w->len, data, n);
    w->len += n;
}

void write_u8(Writer* w, uint8_t v) { write_bytes(w, &v, 1); }
void write_i8(Writer* w, int8_t v) { write_bytes(w, &v, 1); }
void write_u16(Writer* w, uint16_t v) { write_bytes(w, &v, 2); }
void write_i16(Writer* w, int16_t v) { write_bytes(w, &v, 2); }
void write_u32(Writer* w, uint32_t v) { write_bytes(w, &v, 4); }
void write_i32(Writer* w, int32_t v) { write_bytes(w, &v, 4); }
void write_u64(Writer* w, uint64_t v) { write_bytes(w, &v, 8); }
void write_f32(Writer* w, float v) { write_bytes(w, &v, 4); }
void write_bool(Writer* w, bool v) { write_u8(w, v ? 1 : 0); }

void write_u24(Writer* w, uint32_t v)
{
    uint8_t b[3] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16) };
    write_bytes(w, b, 3);
}

void write_vec3(Writer* w, const float v[3])
{
    write_bytes(w, v, 12);
}

void write_sv(Writer* w, String_View s)
{
    write_bytes(w, s.buffer, s.length);
}

void write_str(Writer* w, const char* s)
{
    write_bytes(w, s, strlen(s));
}

void write_cstring(Writer* w, String_View s)
{
    write_sv(w, s);
    write_u8(w, 0);
}

void write_fixed_string(Writer* w, String_View s, size_t n)
{
    size_t k = s.length < n ? s.length : n;
    write_bytes(w, s.buffer, k);
    write_zeros(w, n - k);
}

void write_zeros(Writer* w, size_t n)
{
    if (n == 0) return;
    ARRAY_RESERVE(w->arena, w->buf, w->cap, w->len + n);
    memset(w->buf + w->len, 0, n);
    w->len += n;
}

void write_compact_int(Writer* w, uint32_t v)
{
    for (;;)
    {
        uint8_t b = (uint8_t)(v & 0x7f);
        v >>= 7;
        if (v == 0)
        {
            write_u8(w, b);
            return;
        }
        write_u8(w, b | 0x80);
    }
}

void writer_patch_u32(Writer* w, size_t at, uint32_t v)
{
    if (at + 4 > w->len) return;
    memcpy(w->buf + at, &v, 4);
}

void write_compressed(Writer* w, const void* data, size_t size, bool force)
{
    if (size == 0) return;
    bool compressed = size >= 1024 || force;
    if (w->lzo && w->compression_flag) write_bool(w, compressed);
    if (!compressed)
    {
        write_bytes(w, data, size);
        return;
    }
    // The packed copy is temporary: it comes from a scratch arena.
    Arena scratch = { 0 };
    uint8_t* packed;
    size_t packed_len;
    if (w->lzo)
        lzo1x_compress(&scratch, (const uint8_t*)data, size, &packed, &packed_len);
    else
        lzss_compress(&scratch, (const uint8_t*)data, size, LZSS_CHECKSUM_UNSIGNED, &packed, &packed_len);
    write_bytes(w, packed, packed_len);
    arena_free(&scratch);
}

void write_counted_compressed_array(Writer* w, const void* data, size_t count, size_t elem_size)
{
    write_i32(w, (int32_t)count);
    write_compressed(w, data, count * elem_size, false);
}
