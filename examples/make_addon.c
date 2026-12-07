/*
Example: build a small addon PBO from scratch and read it back.

Usage: make_addon [out.pbo]          (default: example_addon.pbo in the current directory)

Needs no game data. The addon holds a config (binarised, as Arma ships them) and a generated texture:

    example_addon.pbo   prefix "example\addon"
        config.bin              CfgPatches and a recoloured Offroad in CfgVehicles
        data\checker_co.paa     a 256x256 checkerboard, DXT1 with mipmaps

Steps:
  1. cfg_load_text   preprocesses (#define, macros) and parses config.cpp text
  2. cfg_write_rap   binarises it into config.bin, as CfgConvert does
  3. paa_encode      makes a texture from RGBA pixels, as ImageToPAA does; paa_save gives its bytes
  4. pbo_pack        packs the files with a "prefix" property and the SHA1 trailer
  5. pbo_open        reads the archive back: hash, entries, and the config compared with the source
*/

#include <stdio.h>

#include "arma.h"

// The texture path is a game path: the PBO's prefix, then the path inside it.
static const char CONFIG_CPP[] =
    "#define PREFIX \\example\\addon\n"
    "#define QUOTE(s) #s\n"
    "#define TEXTURE(name) QUOTE(PREFIX\\data\\name)\n"
    "\n"
    "class CfgPatches\n"
    "{\n"
    "    class Example_Addon\n"
    "    {\n"
    "        units[] = {\"Example_Offroad_F\"};\n"
    "        weapons[] = {};\n"
    "        requiredVersion = 2.0;\n"
    "        requiredAddons[] = {\"A3_Soft_F\"};\n"
    "    };\n"
    "};\n"
    "\n"
    "class CfgVehicles\n"
    "{\n"
    "    class C_Offroad_01_F;\n"
    "    class Example_Offroad_F: C_Offroad_01_F\n"
    "    {\n"
    "        displayName = \"Checkered Offroad\";\n"
    "        maxSpeed = 120;\n"
    "        hiddenSelectionsTextures[] = {TEXTURE(checker_co.paa), TEXTURE(checker_co.paa)};\n"
    "    };\n"
    "};\n";

static Arma_Error write_file(const char* path, const uint8_t* data, size_t size)
{
    FILE* f = fopen(path, "wb");
    if (!f) return ARMA_ERR_IO;
    size_t written = fwrite(data, 1, size, f);
    return fclose(f) == 0 && written == size ? ARMA_OK : ARMA_ERR_IO;
}

static Arma_Error make_texture(Arena* arena, uint8_t** out, size_t* size)
{
    enum { SIDE = 256, CELL = 32 };
    uint8_t* rgba = arena_alloc(arena, SIDE * SIDE * 4);
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++)
        {
            uint8_t* p = rgba + (y * SIDE + x) * 4;
            bool dark = ((x / CELL) + (y / CELL)) & 1;
            p[0] = dark ? 30 : 230;
            p[1] = dark ? 30 : 180;
            p[2] = dark ? 30 : 40;
            p[3] = 255;
        }

    // NULL options: DXT1 (no pixel has alpha below 255) with the whole mipmap chain.
    Paa paa = {0};
    TRY(paa_encode(rgba, SIDE, SIDE, NULL, arena, &paa));
    return paa_save(&paa, arena, out, size);
}

