/*
WSS sounds: a 26-byte header and the sample data, little endian.

    "WSS0"
    u32 compression       0 PCM as in the .wav, 8 8-bit deltapack, 4 4-bit deltapack ("voice")
    WAVEFORMAT (16 bytes) format tag, channels, sample rate, byte rate, block align, bits per sample:
                          the PCM the data decodes to
    u16 extra             cbSize position of a WAVEFORMATEX; WAVToWSS writes 0, or for the 4-bit deltapack
                          the decoded size truncated to 16 bits. Ignored when decoding.
    data                  interleaved by channel

Deltapacks store one byte (or nibble, high first) per sample: the index of a step added to the channel's
running sum, which starts at 0. Sums are i32 (wrapping) and clamped to i16 for the output, like
`WAVToWSS -convert`. OFP (CWA) uses the same format.

Writing: `wss_save` writes the header and data (a loaded sound comes back byte for byte). `wss_encode` makes a
sound from 16-bit samples: PCM as is, or a deltapack, byte for byte as WAVToWSS (`-d8`, `-d4`) encodes them.
Both track the decoder's running sum. The 8-bit one picks the step index round(ln|d| / ln r) for the
difference d to the next sample (so a difference of 1 is step 0); the 4-bit one the nearest step, ties going to
the larger, never nibble 15. The 4-bit one drops an odd last sample.
*/

#ifndef ARMA_WSS_H
#define ARMA_WSS_H

#include "arma/common.h"

#define WSS_HEADER_SIZE 26
#define WSS_WAVE_FORMAT_PCM 1

typedef enum Wss_Compression
{
    WSS_NONE = 0,
    WSS_DELTA8 = 8,
    WSS_DELTA4 = 4,
} Wss_Compression;

typedef struct Wss_Format
{
    uint16_t format_tag;
    uint16_t channels;
    uint32_t sample_rate;
    uint32_t byte_rate;
    uint16_t block_align;
    uint16_t bits_per_sample;
} Wss_Format;

typedef struct Wss
{
    Wss_Compression compression;
    Wss_Format format;
    uint16_t extra;
    const uint8_t* data; // borrowed from the input (allocated by `wss_encode`)
    size_t size;
} Wss;

/*
Steps of the 8-bit deltapack for indices 0..127; byte v adds STEPS[v] (v < 128), 0 (v = 128) or
-STEPS[256 - v]. Step i is r^i rounded with r = 2^(15/127) in f32.
*/
extern const int32_t WSS_DELTA8_STEPS[128];
// Steps of the 4-bit deltapack by nibble. WAVToWSS never writes 15; its -convert adds WSS_DELTA4_STEP_15.
extern const int32_t WSS_DELTA4_STEPS[16];
#define WSS_DELTA4_STEP_15 11986588

Arma_Error wss_load(const uint8_t* data, size_t size, Wss* out);
Arma_Error wss_load_file(Arena* arena, const char* path, Wss* out);

int32_t wss_delta8_step(uint8_t b);
// Number of sample values (all channels) the data holds.
size_t wss_sample_count(const Wss* w);
// Length in seconds.
double wss_duration(const Wss* w);
// The samples as interleaved i16. PCM of 8 bits (unsigned) is widened, 24 and 32 bits keep their top 16 bits.
Arma_Error wss_decode(const Wss* w, Arena* arena, int16_t** samples, size_t* count);
// The PCM in `w->format`: the data itself without compression, else the decoded samples as bytes.
Arma_Error wss_pcm(const Wss* w, Arena* arena, uint8_t** out, size_t* size);
/*
`wss_pcm` as a .wav file, byte for byte like `WAVToWSS -convert`: RIFF WAVE with an 18-byte fmt chunk (the
format and a cbSize of 0) and the data chunk, without a pad byte after odd sizes.
*/
Arma_Error wss_to_wav(const Wss* w, Arena* arena, uint8_t** out, size_t* size);

Arma_Error wss_save(const Wss* w, Arena* arena, uint8_t** out, size_t* size);
// A sound from interleaved 16-bit samples. The data is allocated; the format describes 16-bit PCM.
Arma_Error wss_encode(const int16_t* samples, size_t count, int channels, int sample_rate, Wss_Compression compression,
                      Arena* arena, Wss* out);
/*
Reads a PCM .wav (RIFF WAVE with a `fmt ` and a `data` chunk) into an uncompressed sound, borrowing the data.
The extended fmt (WAVE_FORMAT_EXTENSIBLE) is accepted when it holds PCM.
*/
Arma_Error wss_from_wav(const uint8_t* data, size_t size, Wss* out);

#endif // ARMA_WSS_H
