/*
Corpus sweep: parses every supported file in the game installs and reports pass/fail per format.

Usage: corpus [--roots=a3,samples,tools,cwa,a12] [--formats=pbo,paa,...] [--limit=N] [--verify-hash] [--out=report.md]

(The single-dash spellings of the Odin tool, `-roots=...`, are accepted too.)

Files inside PBOs are parsed too. Each format has a handler in `HANDLERS`. Where a format has a writer, the file is
also written back and must come out byte for byte (WRP and ODOL are also re-encoded or moved and read again).
*/

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>

#include "arma.h"
#include "cargs.h"
#include "utils/fs.h"
#include "arma/utils/str_map.h"
#include "testdata.h"

// ---- handlers ----

#define VERSION_SIZE 256

// Parses a file; writes a short description of its version into `version` (which may be set on failure too).
typedef Arma_Error (*Handler_Fn)(uint8_t* data, size_t size, const char* path, Arena* arena, char* version);

typedef struct Handler
{
    const char* name;
    const char* extensions[3];
    Handler_Fn parse;
    const char* magic;          // optional: only files starting with this are this format
    size_t magic_size;
    const char* file_names[3];  // optional: only files with one of these names (lowercase)
    const char* name_prefix;    // optional: only files whose name starts with this (lowercase)
} Handler;

typedef struct Loose_Tree
{
    char* base; // lowercase directory path prefix
    Vfs vfs;
} Loose_Tree;

static Vfs g_vfs;                   // every PBO of the root being walked, for #include in text configs
static bool g_vfs_mounted;
static String_View g_current_prefix; // prefix of the PBO being processed
static Loose_Tree g_loose_trees[2];  // loose game trees of the root being walked, for #include in loose configs
static size_t g_loose_tree_count;

static bool same_bytes(const uint8_t* a, size_t an, const uint8_t* b, size_t bn)
{
    return an == bn && (an == 0 || memcmp(a, b, an) == 0);
}

static Loose_Tree* loose_tree_for(const char* path)
{
    for (size_t i = 0; i < g_loose_tree_count; i++)
    {
        const char* base = g_loose_trees[i].base;
        size_t n = strlen(base);
        if (strlen(path) < n) continue;
        bool match = true;
        for (size_t k = 0; k < n && match; k++) match = sv_lower_char(path[k]) == base[k];
        if (match) return &g_loose_trees[i];
    }
    return NULL;
}

// Next to the including file first, then through the loose tree's mounts.
static bool loose_resolver(Cfg_Preprocessor* pp, String_View include, String_View from, Arena* arena, String_View* path,
                           String_View* contents)
{
    if (cfg_fs_resolver(pp, include, from, arena, path, contents)) return true;
    return cfg_vfs_resolver(pp, include, from, arena, path, contents);
}

static Arma_Error parse_config(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    Config cfg;
    const char* sep = strstr(path, "::");
    bool inside_pbo = sep != NULL;
    if (cfg_is_rap(data, size) || cfg_is_compressed_rap(data, size))
    {
        TRY(cfg_load_rap(arena, data, size, &cfg));
    }
    else if (!inside_pbo && fs_exists(path))
    {
        // Loose text: resolve includes next to the file.
        Cfg_Preprocessor pp;
        cfg_preprocessor_init(&pp, arena);
        pp.resolver = cfg_fs_resolver;
        Loose_Tree* tree = loose_tree_for(path);
        if (tree)
        {
            // A sample tree: absolute includes (`\ca\...`) through its mounts.
            pp.resolver = loose_resolver;
            pp.user_data = &tree->vfs;
        }
        TRY(cfg_load_text(&pp, string_view((char*)data, size), string_view_s((char*)path), arena, &cfg));
    }
    else if (inside_pbo)
    {
        // Inside a PBO: resolve includes through all the PBOs of this install.
        Cfg_Preprocessor pp;
        cfg_preprocessor_init(&pp, arena);
        pp.resolver = cfg_vfs_resolver;
        pp.user_data = &g_vfs;
        char* game_path = arena_printf(arena, SV_FMT "\\%s", SV_ARG(g_current_prefix), sep + 2);
        TRY(cfg_load_text(&pp, string_view((char*)data, size), string_view_s(game_path), arena, &cfg));
    }
    else
    {
        TRY(cfg_load(arena, data, size, &cfg));
    }
    // Round trip: binarised configs printed as text must parse back to the same tree.
    if (cfg.source != CFG_SOURCE_TEXT)
    {
        String_View text = cfg_to_text(&cfg, arena);
        Config back;
        Arma_Error perr = cfg_parse(arena, text, &back, NULL);
        if (perr)
        {
            strcpy(version, "roundtrip-parse");
            return perr;
        }
        if (!cfg_equal_class(cfg.root, back.root, 0))
        {
            strcpy(version, "roundtrip-diff");
            return ARMA_ERR_INVALID_DATA;
        }
    }
    // Writing raP: a binarised config must come back as the same bytes, a text one as the same tree.
    {
        const uint8_t* raw = data;
        size_t raw_size = size;
        if (cfg_is_compressed_rap(data, size))
        {
            uint8_t* unpacked;
            TRY(lzss_decompress_unknown_size(arena, data, size, LZSS_CHECKSUM_UNSIGNED, &unpacked, &raw_size));
            raw = unpacked;
        }
        Cfg_Rap_Options opt = {cfg.source == CFG_SOURCE_RAP_OFP, false};
        uint8_t* bin;
        size_t bin_size;
        TRY(cfg_write_rap(&cfg, &opt, arena, &bin, &bin_size));
        if (cfg.source != CFG_SOURCE_TEXT)
        {
            if (!same_bytes(bin, bin_size, raw, raw_size))
            {
                strcpy(version, "rap-rewrite-differs");
                return ARMA_ERR_INVALID_DATA;
            }
        }
        else
        {
            Config back;
            TRY(cfg_load_rap(arena, bin, bin_size, &back));
            if (!cfg_equal_class(cfg.root, back.root, 0))
            {
                strcpy(version, "rap-write-diff");
                return ARMA_ERR_INVALID_DATA;
            }
        }
    }
    switch (cfg.source)
    {
    case CFG_SOURCE_RAP: strcpy(version, cfg_is_compressed_rap(data, size) ? "rap (lzss)" : "rap"); break;
    case CFG_SOURCE_RAP_OFP: strcpy(version, "rap-ofp"); break;
    case CFG_SOURCE_TEXT: strcpy(version, "text"); break;
    }
    return ARMA_OK;
}

