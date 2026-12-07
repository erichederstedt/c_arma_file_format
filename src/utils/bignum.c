#include "utils/bignum.h"

#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

// Largest modulus (in limbs) for Montgomery arithmetic: its R^2 has 2 * s + 1 limbs.
#define MONT_MAX ((BN_MAX_LIMBS - 2) / 2)

static void normalize(Bn* a)
{
    while (a->n > 0 && a->d[a->n - 1] == 0) a->n--;
}

void bn_zero(Bn* a)
{
    a->n = 0;
}

void bn_set_u32(Bn* a, uint32_t v)
{
    a->d[0] = v;
    a->n = v ? 1 : 0;
}

bool bn_from_le(Bn* a, const uint8_t* bytes, size_t size)
{
    while (size > 0 && bytes[size - 1] == 0) size--;
    if (size > (size_t)BN_MAX_LIMBS * 4) return false;
    a->n = (int)((size + 3) / 4);
    memset(a->d, 0, (size_t)a->n * 4);
    for (size_t i = 0; i < size; i++) a->d[i / 4] |= (uint32_t)bytes[i] << (8 * (i % 4));
    return true;
}

bool bn_from_be(Bn* a, const uint8_t* bytes, size_t size)
{
    while (size > 0 && bytes[0] == 0) bytes++, size--;
    if (size > (size_t)BN_MAX_LIMBS * 4) return false;
    a->n = (int)((size + 3) / 4);
    memset(a->d, 0, (size_t)a->n * 4);
    for (size_t i = 0; i < size; i++) a->d[i / 4] |= (uint32_t)bytes[size - 1 - i] << (8 * (i % 4));
    return true;
}

bool bn_to_le(const Bn* a, uint8_t* bytes, size_t size)
{
    if ((size_t)(bn_bits(a) + 7) / 8 > size) return false;
    for (size_t i = 0; i < size; i++)
        bytes[i] = i / 4 < (size_t)a->n ? (uint8_t)(a->d[i / 4] >> (8 * (i % 4))) : 0;
    return true;
}

bool bn_to_be(const Bn* a, uint8_t* bytes, size_t size)
{
    if (!bn_to_le(a, bytes, size)) return false;
    for (size_t i = 0; i < size / 2; i++)
    {
        uint8_t t = bytes[i];
        bytes[i] = bytes[size - 1 - i];
        bytes[size - 1 - i] = t;
    }
    return true;
}

int bn_bits(const Bn* a)
{
    if (a->n == 0) return 0;
    uint32_t top = a->d[a->n - 1];
    int bits = 0;
    while (top) bits++, top >>= 1;
    return (a->n - 1) * 32 + bits;
}

bool bn_bit(const Bn* a, int i)
{
    if (i < 0 || i / 32 >= a->n) return false;
    return (a->d[i / 32] >> (i % 32)) & 1;
}

bool bn_is_zero(const Bn* a)
{
    return a->n == 0;
}

bool bn_is_odd(const Bn* a)
{
    return a->n > 0 && (a->d[0] & 1);
}

int bn_cmp(const Bn* a, const Bn* b)
{
    if (a->n != b->n) return a->n < b->n ? -1 : 1;
    for (int i = a->n - 1; i >= 0; i--)
        if (a->d[i] != b->d[i]) return a->d[i] < b->d[i] ? -1 : 1;
    return 0;
}

void bn_add(Bn* r, const Bn* a, const Bn* b)
{
    if (a->n < b->n)
    {
        const Bn* t = a;
        a = b;
        b = t;
    }
    int n = a->n;
    uint64_t c = 0;
    for (int i = 0; i < n; i++)
    {
        c += (uint64_t)a->d[i] + (i < b->n ? b->d[i] : 0);
        r->d[i] = (uint32_t)c;
        c >>= 32;
    }
    r->n = n;
    if (c && n < BN_MAX_LIMBS) r->d[r->n++] = (uint32_t)c;
}

