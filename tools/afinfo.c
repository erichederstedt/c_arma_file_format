/*
afinfo: prints a summary of an Arma file.

Usage:
  afinfo <file>                           summary of a loose file
  afinfo <archive.pbo>                    archive properties and entry list
  afinfo <archive.pbo> <entry> [--text]   summary of a file inside an archive (--text: a config as text)
  afinfo -x <archive.pbo> <entry> <out>   extract an entry
  afinfo -png <out.png> <file> [entry]    decode mip 0 of a PAA/PAC to PNG (swizzle undone)

Knows PBO/EBO, configs (CPP, raP, SQM, bisurf), RVMAT, stringtables (XML, CSV), PAA/PAC, FXY, RTM/BMTR,
WSS, OGG/OGV, P3D (MLOD, ODOL), WRP (OPRW, 8WVR, 4WVR, 1WVR), texHeaders.bin, keys and signatures, .lip and
squad.xml.
*/

#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>

#include "arma.h"
#include "utils/fs.h"

#pragma warning(push, 0)
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO_FALLBACK
#include "stb_image_write.h"
#pragma warning(pop)

static Arena g_arena;
static int g_argc;
static char** g_argv;

static void fail(const char* what, Arma_Error err)
{
    fprintf(stderr, "%s: %s\n", what, arma_error_name(err));
    exit(1);
}

static void check(const char* what, Arma_Error err)
{
    if (err) fail(what, err);
}

static String_View lower_ext(const char* name)
{
    String_View ext = fs_ext(string_view_s((char*)name));
    char* lower = arena_strndup(&g_arena, ext.buffer, ext.length);
    for (char* c = lower; *c; c++) *c = sv_lower_char(*c);
    return string_view(lower, ext.length);
}

