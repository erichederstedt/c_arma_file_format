#include "arma/wss.h"

#include <math.h>
#include <string.h>

const int32_t WSS_DELTA8_STEPS[128] = {
    0, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 10, 11, 12,
    13, 14, 15, 16, 18, 19, 21, 22, 24, 26, 29, 31, 34, 37, 40, 43, 47, 51, 55, 60, 65, 71, 77, 83,
    90, 98, 106, 115, 125, 136, 148, 160, 174, 189, 205, 222, 241, 262, 284, 308, 334, 363, 394,
    428, 464, 504, 547, 593, 644, 699, 758, 823, 893, 970, 1052, 1142, 1240, 1345, 1460, 1585,
    1720, 1867, 2026, 2199, 2386, 2590, 2811, 3050, 3311, 3593, 3900, 4232, 4593, 4985, 5411, 5872,
    6373, 6917, 7507, 8147, 8842, 9597, 10416, 11304, 12268, 13315, 14451, 15684, 17022, 18474,
    20050, 21761, 23617, 25632, 27819, 30192, 32768,
};

const int32_t WSS_DELTA4_STEPS[16] = {
    -8192, -4096, -2048, -1024, -512, -256, -64, 0, 64, 256, 512, 1024, 2048, 4096, 8192, WSS_DELTA4_STEP_15,
};

Arma_Error wss_load(const uint8_t* data, size_t size, Wss* out)
{
    memset(out, 0, sizeof(*out));
    if (size < 4 || memcmp(data, "WSS0", 4) != 0) return ARMA_ERR_BAD_MAGIC;
    if (size < WSS_HEADER_SIZE) return ARMA_ERR_UNEXPECTED_EOF;
    Reader r = reader_make((uint8_t*)data, size);
    reader_skip(&r, 4);
    uint32_t c = read_u32(&r);
    if (c != 0 && c != 4 && c != 8) return ARMA_ERR_INVALID_DATA;
    out->compression = (Wss_Compression)c;
    out->format.format_tag = read_u16(&r);
    out->format.channels = read_u16(&r);
    out->format.sample_rate = read_u32(&r);
    out->format.byte_rate = read_u32(&r);
    out->format.block_align = read_u16(&r);
    out->format.bits_per_sample = read_u16(&r);
    out->extra = read_u16(&r);
    out->data = data + WSS_HEADER_SIZE;
    out->size = size - WSS_HEADER_SIZE;
    return ARMA_OK;
}

Arma_Error wss_load_file(Arena* arena, const char* path, Wss* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return wss_load(data, size, out);
}

int32_t wss_delta8_step(uint8_t b)
{
    if (b < 128) return WSS_DELTA8_STEPS[b];
    if (b == 128) return 0;
    return -WSS_DELTA8_STEPS[256 - (int)b];
}

size_t wss_sample_count(const Wss* w)
{
    switch (w->compression)
    {
    case WSS_DELTA8: return w->size;
    case WSS_DELTA4: return w->size * 2;
    case WSS_NONE:
    {
        size_t bytes = w->format.bits_per_sample / 8;
        return bytes > 0 ? w->size / bytes : 0;
    }
    }
    return 0;
}

double wss_duration(const Wss* w)
{
    size_t channels = w->format.channels > 1 ? w->format.channels : 1;
    size_t frames = wss_sample_count(w) / channels;
    return (double)frames / (double)(w->format.sample_rate > 1 ? w->format.sample_rate : 1);
}

static int16_t add(int32_t* sums, size_t channels, size_t* ch, int32_t step)
{
    sums[*ch] = (int32_t)((uint32_t)sums[*ch] + (uint32_t)step); // wrapping
    int32_t v = sums[*ch];
    *ch = (*ch + 1) % channels;
    return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
}