void bn_sub(Bn* r, const Bn* a, const Bn* b)
{
    int64_t borrow = 0;
    for (int i = 0; i < a->n; i++)
    {
        int64_t v = (int64_t)a->d[i] - (i < b->n ? b->d[i] : 0) - borrow;
        borrow = v < 0;
        r->d[i] = (uint32_t)(v + (borrow << 32));
    }
    r->n = a->n;
    normalize(r);
}

void bn_add_u32(Bn* r, const Bn* a, uint32_t v)
{
    Bn b;
    bn_set_u32(&b, v);
    bn_add(r, a, &b);
}

void bn_sub_u32(Bn* r, const Bn* a, uint32_t v)
{
    Bn b;
    bn_set_u32(&b, v);
    bn_sub(r, a, &b);
}

void bn_mul(Bn* r, const Bn* a, const Bn* b)
{
    Bn t;
    Bn* out = (r == a || r == b) ? &t : r;
    int n = a->n + b->n;
    if (n > BN_MAX_LIMBS) n = BN_MAX_LIMBS;
    memset(out->d, 0, (size_t)n * 4);
    for (int i = 0; i < a->n; i++)
    {
        uint64_t c = 0;
        uint64_t ai = a->d[i];
        for (int j = 0; j < b->n && i + j < BN_MAX_LIMBS; j++)
        {
            c += out->d[i + j] + ai * b->d[j];
            out->d[i + j] = (uint32_t)c;
            c >>= 32;
        }
        if (i + b->n < BN_MAX_LIMBS) out->d[i + b->n] = (uint32_t)c;
    }
    out->n = n;
    normalize(out);
    if (out != r) *r = *out;
}

void bn_mul_u32(Bn* r, const Bn* a, uint32_t v)
{
    uint64_t c = 0;
    int n = a->n;
    for (int i = 0; i < n; i++)
    {
        c += (uint64_t)a->d[i] * v;
        r->d[i] = (uint32_t)c;
        c >>= 32;
    }
    r->n = n;
    if (c && n < BN_MAX_LIMBS) r->d[r->n++] = (uint32_t)c;
    normalize(r);
}

uint32_t bn_div_u32(Bn* r, const Bn* a, uint32_t v)
{
    uint64_t rem = 0;
    int n = a->n;
    for (int i = n - 1; i >= 0; i--)
    {
        uint64_t cur = (rem << 32) | a->d[i];
        r->d[i] = (uint32_t)(cur / v);
        rem = cur % v;
    }
    r->n = n;
    normalize(r);
    return (uint32_t)rem;
}

uint32_t bn_mod_u32(const Bn* a, uint32_t v)
{
    uint64_t rem = 0;
    for (int i = a->n - 1; i >= 0; i--) rem = ((rem << 32) | a->d[i]) % v;
    return (uint32_t)rem;
}

// Binary long division: one shift and at most one subtraction per bit of `a`.
void bn_mod(Bn* r, const Bn* a, const Bn* m)
{
    if (bn_cmp(a, m) < 0)
    {
        if (r != a) *r = *a;
        return;
    }
    Bn acc;
    acc.n = 0;
    for (int i = bn_bits(a) - 1; i >= 0; i--)
    {
        // acc = acc * 2 + bit
        uint32_t carry = bn_bit(a, i);
        for (int k = 0; k < acc.n; k++)
        {
            uint32_t v = acc.d[k];
            acc.d[k] = (v << 1) | carry;
            carry = v >> 31;
        }
        if (carry) acc.d[acc.n++] = carry;
        if (bn_cmp(&acc, m) >= 0) bn_sub(&acc, &acc, m);
    }
    *r = acc;
}

// ---- Montgomery ----