static Arma_Error parse_rvmat(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    TRY(parse_config(data, size, path, arena, version));
    Rvmat m;
    TRY(rvmat_load(arena, data, size, &m));
    // Writing: an unchanged material saved in its own format gives back the same bytes (raP) or tree (text).
    uint8_t* out;
    size_t out_size;
    TRY(rvmat_save(&m, RVMAT_SAVE_SAME, arena, &out, &out_size));
    if (m.config.source != CFG_SOURCE_TEXT)
    {
        if (!cfg_is_compressed_rap(data, size) && !same_bytes(out, out_size, data, size))
        {
            strcpy(version, "save-differs");
            return ARMA_ERR_INVALID_DATA;
        }
    }
    else
    {
        Config back;
        TRY(cfg_load(arena, out, out_size, &back));
        if (!cfg_equal_class(m.config.root, back.root, 0))
        {
            strcpy(version, "save-differs");
            return ARMA_ERR_INVALID_DATA;
        }
    }
    for (size_t i = 1; i < m.stage_count; i++)
        if (m.stages[i].index == m.stages[i - 1].index) return ARMA_ERR_INVALID_DATA;
    return ARMA_OK;
}

static Arma_Error parse_stringtable(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    (void)path;
    Stringtable st;
    TRY(stringtable_load(arena, data, size, &st));
    if (st.key_count == 0)
    {
        strcpy(version, "empty");
        return ARMA_ERR_INVALID_DATA;
    }
    // Writing: the table written and loaded back must be the same.
    uint8_t* out;
    size_t out_size;
    TRY(stringtable_save(&st, arena, &out, &out_size));
    Stringtable back;
    TRY(stringtable_load(arena, out, out_size, &back));
    if (!stringtable_equal(&st, &back))
    {
        strcpy(version, "write-differs");
        return ARMA_ERR_INVALID_DATA;
    }
    if (st.source == STRINGTABLE_XML) strcpy(version, "xml");
    else if (st.legacy_encoding) strcpy(version, "csv (legacy)");
    else strcpy(version, "csv");
    return ARMA_OK;
}

static const char* paa_type_name(Paa_Type t)
{
    switch (t)
    {
    case PAA_DXT1: return "DXT1";
    case PAA_DXT2: return "DXT2";
    case PAA_DXT3: return "DXT3";
    case PAA_DXT4: return "DXT4";
    case PAA_DXT5: return "DXT5";
    case PAA_ARGB4444: return "ARGB4444";
    case PAA_ARGB1555: return "ARGB1555";
    case PAA_AI88: return "AI88";
    case PAA_ARGB8888: return "ARGB8888";
    case PAA_P8: return "P8";
    default: return "Unknown";
    }
}

static Arma_Error parse_paa(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    bool is_pac = sv_ends_with_fold(string_view_s((char*)path), SV(".pac"));
    Paa p;
    TRY(paa_load(arena, data, size, is_pac, &p));
    uint8_t* rgba;
    TRY(paa_decode(&p, 0, false, arena, &rgba));
    // Writing: saved unchanged, the texture is the same bytes.
    uint8_t* out;
    size_t out_size;
    TRY(paa_save(&p, arena, &out, &out_size));
    if (!same_bytes(out, out_size, data, size))
    {
        strcpy(version, "save-differs");
        return ARMA_ERR_INVALID_DATA;
    }
    snprintf(version, VERSION_SIZE, "%s%s%s%s", paa_type_name(p.type), p.has_type ? "" : " (no type)",
             p.mipmaps[0].lzss_marker ? " lzss-marker" : "",
             memcmp(p.swizzle, PAA_DEFAULT_SWIZZLE, 4) != 0 ? " swizzled" : "");
    return ARMA_OK;
}

static Arma_Error parse_fxy(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    (void)path;
    Fxy_Font f;
    TRY(fxy_load(arena, data, size, &f));
    uint8_t* out;
    size_t out_size;
    TRY(fxy_save(&f, arena, &out, &out_size));
    if (!same_bytes(out, out_size, data, size))
    {
        strcpy(version, "save-differs");
        return ARMA_ERR_INVALID_DATA;
    }
    strcpy(version, f.version == FXY_OFP ? "OFP" : f.version == FXY_V1 ? "V1" : "V2");
    return ARMA_OK;
}

static Arma_Error parse_rtm(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    (void)path;
    Rtm_Animation a;
    TRY(rtm_load(arena, data, size, &a));
    // Writing: the animation written back is the same bytes.
    uint8_t* out;
    size_t out_size;
    TRY(rtm_write(&a, arena, &out, &out_size));
    if (!same_bytes(out, out_size, data, size))
    {
        strcpy(version, "write-differs");
        return ARMA_ERR_INVALID_DATA;
    }
    if (a.is_bmtr) snprintf(version, VERSION_SIZE, "BMTR v%u", a.bmtr.version);
    else
        snprintf(version, VERSION_SIZE, "%s%s", a.rtm.version == RTM_0101 ? "RTM_0101" : "RTM_0100",
                 a.rtm.has_metadata ? " +MDAT" : "");
    return ARMA_OK;
}

