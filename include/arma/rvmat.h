/*
RVMAT materials: a typed view over a config tree (text or binarised).

    class StageN  { texture = "..."; uvSource = "tex"; class uvTransform { aside[]; up[]; dir[]; pos[] }; }
    class TexGenN { uvSource = "tex"; class uvTransform { ... }; }
    stages may instead name a TexGen (`texGen = 1;`, Arma 3 "super" shader materials)

Everything the typed fields do not cover stays reachable through `Rvmat.config`.

Writing: the typed fields are written back into `config`, which is then written as text or raP. A field is written
only when it differs from what the config already holds, so a material loaded and saved unchanged keeps every
entry as it was (and a binarised one comes back byte for byte). Stages and TexGens without a class get a new
`StageN` / `TexGenN` class; stages removed from the list stay in the config.

A material built from scratch starts from a zeroed `Rvmat`: every typed field is then written, so set the colours
you want (the engine's defaults are ambient and diffuse 1,1,1,1, the rest 0).
*/

#ifndef ARMA_RVMAT_H
#define ARMA_RVMAT_H

#include "arma/config.h"

typedef struct Rvmat_Uv_Transform
{
    float aside[3], up[3], dir[3], pos[3];
} Rvmat_Uv_Transform;

extern const Rvmat_Uv_Transform RVMAT_IDENTITY_UV; // aside 1,0,0, up 0,1,0, the rest 0

typedef struct Rvmat_Stage
{
    String_View name; // "Stage1"
    int64_t index;    // the N in StageN
    String_View texture;
    String_View uv_source; // "tex", "tex1", "none" ...; "" when the stage uses a TexGen
    int64_t tex_gen;       // index of the TexGen class, -1 when none
    String_View filter;
    Rvmat_Uv_Transform uv_transform;
    bool has_transform;
    Cfg_Class* cls;
} Rvmat_Stage;

typedef struct Rvmat_Tex_Gen
{
    String_View name;
    int64_t index;
    String_View uv_source;
    Rvmat_Uv_Transform uv_transform;
    bool has_transform;
    Cfg_Class* cls;
} Rvmat_Tex_Gen;

typedef struct Rvmat
{
    float ambient[4];
    float diffuse[4];
    float forced_diffuse[4];
    float emissive[4]; // stored as "emmisive" (BI's spelling)
    float specular[4];
    float specular_power;
    String_View pixel_shader;
    String_View vertex_shader;
    String_View main_light;
    String_View fog_mode;
    String_View surface_info;
    String_View* render_flags;
    size_t render_flag_count;
    Rvmat_Stage* stages; // sorted by index
    size_t stage_count, stage_cap;
    Rvmat_Tex_Gen* tex_gens; // sorted by index
    size_t tex_gen_count, tex_gen_cap;
    Config config;
} Rvmat;

Arma_Error rvmat_load(Arena* arena, const uint8_t* data, size_t size, Rvmat* out);
Arma_Error rvmat_load_file(Arena* arena, const char* path, Rvmat* out);
// Reads the typed fields from an already loaded config.
Arma_Error rvmat_from_config(Arena* arena, const Config* cfg, Rvmat* out);

// The UV source a stage uses: its own, else its TexGen's, else "tex" (the engine's default).
String_View rvmat_stage_uv_source(const Rvmat* m, const Rvmat_Stage* s);
// The stage with a given index, or NULL.
Rvmat_Stage* rvmat_stage(const Rvmat* m, int64_t index);

typedef enum Rvmat_Save_Format
{
    RVMAT_SAVE_SAME, // the format the material was loaded from (text for a new one)
    RVMAT_SAVE_TEXT,
    RVMAT_SAVE_RAP,
    RVMAT_SAVE_RAP_OFP,
} Rvmat_Save_Format;

// Writes the typed fields into `m->config` (creating it for a new material).
Arma_Error rvmat_to_config(Rvmat* m, Arena* arena);
Arma_Error rvmat_save(Rvmat* m, Rvmat_Save_Format format, Arena* arena, uint8_t** out, size_t* size);

#endif // ARMA_RVMAT_H
