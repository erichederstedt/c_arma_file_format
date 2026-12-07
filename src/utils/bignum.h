/*
Unsigned big integers for RSA (DSKeys): just what PKCS#1 v1.5 signing, verification and key generation need.
Not constant time; nothing here is meant to protect secrets from an attacker on the same machine.

Numbers are fixed-size arrays of 32-bit limbs, least significant first, with `n` the number of limbs in use (no
leading zero limbs; zero has n = 0). They hold up to BN_MAX_BITS bits, enough for products of two 16384-bit
numbers. A Bn is about 4 KiB; the functions keep a handful on the stack.
*/

#ifndef BIGNUM_H
#define BIGNUM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BN_MAX_LIMBS 1040
#define BN_MAX_BITS (BN_MAX_LIMBS * 32)

typedef struct Bn
{
    uint32_t d[BN_MAX_LIMBS];
    int n;
} Bn;

void bn_zero(Bn* a);
void bn_set_u32(Bn* a, uint32_t v);
// From bytes, big endian / little endian. False when the value does not fit.
bool bn_from_be(Bn* a, const uint8_t* bytes, size_t size);
bool bn_from_le(Bn* a, const uint8_t* bytes, size_t size);
// To exactly `size` bytes, zero-padded. False when the value needs more.
bool bn_to_be(const Bn* a, uint8_t* bytes, size_t size);
bool bn_to_le(const Bn* a, uint8_t* bytes, size_t size);

int bn_bits(const Bn* a);
bool bn_bit(const Bn* a, int i);
bool bn_is_zero(const Bn* a);
bool bn_is_odd(const Bn* a);
int bn_cmp(const Bn* a, const Bn* b);

// r may alias a or b. Callers keep results below BN_MAX_BITS.
void bn_add(Bn* r, const Bn* a, const Bn* b);
void bn_sub(Bn* r, const Bn* a, const Bn* b); // a >= b
void bn_add_u32(Bn* r, const Bn* a, uint32_t v);
void bn_sub_u32(Bn* r, const Bn* a, uint32_t v); // a >= v
void bn_mul(Bn* r, const Bn* a, const Bn* b);
void bn_mul_u32(Bn* r, const Bn* a, uint32_t v);
// r = a / v, returns a % v.
uint32_t bn_div_u32(Bn* r, const Bn* a, uint32_t v);
uint32_t bn_mod_u32(const Bn* a, uint32_t v);
// r = a mod m (m > 0). r may alias a.
void bn_mod(Bn* r, const Bn* a, const Bn* m);

// r = b^e mod m for an odd m > 1 (Montgomery multiplication). r may alias b.
void bn_mod_exp(Bn* r, const Bn* b, const Bn* e, const Bn* m);

// Fills `out` with cryptographically random bytes (BCryptGenRandom). False on failure.
bool bn_random_bytes(void* out, size_t size);

// Miller-Rabin with `rounds` random bases, after trial division by small primes.
bool bn_is_probable_prime(const Bn* a, int rounds);

// A random prime of exactly `bits` bits whose top two bits are set (so a product of two has 2 * bits bits),
// with p - 1 not divisible by `e` (an odd prime). False when no randomness is available.
bool bn_random_prime(Bn* p, int bits, uint32_t e);

#endif // BIGNUM_H