static Arma_Error parse_wss(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    (void)path;
    Wss w;
    TRY(wss_load(data, size, &w));
    uint8_t* out;
    size_t out_size;
    TRY(wss_save(&w, arena, &out, &out_size));
    if (!same_bytes(out, out_size, data, size))
    {
        strcpy(version, "save-differs");
        return ARMA_ERR_INVALID_DATA;
    }
    int16_t* samples;
    size_t count;
    TRY(wss_decode(&w, arena, &samples, &count));
    if (w.compression == WSS_NONE)
        snprintf(version, VERSION_SIZE, "PCM%u %uch", w.format.bits_per_sample, w.format.channels);
    else
        snprintf(version, VERSION_SIZE, "%s %uch", w.compression == WSS_DELTA8 ? "Delta8" : "Delta4", w.format.channels);
    return ARMA_OK;
}

static const char* ogg_codec_name(Ogg_Codec c)
{
    switch (c)
    {
    case OGG_CODEC_VORBIS: return "Vorbis";
    case OGG_CODEC_THEORA: return "Theora";
    case OGG_CODEC_OPUS: return "Opus";
    case OGG_CODEC_SKELETON: return "Skeleton";
    default: return "Unknown";
    }
}

static const char* theora_format_name(Ogg_Theora_Pixel_Format f)
{
    switch (f)
    {
    case OGG_THEORA_YUV420: return "YUV420";
    case OGG_THEORA_RESERVED: return "Reserved";
    case OGG_THEORA_YUV422: return "YUV422";
    case OGG_THEORA_YUV444: return "YUV444";
    default: return "Unknown";
    }
}

// Appends to a NUL-terminated buffer of VERSION_SIZE bytes.
static void append(char* buf, const char* fmt, ...)
{
    size_t n = strlen(buf);
    if (n + 1 >= VERSION_SIZE) return;
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf + n, VERSION_SIZE - n, fmt, args);
    va_end(args);
}

static Arma_Error parse_ogg(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    (void)path;
    Ogg o;
    TRY(ogg_load(arena, data, size, &o));
    char text[VERSION_SIZE] = {0};
    for (size_t i = 0; i < o.stream_count; i++)
    {
        const Ogg_Stream* s = &o.streams[i];
        if (i > 0) append(text, "+");
        append(text, "%s", ogg_codec_name(s->codec));
        if (s->header_errors) append(text, "(bad headers)");
        if (s->codec == OGG_CODEC_VORBIS) append(text, " %dch", s->vorbis.channels);
        else if (s->codec == OGG_CODEC_THEORA) append(text, " %s", theora_format_name(s->theora.pixel_format));
    }
    // Decode the audio of plain .ogg files (one Vorbis stream) and check its length against the granule.
    if (o.stream_count == 1 && o.streams[0].codec == OGG_CODEC_VORBIS)
    {
        int16_t* samples;
        size_t frames;
        int channels, rate;
        Arma_Error derr = ogg_decode_vorbis(data, size, arena, &samples, &frames, &channels, &rate);
        if (derr == ARMA_ERR_UNSUPPORTED_FEATURE)
        {
            append(text, " (floor 0, not decoded)");
            strcpy(version, text);
            return ARMA_OK;
        }
        if (derr) return derr;
        if ((int64_t)frames != o.streams[0].last_granule) return ARMA_ERR_INVALID_DATA; // decoded length differs
    }
    strcpy(version, text);
    return ARMA_OK;
}

static Arma_Error parse_p3d(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    (void)path;
    P3d_Model m;
    TRY(p3d_load(arena, data, size, true, &m));
    uint8_t* out;
    size_t out_size;
    switch (m.kind)
    {
    case P3D_MLOD:
        // Writing: the model written back is the same bytes.
        TRY(p3d_write_mlod(&m.mlod, arena, &out, &out_size));
        if (!same_bytes(out, out_size, data, size))
        {
            strcpy(version, "MLOD (write differs)");
            return ARMA_ERR_INVALID_DATA;
        }
        strcpy(version, "MLOD");
        return ARMA_OK;
    case P3D_ODOL7: strcpy(version, "ODOL v7"); return ARMA_OK;
    case P3D_ODOL: break;
    }
    P3d_Odol* v = &m.odol;
    // Every LOD body must end at its stored end address.
    for (size_t i = 0; i < v->lod_count; i++)
    {
        P3d_Lod* l = &v->lods[i];
        if (l->end != v->lod_end[i])
        {
            snprintf(version, VERSION_SIZE, "ODOL v%u (lod %zu ends at %zu, not %u)", v->version, i, l->end, v->lod_end[i]);
            return ARMA_ERR_INVALID_DATA;
        }
        size_t(*ranges)[2];
        if (!p3d_section_faces(l, v->version, arena, &ranges))
        {
            snprintf(version, VERSION_SIZE, "ODOL v%u (sections)", v->version);
            return ARMA_ERR_INVALID_DATA;
        }
    }
    // The header ends where the first LOD body starts.
    if (v->lod_count > 0)
    {
        size_t first = SIZE_MAX;
        for (size_t i = 0; i < v->lod_count; i++)
            if (v->lod_start[i] < first) first = v->lod_start[i];
        if (first != v->header_end)
        {
            snprintf(version, VERSION_SIZE, "ODOL v%u (header ends at %zu, first lod at %zu)", v->version, v->header_end, first);
            return ARMA_ERR_INVALID_DATA;
        }
    }
    // Writing: the model written back is the same bytes.
    TRY(p3d_write_odol(v, arena, &out, &out_size));
    if (!same_bytes(out, out_size, data, size))
    {
        snprintf(version, VERSION_SIZE, "ODOL v%u (write differs)", v->version);
        return ARMA_ERR_INVALID_DATA;
    }
    // A longer class name moves every LOD body: they must all still be read to their ends.
    v->info.property_class = string_view_s(arena_printf(arena, SV_FMT "_moved", SV_ARG(v->info.property_class)));
    TRY(p3d_write_odol(v, arena, &out, &out_size));
    P3d_Model back;
    TRY(p3d_load(arena, out, out_size, true, &back));
    P3d_Odol* bv = &back.odol;
    if (back.kind != P3D_ODOL || !sv_eq(bv->info.property_class, v->info.property_class) || bv->lod_count != v->lod_count)
    {
        snprintf(version, VERSION_SIZE, "ODOL v%u (rewrite)", v->version);
        return ARMA_ERR_INVALID_DATA;
    }
    for (size_t i = 0; i < bv->lod_count; i++)
    {
        if (bv->lods[i].end != bv->lod_end[i])
        {
            snprintf(version, VERSION_SIZE, "ODOL v%u (moved lod %zu ends at %zu, not %u)", v->version, i, bv->lods[i].end,
                     bv->lod_end[i]);
            return ARMA_ERR_INVALID_DATA;
        }
    }
    snprintf(version, VERSION_SIZE, "ODOL v%u", v->version);
    return ARMA_OK;
}