Arma_Error wss_decode(const Wss* w, Arena* arena, int16_t** samples, size_t* count)
{
    size_t channels = w->format.channels > 1 ? w->format.channels : 1;
    *samples = NULL;
    *count = 0;
    if (w->compression == WSS_DELTA8 || w->compression == WSS_DELTA4)
    {
        size_t n = wss_sample_count(w);
        int16_t* s = ARENA_ARRAY(arena, int16_t, n + 1);
        Arena scratch = {0};
        int32_t* sums = ARENA_ARRAY(&scratch, int32_t, channels);
        size_t ch = 0;
        if (w->compression == WSS_DELTA8)
        {
            for (size_t i = 0; i < w->size; i++) s[i] = add(sums, channels, &ch, wss_delta8_step(w->data[i]));
        }
        else
        {
            for (size_t i = 0; i < w->size; i++)
            {
                s[2 * i] = add(sums, channels, &ch, WSS_DELTA4_STEPS[w->data[i] >> 4]);
                s[2 * i + 1] = add(sums, channels, &ch, WSS_DELTA4_STEPS[w->data[i] & 15]);
            }
        }
        arena_free(&scratch);
        *samples = s;
        *count = n;
        return ARMA_OK;
    }
    int bits = w->format.bits_per_sample;
    size_t bytes = (size_t)bits / 8;
    if (bytes < 1 || bytes > 4 || bits % 8 != 0) return ARMA_ERR_INVALID_DATA;
    size_t n = w->size / bytes;
    int16_t* s = ARENA_ARRAY(arena, int16_t, n + 1);
    for (size_t i = 0; i < n; i++)
    {
        const uint8_t* p = w->data + i * bytes;
        if (bytes == 1) s[i] = (int16_t)(((int32_t)p[0] - 128) << 8);
        else s[i] = (int16_t)(uint16_t)(p[bytes - 2] | p[bytes - 1] << 8);
    }
    *samples = s;
    *count = n;
    return ARMA_OK;
}

Arma_Error wss_pcm(const Wss* w, Arena* arena, uint8_t** out, size_t* size)
{
    if (w->compression == WSS_NONE)
    {
        *out = (uint8_t*)arena_copy(arena, w->data, w->size);
        *size = w->size;
        return ARMA_OK;
    }
    int16_t* samples;
    size_t n;
    TRY(wss_decode(w, arena, &samples, &n));
    *out = (uint8_t*)samples;
    *size = n * 2;
    return ARMA_OK;
}

Arma_Error wss_to_wav(const Wss* w, Arena* arena, uint8_t** out, size_t* size)
{
    Arena scratch = {0};
    uint8_t* data;
    size_t n;
    Arma_Error e = wss_pcm(w, &scratch, &data, &n);
    if (e != ARMA_OK)
    {
        arena_free(&scratch);
        return e;
    }
    Writer b = writer_make(arena, 46 + n);
    write_bytes(&b, "RIFF", 4);
    write_u32(&b, (uint32_t)(n + 38));
    write_bytes(&b, "WAVEfmt ", 8);
    write_u32(&b, 18);
    write_u16(&b, w->format.format_tag);
    write_u16(&b, w->format.channels);
    write_u32(&b, w->format.sample_rate);
    write_u32(&b, w->format.byte_rate);
    write_u16(&b, w->format.block_align);
    write_u16(&b, w->format.bits_per_sample);
    write_u16(&b, 0);
    write_bytes(&b, "data", 4);
    write_u32(&b, (uint32_t)n);
    write_bytes(&b, data, n);
    arena_free(&scratch);
    *out = b.buf;
    *size = b.len;
    return ARMA_OK;
}

// ---- writing ----

Arma_Error wss_save(const Wss* w, Arena* arena, uint8_t** out, size_t* size)
{
    Writer b = writer_make(arena, WSS_HEADER_SIZE + w->size);
    write_bytes(&b, "WSS0", 4);
    write_u32(&b, (uint32_t)w->compression);
    write_u16(&b, w->format.format_tag);
    write_u16(&b, w->format.channels);
    write_u32(&b, w->format.sample_rate);
    write_u32(&b, w->format.byte_rate);
    write_u16(&b, w->format.block_align);
    write_u16(&b, w->format.bits_per_sample);
    write_u16(&b, w->extra);
    write_bytes(&b, w->data, w->size);
    *out = b.buf;
    *size = b.len;
    return ARMA_OK;
}

// The byte for the difference to `target`; advances `sum` as the decoder will.
static uint8_t delta8_pick(int32_t* sum, int16_t target)
{
    int32_t d = (int32_t)target - *sum;
    uint8_t b = 0;
    if (d != 0)
    {
        const double LN_R = 15.0 / 127.0 * 0.69314718055994530942; // ln r, r = 2^(15/127)
        double ad = d < 0 ? -(double)d : (double)d;
        double kk = round(log(ad) / LN_R);
        int k = kk < 0 ? 0 : kk > 127 ? 127 : (int)kk;
        if (k > 0) b = d > 0 ? (uint8_t)k : (uint8_t)(256 - k);
    }
    *sum = (int32_t)((uint32_t)*sum + (uint32_t)wss_delta8_step(b));
    return b;
}

static int32_t abs32(int32_t v)
{
    return v < 0 ? -v : v;
}

