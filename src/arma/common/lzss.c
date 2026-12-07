#include "arma/common.h"

#include <stdlib.h>
#include <string.h>

#define LZSS_FILL_START (LZSS_WINDOW - 18)

/*
Core decoder. Stops when `dst` is full (input_limit < 0) or when `input_limit` input bytes have been read.
Writes bytes written and bytes consumed (including the checksum unless `checksum == LZSS_CHECKSUM_NONE`).
*/
static Arma_Error lzss_decode(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_len, long long input_limit,
                              Lzss_Checksum checksum, size_t* written, size_t* consumed)
{
    uint8_t window[LZSS_WINDOW];
    memset(window, ' ', LZSS_FILL_START);
    memset(window + LZSS_FILL_START, 0, LZSS_WINDOW - LZSS_FILL_START);
    size_t wpos = LZSS_FILL_START;
    size_t ip = 0, op = 0;
    uint32_t flags = 0;
    int32_t sum = 0;
    size_t limit = input_limit < 0 ? src_len : (size_t)input_limit;
    bool fill_dst = input_limit < 0;
    Arma_Error err = ARMA_OK;

    for (;;)
    {
        if (fill_dst)
        {
            if (op >= dst_len) break;
        }
        else
        {
            if (ip >= limit) break;
        }
        flags >>= 1;
        if ((flags & 0x100) == 0)
        {
            if (ip >= limit) { err = ARMA_ERR_UNEXPECTED_EOF; goto done; }
            flags = (uint32_t)src[ip] | 0xff00;
            ip++;
            if (!fill_dst && ip >= limit) break;
        }
        if (flags & 1)
        {
            if (ip >= limit) { err = ARMA_ERR_UNEXPECTED_EOF; goto done; }
            uint8_t c = src[ip++];
            if (op >= dst_len) { err = ARMA_ERR_DECOMPRESSION_FAILED; goto done; }
            dst[op++] = c;
            sum += checksum == LZSS_CHECKSUM_SIGNED ? (int32_t)(int8_t)c : (int32_t)c;
            window[wpos] = c;
            wpos = (wpos + 1) & (LZSS_WINDOW - 1);
        }
        else
        {
            if (ip + 2 > limit) { err = ARMA_ERR_UNEXPECTED_EOF; goto done; }
            size_t b0 = src[ip], b1 = src[ip + 1];
            ip += 2;
            size_t rpos = b0 | (b1 & 0xf0) << 4;
            size_t length = (b1 & 0x0f) + 3;
            if (op + length > dst_len) { err = ARMA_ERR_DECOMPRESSION_FAILED; goto done; }
            // Matches are relative to the current window position.
            rpos = wpos - rpos;
            for (size_t k = 0; k < length; k++)
            {
                uint8_t c = window[rpos & (LZSS_WINDOW - 1)];
                rpos++;
                dst[op++] = c;
                sum += checksum == LZSS_CHECKSUM_SIGNED ? (int32_t)(int8_t)c : (int32_t)c;
                window[wpos] = c;
                wpos = (wpos + 1) & (LZSS_WINDOW - 1);
            }
        }
    }

    if (checksum != LZSS_CHECKSUM_NONE)
    {
        if (ip + 4 > src_len) { err = ARMA_ERR_UNEXPECTED_EOF; goto done; }
        int32_t stored;
        memcpy(&stored, src + ip, 4);
        ip += 4;
        if (stored != sum) { err = ARMA_ERR_CHECKSUM_MISMATCH; goto done; }
    }
done:
    *written = op;
    *consumed = ip;
    return err;
}

Arma_Error lzss_decompress(Arena* arena, const uint8_t* src, size_t src_len, size_t expected_size, Lzss_Checksum checksum,
                           uint8_t** out, size_t* consumed)
{
    *out = NULL;
    *consumed = 0;
    uint8_t* buf = (uint8_t*)arena_alloc_raw(arena, expected_size);
    size_t written, used;
    Arma_Error err = lzss_decode(src, src_len, buf, expected_size, -1, checksum, &written, &used);
    if (err != ARMA_OK) return err;
    *out = buf;
    *consumed = used;
    return ARMA_OK;
}