static void print_pbo(const Pbo* p)
{
    printf("properties: %zu\n", p->property_count);
    for (size_t i = 0; i < p->property_count; i++)
        printf("  " SV_FMT " = " SV_FMT "\n", SV_ARG(p->properties[i].key), SV_ARG(p->properties[i].value));
    if (p->encrypted)
    {
        printf("encrypted (EBO): entry list not readable\n");
        return;
    }
    printf("hash: %s\n", p->has_hash ? "yes" : "no");
    printf("entries: %zu\n", p->entry_count);
    for (size_t i = 0; i < p->entry_count; i++)
    {
        const Pbo_Entry* e = &p->entries[i];
        bool packed = pbo_is_compressed(e);
        printf("  %10u  " SV_FMT "%s\n", packed ? e->original_size : e->data_size, SV_ARG(e->name), packed ? " (lzss)" : "");
    }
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

static const char* const SOURCE_NAMES[] = {"Text", "Rap", "Rap_OFP"};

static void count_entries(const Cfg_Class* c, size_t* classes, size_t* values)
{
    for (size_t i = 0; i < c->entry_count; i++)
    {
        const Cfg_Entry* e = &c->entries[i];
        if (e->kind == CFG_ENTRY_CLASS)
        {
            (*classes)++;
            count_entries(e->cls, classes, values);
        }
        else (*values)++;
    }
}

static void describe_paa(const char* name, uint8_t* data, size_t size, bool is_pac)
{
    Paa p;
    check(name, paa_load(&g_arena, data, size, is_pac, &p));
    printf("texture %s%s, %dx%d, %zu mipmaps\n", paa_type_name(p.type), p.has_type ? "" : " (no type word)", paa_width(&p),
           paa_height(&p), p.mipmap_count);
    printf("  average colour %u %u %u %u, max colour %u %u %u %u, flags %u\n", p.average_color[0], p.average_color[1],
           p.average_color[2], p.average_color[3], p.max_color[0], p.max_color[1], p.max_color[2], p.max_color[3], p.flags);
    if (memcmp(p.swizzle, PAA_DEFAULT_SWIZZLE, 4) != 0)
        printf("  swizzle (A, R, G, B) %u %u %u %u\n", p.swizzle[0], p.swizzle[1], p.swizzle[2], p.swizzle[3]);
    if (p.palette_count) printf("  palette: %zu colours\n", p.palette_count);
    for (size_t i = 0; i < p.mipmap_count; i++)
    {
        const Paa_Mipmap* m = &p.mipmaps[i];
        printf("  mip %zu: %dx%d, %zu bytes%s\n", i, m->width, m->height, m->size,
               m->lzo ? " lzo" : m->lzss_marker ? " lzss-marker" : "");
    }
}

static void describe_fxy(const char* name, uint8_t* data, size_t size)
{
    Fxy_Font f;
    check(name, fxy_load(&g_arena, data, size, &f));
    static const char* const versions[] = {"OFP", "V1", "V2"};
    int pages = fxy_page_count(&f);
    printf("font %s, %zu glyphs on %d pages\n", versions[f.version], f.glyph_count, pages);
    int32_t height, ascent;
    if (fxy_metrics(&f, &height, &ascent))
        printf("  line height %d, ascent %d, %zu kerning pairs\n", height, ascent, f.kerning_count);
    for (int page = 1; page <= pages; page++)
        printf("  page %d: %s\n", page, fxy_texture_path(&g_arena, string_view_s((char*)name), page));
}

static void describe_rtm(const char* name, uint8_t* data, size_t size)
{
    Rtm_Animation a;
    check(name, rtm_load(&g_arena, data, size, &a));
    if (!a.is_bmtr)
    {
        printf("animation %s%s\n", a.rtm.version == RTM_0101 ? "RTM_0101" : "RTM_0100",
               a.rtm.has_metadata ? " with RTM_MDAT" : "");
        for (size_t i = 0; i < a.rtm.metadata_count; i++)
            printf("  " SV_FMT " = " SV_FMT "\n", SV_ARG(a.rtm.metadata[i].key), SV_ARG(a.rtm.metadata[i].value));
    }
    else
    {
        printf("animation BMTR v%u, flipped_xz %s, preload %s\n", a.bmtr.version, a.bmtr.flipped_xz ? "true" : "false",
               a.bmtr.preload ? "true" : "false");
        for (size_t i = 0; i < a.bmtr.metadata_count; i++)
            if (a.bmtr.metadata[i].length) printf("  metadata %zu = " SV_FMT "\n", i, SV_ARG(a.bmtr.metadata[i]));
    }
    float step[3];
    rtm_step(&a, step);
    printf("  step %g %g %g, %zu frames, %zu bones\n", step[0], step[1], step[2], rtm_frame_count(&a), rtm_bone_count(&a));
    size_t nk;
    const Rtm_Keystone* ks = rtm_keystones(&a, &nk);
    for (size_t i = 0; i < nk; i++)
        printf("  keystone " SV_FMT " at %g \"" SV_FMT "\"\n", SV_ARG(ks[i].name), ks[i].time, SV_ARG(ks[i].value));
    for (size_t i = 0; i < rtm_bone_count(&a); i++) printf("  bone %zu: " SV_FMT "\n", i, SV_ARG(rtm_bone_name(&a, i)));
}

static void describe_wss(const char* name, uint8_t* data, size_t size)
{
    Wss w;
    check(name, wss_load(data, size, &w));
    const char* comp = w.compression == WSS_NONE ? "None" : w.compression == WSS_DELTA8 ? "Delta8" : "Delta4";
    printf("sound %s, %u channels, %u Hz, %u-bit PCM, %.3f s, extra %u\n", comp, w.format.channels, w.format.sample_rate,
           w.format.bits_per_sample, wss_duration(&w), w.extra);
}

static void describe_ogg(const char* name, uint8_t* data, size_t size)
{
    static const char* const codecs[] = {"Unknown", "Vorbis", "Theora", "Opus", "Skeleton"};
    static const char* const formats[] = {"YUV420", "Reserved", "YUV422", "YUV444"};
    Ogg o;
    check(name, ogg_load(&g_arena, data, size, &o));
    printf("ogg, %zu pages, %zu streams\n", o.pages, o.stream_count);
    for (size_t i = 0; i < o.stream_count; i++)
    {
        const Ogg_Stream* s = &o.streams[i];
        printf("  stream %08x %s: %zu pages, %zu packets, last granule %lld, %.3f s%s\n", s->serial, codecs[s->codec],
               s->page_count, s->packet_count, (long long)s->last_granule, ogg_duration(s),
               s->header_errors ? " (bad headers)" : "");
        if (s->codec == OGG_CODEC_VORBIS)
        {
            const Ogg_Vorbis_Info* v = &s->vorbis;
            printf("    %d channels, %d Hz, bitrate %d/%d/%d\n", v->channels, v->sample_rate, v->bitrate_minimum,
                   v->bitrate_nominal, v->bitrate_max);
        }
        else if (s->codec == OGG_CODEC_THEORA)
        {
            const Ogg_Theora_Info* t = &s->theora;
            printf("    theora %u.%u.%u, %dx%d (frame %dx%d), %u/%u fps, %s, %lld frames\n", t->version[0], t->version[1],
                   t->version[2], t->picture_width, t->picture_height, t->frame_width, t->frame_height, t->fps_numerator,
                   t->fps_denominator, formats[t->pixel_format & 3], (long long)ogg_frame_count(s));
        }
        if (s->vendor.length) printf("    vendor \"" SV_FMT "\"\n", SV_ARG(s->vendor));
        for (size_t c = 0; c < s->comment_count; c++) printf("    " SV_FMT "\n", SV_ARG(s->comments[c]));
    }
}

static void describe_p3d(const char* name, uint8_t* data, size_t size)
{
    P3d_Model m;
    check(name, p3d_load(&g_arena, data, size, true, &m));
    switch (m.kind)
    {
    case P3D_MLOD:
        printf("model MLOD, %zu LODs\n", m.mlod.lod_count);
        for (size_t i = 0; i < m.mlod.lod_count; i++)
        {
            const P3d_Mlod_Lod* l = &m.mlod.lods[i];
            size_t sel = 0;
            for (size_t t = 0; t < l->tagg_count; t++) sel += l->taggs[t].kind == P3D_TAGG_NAMED_SELECTION;
            printf("  %-16s %s: %zu points, %zu faces, %zu named selections, %zu taggs\n",
                   p3d_resolution_name(l->resolution, &g_arena), l->sp3x ? "SP3X" : "P3DM", l->point_count, l->face_count, sel,
                   l->tagg_count);
        }
        break;
    case P3D_ODOL:
    {
        const P3d_Odol* v = &m.odol;
        const P3d_Model_Info* in = &v->info;
        char prefix[300] = "";
        if (v->prefix.length) snprintf(prefix, sizeof(prefix), ", prefix \"" SV_FMT "\"", SV_ARG(v->prefix));
        printf("model ODOL v%u%s, %zu LODs, mass %g, class \"" SV_FMT "\", damage \"" SV_FMT "\"\n", v->version, prefix,
               v->lod_count, in->mass, SV_ARG(in->property_class), SV_ARG(in->property_damage));
        if (in->skeleton.name.length)
            printf("  skeleton \"" SV_FMT "\", %zu bones\n", SV_ARG(in->skeleton.name), in->skeleton.bone_count);
        if (v->has_anims) printf("  %zu animations\n", v->animations.class_count);
        for (size_t n = 0; n < v->lod_count; n++)
        {
            const P3d_Lod* l = &v->lods[n];
            printf("  %-16s %u vertices, %zu faces, %zu sections, %zu selections, %zu proxies, %zu textures, %zu materials\n",
                   p3d_resolution_name(v->resolutions[n], &g_arena), l->vertex_count, l->face_count, l->section_count,
                   l->selection_count, l->proxy_count, l->texture_count, l->material_count);
        }
        break;
    }
    case P3D_ODOL7:
        printf("model ODOL v7 (OFP), %zu LODs, mass %g\n", m.odol7.lod_count, m.odol7.info.mass);
        for (size_t i = 0; i < m.odol7.lod_count; i++)
        {
            const P3d_Odol7_Lod* l = &m.odol7.lods[i];
            printf("  %-16s %zu vertices, %zu faces, %zu sections, %zu selections, %zu proxies, %zu frames, %zu textures\n",
                   p3d_resolution_name(l->resolution, &g_arena), l->point_count, l->face_count, l->section_count,
                   l->selection_count, l->proxy_count, l->frame_count, l->texture_count);
        }
        break;
    }
}

static void describe_wrp(const char* name, uint8_t* data, size_t size)
{
    Wrp w;
    check(name, wrp_load(&g_arena, data, size, &w));
    switch (w.kind)
    {
    case WRP_OPRW:
    {
        const Wrp_Oprw* v = &w.oprw;
        printf("terrain OPRW v%u, layer %zux%zu (cell %g m), terrain grid %zux%zu\n", v->version, v->layer_x, v->layer_y,
               v->layer_cell_size, v->map_x, v->map_y);
        float lo = FLT_MAX, hi = -FLT_MAX;
        if (v->elevation)
            for (size_t i = 0; i < v->map_x * v->map_y; i++)
            {
                if (v->elevation[i] < lo) lo = v->elevation[i];
                if (v->elevation[i] > hi) hi = v->elevation[i];
            }
        printf("  elevation %g .. %g, %zu mountains\n", lo, hi, v->mountain_count);
        printf("  %zu materials, %zu models, %zu objects (max id %u), %zu entities\n", v->material_count, v->model_count,
               v->object_count, v->max_object_id, v->entity_count);
        size_t roads = 0;
        if (v->road_net)
            for (size_t i = 0; i < v->layer_x * v->layer_y; i++) roads += v->road_net[i].count;
        printf("  %zu road links, %zu map infos\n", roads, v->map_info_count);
        break;
    }
    case WRP_WVR8_FAMILY:
    {
        const Wrp_Wvr8* v = &w.wvr8;
        printf("terrain %s, layer %zux%zu (cell %g m), terrain grid %zux%zu\n", WRP_WVR8_MAGICS[v->kind], v->layer_x,
               v->layer_y, v->layer_cell_size, v->map_x, v->map_y);
        printf("  %zu materials, %zu extra material layers, %zu objects\n", v->material_count, v->extra_layer_count,
               v->object_count ? v->object_count - 1 : 0);
        break;
    }
    case WRP_WVR4:
        printf("terrain 4WVR, %zux%zu, %s elevations\n", w.wvr4.size_x, w.wvr4.size_y,
               w.wvr4.encoding == WRP_ELEVATION_I16 ? "I16" : "F32");
        printf("  %zu objects\n", w.wvr4.object_count);
        break;
    case WRP_WVR1:
        printf("terrain 1WVR, %zux%zu\n", w.wvr1.size_x, w.wvr1.size_y);
        printf("  %zu objects, %zu nets\n", w.wvr1.object_count, w.wvr1.net_count ? w.wvr1.net_count - 1 : 0);
        break;
    }
}

static void describe_stringtable(const char* name, uint8_t* data, size_t size)
{
    Stringtable st;
    check(name, stringtable_load(&g_arena, data, size, &st));
    printf("stringtable (%s%s): %zu keys, %zu languages\n", st.source == STRINGTABLE_XML ? "Xml" : "Csv",
           st.legacy_encoding ? ", legacy code pages" : "", st.key_count, st.language_count);
    if (st.project.length) printf("  project \"" SV_FMT "\"\n", SV_ARG(st.project));
    printf("  languages:");
    for (size_t i = 0; i < st.language_count; i++) printf("%s" SV_FMT, i ? ", " : " ", SV_ARG(st.languages[i]));
    printf("\n");
    for (size_t i = 0; i < st.key_count && i < 5; i++)
    {
        String_View en = SV("");
        stringtable_text(&st.keys[i], SV("English"), &en);
        printf("  " SV_FMT " = \"" SV_FMT "\"\n", SV_ARG(st.keys[i].id), SV_ARG(en));
    }
    if (st.key_count > 5) printf("  ...\n");
}

static void describe_rvmat(const char* name, uint8_t* data, size_t size)
{
    Rvmat m;
    check(name, rvmat_load(&g_arena, data, size, &m));
    printf("material (%s)\n", SOURCE_NAMES[m.config.source]);
    printf("  shaders: pixel \"" SV_FMT "\", vertex \"" SV_FMT "\"\n", SV_ARG(m.pixel_shader), SV_ARG(m.vertex_shader));
    printf("  diffuse %g %g %g %g, specular power %g\n", m.diffuse[0], m.diffuse[1], m.diffuse[2], m.diffuse[3],
           m.specular_power);
    for (size_t i = 0; i < m.stage_count; i++)
    {
        const Rvmat_Stage* s = &m.stages[i];
        printf("  " SV_FMT ": \"" SV_FMT "\" uv \"" SV_FMT "\" texgen %lld\n", SV_ARG(s->name), SV_ARG(s->texture),
               SV_ARG(s->uv_source), (long long)s->tex_gen);
    }
}

static void describe_config(const char* name, uint8_t* data, size_t size)
{
    Config cfg;
    if (fs_exists(name)) check(name, cfg_load_file(&g_arena, name, &cfg));
    else check(name, cfg_load(&g_arena, data, size, &cfg));
    if (g_argc > 3 && strcmp(g_argv[1], "-x") != 0)
    {
        // afinfo <archive> <entry> --text : print the config as text
        String_View text = cfg_to_text(&cfg, &g_arena);
        fwrite(text.buffer, 1, text.length, stdout);
        return;
    }
    size_t classes = 0, values = 0;
    count_entries(cfg.root, &classes, &values);
    printf("config (%s): %zu classes, %zu values, %zu enums\n", SOURCE_NAMES[cfg.source], classes, values, cfg.enum_count);
    for (size_t i = 0; i < cfg.root->entry_count; i++)
    {
        const Cfg_Entry* e = &cfg.root->entries[i];
        if (e->kind == CFG_ENTRY_CLASS) printf("  class " SV_FMT " (%zu entries)\n", SV_ARG(e->name), e->cls->entry_count);
    }
}

static void describe_texheaders(const char* name, uint8_t* data, size_t size)
{
    Texheaders th;
    check(name, texheaders_load(&g_arena, data, size, &th));
    printf("texHeaders v%u, %zu textures\n", th.version, th.texture_count);
    for (size_t i = 0; i < th.texture_count; i++)
    {
        const Texheaders_Texture* t = &th.textures[i];
        printf("  " SV_FMT ": format %d, type %u, %zu mipmaps, %u bytes\n", SV_ARG(t->path), (int)t->format,
               t->texture_type, t->mipmap_count, t->file_size);
    }
}

static void describe_key(const char* label, const Dskeys_Public_Key* k)
{
    printf("%s \"" SV_FMT "\", %u bits, exponent %u\n", label, SV_ARG(k->name), k->bits, k->exponent);
}

// Prints what is known about a file's contents.
static void describe(const char* name, uint8_t* data, size_t size)
{
    String_View ext = lower_ext(name);
    String_View base = fs_base(string_view_s((char*)name));
    if (sv_eq_c(ext, ".paa") || sv_eq_c(ext, ".pac")) describe_paa(name, data, size, sv_eq_c(ext, ".pac"));
    else if (sv_eq_c(ext, ".fxy")) describe_fxy(name, data, size);
    else if (sv_eq_c(ext, ".rtm")) describe_rtm(name, data, size);
    else if (sv_eq_c(ext, ".wss")) describe_wss(name, data, size);
    else if (sv_eq_c(ext, ".ogg") || sv_eq_c(ext, ".ogv")) describe_ogg(name, data, size);
    else if (sv_eq_c(ext, ".p3d")) describe_p3d(name, data, size);
    else if (sv_eq_c(ext, ".wrp")) describe_wrp(name, data, size);
    else if (sv_eq_fold(base, SV("texHeaders.bin"))) describe_texheaders(name, data, size);
    else if (sv_eq_c(ext, ".bikey"))
    {
        Dskeys_Public_Key k;
        check(name, dskeys_load_public_key(data, size, &k));
        describe_key("public key", &k);
    }
    else if (sv_eq_c(ext, ".biprivatekey"))
    {
        Dskeys_Private_Key k;
        check(name, dskeys_load_private_key(data, size, &k));
        describe_key("private key", &k.pub);
    }
    else if (sv_eq_c(ext, ".bisign"))
    {
        Dskeys_Signature s;
        check(name, dskeys_load_signature(data, size, &s));
        printf("signature v%u\n", s.version);
        describe_key("  key", &s.key);
    }
    else if (sv_eq_c(ext, ".lip"))
    {
        Lip l;
        check(name, lip_load(&g_arena, data, size, &l));
        printf("lip sync, %zu keys, %.3f s, frame \"" SV_FMT "\"\n", l.key_count, lip_duration(&l), SV_ARG(l.frame));
    }
    else if (sv_eq_fold(base, SV("squad.xml")))
    {
        Squadxml s;
        check(name, squadxml_load(&g_arena, data, size, &s));
        printf("squad \"" SV_FMT "\" (" SV_FMT "), %zu members\n", SV_ARG(s.nick), SV_ARG(s.name), s.member_count);
        for (size_t i = 0; i < s.member_count; i++)
            printf("  " SV_FMT ": " SV_FMT "\n", SV_ARG(s.members[i].id), SV_ARG(s.members[i].nick));
    }
    else if (sv_eq_c(ext, ".xml") || sv_eq_c(ext, ".csv")) describe_stringtable(name, data, size);
    else if (sv_eq_c(ext, ".rvmat")) describe_rvmat(name, data, size);
    else if (cfg_is_rap(data, size) || cfg_is_compressed_rap(data, size) || sv_eq_c(ext, ".cpp") || sv_eq_c(ext, ".hpp") ||
             sv_eq_c(ext, ".ext") || sv_eq_c(ext, ".sqm") || sv_eq_c(ext, ".bisurf"))
        describe_config(name, data, size);
    else
    {
        size_t n = size < 4 ? size : 4;
        printf("%s: %zu bytes, starts with \"%.*s\"\n", name, size, (int)n, (const char*)data);
    }
}

static void read_entry(const char* archive, const char* entry, uint8_t** data, size_t* size)
{
    Pbo p;
    check(archive, pbo_open(&g_arena, archive, &p));
    check(entry, pbo_read_file(&p, string_view_s((char*)entry), &g_arena, data, size));
    pbo_close(&p);
}

static void extract(const char* archive, const char* entry, const char* out)
{
    uint8_t* data;
    size_t size;
    read_entry(archive, entry, &data, &size);
    if (fs_write_file(out, data, size) != 0)
    {
        fprintf(stderr, "%s: cannot write\n", out);
        exit(1);
    }
}

static void write_png(void* context, void* data, int size)
{
    Writer* w = context;
    write_bytes(w, data, (size_t)size);
}

static void to_png(const char* out, const char* path, const char* entry)
{
    uint8_t* data;
    size_t size;
    const char* name = path;
    if (entry)
    {
        read_entry(path, entry, &data, &size);
        name = entry;
    }
    else check(path, arma_read_file(&g_arena, path, &data, &size));
    Paa t;
    check(name, paa_load(&g_arena, data, size, sv_ends_with_fold(string_view_s((char*)name), SV(".pac")), &t));
    uint8_t* rgba;
    check(name, paa_decode(&t, 0, true, &g_arena, &rgba));
    Writer w = writer_make(&g_arena, 1 << 16);
    int width = paa_width(&t), height = paa_height(&t);
    if (!stbi_write_png_to_func(write_png, &w, width, height, 4, rgba, width * 4) || fs_write_file(out, w.buf, w.len) != 0)
    {
        fprintf(stderr, "%s: cannot write\n", out);
        exit(1);
    }
}

int main(int argc, char** argv)
{
    SetConsoleOutputCP(CP_UTF8);
    g_argc = argc;
    g_argv = argv;
    if (argc < 2)
    {
        fprintf(stderr, "usage: afinfo <file> [entry] | afinfo -x <archive> <entry> <out> | afinfo -png <out.png> <file> [entry]\n");
        return 2;
    }
    if (strcmp(argv[1], "-x") == 0 && argc == 5)
    {
        extract(argv[2], argv[3], argv[4]);
        return 0;
    }
    if (strcmp(argv[1], "-png") == 0 && argc >= 4)
    {
        to_png(argv[2], argv[3], argc > 4 ? argv[4] : NULL);
        return 0;
    }
    const char* path = argv[1];
    String_View ext = lower_ext(path);
    if (sv_eq_c(ext, ".pbo") || sv_eq_c(ext, ".ebo"))
    {
        if (argc >= 3)
        {
            uint8_t* data;
            size_t size;
            read_entry(path, argv[2], &data, &size);
            describe(argv[2], data, size);
            return 0;
        }
        Pbo p;
        check(path, pbo_open(&g_arena, path, &p));
        print_pbo(&p);
        pbo_close(&p);
        return 0;
    }
    uint8_t* data;
    size_t size;
    check(path, arma_read_file(&g_arena, path, &data, &size));
    describe(path, data, size);
    return 0;
}