static const char* const BLOCK_NAMES[WRP_BLOCK_COUNT] = {
    "Geography", "Sound_Map",          "Material_Index", "Random",     "Grass",            "Primary_Texture",
    "Elevation", "Object_Offsets",     "Map_Object_Offsets", "Persistent", "Subdivision_Hints",
};

static Arma_Error parse_wrp(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    (void)path;
    Wrp w;
    TRY(wrp_load(arena, data, size, &w));
    uint8_t* out;
    size_t out_size;
    switch (w.kind)
    {
    case WRP_OPRW:
    {
        Wrp_Oprw* v = &w.oprw;
        // Indices must be in range.
        if (v->material_index)
            for (size_t i = 0; i < v->layer_x * v->layer_y; i++)
                if (v->material_index[i] >= v->material_count) return ARMA_ERR_INVALID_DATA;
        for (size_t i = 0; i < v->object_count; i++)
            if (v->objects[i].model_index >= v->model_count || v->objects[i].id > v->max_object_id)
                return ARMA_ERR_INVALID_DATA;
        // Writing: the terrain written back is the same bytes.
        TRY(wrp_write_oprw(v, arena, &out, &out_size));
        if (!same_bytes(out, out_size, data, size))
        {
            snprintf(version, VERSION_SIZE, "OPRW v%u (write differs)", v->version);
            return ARMA_ERR_INVALID_DATA;
        }
        // Re-encoded from scratch (no stored blocks), it must load back the same. Quad trees come out as stored.
        Wrp_Oprw fresh = *v;
        memset(fresh.stored, 0, sizeof(fresh.stored));
        TRY(wrp_write_oprw(&fresh, arena, &out, &out_size));
        Wrp back;
        TRY(wrp_load(arena, out, out_size, &back));
        Wrp_Oprw* bv = &back.oprw;
        if (back.kind != WRP_OPRW) return ARMA_ERR_INVALID_DATA;
        for (int b = 0; b < WRP_BLOCK_COUNT; b++)
        {
            if (bv->stored[b].hash != v->stored[b].hash)
            {
                snprintf(version, VERSION_SIZE, "OPRW v%u (%s re-encoded differs)", v->version, BLOCK_NAMES[b]);
                return ARMA_ERR_INVALID_DATA;
            }
        }
        static const Wrp_Oprw_Block quad_trees[] = {WRP_BLOCK_GEOGRAPHY, WRP_BLOCK_SOUND_MAP, WRP_BLOCK_MATERIAL_INDEX,
                                                    WRP_BLOCK_OBJECT_OFFSETS, WRP_BLOCK_MAP_OBJECT_OFFSETS};
        for (size_t i = 0; i < sizeof(quad_trees) / sizeof(quad_trees[0]); i++)
        {
            Wrp_Oprw_Block b = quad_trees[i];
            if (v->version > 3 &&
                !same_bytes(bv->stored[b].data, bv->stored[b].size, v->stored[b].data, v->stored[b].size))
            {
                snprintf(version, VERSION_SIZE, "OPRW v%u (%s quad tree differs)", v->version, BLOCK_NAMES[b]);
                return ARMA_ERR_INVALID_DATA;
            }
        }
        if (bv->object_count != v->object_count || bv->map_info_count != v->map_info_count ||
            bv->road_net_size != v->road_net_size)
        {
            snprintf(version, VERSION_SIZE, "OPRW v%u (re-encoded differs)", v->version);
            return ARMA_ERR_INVALID_DATA;
        }
        snprintf(version, VERSION_SIZE, "OPRW v%u%s", v->version, v->lzss_packed ? " packed" : "");
        return ARMA_OK;
    }
    case WRP_WVR8_FAMILY:
        TRY(wrp_write_wvr8(&w.wvr8, arena, &out, &out_size));
        if (!same_bytes(out, out_size, data, size))
        {
            strcpy(version, "8WVR (write differs)");
            return ARMA_ERR_INVALID_DATA;
        }
        strcpy(version, WRP_WVR8_MAGICS[w.wvr8.kind]);
        return ARMA_OK;
    case WRP_WVR4:
        TRY(wrp_write_wvr4(&w.wvr4, arena, &out, &out_size));
        if (!same_bytes(out, out_size, data, size))
        {
            strcpy(version, "4WVR (write differs)");
            return ARMA_ERR_INVALID_DATA;
        }
        strcpy(version, "4WVR");
        return ARMA_OK;
    case WRP_WVR1:
        TRY(wrp_write_wvr1(&w.wvr1, arena, &out, &out_size));
        if (!same_bytes(out, out_size, data, size))
        {
            strcpy(version, "1WVR (write differs)");
            return ARMA_ERR_INVALID_DATA;
        }
        strcpy(version, "1WVR");
        return ARMA_OK;
    }
    return ARMA_OK;
}

