#include "arma/common.h"

#include "utils/fs.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static const char* const ERROR_NAMES[ARMA_ERR_COUNT] = {
    "None",
    "Unexpected_EOF",
    "Bad_Magic",
    "Unsupported_Version",
    "Invalid_Data",
    "Checksum_Mismatch",
    "Decompression_Failed",
    "Encrypted",
    "Not_Found",
    "Unsupported_Feature",
    "IO",
};

const char* arma_error_name(Arma_Error e)
{
    return (unsigned)e < ARMA_ERR_COUNT ? ERROR_NAMES[e] : "Unknown";
}

Arma_Error arma_read_file(Arena* arena, const char* path, uint8_t** data, size_t* size)
{
    unsigned long e = fs_read_file(arena, path, data, size);
    if (e == 0) return ARMA_OK;
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return ARMA_ERR_NOT_FOUND;
    return ARMA_ERR_IO;
}

uint64_t arma_fnv1a64(const void* data, size_t len)
{
    const uint8_t* p = (const uint8_t*)data;
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < len; i++)
    {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}
