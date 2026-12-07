/*
texHeaders.bin: an index of every texture in an addon, written by Binarize (`-texheader`) into the PBO root so
the engine need not open each PAA to learn its size, format and mipmaps. Little endian.

    "0DHT" u32 version (1) u32 count
    count * texture:
        u32 palettes (1), u32 palette pointer (0)
        4 * f32 average colour (RGBA, the PAA's AVGC / 255)
        4 * u8 (BGRA), 4 * u8 (BGRA)     see `Texheaders_Texture`
        u32 clamp flags (0), u32 transparent colour (0xFFFFFFFF)
        u8 has max colour, u8 alpha, u8 transparent, u8 alpha non-opaque
        u32 mipmap count, u32 format (see `Texheaders_Format`), u8 little endian (1), u8 is PAA
        cstring path (relative to the texHeaders.bin, backslashes)
        u32 texture type (from the file name suffix, see `Texheaders_Texture_Type`), u32 mipmap count again
        mipmap count * (u16 width, u16 height, u16 0, u8 format, u8 3, u32 offset of the mipmap in the PAA)
        u32 PAA file size
*/

#ifndef ARMA_TEXHEADERS_H
#define ARMA_TEXHEADERS_H

#include "arma/paa.h"

#define TEXHEADERS_MAGIC "0DHT"
#define TEXHEADERS_VERSION 1u

// Pixel formats, as numbered in texHeaders (not the PAA type word).
typedef enum Texheaders_Format
{
    TEXHEADERS_P8 = 0,
    TEXHEADERS_AI88 = 1,
    TEXHEADERS_RGB565 = 2,
    TEXHEADERS_ARGB1555 = 3,
    TEXHEADERS_ARGB4444 = 4,
    TEXHEADERS_ARGB8888 = 5,
    TEXHEADERS_DXT1 = 6,
    TEXHEADERS_DXT2 = 7,
    TEXHEADERS_DXT3 = 8,
    TEXHEADERS_DXT4 = 9,
    TEXHEADERS_DXT5 = 10,
} Texheaders_Format;

// Texture types (the engine's TextureType), as Binarize assigns them from the file name.
typedef enum Texheaders_Texture_Type
{
    TEXHEADERS_TYPE_COLOR = 0,           // sRGB colour; everything not listed below
    TEXHEADERS_TYPE_COLOR_LINEAR = 1,    // _sky, _lco (except satellite tiles)
    TEXHEADERS_TYPE_DETAIL = 2,          // _detail, _cdt, _dt, _mco
    TEXHEADERS_TYPE_NORMAL = 3,          // _no, _non, _nopx, _noex, _nohq, _novhq, _nofhq, _nof, _nofex, _ns, ...
    TEXHEADERS_TYPE_IRRADIANCE = 4,
    TEXHEADERS_TYPE_RANDOM = 5,
    TEXHEADERS_TYPE_TREE_CROWN = 6,
    TEXHEADERS_TYPE_MACRO = 7,           // _mc
    TEXHEADERS_TYPE_AMBIENT_SHADOW = 8,  // _as
    TEXHEADERS_TYPE_SPECULAR = 9,        // _sm, _smdi
    TEXHEADERS_TYPE_DITHER = 10,
    TEXHEADERS_TYPE_DETAIL_SPECULAR = 11, // _dtsmdi
    TEXHEADERS_TYPE_MASK = 12,           // _mask
    TEXHEADERS_TYPE_THERMAL = 13,        // _ti_ca
} Texheaders_Texture_Type;

typedef struct Texheaders_Mipmap
{
    uint16_t width, height;
    uint16_t zero;   // 0
    uint8_t format;  // the texture's format again
    uint8_t three;   // 3
    uint32_t offset; // of the mipmap header in the PAA
} Texheaders_Mipmap;

typedef struct Texheaders_Texture
{
    uint32_t palettes;         // 1
    uint32_t palette_pointer;  // 0
    float average_color[4];    // RGBA, 0..1
    uint8_t color_a[4];        // BGRA as stored; the wiki calls it the AVGC bytes (0 in Binarize's output)
    uint8_t color_b[4];        // the PAA's MAXC, BGRA
    uint32_t clamp_flags;      // 0
    uint32_t transparent_color; // 0xFFFFFFFF
    bool has_max_color;
    bool alpha;       // PAA FLAG 1: alpha blended
    bool transparent; // PAA FLAG 2: alpha tested
    bool alpha_non_opaque;
    Texheaders_Format format;
    bool little_endian; // true
    bool is_paa;        // false for .pac
    String_View path;
    uint32_t texture_type;
    uint32_t stored_mipmap_count; // the first count field (equal to mipmap_count in BI's files)
    Texheaders_Mipmap* mipmaps;
    size_t mipmap_count;
    uint32_t file_size;
} Texheaders_Texture;

typedef struct Texheaders
{
    uint32_t version;
    Texheaders_Texture* textures;
    size_t texture_count;
} Texheaders;

// Strings stay borrowed from `data`.
Arma_Error texheaders_load(Arena* arena, uint8_t* data, size_t size, Texheaders* out);
Arma_Error texheaders_load_file(Arena* arena, const char* path, Texheaders* out);
// The texture with a path (relative to the texHeaders.bin; case and slash direction ignored), or NULL.
Texheaders_Texture* texheaders_find(const Texheaders* th, String_View path);

// Writes a texHeaders.bin. A loaded file comes back byte for byte.
Arma_Error texheaders_save(const Texheaders* th, Arena* arena, uint8_t** out, size_t* size);

// The texHeaders format of a PAA type; false for types texHeaders has no number for.
bool texheaders_format_of(Paa_Type t, Texheaders_Format* out);

/*
The texture type Binarize gives a file name: the suffix before the extension (Binarize's table of `_co.`,
`_nohq.`, ...; `_ti_ca` is thermal). Satellite tiles (`s_000_000_lco`) are colour, not linear colour, as in
every shipped texHeaders.bin.
*/
Texheaders_Texture_Type texheaders_texture_type_of(String_View path);

/*
The entry Binarize writes for a texture: `path` is relative to the texHeaders.bin (copied), `file_size` the
PAA's size. The average colour comes from the AVGC tagg (as float multiplied by 1/255, which is how Binarize
rounds).
*/
Arma_Error texheaders_texture_from_paa(Arena* arena, const Paa* p, String_View path, size_t file_size, bool is_paa,
                                       Texheaders_Texture* out);

/*
Builds the texHeaders of a folder: every .paa and .pac below it, paths relative to it, sorted by lowercase
path. (Binarize's own order is not reproduced: it differs between files, and the engine looks textures up by
name.)
*/
Arma_Error texheaders_build_from_folder(Arena* arena, const char* dir, Texheaders* out);

#endif // ARMA_TEXHEADERS_H