// texHeaders.bin: read and written back byte for byte (entries are checked against their PAAs in the tests).
static Arma_Error parse_texheaders(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    (void)path;
    Texheaders th;
    TRY(texheaders_load(arena, data, size, &th));
    uint8_t* out;
    size_t out_size;
    TRY(texheaders_save(&th, arena, &out, &out_size));
    if (!same_bytes(out, out_size, data, size))
    {
        strcpy(version, "save-differs");
        return ARMA_ERR_INVALID_DATA;
    }
    snprintf(version, VERSION_SIZE, "v%u", th.version);
    return ARMA_OK;
}

// Keys and signatures: read and written back byte for byte (verification against the PBOs is in the tests).
static Arma_Error parse_bikey(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    (void)path;
    Dskeys_Public_Key k;
    TRY(dskeys_load_public_key(data, size, &k));
    uint8_t* out;
    size_t out_size;
    TRY(dskeys_save_public_key(&k, arena, &out, &out_size));
    if (!same_bytes(out, out_size, data, size))
    {
        strcpy(version, "save-differs");
        return ARMA_ERR_INVALID_DATA;
    }
    snprintf(version, VERSION_SIZE, "%ubit", k.bits);
    return ARMA_OK;
}

static Arma_Error parse_bisign(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    (void)path;
    Dskeys_Signature s;
    TRY(dskeys_load_signature(data, size, &s));
    uint8_t* out;
    size_t out_size;
    TRY(dskeys_save_signature(&s, arena, &out, &out_size));
    if (!same_bytes(out, out_size, data, size))
    {
        strcpy(version, "save-differs");
        return ARMA_ERR_INVALID_DATA;
    }
    snprintf(version, VERSION_SIZE, "v%u", s.version);
    return ARMA_OK;
}

static Arma_Error parse_lip(uint8_t* data, size_t size, const char* path, Arena* arena, char* version)
{
    (void)path;
    Lip l;
    TRY(lip_load(arena, data, size, &l));
    uint8_t* out;
    size_t out_size;
    TRY(lip_save(&l, arena, &out, &out_size));
    if (!same_bytes(out, out_size, data, size))
    {
        strcpy(version, "save-differs");
        return ARMA_ERR_INVALID_DATA;
    }
    strcpy(version, l.frame.length ? "frame" : "no frame");
    return ARMA_OK;
}

// One entry per format. The first match wins: texheaders before config-bin, both being .bin.
static const Handler HANDLERS[] = {
    {"texheaders", {"bin"}, parse_texheaders, NULL, 0, {"texheaders.bin"}, NULL},
    {"config-bin", {"bin"}, parse_config, CFG_RAP_MAGIC, 4, {NULL}, NULL},
    {"config-text", {"cpp", "ext"}, parse_config, NULL, 0, {"config.cpp", "description.ext"}, NULL},
    {"model-cfg", {"cfg"}, parse_config, NULL, 0, {"model.cfg"}, NULL},
    {"rvmat", {"rvmat"}, parse_rvmat, NULL, 0, {NULL}, NULL},
    {"bisurf", {"bisurf"}, parse_config, NULL, 0, {NULL}, NULL},
    {"sqm", {"sqm"}, parse_config, NULL, 0, {NULL}, NULL},
    {"fxy", {"fxy"}, parse_fxy, NULL, 0, {NULL}, NULL},
    {"rtm", {"rtm"}, parse_rtm, NULL, 0, {NULL}, NULL},
    {"wss", {"wss"}, parse_wss, NULL, 0, {NULL}, NULL},
    {"ogg", {"ogg", "ogv"}, parse_ogg, NULL, 0, {NULL}, NULL},
    {"p3d", {"p3d"}, parse_p3d, NULL, 0, {NULL}, NULL},
    {"paa", {"paa", "pac"}, parse_paa, NULL, 0, {NULL}, NULL},
    {"wrp", {"wrp"}, parse_wrp, NULL, 0, {NULL}, NULL},
    {"bikey", {"bikey"}, parse_bikey, NULL, 0, {NULL}, NULL},
    {"bisign", {"bisign"}, parse_bisign, NULL, 0, {NULL}, NULL},
    {"lip", {"lip"}, parse_lip, NULL, 0, {NULL}, NULL},
    {"stringtable", {"xml", "csv"}, parse_stringtable, NULL, 0, {NULL}, "stringtable"},
};
#define HANDLER_COUNT (sizeof(HANDLERS) / sizeof(HANDLERS[0]))

// ---- statistics ----

typedef struct Failure
{
    const char* reason;
    int count;
    char* examples[5];
    int example_count;
} Failure;

typedef struct Stats
{
    char* name;
    int total, ok;
    Failure failures[ARMA_ERR_COUNT]; // in the order first seen
    int failure_count;
    Str_Map versions; // version -> count
} Stats;

typedef struct Options
{
    bool roots[DATA_ROOT_COUNT];
    Str_Map formats; // empty = all
    int limit;       // max files per format, 0 = no limit
    bool verify_hash;
    const char* out;
} Options;

static Arena g_keep;  // statistics and options, for the whole run
static Arena g_arena; // one file at a time
static Options g_opts;
static Stats* g_stats;
static size_t g_stat_count, g_stat_cap;

static Stats* stats_for(const char* name)
{
    for (size_t i = 0; i < g_stat_count; i++)
        if (strcmp(g_stats[i].name, name) == 0) return &g_stats[i];
    Stats* s = ARRAY_PUSH(&g_keep, g_stats, g_stat_count, g_stat_cap);
    s->name = arena_strdup(&g_keep, name);
    s->versions.arena = &g_keep;
    return s;
}

static bool wants(const char* name)
{
    if (g_opts.formats.count == 0) return true;
    size_t v;
    return str_map_get(&g_opts.formats, string_view_s((char*)name), &v);
}

