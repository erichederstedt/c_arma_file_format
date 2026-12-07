/*
FXY fonts: a glyph table whose pixels live in sibling PAA pages (`Purista10.fxy` -> `Purista10-01.paa`,
`Purista10-02.paa`, ...).

Three layouts:

    OFP (no header)       records of u16 code - 0x20, page, x, y, width, height. Codes are bytes in the
                          font's 8-bit code page (cp1252, cp1250 for the CZ_ fonts), not Unicode.
    "BIFo" u32 0x101      records of u16 code - 0x20, page, x, y, width, height, advance.
    "BIFo" u32 0x102      pages until the end:
                            u16 page, i32 line height, i32 ascent,
                            u32 count + count * (u16 first, u16 second, i32 amount)      kerning
                            u32 count + count * (u16 code, u16 x, y, width, height,
                                                 i32 x_offset, y_offset, advance)        glyphs

Pages count from 1. A glyph rectangle can reach one pixel past the edge of its page (its width or height is often
one more than the pixels it covers). In version 2, kerning pairs are stored on the page of their first character,
and FontToTGA writes x/y offsets of -10 for glyphs without pixels (the space).

Writing uses the font's `version` layout. Version 2 writes `pages` with the glyph and kerning ranges they hold; a
loaded font comes back byte for byte. For a font built in code, `fxy_rebuild_pages` makes the pages from the
glyphs' pages (kerning goes to the page of its first character, as FontToTGA stores it).
*/

#ifndef ARMA_FXY_H
#define ARMA_FXY_H

#include "arma/common.h"

#define FXY_VERSION_1 0x101
#define FXY_VERSION_2 0x102
// Version 2 x/y offset of glyphs without pixels.
#define FXY_EMPTY_GLYPH_OFFSET (-10)
// OFP and version 1 store the character minus this.
#define FXY_CODE_BASE 0x20

typedef enum Fxy_Version
{
    FXY_OFP, // headerless, no advance
    FXY_V1,
    FXY_V2,
} Fxy_Version;

typedef struct Fxy_Glyph
{
    uint32_t code;           // UTF-16 code unit; a code-page byte in OFP fonts
    uint16_t page;           // texture page, from 1
    uint16_t x, y;           // top left of the rectangle on the page
    uint16_t width, height;
    int32_t x_offset;        // V2: pen position -> left of the rectangle (0 otherwise)
    int32_t y_offset;        // V2: top of the line -> top of the rectangle (0 otherwise)
    int32_t advance;         // how far the pen moves; OFP has none and uses the width
} Fxy_Glyph;

typedef struct Fxy_Kerning
{
    uint16_t first, second;
    int32_t amount; // added to the advance of `first` when `second` follows
} Fxy_Kerning;

// A version 2 page, with the ranges of `Fxy_Font.glyphs` and `Fxy_Font.kerning` stored on it.
typedef struct Fxy_Page
{
    uint16_t page;
    int32_t height; // line height in pixels
    int32_t ascent; // top of the line -> baseline
    size_t first_glyph, glyph_count;
    size_t first_kerning, kerning_count;
} Fxy_Page;

typedef struct Fxy_Index_Entry
{
    uint32_t code;
    size_t glyph;
} Fxy_Index_Entry;

/*
A font. Its arrays grow in `arena` (set it before building a font in code). `index` maps a code to its first
glyph; `fxy_rebuild_index` remakes it after the glyphs change.
*/
typedef struct Fxy_Font
{
    Arena* arena;
    Fxy_Version version;
    Fxy_Glyph* glyphs; // file order (version 2: all pages one after another)
    size_t glyph_count, glyph_cap;
    Fxy_Kerning* kerning; // version 2 only
    size_t kerning_count, kerning_cap;
    Fxy_Page* pages; // version 2 only
    size_t page_count, page_cap;
    Fxy_Index_Entry* index; // sorted by code
    size_t index_count;
} Fxy_Font;

/*
Parses a font. Data without the "BIFo" signature is read as an OFP font, which has no header: it must be whole
12-byte records with increasing codes and pages from 1 to 255.
*/
Arma_Error fxy_load(Arena* arena, const uint8_t* data, size_t size, Fxy_Font* out);
Arma_Error fxy_load_file(Arena* arena, const char* path, Fxy_Font* out);

// The first glyph of a character, or NULL.
Fxy_Glyph* fxy_find(const Fxy_Font* f, uint32_t code);
// The kerning of `first` followed by `second`; 0 without a pair (always in OFP and version 1).
int32_t fxy_kerning(const Fxy_Font* f, uint32_t first, uint32_t second);
// Line height and ascent (version 2, from the first page); false without pages.
bool fxy_metrics(const Fxy_Font* f, int32_t* height, int32_t* ascent);
// The highest texture page any glyph uses; the font needs pages 1 through this.
int fxy_page_count(const Fxy_Font* f);
/*
The texture of a page, next to the font: `Fonts\Purista\Purista10.fxy` and page 1 give
`Fonts\Purista\Purista10-01.paa`. A `.fxy` extension (any case) is dropped.
*/
char* fxy_texture_path(Arena* arena, String_View fxy_path, int page);
void fxy_rebuild_index(Fxy_Font* f);

Arma_Error fxy_save(const Fxy_Font* f, Arena* arena, uint8_t** out, size_t* size);
/*
Version 2: orders glyphs by page and kerning by the page of its first character (otherwise keeping their order),
and remakes `pages` with the given line metrics. Pairs whose first character has no glyph go to the first page.
*/
Arma_Error fxy_rebuild_pages(Fxy_Font* f, int32_t height, int32_t ascent);

#endif // ARMA_FXY_H
