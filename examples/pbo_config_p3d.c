/*
Example: open a PBO, read a config inside it, look up a vehicle class, and load the model the class names.

Usage: pbo_config_p3d [archive.pbo] [config entry] [class]

The defaults use Arma 3's soft_f.pbo (found through ARMA3_DIR, see src/arma/common/testdata.c):

    pbo_config_p3d "...\Arma 3\Addons\soft_f.pbo" Offroad_01\config.bin C_Offroad_01_F

Steps:
  1. pbo_open        memory-maps the archive and reads its header
  2. pbo_read_file   finds an entry (case and slash direction ignored) and decompresses it
  3. cfg_load        reads the config, binarised (raP) or text
  4. cfg_get         looks up values the way the game does, through the class's parents
  5. p3d_load        reads the model (MLOD or ODOL), with every LOD
*/

#include <stdio.h>

#include "arma.h"

// A config value, or "(not here)" when neither the class nor any parent in this file defines it.
static void print_value(const Cfg_Class* cls, const char* name)
{
    Cfg_Class* owner;
    Cfg_Entry* e = cfg_get(cls, string_view_s((char*)name), &owner);
    printf("  %-24s ", name);
    if (!e)
    {
        printf("(not here)\n");
        return;
    }

    String_View s;
    float f;
    Cfg_Array a;
    if (cfg_as_string(e->value, &s)) printf("\"" SV_FMT "\"", SV_ARG(s));
    else if (cfg_as_float(e->value, &f)) printf("%g", f);
    else if (cfg_as_array(e->value, &a)) printf("array of %zu", a.count);
    if (owner != cls) printf("   (from " SV_FMT ")", SV_ARG(owner->name));
    printf("\n");
}

// The parent chain as far as this config knows it. The game merges every addon's config into one tree; a single
// file usually ends at a class defined elsewhere (here Car_F, which lives in another config.bin).
static void print_parents(const Cfg_Class* cls)
{
    printf("  parents:                 ");
    for (const Cfg_Class* c = cls; c; c = cfg_resolve_parent(c))
    {
        printf(SV_FMT, SV_ARG(c->name));
        if (c->parent.length == 0) break;
        if (!cfg_resolve_parent(c))
        {
            printf(" : " SV_FMT " (not in this file)", SV_ARG(c->parent));
            break;
        }
        printf(" : ");
    }
    printf("\n");
}

static void print_model(const P3d_Model* m, Arena* arena)
{
    if (m->kind != P3D_ODOL)
    {
        // MLOD (an unbinarised model, as in Arma 3 Samples) and OFP's ODOL v7 have their own structs.
        printf("  %s model, not described by this example\n", m->kind == P3D_MLOD ? "MLOD" : "ODOL v7");
        return;
    }

    const P3d_Odol* o = &m->odol;
    printf("  ODOL v%u, %zu LODs, mass %g\n", o->version, o->lod_count, o->info.mass);
    printf("  bounding box (%.2f %.2f %.2f) .. (%.2f %.2f %.2f)\n", o->info.bbox_min[0], o->info.bbox_min[1],
           o->info.bbox_min[2], o->info.bbox_max[0], o->info.bbox_max[1], o->info.bbox_max[2]);

    printf("\n  %-20s %9s %9s %9s %9s\n", "LOD", "vertices", "faces", "sections", "proxies");
    for (size_t i = 0; i < o->lod_count; i++)
    {
        const P3d_Lod* l = &o->lods[i];
        printf("  %-20s %9zu %9zu %9zu %9zu\n", p3d_resolution_name(o->resolutions[i], arena),
               l->vertex_array_count, l->face_count, l->section_count, l->proxy_count);
    }

    // The first LOD is the most detailed visual one: list what it is drawn with.
    const P3d_Lod* l = &o->lods[0];
    printf("\n  textures of LOD %s:\n", p3d_resolution_name(o->resolutions[0], arena));
    for (size_t i = 0; i < l->texture_count; i++)
        if (l->textures[i].length) printf("    " SV_FMT "\n", SV_ARG(l->textures[i]));
    printf("  materials:\n");
    for (size_t i = 0; i < l->material_count; i++) printf("    " SV_FMT "\n", SV_ARG(l->materials[i].name));
    printf("  some named selections:");
    for (size_t i = 0; i < l->selection_count && i < 8; i++) printf(" " SV_FMT, SV_ARG(l->selections[i].name));
    printf("%s\n", l->selection_count > 8 ? " ..." : "");
}

