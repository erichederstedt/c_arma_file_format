#include "utils/sha1.h"

#include <string.h>

#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static void sha1_block(Sha1* s, const uint8_t* p)
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
    {
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | (uint32_t)p[i * 4 + 3];
    }
    for (int i = 16; i < 80; i++) w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    uint32_t a = s->state[0], b = s->state[1], c = s->state[2], d = s->state[3], e = s->state[4];
    for (int i = 0; i < 80; i++)
    {
        uint32_t f, k;
        if (i < 20)
        {
            f = (b & c) | (~b & d);
            k = 0x5A827999;
        }
        else if (i < 40)
        {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1;
        }
        else if (i < 60)
        {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDC;
        }
        else
        {
            f = b ^ c ^ d;
            k = 0xCA62C1D6;
        }
        uint32_t t = ROL(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = ROL(b, 30);
        b = a;
        a = t;
    }
    s->state[0] += a;
    s->state[1] += b;
    s->state[2] += c;
    s->state[3] += d;
    s->state[4] += e;
}

void sha1_init(Sha1* s)
{
    memset(s, 0, sizeof(*s));
    s->state[0] = 0x67452301;
    s->state[1] = 0xEFCDAB89;
    s->state[2] = 0x98BADCFE;
    s->state[3] = 0x10325476;
    s->state[4] = 0xC3D2E1F0;
}

void sha1_update(Sha1* s, const void* data, size_t size)
{
    const uint8_t* p = (const uint8_t*)data;
    s->length += size;
    if (s->block_used > 0)
    {
        size_t n = 64 - s->block_used < size ? 64 - s->block_used : size;
        memcpy(s->block + s->block_used, p, n);
        s->block_used += n;
        p += n;
        size -= n;
        if (s->block_used < 64) return;
        sha1_block(s, s->block);
        s->block_used = 0;
    }
    while (size >= 64)
    {
        sha1_block(s, p);
        p += 64;
        size -= 64;
    }
    memcpy(s->block, p, size);
    s->block_used = size;
}

void sha1_final(Sha1* s, uint8_t digest[SHA1_DIGEST_SIZE])
{
    uint64_t bits = s->length * 8;
    uint8_t pad = 0x80;
    sha1_update(s, &pad, 1);
    pad = 0;
    while (s->block_used != 56) sha1_update(s, &pad, 1);
    uint8_t len[8];
    for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha1_update(s, len, 8);
    for (int i = 0; i < 5; i++)
    {
        digest[i * 4] = (uint8_t)(s->state[i] >> 24);
        digest[i * 4 + 1] = (uint8_t)(s->state[i] >> 16);
        digest[i * 4 + 2] = (uint8_t)(s->state[i] >> 8);
        digest[i * 4 + 3] = (uint8_t)s->state[i];
    }
}

void sha1(const void* data, size_t size, uint8_t digest[SHA1_DIGEST_SIZE])
{
    Sha1 s;
    sha1_init(&s);
    sha1_update(&s, data, size);
    sha1_final(&s, digest);
}