static uint8_t delta4_pick(int32_t* sum, int16_t target)
{
    int32_t d = (int32_t)target - *sum;
    int best = 7;
    int32_t bd = INT32_MAX;
    for (int k = 0; k < 15; k++)
    {
        int32_t e = abs32(WSS_DELTA4_STEPS[k] - d);
        if (e < bd || (e == bd && abs32(WSS_DELTA4_STEPS[k]) > abs32(WSS_DELTA4_STEPS[best])))
        {
            best = k;
            bd = e;
        }
    }
    *sum += WSS_DELTA4_STEPS[best];
    return (uint8_t)best;
}

Arma_Error wss_encode(const int16_t* samples, size_t count, int channels, int sample_rate, Wss_Compression compression,
                      Arena* arena, Wss* out)
{
    memset(out, 0, sizeof(*out));
    if (channels < 1 || channels > 0xFFFF || count % (size_t)channels != 0) return ARMA_ERR_INVALID_DATA;
    Wss w;
    memset(&w, 0, sizeof(w));
    w.compression = compression;
    w.format.format_tag = WSS_WAVE_FORMAT_PCM;
    w.format.channels = (uint16_t)channels;
    w.format.sample_rate = (uint32_t)sample_rate;
    w.format.byte_rate = (uint32_t)(sample_rate * channels * 2);
    w.format.block_align = (uint16_t)(channels * 2);
    w.format.bits_per_sample = 16;
    Arena scratch = {0};
    int32_t* sums = ARENA_ARRAY(&scratch, int32_t, channels);
    uint8_t* data = NULL;
    switch (compression)
    {
    case WSS_NONE:
        w.size = count * 2;
        data = (uint8_t*)arena_alloc(arena, w.size + 1);
        for (size_t i = 0; i < count; i++)
        {
            data[i * 2] = (uint8_t)(uint16_t)samples[i];
            data[i * 2 + 1] = (uint8_t)((uint16_t)samples[i] >> 8);
        }
        break;
    case WSS_DELTA8:
        w.size = count;
        data = (uint8_t*)arena_alloc(arena, w.size + 1);
        for (size_t i = 0; i < count; i++) data[i] = delta8_pick(&sums[i % (size_t)channels], samples[i]);
        break;
    case WSS_DELTA4:
        w.size = count / 2;
        data = (uint8_t*)arena_alloc(arena, w.size + 1);
        for (size_t i = 0; i < w.size * 2; i++)
        {
            uint8_t nib = delta4_pick(&sums[i % (size_t)channels], samples[i]);
            if (i % 2 == 0) data[i / 2] = (uint8_t)(nib << 4);
            else data[i / 2] |= nib;
        }
        w.extra = (uint16_t)(w.size * 4); // the decoded size in bytes, truncated
        break;
    default:
        arena_free(&scratch);
        return ARMA_ERR_INVALID_DATA;
    }
    arena_free(&scratch);
    w.data = data;
    *out = w;
    return ARMA_OK;
}

Arma_Error wss_from_wav(const uint8_t* data, size_t size, Wss* out)
{
    memset(out, 0, sizeof(*out));
    if (size < 12 || memcmp(data, "RIFF", 4) != 0 || memcmp(data + 8, "WAVE", 4) != 0) return ARMA_ERR_BAD_MAGIC;
    Reader r = reader_make((uint8_t*)data, size);
    reader_seek(&r, 12);
    bool have_fmt = false;
    while (reader_remaining(&r) >= 8)
    {
        const uint8_t* id = reader_take(&r, 4);
        size_t chunk = read_u32(&r);
        size_t start = r.pos;
        if (memcmp(id, "fmt ", 4) == 0)
        {
            if (chunk < 16) return ARMA_ERR_INVALID_DATA;
            out->format.format_tag = read_u16(&r);
            out->format.channels = read_u16(&r);
            out->format.sample_rate = read_u32(&r);
            out->format.byte_rate = read_u32(&r);
            out->format.block_align = read_u16(&r);
            out->format.bits_per_sample = read_u16(&r);
            if (out->format.format_tag == 0xFFFE) out->format.format_tag = WSS_WAVE_FORMAT_PCM;
            if (out->format.format_tag != WSS_WAVE_FORMAT_PCM) return ARMA_ERR_UNSUPPORTED_FEATURE;
            have_fmt = true;
        }
        else if (memcmp(id, "data", 4) == 0)
        {
            if (!have_fmt) return ARMA_ERR_INVALID_DATA;
            size_t end = start + chunk < size ? start + chunk : size;
            out->data = data + start;
            out->size = end - start;
            return ARMA_OK;
        }
        reader_seek(&r, start + chunk + (chunk & 1));
        if (r.err != ARMA_OK) break;
    }
    return ARMA_ERR_INVALID_DATA;
}