static Arma_Error build(Arena* arena, const char* out_path, Config* source)
{
    // 1. Text config: preprocess and parse. A preprocessor with include dirs or cfg_vfs_resolver could also
    // resolve #include "\a3\..." (cfg_load_file resolves includes next to a file on disk).
    Cfg_Preprocessor pp;
    cfg_preprocessor_init(&pp, arena);
    Arma_Error err = cfg_load_text(&pp, SV(CONFIG_CPP), SV("config.cpp"), arena, source);
    if (err)
    {
        fprintf(stderr, "config.cpp(%d): %s\n", pp.error_line, arma_error_name(err));
        return err;
    }

    // 2. Binarise.
    Cfg_Rap_Options rap = {0};
    uint8_t* config_bin;
    size_t config_bin_size;
    TRY(cfg_write_rap(source, &rap, arena, &config_bin, &config_bin_size));

    // 3. The texture.
    uint8_t* paa;
    size_t paa_size;
    TRY(make_texture(arena, &paa, &paa_size));

    // 4. Pack. Entry names are backslash separated and relative to the prefix.
    Pbo_Pack_File files[] = {
        {.name = SV("config.bin"), .data = config_bin, .size = config_bin_size},
        {.name = SV("data\\checker_co.paa"), .data = paa, .size = paa_size},
    };
    Pbo_Property properties[] = {{SV("prefix"), SV("example\\addon")}};
    Pbo_Pack_Options options = {.properties = properties, .property_count = 1, .hash = true};
    uint8_t* pbo;
    size_t pbo_size;
    TRY(pbo_pack(files, sizeof(files) / sizeof(files[0]), &options, arena, &pbo, &pbo_size));

    err = write_file(out_path, pbo, pbo_size);
    if (err) fprintf(stderr, "%s: cannot write\n", out_path);
    else printf("wrote %s (%zu bytes)\n", out_path, pbo_size);
    return err;
}

static Arma_Error check(Arena* arena, const char* path, const Config* source)
{
    // 5. Read it back as any PBO.
    Pbo p;
    TRY(pbo_open(arena, path, &p));
    printf("  prefix " SV_FMT ", SHA1 %s\n", SV_ARG(pbo_prefix(&p)), pbo_verify_hash(&p) ? "ok" : "wrong");
    for (size_t i = 0; i < p.entry_count; i++) printf("  %8u  " SV_FMT "\n", p.entries[i].data_size, SV_ARG(p.entries[i].name));

    uint8_t* data;
    size_t size;
    Config cfg = {0};
    Paa paa = {0};
    Arma_Error err = pbo_read_file(&p, SV("config.bin"), arena, &data, &size);
    if (!err) err = cfg_load(arena, data, size, &cfg);
    // Paths with the prefix work too, as the game writes them in configs.
    if (!err) err = pbo_read_file(&p, SV("\\example\\addon\\data\\checker_co.paa"), arena, &data, &size);
    if (!err) err = paa_load(arena, data, size, false, &paa);
    if (!err)
    {
        printf("\n  config.bin is %s, the same tree as the source: %s\n",
               cfg.source == CFG_SOURCE_RAP ? "raP" : "text", cfg_equal_class(cfg.root, source->root, 0) ? "yes" : "no");
        printf("  checker_co.paa: %dx%d, %zu mipmaps, average colour %u %u %u\n", paa_width(&paa), paa_height(&paa),
               paa.mipmap_count, paa.average_color[0], paa.average_color[1], paa.average_color[2]);

        // A value through its full path; Example_Offroad_F's parent is only declared here, so a value it
        // inherits (like model) cannot be found outside the game's merged config.
        Cfg_Entry* tex = cfg_lookup(cfg.root, SV("CfgVehicles/Example_Offroad_F/hiddenSelectionsTextures"));
        String_View first;
        if (tex && tex->value.as.array.count && cfg_as_string(tex->value.as.array.items[0], &first))
            printf("  hiddenSelectionsTextures[0] = \"" SV_FMT "\"\n", SV_ARG(first));

        // The binarised config, back as text (what afinfo --text and CfgConvert -txt print).
        printf("\n" SV_FMT, SV_ARG(cfg_to_text(&cfg, arena)));
    }
    pbo_close(&p);
    return err;
}

int main(int argc, char** argv)
{
    const char* out_path = argc > 1 ? argv[1] : "example_addon.pbo";
    Arena arena = {0};
    Config source;
    Arma_Error err = build(&arena, out_path, &source);
    if (!err) err = check(&arena, out_path, &source);
    if (err) fprintf(stderr, "%s\n", arma_error_name(err));
    arena_free(&arena);
    return err ? 1 : 0;
}
