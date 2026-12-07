/* Vorbis decoding through stb_vorbis (public domain, external/stb_vorbis.c), compiled into this file only. */

#include "arma/ogg.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#pragma warning(push, 0)
#define STB_VORBIS_NO_STDIO
#include "stb_vorbis.c"
#pragma warning(pop)

Arma_Error ogg_decode_vorbis(const uint8_t* data, size_t size, Arena* arena, int16_t** samples, size_t* frames, int* channels,
                             int* sample_rate)
{
    *samples = NULL;
    *frames = 0;
    *channels = 0;
    *sample_rate = 0;
    if (size > INT_MAX) return ARMA_ERR_INVALID_DATA;
    // Open once for the error code: stb cannot decode floor 0 (old encoders; CWA's voice files).
    int verr = 0;
    stb_vorbis* v = stb_vorbis_open_memory(data, (int)size, &verr, NULL);
    if (!v) return verr == VORBIS_feature_not_supported ? ARMA_ERR_UNSUPPORTED_FEATURE : ARMA_ERR_INVALID_DATA;
    stb_vorbis_close(v);
    int ch = 0, rate = 0;
    short* out = NULL;
    int n = stb_vorbis_decode_memory(data, (int)size, &ch, &rate, &out);
    if (n < 0 || !out) return ARMA_ERR_INVALID_DATA;
    // The last page's granule position trims the end of the stream (Vorbis I spec, A.2); stb leaves it.
    size_t count = (size_t)n;
    Arena scratch = {0};
    Ogg o;
    if (ogg_load(&scratch, data, size, &o) == ARMA_OK && o.stream_count > 0)
    {
        int64_t g = o.streams[0].last_granule;
        if (g >= 0 && (size_t)g < count) count = (size_t)g;
    }
    arena_free(&scratch);
    *samples = (int16_t*)arena_copy(arena, out, count * (size_t)ch * sizeof(int16_t));
    free(out);
    *frames = count;
    *channels = ch;
    *sample_rate = rate;
    return ARMA_OK;
}