static bool over_limit(const char* name)
{
    if (g_opts.limit <= 0) return false;
    return stats_for(name)->total >= g_opts.limit;
}

static void record(const char* name, const char* path, const char* version, Arma_Error err)
{
    Stats* s = stats_for(name);
    s->total++;
    if (version && version[0])
    {
        String_View v = string_view_s((char*)version);
        size_t n = 0;
        str_map_get(&s->versions, v, &n);
        str_map_set(&s->versions, v, n + 1);
    }
    if (err == ARMA_OK)
    {
        s->ok++;
        return;
    }
    const char* reason = arma_error_name(err);
    Failure* f = NULL;
    for (int i = 0; i < s->failure_count; i++)
        if (strcmp(s->failures[i].reason, reason) == 0) f = &s->failures[i];
    if (!f)
    {
        f = &s->failures[s->failure_count++];
        f->reason = reason;
    }
    f->count++;
    if (f->example_count < 5) f->examples[f->example_count++] = arena_strdup(&g_keep, path);
}

// The extension of the last path component, lowercase, without the dot.
static String_View lower_ext(const char* path, char* buf, size_t buf_size)
{
    String_View base = fs_base(string_view_s((char*)path));
    long long dot = sv_last_index_byte(base, '.');
    if (dot < 0) return SV("");
    String_View ext = sv_from(base, (size_t)dot + 1);
    size_t n = ext.length < buf_size ? ext.length : buf_size - 1;
    for (size_t i = 0; i < n; i++) buf[i] = sv_lower_char(ext.buffer[i]);
    return string_view(buf, n);
}

static bool has_magic(const Handler* h, const uint8_t* data, size_t size)
{
    return !h->magic || (size >= h->magic_size && memcmp(data, h->magic, h->magic_size) == 0);
}

static const Handler* find_handler(const char* path)
{
    char ext_buf[32], base_buf[512];
    String_View ext = lower_ext(path, ext_buf, sizeof(ext_buf));
    String_View base = fs_base(string_view_s((char*)path));
    long long bs = sv_last_index_byte(base, '\\');
    if (bs >= 0) base = sv_from(base, (size_t)bs + 1);
    size_t n = base.length < sizeof(base_buf) ? base.length : sizeof(base_buf) - 1;
    for (size_t i = 0; i < n; i++) base_buf[i] = sv_lower_char(base.buffer[i]);
    base = string_view(base_buf, n);
    for (size_t i = 0; i < HANDLER_COUNT; i++)
    {
        const Handler* h = &HANDLERS[i];
        bool ext_ok = false;
        for (int k = 0; k < 3 && h->extensions[k]; k++) ext_ok |= sv_eq_c(ext, h->extensions[k]) != 0;
        if (!ext_ok) continue;
        if (h->file_names[0])
        {
            bool name_ok = false;
            for (int k = 0; k < 3 && h->file_names[k]; k++) name_ok |= sv_eq_c(base, h->file_names[k]) != 0;
            if (!name_ok) continue;
        }
        if (h->name_prefix && !sv_starts_with(base, string_view_s((char*)h->name_prefix))) continue;
        return h;
    }
    return NULL;
}

// ---- walking ----

static void process_pbo(const char* path)
{
    char ext_buf[8];
    String_View ext = lower_ext(path, ext_buf, sizeof(ext_buf));
    char version[VERSION_SIZE];
    strcpy(version, sv_eq_c(ext, "ebo") ? "ebo" : "pbo");
    Arena pbo_arena = {0};
    Pbo p;
    Arma_Error err = pbo_open(&pbo_arena, path, &p);
    if (err)
    {
        record("pbo", path, version, err);
        arena_free(&pbo_arena);
        return;
    }
    g_current_prefix = pbo_prefix(&p);
    if (g_current_prefix.length == 0) g_current_prefix = fs_stem(string_view_s((char*)path));

    if (p.encrypted) strcpy(version, "ebo (encrypted)");
    else if (!p.has_hash) strcpy(version, "pbo (no hash)");

    // The archive itself: every compressed entry must decompress.
    Arma_Error archive_err = ARMA_OK;
    if (wants("pbo"))
    {
        if (g_opts.verify_hash && p.has_hash && !pbo_verify_hash(&p)) archive_err = ARMA_ERR_CHECKSUM_MISMATCH;
        // Writing: the header written back must be the bytes read (`pbo_save` adds the data and hash).
        if (!p.encrypted)
        {
            uint8_t* header;
            size_t header_size;
            Arma_Error herr = pbo_write_header(&p, &g_arena, &header, &header_size);
            if (herr) archive_err = herr;
            else if (!same_bytes(header, header_size, p.data, p.header_size))
            {
                archive_err = ARMA_ERR_INVALID_DATA;
                strcpy(version, "pbo (header rewrite differs)");
            }
            arena_clear(&g_arena);
        }
    }

    for (size_t i = 0; i < p.entry_count; i++)
    {
        Pbo_Entry* e = &p.entries[i];
        bool needs_pbo_check = wants("pbo") && pbo_is_compressed(e);
        char* name = arena_strndup(&g_arena, e->name.buffer, e->name.length);
        const Handler* h = find_handler(name);
        if (h && (!wants(h->name) || over_limit(h->name))) h = NULL;
        if (!h && !needs_pbo_check)
        {
            arena_clear(&g_arena);
            continue;
        }
        char* entry_path = arena_printf(&g_arena, "%s::%s", path, name);
        uint8_t* data;
        size_t size;
        Arma_Error rerr = pbo_read_entry(&p, e, &g_arena, &data, &size);
        if (rerr)
        {
            if (!archive_err) archive_err = rerr;
            record("pbo-entry", entry_path, "", rerr);
            arena_clear(&g_arena);
            continue;
        }
        if (needs_pbo_check) record("pbo-entry", entry_path, "", ARMA_OK);
        if (h && has_magic(h, data, size))
        {
            char entry_version[VERSION_SIZE] = {0};
            Arma_Error herr = h->parse(data, size, entry_path, &g_arena, entry_version);
            record(h->name, entry_path, entry_version, herr);
        }
        arena_clear(&g_arena);
    }
    if (wants("pbo")) record("pbo", path, version, archive_err);
    pbo_close(&p);
    arena_free(&pbo_arena);
}

