/*
PAA / PAC textures.

    u16 type                       0xFF01..0xFF05 DXT1-5, 0x4444 ARGB4444, 0x1555 ARGB1555, 0x8080 AI88,
                                   0x8888 ARGB8888. Old files (OFP .pac/.paa) may have no type: the first u16
                                   is then already the palette size.
    taggs*                         "GGAT" + 4-char name (stored reversed: "CGVA" = AVGC) + u32 size + data
    u16 palette count + count*BGR  only P8 (.pac) uses it
    mipmaps*                       [u16 1234, u16 8765]  OFP: data is LZSS even for P8
                                   u16 width (bit 15 = LZO compressed DXT), u16 height, u24 size, data
    u16 0 (+ u32 0)                end

Pixel data per type (after decompression):
    DXT1-5    BC1/BC2/BC3 blocks; LZO-compressed when the width flag is set
    others    16/32-bit pixels, LZSS-compressed (signed checksum) unless the size equals the raw size
    P8        palette indices, RLE-compressed unless the OFP LZSS marker is present

Decoding returns RGBA8 (bytes r, g, b, a). Channel swizzles (SWIZ tagg) are not undone unless asked for: the
stored channels are what the engine samples. SWIZ byte i (A, R, G, B) says what stored channel i holds; undoing
it matches ImageToPAA's PAA -> TGA output on every swizzle in the game.
*/

#ifndef ARMA_PAA_H
#define ARMA_PAA_H

#include "arma/common.h"

typedef enum Paa_Type
{
    PAA_UNKNOWN = 0,
    PAA_DXT1 = 0xFF01,
    PAA_DXT2 = 0xFF02,
    PAA_DXT3 = 0xFF03,
    PAA_DXT4 = 0xFF04,
    PAA_DXT5 = 0xFF05,
    PAA_ARGB4444 = 0x4444,
    PAA_ARGB1555 = 0x1555,
    PAA_AI88 = 0x8080, // 8-bit grey + 8-bit alpha
    PAA_ARGB8888 = 0x8888,
    PAA_P8 = 1,        // not stored: palette-indexed (.pac)
} Paa_Type;

typedef enum Paa_Swizzle
{
    PAA_SWIZ_ALPHA,
    PAA_SWIZ_RED,
    PAA_SWIZ_GREEN,
    PAA_SWIZ_BLUE,
    PAA_SWIZ_INV_ALPHA,
    PAA_SWIZ_INV_RED,
    PAA_SWIZ_INV_GREEN,
    PAA_SWIZ_INV_BLUE,
    PAA_SWIZ_ONE,
} Paa_Swizzle;

// For each of A, R, G, B: which source channel the stored channel holds (Paa_Swizzle values).
extern const uint8_t PAA_DEFAULT_SWIZZLE[4];

#define PAA_FLAG_ALPHA 1       // alpha used for blending
#define PAA_FLAG_TRANSPARENT 2 // alpha used for alpha testing only

typedef struct Paa_Tagg
{
    char name[5]; // as stored, e.g. "CGVA"
    const uint8_t* data;
    size_t size;
} Paa_Tagg;

typedef struct Paa_Mipmap
{
    int width, height;
    bool lzo;            // DXT data is LZO-compressed (bit 15 of the width)
    bool lzss_marker;    // OFP: 1234/8765 before the size, P8 data is LZSS instead of RLE
    const uint8_t* data; // as stored, borrowed from the input
    size_t size;
    size_t offset;       // of the mipmap header in the file
} Paa_Mipmap;

typedef struct Paa
{
    Paa_Type type;
    bool has_type; // false for old files without the type word
    Paa_Tagg* taggs;
    size_t tagg_count, tagg_cap;
    uint8_t average_color[4]; // RGBA, from AVGC
    uint8_t max_color[4];     // RGBA, from MAXC; white when absent
    uint32_t flags;           // PAA_FLAG_*
    uint8_t swizzle[4];       // Paa_Swizzle per stored A, R, G, B
    uint8_t (*palette)[3];    // RGB
    size_t palette_count;
    Paa_Mipmap* mipmaps;
    size_t mipmap_count, mipmap_cap;
    const uint8_t* trailer; // the bytes after the last mipmap (normally u16 0 + u32 0)
    size_t trailer_size;
} Paa;

