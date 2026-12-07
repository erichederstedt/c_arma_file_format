/*
DSKeys: the keys and signatures servers use to check addons (DSCreateKey, DSSignFile, DSCheckSignatures).
Little endian. Every file is a cstring authority name, a u32 blob size and a Windows CryptoAPI key blob:

    public key blob   u8 6 (PUBLICKEYBLOB), u8 2, u16 0, u32 0x2400 (CALG_RSA_SIGN), "RSA1",
                      u32 bit length, u32 public exponent, modulus (bits / 8 bytes)
    private key blob  u8 7 (PRIVATEKEYBLOB), u8 2, u16 0, u32 0x2400, "RSA2", u32 bit length, u32 public exponent,
                      modulus, prime1, prime2, exponent1, exponent2, coefficient (bits / 16 bytes each),
                      private exponent (bits / 8)

    .bikey          name, u32 size, public key blob
    .biprivatekey   name, u32 size, private key blob
    .bisign         name, u32 size, public key blob,
                    u32 size + signature 1, u32 version (2 or 3), u32 size + signature 2, u32 size + signature 3

Numbers in the blobs are little endian (CryptoAPI order). Signatures are RSA PKCS#1 v1.5 over SHA-1 hashes of
the PBO (see `dskeys_pbo_hashes`). The RSA arithmetic is utils/bignum.
*/

#ifndef ARMA_DSKEYS_H
#define ARMA_DSKEYS_H

#include "arma/pbo.h"

#define DSKEYS_PUBLIC_BLOB 6
#define DSKEYS_PRIVATE_BLOB 7
#define DSKEYS_BLOB_VERSION 2
#define DSKEYS_CALG_RSA_SIGN 0x2400u
#define DSKEYS_PUBLIC_MAGIC "RSA1"
#define DSKEYS_PRIVATE_MAGIC "RSA2"
#define DSKEYS_BLOB_HEADER_SIZE 20

typedef struct Dskeys_Public_Key
{
    String_View name; // the authority
    uint32_t bits;
    uint32_t exponent;
    uint8_t* modulus; // little endian, bits / 8 bytes
    size_t modulus_size;
} Dskeys_Public_Key;

// The parts are little endian: bits / 16 bytes each, the private exponent bits / 8.
typedef struct Dskeys_Private_Key
{
    Dskeys_Public_Key pub;
    uint8_t* prime1;
    uint8_t* prime2;
    uint8_t* exponent1;
    uint8_t* exponent2;
    uint8_t* coefficient;
    uint8_t* private_exponent;
} Dskeys_Private_Key;

typedef struct Dskeys_Signature
{
    Dskeys_Public_Key key; // the signer's public key (its name is the authority)
    uint32_t version;      // 2 or 3: which files the third hash covers
    uint8_t* sigs[3];      // little endian, key.modulus_size bytes each
} Dskeys_Signature;

// Data must outlive the results: names and numbers point into it.
Arma_Error dskeys_load_public_key(uint8_t* data, size_t size, Dskeys_Public_Key* out);
Arma_Error dskeys_load_private_key(uint8_t* data, size_t size, Dskeys_Private_Key* out);
Arma_Error dskeys_load_signature(uint8_t* data, size_t size, Dskeys_Signature* out);
Arma_Error dskeys_load_public_key_file(Arena* arena, const char* path, Dskeys_Public_Key* out);
Arma_Error dskeys_load_private_key_file(Arena* arena, const char* path, Dskeys_Private_Key* out);
Arma_Error dskeys_load_signature_file(Arena* arena, const char* path, Dskeys_Signature* out);

Arma_Error dskeys_save_public_key(const Dskeys_Public_Key* k, Arena* arena, uint8_t** out, size_t* size);
Arma_Error dskeys_save_private_key(const Dskeys_Private_Key* k, Arena* arena, uint8_t** out, size_t* size);
Arma_Error dskeys_save_signature(const Dskeys_Signature* s, Arena* arena, uint8_t** out, size_t* size);

// The usual file names: `<authority>.bikey`, `<pbo>.<authority>.bisign`.
char* dskeys_key_file_name(Arena* arena, String_View authority);
char* dskeys_signature_file_name(Arena* arena, String_View pbo_file_name, String_View authority);

// Whether two public keys are the same (authority and modulus).
bool dskeys_same_key(const Dskeys_Public_Key* a, const Dskeys_Public_Key* b);

/*
The three SHA-1 hashes a signature covers:

    hash 1  the PBO's own checksum (the SHA-1 stored at its end)
    hash 2  SHA-1(checksum, name hash, prefix)
    hash 3  SHA-1(file hash, name hash, prefix)

    name hash  SHA-1 of the lowercase names of the entries with data, sorted
    file hash  SHA-1 of the data of the entries whose extension is listed for the version (v2: all but the
               binarised and media types; v3: scripts, compiled scripts (.sqfc) and configs), in PBO order;
               "nothing" (v2) or "gnihton" (v3) when there are none
    prefix     the PBO's prefix property followed by a backslash, nothing when it has none

`arena` holds the decompressed entries while hashing.
*/
Arma_Error dskeys_pbo_hashes(const Pbo* p, uint32_t version, Arena* arena, uint8_t hashes[3][20]);

typedef enum Dskeys_Verify_Result
{
    DSKEYS_NOT_CHECKED,         // an error stopped the check
    DSKEYS_OK,
    DSKEYS_OK_CHECKSUM_ONLY,    // EBO: signature 1 (the trailing checksum) is good; 2 and 3 cover the encrypted file list
    DSKEYS_WRONG_KEY,           // the signature was made with another key
    DSKEYS_BAD_CHECKSUM,        // the PBO's stored checksum does not match its contents
    DSKEYS_BAD_SIGNATURE_1,
    DSKEYS_BAD_SIGNATURE_2,
    DSKEYS_BAD_SIGNATURE_3,
    DSKEYS_VERIFY_RESULT_COUNT,
} Dskeys_Verify_Result;

/*
Checks a signature of a PBO against a public key. The signatures cover the PBO's stored checksum, not its
bytes, so `check_contents` also checks that checksum against the contents (DSCheckSignatures -deep); without it
a changed file that the version does not hash goes unnoticed.
*/
Arma_Error dskeys_verify(const Pbo* p, const Dskeys_Signature* s, const Dskeys_Public_Key* key, bool check_contents,
                         Arena* arena, Dskeys_Verify_Result* result);

// Signs a PBO (DSSignFile; version 3 is what current tools write). Signing is deterministic.
Arma_Error dskeys_sign(const Pbo* p, const Dskeys_Private_Key* key, uint32_t version, Arena* arena, Dskeys_Signature* out);

// Makes a new key pair for an authority (DSCreateKey uses 1024 bits); the exponent is 65537.
Arma_Error dskeys_create_key(Arena* arena, String_View authority, uint32_t bits, Dskeys_Private_Key* out);

#endif // ARMA_DSKEYS_H