static void process_loose(const char* path)
{
    const Handler* h = find_handler(path);
    if (!h || !wants(h->name) || over_limit(h->name)) return;
    uint8_t* data;
    size_t size;
    Arma_Error err = arma_read_file(&g_arena, path, &data, &size);
    if (err)
    {
        record(h->name, path, "", err);
        arena_clear(&g_arena);
        return;
    }
    if (has_magic(h, data, size))
    {
        char version[VERSION_SIZE] = {0};
        Arma_Error perr = h->parse(data, size, path, &g_arena, version);
        record(h->name, path, version, perr);
    }
    arena_clear(&g_arena);
}

static char* lower_copy(Arena* arena, const char* s)
{
    char* out = arena_strdup(arena, s);
    for (char* c = out; *c; c++) *c = sv_lower_char(*c);
    return out;
}

/*
The Arma 1 and 2 sample data splits BI's `P:\ca` across folders: in Arma 2's, every `CA` folder and
`RootCfg` (the root of `ca` itself) are `\ca`; in Arma 1's, the `ASM_Data_*` folders are. Arma 1 and 2 files
must not see each other's, so each game gets its own tree.
*/
static void mount_sample_trees(const char* dir, Arena* arena)
{
    Loose_Tree* a1 = &g_loose_trees[0];
    Loose_Tree* a2 = &g_loose_trees[1];
    memset(a1, 0, sizeof(*a1));
    memset(a2, 0, sizeof(*a2));
    a1->base = lower_copy(arena, fs_join(arena, dir, "A1SM_"));
    a2->base = lower_copy(arena, fs_join(arena, dir, "A2SM_"));
    a1->vfs.arena = arena;
    a2->vfs.arena = arena;
    size_t dir_len = strlen(dir);
    while (dir_len > 0 && (dir[dir_len - 1] == '\\' || dir[dir_len - 1] == '/')) dir_len--;
    Fs_Walker w;
    fs_walker_open(&w, dir);
    Fs_Entry e;
    while (fs_walker_next(&w, &e))
    {
        if (!e.is_dir) continue;
        const char* rel = e.path + dir_len;
        while (*rel == '\\' || *rel == '/') rel++;
        int depth = 0;
        for (const char* c = rel; *c; c++) depth += *c == '\\' || *c == '/';
        String_View name = string_view_s((char*)e.name);
        if (strncmp(rel, "A1SM_", 5) == 0 && depth == 1 && sv_starts_with(name, SV("ASM_Data")))
            vfs_mount_loose(&a1->vfs, e.path, "ca");
        else if (strncmp(rel, "A2SM_", 5) == 0 && (sv_eq_fold(name, SV("ca")) || sv_eq_fold(name, SV("RootCfg"))))
            vfs_mount_loose(&a2->vfs, e.path, "ca");
    }
    fs_walker_close(&w);
    g_loose_tree_count = 2;
}

static void walk_root(Data_Root root)
{
    Arena root_arena = {0};
    char* dir;
    if (!data_root(&root_arena, root, &dir))
    {
        fprintf(stderr, "skipping %s: %s not found\n", data_root_name(root), dir ? dir : "");
        arena_free(&root_arena);
        return;
    }
    fprintf(stderr, "walking %s: %s\n", data_root_name(root), dir);
    bool includes = wants("config-text") || wants("sqm") || wants("model-cfg");
    memset(&g_vfs, 0, sizeof(g_vfs));
    g_vfs.arena = &root_arena;
    if (includes)
    {
        int n = vfs_mount_dir(&g_vfs, dir);
        fprintf(stderr, "  mounted %d PBOs for includes\n", n);
    }
    if (root == DATA_ROOT_ARMA12_SAMPLES && includes) mount_sample_trees(dir, &root_arena);

    Fs_Walker w;
    fs_walker_open(&w, dir);
    Fs_Entry e;
    while (fs_walker_next(&w, &e))
    {
        if (e.is_dir) continue;
        char ext_buf[8];
        String_View ext = lower_ext(e.path, ext_buf, sizeof(ext_buf));
        if (sv_eq_c(ext, "pbo") || sv_eq_c(ext, "ebo")) process_pbo(e.path);
        else process_loose(e.path);
    }
    fs_walker_close(&w);

    vfs_destroy(&g_vfs);
    for (size_t i = 0; i < g_loose_tree_count; i++) vfs_destroy(&g_loose_trees[i].vfs);
    g_loose_tree_count = 0;
    arena_free(&root_arena);
}

// ---- options and report ----

static const cag_option OPTIONS[] = {
    {'r', NULL, "roots", "LIST", "data roots to walk: a3,samples,tools,cwa,a12 (default: all)"},
    {'f', NULL, "formats", "LIST", "formats to check (default: all)"},
    {'l', NULL, "limit", "N", "at most N files per format"},
    {'v', NULL, "verify-hash", NULL, "check every PBO's SHA1"},
    {'o', NULL, "out", "FILE", "also write the report to FILE"},
    {'h', "h", "help", NULL, "show this help"},
};

static void usage(FILE* f)
{
    fprintf(f, "Usage: corpus [options]\n\n");
    cag_option_print(OPTIONS, CAG_ARRAY_SIZE(OPTIONS), f);
}

