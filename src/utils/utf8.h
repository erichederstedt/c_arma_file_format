/* UTF-8 decoding and encoding. */

#ifndef UTF8_H
#define UTF8_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UTF8_RUNE_ERROR 0xFFFD

// Whether `s` is well-formed UTF-8 (no overlong forms, surrogates or values above U+10FFFF).
bool utf8_valid(const char* s, size_t n);
/*
Decodes the code point at the start of `s` and returns its byte length (0 only when `n` is 0). A malformed
sequence decodes as UTF8_RUNE_ERROR with a length of 1.
*/
size_t utf8_decode(const char* s, size_t n, uint32_t* rune);
// Encodes a code point into `out` (4 bytes at most) and returns its length. Surrogates and values above
// U+10FFFF are encoded as UTF8_RUNE_ERROR.
size_t utf8_encode(uint32_t rune, char out[4]);

#endif // UTF8_H
