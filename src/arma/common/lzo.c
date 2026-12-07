#include "arma/common.h"

#include <stdlib.h>
#include <string.h>

/*
LZO1X decompression, the "safe" variant: every read and write is bounds-checked. Positions are signed so that
a match pointing before the output is caught instead of wrapping.
*/

typedef enum Lzo_State
{
    LZO_LITERAL_RUN,       // B_3 in the reference: read an instruction expecting a literal run
    LZO_FIRST_LITERAL_RUN, // after a literal run: short matches use the M2 + 1 offset form
    LZO_MATCH,             // `t` holds an instruction >= 16 (or < 16 after match_next)
    LZO_MATCH_DONE,        // copy 0-3 trailing literals coded in the last instruction
    LZO_MATCH_NEXT,
} Lzo_State;

// Reads a run length: zero bytes each add 255, then the final byte plus `base`.
static bool lzo_ext_len(const uint8_t* src, long long src_len, long long* ip, long long base, long long* out)
{
    long long n = 0;
    for (;;)
    {
        if (*ip >= src_len) return false;
        if (src[*ip] != 0) break;
        n += 255;
        (*ip)++;
    }
    n += base + src[*ip];
    (*ip)++;
    *out = n;
    return true;
}

// Copies `n` bytes from `dst[m..]` to `dst[op..]`, byte by byte (the ranges may overlap).
static bool lzo_copy_match(uint8_t* dst, long long dst_len, long long* op, long long m, long long n)
{
    if (m < 0 || m >= *op || *op + n > dst_len) return false;
    for (long long k = 0; k < n; k++) dst[*op + k] = dst[m + k];
    *op += n;
    return true;
}

Arma_Error lzo1x_decompress(const uint8_t* src, size_t src_len_u, uint8_t* dst, size_t dst_len_u, size_t* consumed)
{
    long long src_len = (long long)src_len_u, dst_len = (long long)dst_len_u;
    long long ip = 0, op = 0, t = 0;
    Lzo_State state = LZO_LITERAL_RUN;
    Arma_Error err = ARMA_OK;

    if (src_len == 0)
    {
        *consumed = 0;
        return ARMA_ERR_UNEXPECTED_EOF;
    }

#define LZO_FAIL(e) do { err = (e); goto done; } while (0)

    if (src[0] > 17)
    {
        t = (long long)src[0] - 17;
        ip = 1;
        if (t < 4)
        {
            state = LZO_MATCH_NEXT;
        }
        else
        {
            if (ip + t > src_len) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
            if (op + t > dst_len) LZO_FAIL(ARMA_ERR_DECOMPRESSION_FAILED);
            memcpy(dst + op, src + ip, (size_t)t);
            ip += t;
            op += t;
            state = LZO_FIRST_LITERAL_RUN;
        }
    }

    for (;;)
    {
        switch (state)
        {
        case LZO_LITERAL_RUN:
        {
            if (ip >= src_len) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
            t = src[ip++];
            if (t >= 16)
            {
                state = LZO_MATCH;
                continue;
            }
            if (t == 0)
            {
                long long n;
                if (!lzo_ext_len(src, src_len, &ip, 15, &n)) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
                t = n;
            }
            long long n = t + 3;
            if (ip + n > src_len) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
            if (op + n > dst_len) LZO_FAIL(ARMA_ERR_DECOMPRESSION_FAILED);
            memcpy(dst + op, src + ip, (size_t)n);
            ip += n;
            op += n;
            state = LZO_FIRST_LITERAL_RUN;
        } break;

        case LZO_FIRST_LITERAL_RUN:
        {
            if (ip >= src_len) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
            t = src[ip++];
            if (t >= 16)
            {
                state = LZO_MATCH;
                continue;
            }
            if (ip >= src_len) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
            long long m = op - (1 + 0x0800) - (t >> 2) - ((long long)src[ip] << 2);
            ip++;
            if (!lzo_copy_match(dst, dst_len, &op, m, 3)) LZO_FAIL(ARMA_ERR_DECOMPRESSION_FAILED);
            state = LZO_MATCH_DONE;
        } break;

        case LZO_MATCH:
        {
            if (t >= 64)
            {
                if (ip >= src_len) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
                long long m = op - 1 - ((t >> 2) & 7) - ((long long)src[ip] << 3);
                ip++;
                long long n = (t >> 5) - 1 + 2;
                if (!lzo_copy_match(dst, dst_len, &op, m, n)) LZO_FAIL(ARMA_ERR_DECOMPRESSION_FAILED);
            }
            else if (t >= 32)
            {
                long long n = t & 31;
                if (n == 0)
                {
                    if (!lzo_ext_len(src, src_len, &ip, 31, &n)) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
                }
                if (ip + 2 > src_len) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
                long long m = op - 1 - (((long long)src[ip] >> 2) + ((long long)src[ip + 1] << 6));
                ip += 2;
                if (!lzo_copy_match(dst, dst_len, &op, m, n + 2)) LZO_FAIL(ARMA_ERR_DECOMPRESSION_FAILED);
            }
            else if (t >= 16)
            {
                long long m = op - ((t & 8) << 11);
                long long n = t & 7;
                if (n == 0)
                {
                    if (!lzo_ext_len(src, src_len, &ip, 7, &n)) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
                }
                if (ip + 2 > src_len) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
                m -= ((long long)src[ip] >> 2) + ((long long)src[ip + 1] << 6);
                ip += 2;
                if (m == op)
                {
                    // End of stream marker.
                    if (op != dst_len) LZO_FAIL(ARMA_ERR_DECOMPRESSION_FAILED);
                    goto done;
                }
                m -= 0x4000;
                if (!lzo_copy_match(dst, dst_len, &op, m, n + 2)) LZO_FAIL(ARMA_ERR_DECOMPRESSION_FAILED);
            }
            else
            {
                if (ip >= src_len) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
                long long m = op - 1 - (t >> 2) - ((long long)src[ip] << 2);
                ip++;
                if (!lzo_copy_match(dst, dst_len, &op, m, 2)) LZO_FAIL(ARMA_ERR_DECOMPRESSION_FAILED);
            }
            state = LZO_MATCH_DONE;
        } break;

        case LZO_MATCH_DONE:
        {
            // The low 2 bits of the second-to-last instruction byte give 0-3 trailing literals.
            t = src[ip - 2] & 3;
            state = t == 0 ? LZO_LITERAL_RUN : LZO_MATCH_NEXT;
        } break;

        case LZO_MATCH_NEXT:
        {
            if (ip + t + 1 > src_len) LZO_FAIL(ARMA_ERR_UNEXPECTED_EOF);
            if (op + t > dst_len) LZO_FAIL(ARMA_ERR_DECOMPRESSION_FAILED);
            memcpy(dst + op, src + ip, (size_t)t);
            ip += t;
            op += t;
            t = src[ip++];
            state = LZO_MATCH;
        } break;
        }
    }
#undef LZO_FAIL
done:
    *consumed = (size_t)ip;
    return err;
}