static void parse_args(int argc, char** argv)
{
    for (int i = 0; i < DATA_ROOT_COUNT; i++) g_opts.roots[i] = true;
    g_opts.formats.arena = &g_keep;
    // "-roots=a3" (the Odin tool's spelling) -> "--roots=a3"
    for (int i = 1; i < argc; i++)
        if (argv[i][0] == '-' && argv[i][1] != '-' && argv[i][1] && argv[i][2]) argv[i] = arena_printf(&g_keep, "-%s", argv[i]);
    cag_option_context ctx;
    cag_option_init(&ctx, OPTIONS, CAG_ARRAY_SIZE(OPTIONS), argc, argv);
    while (cag_option_fetch(&ctx))
    {
        const char* value = cag_option_get_value(&ctx);
        switch (cag_option_get_identifier(&ctx))
        {
        case 'r':
        {
            for (int i = 0; i < DATA_ROOT_COUNT; i++) g_opts.roots[i] = false;
            String_View rest = string_view_s((char*)(value ? value : ""));
            while (rest.length > 0)
            {
                long long comma = sv_index_byte(rest, ',');
                String_View r = comma < 0 ? rest : sv_slice(rest, 0, (size_t)comma);
                rest = comma < 0 ? sv_from(rest, rest.length) : sv_from(rest, (size_t)comma + 1);
                if (sv_eq_c(r, "a3")) g_opts.roots[DATA_ROOT_ARMA3] = true;
                else if (sv_eq_c(r, "samples")) g_opts.roots[DATA_ROOT_ARMA3_SAMPLES] = true;
                else if (sv_eq_c(r, "tools")) g_opts.roots[DATA_ROOT_ARMA3_TOOLS] = true;
                else if (sv_eq_c(r, "cwa")) g_opts.roots[DATA_ROOT_CWA] = true;
                else if (sv_eq_c(r, "a12")) g_opts.roots[DATA_ROOT_ARMA12_SAMPLES] = true;
                else
                {
                    fprintf(stderr, "unknown root \"" SV_FMT "\"\n", SV_ARG(r));
                    exit(2);
                }
            }
            break;
        }
        case 'f':
        {
            String_View rest = string_view_s((char*)(value ? value : ""));
            while (rest.length > 0)
            {
                long long comma = sv_index_byte(rest, ',');
                String_View f = comma < 0 ? rest : sv_slice(rest, 0, (size_t)comma);
                rest = comma < 0 ? sv_from(rest, rest.length) : sv_from(rest, (size_t)comma + 1);
                str_map_set(&g_opts.formats, f, 1);
            }
            break;
        }
        case 'l': g_opts.limit = value ? atoi(value) : 0; break;
        case 'v': g_opts.verify_hash = true; break;
        case 'o': g_opts.out = value; break;
        case 'h': usage(stdout); exit(0);
        default:
            cag_option_print_error(&ctx, stderr);
            usage(stderr);
            exit(2);
        }
    }
    if (cag_option_get_index(&ctx) < argc)
    {
        fprintf(stderr, "unknown argument \"%s\"\n", argv[cag_option_get_index(&ctx)]);
        exit(2);
    }
}

static int compare_stats(const void* a, const void* b)
{
    return strcmp(((const Stats*)a)->name, ((const Stats*)b)->name);
}

static int compare_slots(const void* a, const void* b)
{
    return sv_compare(((const Str_Map_Slot*)a)->key, ((const Str_Map_Slot*)b)->key);
}

static void report(Writer* w)
{
    qsort(g_stats, g_stat_count, sizeof(Stats), compare_stats);
    write_str(w, "| Format | Total | OK | Failed |\n");
    write_str(w, "| --- | ---: | ---: | ---: |\n");
    char line[1024];
    for (size_t i = 0; i < g_stat_count; i++)
    {
        Stats* s = &g_stats[i];
        snprintf(line, sizeof(line), "| %s | %d | %d | %d |\n", s->name, s->total, s->ok, s->total - s->ok);
        write_str(w, line);
    }
    for (size_t i = 0; i < g_stat_count; i++)
    {
        Stats* s = &g_stats[i];
        snprintf(line, sizeof(line), "\n### %s\n", s->name);
        write_str(w, line);
        if (s->versions.count > 0)
        {
            Str_Map_Slot* vs = ARENA_ARRAY(&g_keep, Str_Map_Slot, s->versions.count);
            size_t n = 0;
            for (size_t k = 0; k < s->versions.cap; k++)
                if (s->versions.slots[k].state == 1) vs[n++] = s->versions.slots[k];
            qsort(vs, n, sizeof(Str_Map_Slot), compare_slots);
            write_str(w, "Versions:");
            for (size_t k = 0; k < n; k++)
            {
                snprintf(line, sizeof(line), " `" SV_FMT "`: %zu,", SV_ARG(vs[k].key), vs[k].value);
                write_str(w, line);
            }
            write_str(w, "\n");
        }
        for (int k = 0; k < s->failure_count; k++)
        {
            Failure* f = &s->failures[k];
            snprintf(line, sizeof(line), "- **%s** \xC3\x97 %d\n", f->reason, f->count);
            write_str(w, line);
            for (int x = 0; x < f->example_count; x++)
            {
                write_str(w, "  - `");
                write_str(w, f->examples[x]);
                write_str(w, "`\n");
            }
        }
    }
}

int main(int argc, char** argv)
{
    SetConsoleOutputCP(CP_UTF8);
    parse_args(argc, argv);
    ULONGLONG start = GetTickCount64();
    for (int root = 0; root < DATA_ROOT_COUNT; root++)
        if (g_opts.roots[root]) walk_root((Data_Root)root);
    Writer w = writer_make(&g_keep, 64 * 1024);
    report(&w);
    fwrite(w.buf, 1, w.len, stdout);
    printf("\n");
    fprintf(stderr, "done in %.1fs\n", (double)(GetTickCount64() - start) / 1000.0);
    if (g_opts.out && fs_write_file(g_opts.out, w.buf, w.len) != 0)
    {
        fprintf(stderr, "cannot write %s\n", g_opts.out);
        return 1;
    }
    return 0;
}