static Arma_Error run(Arena* arena, const char* pbo_path, const char* config_name, const char* class_name)
{
    // 1. Open the archive. Entry names and stored data point into the mapping, so keep it open while using them.
    Pbo pbo;
    Arma_Error err = pbo_open(arena, pbo_path, &pbo);
    if (err)
    {
        fprintf(stderr, "%s: %s\n", pbo_path, arma_error_name(err));
        return err;
    }
    printf("%s\n  prefix " SV_FMT ", %zu entries, SHA1 %s\n\n", pbo_path, SV_ARG(pbo_prefix(&pbo)), pbo.entry_count,
           pbo_verify_hash(&pbo) ? "ok" : "missing or wrong");

    // 2. Read the config's bytes. The name may also be written with '/' or with the prefix in front.
    uint8_t* data;
    size_t size;
    err = pbo_read_file(&pbo, string_view_s((char*)config_name), arena, &data, &size);
    if (err)
    {
        fprintf(stderr, "%s: %s\n", config_name, arma_error_name(err));
        goto done;
    }

    // 3. Parse it. cfg_load tells raP from text by itself.
    Config cfg;
    err = cfg_load(arena, data, size, &cfg);
    if (err)
    {
        fprintf(stderr, "%s: %s\n", config_name, arma_error_name(err));
        goto done;
    }

    // 4. Find the class and read some values. cfg_lookup("CfgVehicles/C_Offroad_01_F/model") would do it in one go.
    Cfg_Class* vehicles = cfg_find_class(cfg.root, SV("CfgVehicles"));
    Cfg_Class* cls = vehicles ? cfg_find_class(vehicles, string_view_s((char*)class_name)) : NULL;
    if (!cls)
    {
        fprintf(stderr, "%s has no class CfgVehicles/%s\n", config_name, class_name);
        err = ARMA_ERR_NOT_FOUND;
        goto done;
    }
    printf("class %s (%s)\n", class_name, config_name);
    print_parents(cls);
    print_value(cls, "displayName");
    print_value(cls, "faction");
    print_value(cls, "maxSpeed");
    print_value(cls, "hiddenSelections");
    print_value(cls, "model");

    // Model paths are game paths ("\A3\soft_f\Offroad_01\Offroad_01_unarmed_F"), often without ".p3d".
    // pbo_find accepts them as they are when the archive's prefix matches.
    Cfg_Entry* model_entry = cfg_get(cls, SV("model"), NULL);
    String_View model;
    if (!model_entry || !cfg_as_string(model_entry->value, &model))
    {
        fprintf(stderr, "no model\n");
        goto done;
    }
    if (!sv_ends_with_fold(model, SV(".p3d"))) model = string_view_s(arena_printf(arena, SV_FMT ".p3d", SV_ARG(model)));

    Pbo_Entry* entry = pbo_find(&pbo, model);
    if (!entry)
    {
        // A config may name a model in another archive; see vfs_model_textures.c for following it there.
        printf("\n" SV_FMT " is not in this archive\n", SV_ARG(model));
        goto done;
    }

    // 5. Read and parse the model. read_lods = true reads every LOD body now; false reads only the header, and
    // p3d_read_lod reads LODs one at a time.
    err = pbo_read_entry(&pbo, entry, arena, &data, &size);
    if (err) goto done;
    P3d_Model m;
    err = p3d_load(arena, data, size, true, &m);
    if (err)
    {
        fprintf(stderr, SV_FMT ": %s\n", SV_ARG(model), arma_error_name(err));
        goto done;
    }
    printf("\n" SV_FMT " (%u bytes)\n", SV_ARG(entry->name), entry->original_size ? entry->original_size : entry->data_size);
    print_model(&m, arena);

done:
    pbo_close(&pbo);
    return err;
}

int main(int argc, char** argv)
{
    Arena arena = {0};
    const char* pbo_path;
    if (argc > 1) pbo_path = argv[1];
    else if (!data_path(&arena, DATA_ROOT_ARMA3, "Addons\\soft_f.pbo", (char**)&pbo_path))
    {
        fprintf(stderr, "usage: pbo_config_p3d <archive.pbo> [config entry] [class]\n"
                        "(or set ARMA3_DIR to use Arma 3's soft_f.pbo)\n");
        return 1;
    }
    const char* config_name = argc > 2 ? argv[2] : "Offroad_01\\config.bin";
    const char* class_name = argc > 3 ? argv[3] : "C_Offroad_01_F";

    Arma_Error err = run(&arena, pbo_path, config_name, class_name);
    arena_free(&arena); // everything above came from this arena
    return err ? 1 : 0;
}