void lzo1x_store(Arena* arena, const uint8_t* src, size_t n, uint8_t** out, size_t* out_len)
{
    Writer w = writer_make(arena, n + n / 255 + 16);
    if (n > 0)
    {
        if (n <= 238)
        {
            write_u8(&w, (uint8_t)(n + 17));
        }
        else
        {
            // Literal run instruction 0 with extended length: t = 15 + ext, run = t + 3.
            write_u8(&w, 0);
            size_t rest = n - 3 - 15;
            while (rest > 255)
            {
                write_u8(&w, 0);
                rest -= 255;
            }
            write_u8(&w, (uint8_t)rest);
        }
        write_bytes(&w, src, n);
    }
    // End marker: M4 instruction with distance 0.
    write_u8(&w, 0x11);
    write_u8(&w, 0);
    write_u8(&w, 0);
    *out = w.buf;
    *out_len = w.len;
}

#define D_BITS 14
#define D_MASK ((1 << D_BITS) - 1)
#define D_HIGH ((D_MASK >> 1) + 1)
#define M2_MAX_LEN 8
#define M4_MAX_LEN 9
#define M2_MAX_OFFSET 0x0800
#define M3_MAX_OFFSET 0x4000
#define M4_MAX_OFFSET 0xBFFF
#define M3_MARKER 32
#define M4_MARKER 16

// Appends the length of a literal run (the bytes follow), coded as after a match.
static void lzo_run_length(Writer* w, size_t t)
{
    if (t <= 3)
    {
        w->buf[w->len - 2] |= (uint8_t)t;
    }
    else if (t <= 18)
    {
        write_u8(w, (uint8_t)(t - 3));
    }
    else
    {
        size_t tt = t - 18;
        write_u8(w, 0);
        while (tt > 255)
        {
            tt -= 255;
            write_u8(w, 0);
        }
        write_u8(w, (uint8_t)tt);
    }
}