// r = a * b / R mod n (all s limbs, a and b < n). r may alias a or b.
static void mont_mul(uint32_t* r, const uint32_t* a, const uint32_t* b, const uint32_t* n, uint32_t n0, int s)
{
    uint32_t t[MONT_MAX + 2];
    memset(t, 0, (size_t)(s + 2) * 4);
    for (int i = 0; i < s; i++)
    {
        uint64_t c = 0;
        uint64_t bi = b[i];
        for (int j = 0; j < s; j++)
        {
            c += (uint64_t)t[j] + (uint64_t)a[j] * bi;
            t[j] = (uint32_t)c;
            c >>= 32;
        }
        c += t[s];
        t[s] = (uint32_t)c;
        t[s + 1] = (uint32_t)(c >> 32);
        uint32_t m = t[0] * n0;
        c = ((uint64_t)t[0] + (uint64_t)m * n[0]) >> 32;
        for (int j = 1; j < s; j++)
        {
            c += (uint64_t)t[j] + (uint64_t)m * n[j];
            t[j - 1] = (uint32_t)c;
            c >>= 32;
        }
        c += t[s];
        t[s - 1] = (uint32_t)c;
        t[s] = t[s + 1] + (uint32_t)(c >> 32);
    }
    bool ge = t[s] != 0;
    if (!ge)
    {
        ge = true; // equal counts as >=
        for (int j = s - 1; j >= 0; j--)
        {
            if (t[j] != n[j])
            {
                ge = t[j] > n[j];
                break;
            }
        }
    }
    if (ge)
    {
        int64_t borrow = 0;
        for (int j = 0; j < s; j++)
        {
            int64_t v = (int64_t)t[j] - n[j] - borrow;
            borrow = v < 0;
            t[j] = (uint32_t)(v + (borrow << 32));
        }
    }
    memcpy(r, t, (size_t)s * 4);
}

static void to_limbs(uint32_t* out, const Bn* a, int s)
{
    memset(out, 0, (size_t)s * 4);
    memcpy(out, a->d, (size_t)(a->n < s ? a->n : s) * 4);
}

void bn_mod_exp(Bn* r, const Bn* b, const Bn* e, const Bn* m)
{
    int s = m->n;
    if (s == 0 || s > MONT_MAX || !bn_is_odd(m)) // not supported: callers only use odd moduli
    {
        bn_zero(r);
        return;
    }
    // n0 = -m^-1 mod 2^32 (Newton's iteration doubles the correct bits each step)
    uint32_t inv = 1;
    for (int i = 0; i < 5; i++) inv *= 2 - m->d[0] * inv;
    uint32_t n0 = 0u - inv;

    Bn tmp;
    uint32_t r2[MONT_MAX], x[MONT_MAX], acc[MONT_MAX], one[MONT_MAX];
    // R^2 mod m, R = 2^(32 s)
    memset(tmp.d, 0, (size_t)(2 * s + 1) * 4);
    tmp.d[2 * s] = 1;
    tmp.n = 2 * s + 1;
    bn_mod(&tmp, &tmp, m);
    to_limbs(r2, &tmp, s);
    bn_mod(&tmp, b, m);
    to_limbs(x, &tmp, s);
    mont_mul(x, x, r2, m->d, n0, s); // x R
    memset(one, 0, (size_t)s * 4);
    one[0] = 1;
    mont_mul(acc, one, r2, m->d, n0, s); // R mod m
    for (int i = bn_bits(e) - 1; i >= 0; i--)
    {
        mont_mul(acc, acc, acc, m->d, n0, s);
        if (bn_bit(e, i)) mont_mul(acc, acc, x, m->d, n0, s);
    }
    mont_mul(acc, acc, one, m->d, n0, s);
    memcpy(r->d, acc, (size_t)s * 4);
    r->n = s;
    normalize(r);
}

// ---- primes ----

