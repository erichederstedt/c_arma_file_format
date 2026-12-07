/*
Ogg containers: .ogg (Vorbis audio) and .ogv (Theora video, usually with a Vorbis track).

A file is a sequence of pages:

    "OggS" u8 version (0) u8 flags (1 continued packet, 2 first page, 4 last page) i64 granule position
    u32 serial u32 page sequence u32 CRC (poly 0x04C11DB7, computed with this field zeroed)
    u8 segment count, segment table (lacing values), data

Packets are split into 255-byte segments; a lacing value below 255 ends a packet. Pages of several logical
streams (told apart by serial) can interleave.

`ogg_load` demuxes every stream and decodes the codec headers: Vorbis identification and comments, Theora
identification and comments. Durations come from the last granule position. `ogg_decode_vorbis` decodes Vorbis
audio to i16 through stb_vorbis. Theora frames are not decoded (metadata only).
*/

#ifndef ARMA_OGG_H
#define ARMA_OGG_H

#include "arma/common.h"

#define OGG_FLAG_CONTINUED 1
#define OGG_FLAG_FIRST 2
#define OGG_FLAG_LAST 4

typedef enum Ogg_Codec
{
    OGG_CODEC_UNKNOWN,
    OGG_CODEC_VORBIS,
    OGG_CODEC_THEORA,
    OGG_CODEC_OPUS,
    OGG_CODEC_SKELETON,
} Ogg_Codec;

typedef struct Ogg_Vorbis_Info
{
    uint32_t version;
    int channels;
    int sample_rate;
    int32_t bitrate_max, bitrate_nominal, bitrate_minimum;
} Ogg_Vorbis_Info;

typedef enum Ogg_Theora_Pixel_Format
{
    OGG_THEORA_YUV420 = 0,
    OGG_THEORA_RESERVED = 1,
    OGG_THEORA_YUV422 = 2,
    OGG_THEORA_YUV444 = 3,
} Ogg_Theora_Pixel_Format;

typedef struct Ogg_Theora_Info
{
    uint8_t version[3];                // major, minor, revision
    int frame_width, frame_height;     // encoded size (multiples of 16)
    int picture_width, picture_height; // visible region
    int picture_x, picture_y;          // offset of the visible region (y from the bottom, as stored)
    uint32_t fps_numerator;
    uint32_t fps_denominator;
    uint32_t aspect_numerator;
    uint32_t aspect_denominator;
    uint8_t color_space;
    uint32_t nominal_bitrate;
    uint8_t quality;
    uint8_t keyframe_granule_shift;
    Ogg_Theora_Pixel_Format pixel_format;
} Ogg_Theora_Info;

typedef struct Ogg_Stream
{
    uint32_t serial;
    Ogg_Codec codec;
    Ogg_Vorbis_Info vorbis;
    Ogg_Theora_Info theora;
    String_View vendor;    // from the comment header
    String_View* comments; // "KEY=value", from the comment header
    size_t comment_count;
    size_t page_count;
    size_t packet_count;
    int64_t last_granule; // of the last page that has one (-1: none)
    bool header_errors;   // the codec headers could not be parsed
} Ogg_Stream;

typedef struct Ogg
{
    Ogg_Stream* streams;
    size_t stream_count, stream_cap;
    size_t pages;
} Ogg;

/*
Demuxes the file and parses the codec headers of each stream. Every page's CRC is checked. A file must start
with a page; data after the last complete page is an error (ARMA_ERR_UNEXPECTED_EOF).
*/
Arma_Error ogg_load(Arena* arena, const uint8_t* data, size_t size, Ogg* out);
Arma_Error ogg_load_file(Arena* arena, const char* path, Ogg* out);

// The first stream of a codec, or NULL.
Ogg_Stream* ogg_find_stream(const Ogg* o, Ogg_Codec codec);
// Length in seconds of a Vorbis or Theora stream, from its last granule position; 0 if unknown.
double ogg_duration(const Ogg_Stream* s);
/*
Frames of a Theora stream, from its last granule position: keyframe number (high bits) plus frames since it
(low `keyframe_granule_shift` bits). From bitstream 3.2.1 on that is the frame count; 3.2.0 counts from 0.
*/
int64_t ogg_frame_count(const Ogg_Stream* s);
// A comment's value ("KEY=value", key compared without case); empty if absent.
String_View ogg_comment(const Ogg_Stream* s, String_View key);
// The CRC of a page (bytes 22..25, the stored CRC, count as zero).
uint32_t ogg_page_crc(const uint8_t* page, size_t size);

/*
Decodes the first Vorbis stream of an .ogg to interleaved i16 samples (stb_vorbis). Files with several streams
(e.g. .ogv) are not supported by stb. Floor-0 streams (old encoders, e.g. CWA's voice files) give
ARMA_ERR_UNSUPPORTED_FEATURE. `frames` is the sample count per channel.
*/
Arma_Error ogg_decode_vorbis(const uint8_t* data, size_t size, Arena* arena, int16_t** samples, size_t* frames, int* channels,
                             int* sample_rate);

#endif // ARMA_OGG_H