void lzo1x_compress(Arena* arena, const uint8_t* src, size_t n, uint8_t** out, size_t* out_len)
{
    Writer w = writer_make(arena, n + n / 16 + 64 + 3);
    size_t t = n; // literals left for the tail
    if (n > M2_MAX_LEN + 5)
    {
        uint32_t* dict = (uint32_t*)calloc((size_t)1 << D_BITS, sizeof(uint32_t));
        if (!dict) abort();
        size_t ip_end = n - M2_MAX_LEN - 5;
        size_t ii = 0;
        size_t ip = 4;
        for (;;)
        {
            const uint8_t* p = src + ip;
            size_t dindex = ((0x21 * ((((((uint32_t)p[3] << 5) ^ p[2]) << 6) ^ p[1]) << 5 ^ p[0])) >> 5) & D_MASK;
            size_t m_pos = dict[dindex];
            size_t m_off = ip - m_pos;
            bool found = false;
            if (m_off > 0 && m_off <= M4_MAX_OFFSET)
            {
                if (m_off <= M2_MAX_OFFSET || src[m_pos + 3] == p[3])
                {
                    found = true;
                }
                else
                {
                    dindex = (dindex & (D_MASK & 0x7FF)) ^ (D_HIGH | 0x1F);
                    m_pos = dict[dindex];
                    m_off = ip - m_pos;
                    found = m_off > 0 && m_off <= M4_MAX_OFFSET && (m_off <= M2_MAX_OFFSET || src[m_pos + 3] == p[3]);
                }
            }
            bool two = found && src[m_pos] == p[0] && src[m_pos + 1] == p[1];
            if (!two || src[m_pos + 2] != p[2])
            {
                // A literal.
                dict[dindex] = (uint32_t)ip;
                ip++;
                if (ip >= ip_end) break;
                continue;
            }
            // A match: first the pending literals.
            dict[dindex] = (uint32_t)ip;
            if (ip > ii)
            {
                lzo_run_length(&w, ip - ii);
                write_bytes(&w, src + ii, ip - ii);
                ii = ip;
            }
            ip += 3;
            bool is_short = false;
            for (size_t k = 3; k < 9; k++)
            {
                if (src[m_pos + k] != src[ip])
                {
                    is_short = true;
                    break;
                }
                ip++;
            }
            if (is_short)
            {
                // 3 to 8 bytes
                size_t m_len = ip - ii;
                if (m_off <= M2_MAX_OFFSET)
                {
                    size_t o = m_off - 1;
                    write_u8(&w, (uint8_t)((m_len - 1) << 5 | (o & 7) << 2));
                    write_u8(&w, (uint8_t)(o >> 3));
                }
                else if (m_off <= M3_MAX_OFFSET)
                {
                    size_t o = m_off - 1;
                    write_u8(&w, (uint8_t)(M3_MARKER | (m_len - 2)));
                    write_u8(&w, (uint8_t)((o & 63) << 2));
                    write_u8(&w, (uint8_t)(o >> 6));
                }
                else
                {
                    size_t o = m_off - 0x4000;
                    write_u8(&w, (uint8_t)(M4_MARKER | ((o & 0x4000) >> 11) | (m_len - 2)));
                    write_u8(&w, (uint8_t)((o & 63) << 2));
                    write_u8(&w, (uint8_t)(o >> 6));
                }
            }
            else
            {
                size_t m = m_pos + M2_MAX_LEN + 1;
                while (ip < n && src[m] == src[ip])
                {
                    m++;
                    ip++;
                }
                size_t m_len = ip - ii;
                size_t o;
                long long extra = -1;
                if (m_off <= M3_MAX_OFFSET)
                {
                    o = m_off - 1;
                    if (m_len <= 33)
                    {
                        write_u8(&w, (uint8_t)(M3_MARKER | (m_len - 2)));
                    }
                    else
                    {
                        write_u8(&w, M3_MARKER);
                        extra = (long long)(m_len - 33);
                    }
                }
                else
                {
                    o = m_off - 0x4000;
                    if (m_len <= M4_MAX_LEN)
                    {
                        write_u8(&w, (uint8_t)(M4_MARKER | ((o & 0x4000) >> 11) | (m_len - 2)));
                    }
                    else
                    {
                        write_u8(&w, (uint8_t)(M4_MARKER | ((o & 0x4000) >> 11)));
                        extra = (long long)(m_len - M4_MAX_LEN);
                    }
                }
                if (extra >= 0)
                {
                    while (extra > 255)
                    {
                        extra -= 255;
                        write_u8(&w, 0);
                    }
                    write_u8(&w, (uint8_t)extra);
                }
                write_u8(&w, (uint8_t)((o & 63) << 2));
                write_u8(&w, (uint8_t)(o >> 6));
            }
            ii = ip;
            if (ip >= ip_end) break;
        }
        t = n - ii;
        free(dict);
    }
    if (t > 0)
    {
        if (w.len == 0 && t <= 238)
        {
            write_u8(&w, (uint8_t)(17 + t));
        }
        else
        {
            lzo_run_length(&w, t);
        }
        write_bytes(&w, src + n - t, t);
    }
    write_u8(&w, M4_MARKER | 1);
    write_u8(&w, 0);
    write_u8(&w, 0);
    *out = w.buf;
    *out_len = w.len;
}