bool bn_random_bytes(void* out, size_t size)
{
    return BCRYPT_SUCCESS(BCryptGenRandom(NULL, (PUCHAR)out, (ULONG)size, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

#define SMALL_PRIME_LIMIT 2048

// The odd primes below SMALL_PRIME_LIMIT; returns how many.
static int small_primes(uint16_t* out)
{
    bool composite[SMALL_PRIME_LIMIT];
    memset(composite, 0, sizeof(composite));
    int n = 0;
    for (int i = 3; i < SMALL_PRIME_LIMIT; i += 2)
    {
        if (composite[i]) continue;
        out[n++] = (uint16_t)i;
        for (int j = i * i; j < SMALL_PRIME_LIMIT; j += 2 * i) composite[j] = true;
    }
    return n;
}

static bool miller_rabin(const Bn* a, int rounds)
{
    Bn d, a_minus_1, x, base, range;
    bn_sub_u32(&a_minus_1, a, 1);
    d = a_minus_1;
    int r = 0;
    while (!bn_is_odd(&d))
    {
        bn_div_u32(&d, &d, 2);
        r++;
    }
    bn_sub_u32(&range, a, 3); // bases in [2, a - 2]
    for (int round = 0; round < rounds; round++)
    {
        uint8_t bytes[BN_MAX_LIMBS * 4];
        size_t nbytes = (size_t)a->n * 4 + 8;
        if (!bn_random_bytes(bytes, nbytes)) return false;
        bn_from_le(&base, bytes, nbytes);
        bn_mod(&base, &base, &range);
        bn_add_u32(&base, &base, 2);
        bn_mod_exp(&x, &base, &d, a);
        if ((x.n == 1 && x.d[0] == 1) || bn_cmp(&x, &a_minus_1) == 0) continue;
        bool witness = true;
        for (int i = 1; i < r && witness; i++)
        {
            bn_mul(&x, &x, &x);
            bn_mod(&x, &x, a);
            if (bn_cmp(&x, &a_minus_1) == 0) witness = false;
        }
        if (witness) return false;
    }
    return true;
}

static bool is_probable_prime(const Bn* a, int rounds, const uint16_t* primes, int prime_count)
{
    if (a->n == 0 || (a->n == 1 && a->d[0] < 4)) return a->n == 1 && a->d[0] >= 2;
    if (!bn_is_odd(a)) return false;
    for (int i = 0; i < prime_count; i++)
    {
        if (a->n == 1 && a->d[0] == primes[i]) return true;
        if (bn_mod_u32(a, primes[i]) == 0) return false;
    }
    if (a->n == 1 && a->d[0] < (uint32_t)SMALL_PRIME_LIMIT * SMALL_PRIME_LIMIT) return true;
    return miller_rabin(a, rounds);
}

bool bn_is_probable_prime(const Bn* a, int rounds)
{
    uint16_t primes[SMALL_PRIME_LIMIT / 2];
    int n = small_primes(primes);
    return is_probable_prime(a, rounds, primes, n);
}

bool bn_random_prime(Bn* p, int bits, uint32_t e)
{
    if (bits < 16 || bits > BN_MAX_BITS / 2) return false;
    uint16_t primes[SMALL_PRIME_LIMIT / 2];
    int prime_count = small_primes(primes);
    int limbs = (bits + 31) / 32;
    for (;;)
    {
        if (!bn_random_bytes(p->d, (size_t)limbs * 4)) return false;
        int top = (bits - 1) % 32; // the top bit within the last limb
        p->d[limbs - 1] &= top == 31 ? 0xFFFFFFFFu : ((1u << (top + 1)) - 1);
        p->d[limbs - 1] |= 1u << top;
        if (top > 0) p->d[limbs - 1] |= 1u << (top - 1);
        else p->d[limbs - 2] |= 0x80000000u;
        p->d[0] |= 1;
        p->n = limbs;
        if (bn_mod_u32(p, e) == 1) continue; // p - 1 divisible by e
        if (is_probable_prime(p, 40, primes, prime_count)) return true;
    }
}
