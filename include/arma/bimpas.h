/*
.bimpas: transition materials (Xbox Elite, Visitor 3), the precursor of terrain RVMATs. A config (text or raP) of
numbered passes, each blending one surface material in with an alpha at each corner of a cell:

    class Pass0 { material = "LandText\az.rvmat"; texture = "LandText\az.paa"; trAlpha = 1; };
    class Pass1 { material = "LandText\ba.rvmat"; texture = "LandText\ba.paa"; blAlpha = 1; };

A missing corner alpha is 0. Everything the typed fields do not cover stays reachable through `Bimpas.config`.

The wiki notes that some binarised files have spaces where zero bytes should be. No such file has turned up, so
the raP reader is not lenient about it.

Writing puts the passes back into `config` and saves it. A field is written only when it differs from what the
config holds (a missing alpha counts as 0), so a file loaded and saved unchanged keeps every entry as it was.
Passes without a class get a new `PassN` class; passes removed from the list stay in the config.
*/

#ifndef ARMA_BIMPAS_H
#define ARMA_BIMPAS_H

#include "arma/config.h"

typedef enum Bimpas_Corner
{
    BIMPAS_TOP_LEFT,
    BIMPAS_TOP_RIGHT,
    BIMPAS_BOTTOM_LEFT,
    BIMPAS_BOTTOM_RIGHT,
} Bimpas_Corner;

extern const char* const BIMPAS_CORNER_NAMES[4]; // "tlAlpha", "trAlpha", "blAlpha", "brAlpha"

typedef struct Bimpas_Pass
{
    String_View name; // "Pass0"
    int64_t index;    // the N in PassN
    String_View material; // an .rvmat
    String_View texture;
    float alpha[4]; // by Bimpas_Corner: tl, tr, bl, br
    Cfg_Class* cls;
} Bimpas_Pass;

typedef struct Bimpas
{
    Bimpas_Pass* passes; // sorted by index
    size_t pass_count, pass_cap;
    Config config;
} Bimpas;

Arma_Error bimpas_load(Arena* arena, const uint8_t* data, size_t size, Bimpas* out);
Arma_Error bimpas_load_file(Arena* arena, const char* path, Bimpas* out);
// Reads the passes from an already loaded config.
Arma_Error bimpas_from_config(Arena* arena, const Config* cfg, Bimpas* out);
// The pass with a given index, or NULL.
Bimpas_Pass* bimpas_pass(const Bimpas* b, int64_t index);

typedef enum Bimpas_Save_Format
{
    BIMPAS_SAVE_SAME, // the format the file was loaded from (text for a new one)
    BIMPAS_SAVE_TEXT,
    BIMPAS_SAVE_RAP,
} Bimpas_Save_Format;

// Writes the typed fields into `b->config` (creating it for a new file).
void bimpas_to_config(Bimpas* b, Arena* arena);
Arma_Error bimpas_save(Bimpas* b, Bimpas_Save_Format format, Arena* arena, uint8_t** out, size_t* size);

#endif // ARMA_BIMPAS_H
