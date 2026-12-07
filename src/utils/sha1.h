/* SHA-1 (FIPS 180-4). Used for PBO checksums and BI signatures; not for anything that needs to be secure. */

#ifndef SHA1_H
#define SHA1_H

#include <stddef.h>
#include <stdint.h>

#define SHA1_DIGEST_SIZE 20

typedef struct Sha1
{
    uint32_t state[5];
    uint64_t length;    // bytes hashed so far
    uint8_t block[64];
    size_t block_used;
} Sha1;

void sha1_init(Sha1* s);
void sha1_update(Sha1* s, const void* data, size_t size);
void sha1_final(Sha1* s, uint8_t digest[SHA1_DIGEST_SIZE]);
void sha1(const void* data, size_t size, uint8_t digest[SHA1_DIGEST_SIZE]);

#endif // SHA1_H