Arma_Error lzss_decompress_unknown_size(Arena* arena, const uint8_t* src, size_t src_len, Lzss_Checksum checksum,
                                        uint8_t** out, size_t* out_len)
{
    *out = NULL;
    *out_len = 0;
    if (src_len < 4) return ARMA_ERR_UNEXPECTED_EOF;
    // An LZSS token is at most 2 input bytes for 18 output bytes, so this bounds the output size.
    size_t cap = (src_len - 4) * 9 + 18;
    uint8_t* buf = (uint8_t*)malloc(cap);
    if (!buf) return ARMA_ERR_INVALID_DATA;
    size_t written, used;
    Arma_Error err = lzss_decode(src, src_len, buf, cap, (long long)(src_len - 4), checksum, &written, &used);
    if (err == ARMA_OK)
    {
        *out = (uint8_t*)arena_copy(arena, buf, written);
        *out_len = written;
    }
    free(buf);
    return err;
}

#define LZSS_MIN_MATCH 3
#define LZSS_MAX_MATCH 18
#define LZSS_HASH_SIZE (1 << 14)
#define LZSS_MAX_CHAIN 64

static size_t lzss_hash3(const uint8_t* s, size_t i)
{
    return (((uint32_t)s[i] << 10) ^ ((uint32_t)s[i + 1] << 5) ^ (uint32_t)s[i + 2]) & (LZSS_HASH_SIZE - 1);
}

// head/prev hold source positions + 1 (0 = none).
static void lzss_insert(const uint8_t* s, size_t len, int32_t* head, int32_t* prev, size_t i)
{
    if (i + LZSS_MIN_MATCH <= len)
    {
        size_t h = lzss_hash3(s, i);
        prev[i] = head[h];
        head[h] = (int32_t)(i + 1);
    }
}

void lzss_compress(Arena* arena, const uint8_t* src, size_t src_len, Lzss_Checksum checksum, uint8_t** out, size_t* out_len)
{
    Writer w = writer_make(arena, src_len + src_len / 8 + 16);
    int32_t* head = (int32_t*)calloc(LZSS_HASH_SIZE, sizeof(int32_t));
    int32_t* prev = (int32_t*)calloc(src_len + 1, sizeof(int32_t));
    if (!head || !prev) abort();

    int32_t sum = 0;
    for (size_t k = 0; k < src_len; k++)
    {
        sum += checksum == LZSS_CHECKSUM_SIGNED ? (int32_t)(int8_t)src[k] : (int32_t)src[k];
    }

    // The window starts filled with spaces, which the decoder can match against at the start. We do not use
    // that, so every match refers to real earlier output (distance 1..4095 back).
    size_t i = 0;
    while (i < src_len)
    {
        size_t flag_index = w.len;
        write_u8(&w, 0);
        uint8_t flags = 0;
        for (int bit = 0; bit < 8; bit++)
        {
            if (i >= src_len) break;
            size_t best_len = 0, best_dist = 0;
            if (i + LZSS_MIN_MATCH <= src_len)
            {
                int32_t cand = head[lzss_hash3(src, i)];
                int chain = 0;
                while (cand != 0 && chain < LZSS_MAX_CHAIN)
                {
                    size_t p = (size_t)cand - 1;
                    size_t dist = i - p;
                    if (dist >= LZSS_WINDOW - LZSS_MAX_MATCH) break;
                    size_t l = 0;
                    size_t maxl = src_len - i < LZSS_MAX_MATCH ? src_len - i : LZSS_MAX_MATCH;
                    while (l < maxl && src[p + l] == src[i + l]) l++;
                    if (l > best_len)
                    {
                        best_len = l;
                        best_dist = dist;
                        if (l == LZSS_MAX_MATCH) break;
                    }
                    cand = prev[p];
                    chain++;
                }
            }
            if (best_len >= LZSS_MIN_MATCH)
            {
                // The decoder computes the source as (window_pos - stored) & 4095, so store the distance.
                write_u8(&w, (uint8_t)(best_dist & 0xff));
                write_u8(&w, (uint8_t)(((best_dist >> 4) & 0xf0) | (best_len - LZSS_MIN_MATCH)));
                for (size_t k = 0; k < best_len; k++) lzss_insert(src, src_len, head, prev, i + k);
                i += best_len;
            }
            else
            {
                flags |= (uint8_t)(1u << bit);
                write_u8(&w, src[i]);
                lzss_insert(src, src_len, head, prev, i);
                i++;
            }
        }
        w.buf[flag_index] = flags;
    }

    if (checksum != LZSS_CHECKSUM_NONE) write_i32(&w, sum);
    free(head);
    free(prev);
    *out = w.buf;
    *out_len = w.len;
}