/*
Parses the header and mipmap table. Pixel data stays borrowed from `data`; decode it with `paa_decode` or
`paa_mipmap_pixels`. `is_pac` selects P8 for files without a type word (.pac files).
*/
Arma_Error paa_load(Arena* arena, const uint8_t* data, size_t size, bool is_pac, Paa* out);
Arma_Error paa_load_file(Arena* arena, const char* path, Paa* out, uint8_t** data, size_t* size);

int paa_width(const Paa* p);
int paa_height(const Paa* p);
bool paa_is_dxt(Paa_Type t);
// Bytes of BC blocks covering w x h, 0 for non-DXT types.
size_t paa_block_data_size(Paa_Type t, int w, int h);
// Bytes per pixel of the uncompressed non-DXT types.
int paa_bytes_per_pixel(Paa_Type t);

/*
The mipmap's pixel data with the file compression removed: BC blocks for DXT, 16/32-bit pixels or palette
indices otherwise. Points at the stored bytes when they were not compressed.
*/
Arma_Error paa_mipmap_pixels(const Paa* p, size_t index, Arena* arena, const uint8_t** out, size_t* size);
// Decodes a mipmap to RGBA8 (r, g, b, a per pixel, rows top to bottom).
Arma_Error paa_decode(const Paa* p, size_t index, bool apply_swizzle, Arena* arena, uint8_t** rgba);
/*
Undoes a channel swizzle in place: after this each pixel holds the channels of the source image the texture was
converted from (e.g. a `_nohq` normal map's red channel moved back out of alpha).
*/
void paa_unswizzle(uint8_t* rgba, size_t size, const uint8_t swizzle[4]);

// BC1 / BC2 / BC3 (DXT1 / DXT3 / DXT5) blocks to and from RGBA8.
void paa_decode_bc1(const uint8_t* src, size_t src_size, int w, int h, uint8_t* out);
void paa_decode_bc2(const uint8_t* src, size_t src_size, int w, int h, uint8_t* out);
void paa_decode_bc3(const uint8_t* src, size_t src_size, int w, int h, uint8_t* out);
void paa_encode_bc1(const uint8_t* rgba, int w, int h, bool alpha_mode, uint8_t* out);
void paa_encode_bc2(const uint8_t* rgba, int w, int h, uint8_t* out);
void paa_encode_bc3(const uint8_t* rgba, int w, int h, uint8_t* out);

/*
Writing. `paa_save` writes a texture back: type word, taggs as stored (except OFFS, whose mipmap offsets are
recomputed), palette, mipmaps with their stored (compressed) data and flags, and the trailer. A loaded texture
saved unchanged is byte-identical.

`paa_encode` builds a texture from RGBA8 the way ImageToPAA lays it out:
    taggs      AVGC (average colour, linear light, alpha-weighted), MAXC (white), FLAG (1 when the image has
               alpha), OFFS (mipmap offsets)
    mipmaps    box-filtered in linear light, halving down to a 4-pixel side for DXT and 1 for the rest; DXT
               levels 256 pixels or more across are LZO-compressed, other types LZSS-compressed whenever that is
               smaller
    trailer    u16 0 + u32 0
DXT2 / DXT4 (premultiplied) and P8 are not encoded.
*/
Arma_Error paa_save(const Paa* p, Arena* arena, uint8_t** out, size_t* size);

typedef struct Paa_Encode_Options
{
    Paa_Type type; // PAA_UNKNOWN: DXT5 when any pixel has alpha below 255, otherwise DXT1
    bool mipmaps;  // the whole chain; false writes only the full-size level
} Paa_Encode_Options;

// Builds a texture from RGBA8 pixels (rows top to bottom). Sides must be powers of two. NULL options: the
// type chosen by alpha, with mipmaps.
Arma_Error paa_encode(const uint8_t* rgba, int width, int height, const Paa_Encode_Options* options, Arena* arena, Paa* out);
// The average colour, in linear light and weighted by alpha; alpha is a plain average.
void paa_average_color(const uint8_t* rgba, size_t size, uint8_t out[4]);

#endif // ARMA_PAA_H
