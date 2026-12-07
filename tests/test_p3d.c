#include "arma_test.h"

#include <math.h>

// ---- synthetic ----

static void put_cstr(Writer* b, const char* s)
{
    write_cstring(b, string_view_s((char*)s));
}

static void put_tagg(Writer* b, const char* name, const void* data, size_t size)
{
    write_u8(b, 1);
    put_cstr(b, name);
    write_u32(b, (uint32_t)size);
    write_bytes(b, data, size);
}

static void put_vec3(Writer* b, float x, float y, float z)
{
    write_f32(b, x);
    write_f32(b, y);
    write_f32(b, z);
}

// One P3DM LOD: 3 points, one triangle, a named selection, a property, masses and a UV set.
static Writer synthetic_mlod(int uv_size_delta)
{
    Writer b = writer_make(TEST_ARENA, 1024);
    write_str(&b, "MLOD");
    write_u32(&b, P3D_MLOD_VERSION);
    write_u32(&b, 1);
    write_str(&b, "P3DM");
    write_u32(&b, P3D_P3DM_HEADER_SIZE);
    write_u32(&b, P3D_P3DM_VERSION);
    write_u32(&b, 3);
    write_u32(&b, 1);
    write_u32(&b, 1);
    write_u32(&b, 0);
    for (int i = 0; i < 3; i++)
    {
        put_vec3(&b, (float)i, 0, 0);
        write_u32(&b, 0);
    }
    put_vec3(&b, 0, 1, 0);
    write_u32(&b, 3);
    for (int i = 0; i < 4; i++)
    {
        write_u32(&b, (uint32_t)(i % 3));
        write_u32(&b, 0);
        write_f32(&b, (float)i / 4);
        write_f32(&b, 0.5f);
    }
    write_u32(&b, 0);
    put_cstr(&b, "data\\tex_co.paa");
    put_cstr(&b, "");
    write_str(&b, "TAGG");
    const uint8_t door[] = {0, 1, 255, 1}; // points 0 and 2 (weights 0 and 1/255), the face
    put_tagg(&b, "Door", door, sizeof(door));
    uint8_t prop[2 * P3D_PROPERTY_LEN] = {0};
    memcpy(prop, "class", 5);
    memcpy(prop + P3D_PROPERTY_LEN, "house", 5);
    put_tagg(&b, "#Property#", prop, sizeof(prop));
    const float masses[3] = {1, 2, 3.5f};
    put_tagg(&b, "#Mass#", masses, sizeof(masses));
    Writer uv = writer_make(TEST_ARENA, 64);
    write_u32(&uv, 1);
    for (int i = 0; i < 3; i++)
    {
        write_f32(&uv, (float)i);
        write_f32(&uv, 1);
    }
    write_u8(&b, 1);
    put_cstr(&b, "#UVSet#");
    write_u32(&b, (uint32_t)((int)uv.len + uv_size_delta));
    write_bytes(&b, uv.buf, uv.len);
    put_tagg(&b, "#EndOfFile#", NULL, 0);
    write_f32(&b, 1);
    return b;
}

TEST_CASE(test_mlod_synthetic)
{
    const int deltas[] = {0, -4}; // Object Builder ignores a wrong #UVSet# size
    for (int d = 0; d < 2; d++)
    {
        Writer w = synthetic_mlod(deltas[d]);
        P3d_Model m;
        TEST_ASSERT(p3d_load(TEST_ARENA, w.buf, w.len, true, &m) == ARMA_OK);
        TEST_ASSERT(m.kind == P3D_MLOD);
        P3d_Mlod* ml = &m.mlod;
        TEST_EXPECT_UINT(ml->lod_count, 1);
        P3d_Mlod_Lod* l = p3d_mlod_lod(ml, 1);
        TEST_ASSERT(l != NULL);
        TEST_EXPECT_UINT(l->point_count, 3);
        TEST_EXPECT_UINT(l->faces[0].sides, 3);
        TEST_EXPECT_STR(l->faces[0].texture, "data\\tex_co.paa");
        TEST_EXPECT_UINT(p3d_corners(l), 3);
        TEST_EXPECT_UINT(l->tagg_count, 4);

        P3d_Selection s;
        TEST_EXPECT(p3d_named_selection(l, SV("DOOR"), &s));
        TEST_EXPECT_UINT(s.point_count, 3);
        TEST_EXPECT_FLOAT(p3d_weight_from_byte(s.points[0]), 0);
        TEST_EXPECT_FLOAT(p3d_weight_from_byte(s.points[1]), 1);
        TEST_EXPECT_FLOAT(p3d_weight_from_byte(s.points[2]), 1.0f / 255);
        TEST_EXPECT_UINT(s.faces[0], 1);

        String_View v;
        TEST_EXPECT(p3d_mlod_property(l, SV("Class"), &v));
        TEST_EXPECT_STR(v, "house");
        float* masses;
        size_t nm;
        TEST_EXPECT(p3d_tagg_mass(l, &l->taggs[2], TEST_ARENA, &masses, &nm));
        TEST_EXPECT_FLOAT(masses[2], 3.5f);
        uint32_t id;
        float(*uvs)[2];
        size_t nuv;
        TEST_EXPECT(p3d_tagg_uv_set(&l->taggs[3], TEST_ARENA, &id, &uvs, &nuv));
        TEST_EXPECT_UINT(id, 1);
        TEST_ASSERT(nuv == 3);
        TEST_EXPECT(uvs[2][0] == 2 && uvs[2][1] == 1);
        size_t nres;
        TEST_EXPECT_FLOAT(p3d_resolutions(&m, TEST_ARENA, &nres)[0], 1);
    }

    Writer good = synthetic_mlod(0);
    uint8_t* bad = arena_copy(TEST_ARENA, good.buf, good.len);
    P3d_Model m;
    bad[0] = 'X';
    TEST_EXPECT_ERR(p3d_load(TEST_ARENA, bad, good.len, true, &m), ARMA_ERR_BAD_MAGIC);
    bad = arena_copy(TEST_ARENA, good.buf, good.len);
    bad[4] = 0x02;
    TEST_EXPECT_ERR(p3d_load(TEST_ARENA, bad, good.len, true, &m), ARMA_ERR_UNSUPPORTED_VERSION);
    const size_t cuts[] = {10, 60, 200, good.len - 2};
    for (int i = 0; i < 4; i++)
    {
        Arma_Error e = p3d_load(TEST_ARENA, good.buf, cuts[i], true, &m);
        TEST_EXPECTF(e == ARMA_ERR_UNEXPECTED_EOF || e == ARMA_ERR_INVALID_DATA, "cut at %zu: %s", cuts[i], arma_error_name(e));
    }
    uint8_t* extra = arena_alloc(TEST_ARENA, good.len + 1);
    memcpy(extra, good.buf, good.len);
    TEST_EXPECT_ERR(p3d_load(TEST_ARENA, extra, good.len + 1, true, &m), ARMA_ERR_INVALID_DATA);
    TEST_PASS();
}

// ---- real data ----

static float mlod_mass(const P3d_Mlod* m)
{
    float total = 0;
    P3d_Mlod_Lod* l = p3d_mlod_lod(m, 1e13f); // the geometry LOD
    if (!l) return 0;
    for (size_t i = 0; i < l->tagg_count; i++)
    {
        float* masses;
        size_t n;
        if (!p3d_tagg_mass(l, &l->taggs[i], TEST_ARENA, &masses, &n)) continue;
        for (size_t k = 0; k < n; k++) total += masses[k];
    }
    return total;
}

static void check_odol(const P3d_Odol* o, const char* name)
{
    for (size_t i = 0; i < o->lod_count; i++)
    {
        const P3d_Lod* l = &o->lods[i];
        TEST_EXPECTF(l->end == o->lod_end[i], "%s lod %zu ends at %zu, not %u", name, i, l->end, o->lod_end[i]);
        size_t(*ranges)[2];
        TEST_EXPECTF(p3d_section_faces(l, o->version, TEST_ARENA, &ranges), "%s lod %zu: bad sections", name, i);
    }
}

/*
Writes `data` as `file` into a fresh "in" folder below %TEMP%\`base`, runs Binarize on it and returns the path of
its output, or NULL with the reason in `why`.
*/
static char* run_binarize(const char* tool, const char* base, const char* file, const uint8_t* data, size_t size,
                          char* why, size_t why_size)
{
    char* root = fs_join(TEST_ARENA, fs_temp_dir(TEST_ARENA), base);
    char* in_dir = fs_join(TEST_ARENA, root, "in");
    char* out_dir = fs_join(TEST_ARENA, root, "out");
    fs_make_dir_all(in_dir);
    fs_make_dir_all(out_dir);
    char* in_file = fs_join(TEST_ARENA, in_dir, file);
    char* out_file = fs_join(TEST_ARENA, out_dir, file);
    fs_remove_all(out_file);
    if (fs_write_file(in_file, data, size) != 0)
    {
        snprintf(why, why_size, "cannot write %s", in_file);
        return NULL;
    }
    String_View tool_dir_sv = fs_dir(string_view_s((char*)tool));
    char* tool_dir = arena_strndup(TEST_ARENA, tool_dir_sv.buffer, tool_dir_sv.length);
    const char* argv[] = {tool, "-silent", "-always", in_dir, out_dir};
    int exit_code;
    String_View output;
    unsigned long e = fs_run(TEST_ARENA, argv, 5, tool_dir, &exit_code, &output);
    if (e != 0 || exit_code != 0)
    {
        snprintf(why, why_size, "Binarize failed: %lu %d %.*s", e, exit_code, (int)output.length, output.buffer);
        return NULL;
    }
    return out_file;
}

TEST_CASE(test_samples_mlod)
{
    char* dir;
    REQUIRE_DATA(dir, DATA_ROOT_ARMA3_SAMPLES, "");
    int count = 0;
    Fs_Walker w;
    fs_walker_open(&w, dir);
    Fs_Entry e;
    while (fs_walker_next(&w, &e))
    {
        if (e.is_dir || !sv_ends_with_fold(string_view_s((char*)e.name), SV(".p3d"))) continue;
        P3d_Model m;
        Arma_Error err = p3d_load_file(TEST_ARENA, e.path, true, &m);
        if (!TEST_EXPECTF(err == ARMA_OK, "%s: %s", e.path, arma_error_name(err))) continue;
        if (!TEST_EXPECTF(m.kind == P3D_MLOD, "%s is not MLOD", e.path)) continue;
        P3d_Mlod* ml = &m.mlod;
        TEST_EXPECT(ml->lod_count > 0);
        for (size_t li = 0; li < ml->lod_count; li++)
        {
            P3d_Mlod_Lod* l = &ml->lods[li];
            TEST_EXPECT(!l->sp3x);
            for (size_t ti = 0; ti < l->tagg_count; ti++)
            {
                P3d_Mlod_Tagg* tg = &l->taggs[ti];
                switch (tg->kind)
                {
                case P3D_TAGG_NAMED_SELECTION:
                case P3D_TAGG_SELECTED:
                case P3D_TAGG_HIDDEN:
                case P3D_TAGG_LOCK:
                {
                    P3d_Selection s;
                    TEST_EXPECTF(p3d_tagg_selection(l, tg, &s), "%s: selection " SV_FMT " has %zu bytes", e.path,
                                 SV_ARG(tg->name), tg->size);
                    break;
                }
                case P3D_TAGG_PROPERTY:
                {
                    String_View n, v;
                    TEST_EXPECT(p3d_tagg_property(tg, &n, &v));
                    break;
                }
                case P3D_TAGG_UV_SET:
                {
                    uint32_t id;
                    float(*uvs)[2];
                    size_t nuv;
                    TEST_EXPECT(p3d_tagg_uv_set(tg, TEST_ARENA, &id, &uvs, &nuv) && nuv == p3d_corners(l));
                    break;
                }
                default:
                    break;
                }
            }
            for (size_t fi = 0; fi < l->face_count; fi++)
            {
                P3d_Mlod_Face* f = &l->faces[fi];
                for (uint32_t k = 0; k < f->sides; k++)
                {
                    TEST_EXPECT(f->vertices[k].point < l->point_count && f->vertices[k].normal < l->normal_count);
                }
            }
        }
        count++;
    }
    fs_walker_close(&w);
    TEST_EXPECT_INT(count, 34);

    char* path = fs_join(TEST_ARENA, dir, "Addons\\Test_House_01\\Test_House_01_F.p3d");
    P3d_Model m;
    TEST_ASSERT(p3d_load_file(TEST_ARENA, path, true, &m) == ARMA_OK);
    P3d_Mlod* ml = &m.mlod;
    TEST_EXPECT_UINT(ml->lod_count, 11);
    P3d_Mlod_Lod* l = p3d_mlod_lod(ml, 1);
    TEST_ASSERT(l != NULL);
    TEST_EXPECT_UINT(l->point_count, 3139);
    TEST_EXPECT_UINT(l->face_count, 4241);
    P3d_Selection s;
    TEST_EXPECT(p3d_named_selection(l, SV("door_1"), &s));
    TEST_EXPECT_UINT(s.point_count, 3139);
    P3d_Mlod_Lod* geo = p3d_mlod_lod(ml, 1e13f);
    TEST_ASSERT(geo != NULL);
    String_View cls = SV_NULL;
    p3d_mlod_property(geo, SV("class"), &cls);
    TEST_EXPECT_STR(cls, "house");
    TEST_PASS();
}

/*
Binarize (Arma 3 Tools) turns the sample house into ODOL v75. The ODOL must parse exactly, keep every MLOD
LOD, face count and named selection, and give the masses and special LODs of the source.
*/
TEST_CASE(test_match_binarize)
{
    char* tool;
    REQUIRE_DATA(tool, DATA_ROOT_ARMA3_TOOLS, "Binarize\\binarize_x64.exe");
    char* src_path;
    REQUIRE_DATA(src_path, DATA_ROOT_ARMA3_SAMPLES, "Addons\\Test_House_01\\Test_House_01_F.p3d");
    uint8_t* data;
    size_t size;
    READ_TEST_FILE(src_path, data, size);
    P3d_Model src;
    TEST_ASSERT(p3d_load(TEST_ARENA, data, size, true, &src) == ARMA_OK);
    P3d_Mlod* ml = &src.mlod;

    char why[1024];
    char* out_file = run_binarize(tool, "arma_c_binarize_p3d_test", "house.p3d", data, size, why, sizeof(why));
    TEST_ASSERTF(out_file != NULL, "%s", why);
    P3d_Model bin;
    TEST_ASSERT(p3d_load_file(TEST_ARENA, out_file, true, &bin) == ARMA_OK);
    TEST_ASSERT(bin.kind == P3D_ODOL);
    P3d_Odol* o = &bin.odol;
    TEST_EXPECT_UINT(o->version, 75);
    check_odol(o, "binarized house");
    for (size_t li = 0; li < ml->lod_count; li++)
    {
        P3d_Mlod_Lod* l = &ml->lods[li];
        int64_t i = p3d_odol_lod_index(o, l->resolution);
        if (!TEST_EXPECTF(i >= 0, "LOD %g missing", l->resolution)) continue;
        P3d_Lod* ol = &o->lods[i];
        if (l->resolution < 10000 || l->resolution == 1e13f)
        {
            TEST_EXPECTF(ol->face_count == l->face_count, "LOD %g: %zu faces, MLOD %zu", l->resolution, ol->face_count,
                         l->face_count);
        }
        for (size_t ti = 0; ti < l->tagg_count; ti++)
        {
            P3d_Mlod_Tagg* tg = &l->taggs[ti];
            if (tg->kind == P3D_TAGG_NAMED_SELECTION && tg->name.buffer[0] != '-') // Binarize drops "-name" selections
            {
                TEST_EXPECTF(p3d_lod_selection(ol, tg->name) != NULL, "LOD %g: no selection " SV_FMT, l->resolution,
                             SV_ARG(tg->name));
            }
        }
    }
    P3d_Model_Info* info = &o->info;
    TEST_EXPECTF(fabsf(info->mass - mlod_mass(ml)) < 0.01f, "mass %g, MLOD %g", info->mass, mlod_mass(ml));
    TEST_EXPECT_FLOAT(o->resolutions[info->memory], 1e15f);
    TEST_EXPECT_FLOAT(o->resolutions[info->geometry], 1e13f);
    TEST_EXPECT_FLOAT(o->resolutions[info->geometry_phys], 4e13f);
    TEST_EXPECT_FLOAT(o->resolutions[info->geometry_fire], 7e15f);
    TEST_EXPECT_FLOAT(o->resolutions[info->geometry_view], 6e15f);
    TEST_EXPECT_FLOAT(o->resolutions[info->roadway], 3e15f);
    TEST_EXPECT_FLOAT(o->resolutions[info->paths], 4e15f);
    TEST_EXPECT_FLOAT(o->resolutions[info->hitpoints], 5e15f);
    TEST_EXPECT_UINT(info->geometry_simple, 255);
    TEST_EXPECT_STR(info->property_class, "house");
    TEST_EXPECT_STR(info->property_damage, "building");
    TEST_PASS();
}

TEST_CASE(test_arma3_odol)
{
    uint8_t* data;
    size_t size;
    READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\signs_f.pbo", "a3\\signs_f\\SignC\\SignC_01_1.p3d", data, size);
    P3d_Model m;
    TEST_ASSERT(p3d_load(TEST_ARENA, data, size, true, &m) == ARMA_OK);
    TEST_ASSERT(m.kind == P3D_ODOL);
    P3d_Odol* o = &m.odol;
    TEST_EXPECT_UINT(o->version, 73);
    const float want[] = {1, 2, 3, 4, 10000, 10010, 1e13f, 11000, 11010};
    TEST_EXPECT(o->lod_count == 9 && memcmp(o->resolutions, want, sizeof(want)) == 0);
    check_odol(o, "SignC_01_1");
    TEST_EXPECT_UINT(o->lods[0].vertex_array_count, 4095);
    TEST_EXPECT_UINT(o->lods[0].face_count, 2779);
    TEST_EXPECT_UINT(o->lods[0].material_count, 4);
    String_View v = SV_NULL;
    TEST_EXPECT(p3d_lod_property(&o->lods[0], SV("LODNoShadow"), &v) && sv_eq_c(v, "1"));
    int64_t gi = p3d_odol_lod_index(o, 1e13f);
    TEST_ASSERT(gi >= 0);
    P3d_Lod* geo = &o->lods[gi];
    TEST_EXPECT(p3d_lod_selection(geo, SV("component03")) != NULL);
    String_View damage = SV_NULL;
    p3d_lod_property(geo, SV("damage"), &damage);
    TEST_EXPECT_STR(damage, "tree");
    TEST_EXPECT_FLOAT(o->info.mass, 40);
    TEST_EXPECT_UINT(o->info.geometry, 6);
    TEST_EXPECT_UINT(o->info.memory, 255);

    // Without LODs: the header and model info only.
    P3d_Model m2;
    TEST_EXPECT_ERR(p3d_load(TEST_ARENA, data, size, false, &m2), ARMA_OK);
    P3d_Odol* o2 = &m2.odol;
    TEST_EXPECT_UINT(o2->lods[6].selection_count, 0); // left empty
    P3d_Lod l;
    TEST_EXPECT_ERR(p3d_read_lod(o2, 6, TEST_ARENA, &l), ARMA_OK);
    TEST_EXPECT_UINT(l.selection_count, 3);
    TEST_PASS();
}

TEST_CASE(test_cwa_odol7)
{
    {
        uint8_t* data;
        size_t size;
        READ_FROM_PBO(DATA_ROOT_CWA, "AddOns\\ABox.pbo", "ABox.p3d", data, size);
        P3d_Model m;
        TEST_ASSERT(p3d_load(TEST_ARENA, data, size, true, &m) == ARMA_OK);
        TEST_ASSERT(m.kind == P3D_ODOL7);
        P3d_Odol7* o = &m.odol7;
        size_t nres;
        float* res = p3d_resolutions(&m, TEST_ARENA, &nres);
        const float want[] = {0.5f, 1, 1e13f, 1e15f, 3e15f, 6e15f};
        TEST_EXPECT(nres == 6 && memcmp(res, want, sizeof(want)) == 0);
        TEST_EXPECT_FLOAT(o->info.mass, 250);
        TEST_ASSERT(o->info.mass_array_count == 8);
        TEST_EXPECT_FLOAT(o->info.mass_array[7], 31.25f);
        TEST_EXPECT_FLOAT(o->info.armor, 200);
        TEST_EXPECT_FLOAT(o->lods[o->info.memory].resolution, 1e15f);
        TEST_EXPECT_FLOAT(o->lods[o->info.geometry].resolution, 1e13f);
        TEST_EXPECT_FLOAT(o->lods[o->info.roadway].resolution, 3e15f);
        TEST_EXPECT_UINT(o->info.paths, 255);
        P3d_Odol7_Lod* geo = &o->lods[o->info.geometry];
        TEST_EXPECT_STR(geo->selections[0].name, "component01");
        TEST_EXPECT_UINT(geo->selections[0].face_count, 6);
        TEST_EXPECT_UINT(geo->selections[0].vertex_count, 24);
    }
    {
        // Large enough for packed arrays, with proxies and sectional selections.
        uint8_t* data;
        size_t size;
        READ_FROM_PBO(DATA_ROOT_CWA, "AddOns\\Apac.pbo", "apac.p3d", data, size);
        P3d_Model m;
        TEST_ASSERT(p3d_load(TEST_ARENA, data, size, true, &m) == ARMA_OK);
        TEST_ASSERT(m.kind == P3D_ODOL7);
        P3d_Odol7* o = &m.odol7;
        TEST_ASSERT(o->lod_count == 15);
        P3d_Odol7_Lod* l = &o->lods[0];
        TEST_EXPECT_FLOAT(l->resolution, 0.5f);
        TEST_EXPECT_UINT(l->point_count, 5868);
        TEST_EXPECT_UINT(l->uv_count, 5868);
        TEST_EXPECT_UINT(l->vertex_flag_count, 5868);
        TEST_EXPECT_UINT(l->face_count, 2797);
        TEST_EXPECT_UINT(l->section_count, 65);
        TEST_ASSERT(l->proxy_count == 11);
        TEST_EXPECT_STR(l->proxies[1].model, "ah64pilot");
        TEST_EXPECT_STR(l->selections[l->proxies[1].named_selection].name, "proxy:ah64pilot.01");
        P3d_Odol7_Selection* blur = &l->selections[2];
        TEST_EXPECT_STR(blur->name, "velka vrtule blur");
        TEST_EXPECT(blur->sectional);
        TEST_EXPECT_UINT(blur->section_count, 1);
        TEST_ASSERT(blur->face_offset_count >= 2);
        TEST_EXPECT_UINT(blur->face_offsets[1] - blur->face_offsets[0], 18);
    }
    TEST_PASS();
}

static int check_odol7_lod(const P3d_Odol7_Lod* l, String_View name)
{
    int ok = 1;
    size_t nv = l->point_count;
    ok &= TEST_EXPECTF(l->normal_count == nv && l->uv_count == nv && l->vertex_flag_count == nv,
                       SV_FMT ": vertex arrays differ", SV_ARG(name));
    // Edges (wiki "P3D Lod Edges"): per vertex an index into the MLOD index table.
    if (TEST_EXPECTF(l->edges_vertex_count == nv || l->edges_vertex_count == 0, SV_FMT ": %zu edge vertices, %zu vertices",
                     SV_ARG(name), l->edges_vertex_count, nv))
    {
        for (size_t i = 0; i < l->edges_vertex_count; i++)
        {
            if (!TEST_EXPECTF(l->edges_vertex[i] < l->edges_mlod_count, SV_FMT ": edge index %u of %zu", SV_ARG(name),
                              l->edges_vertex[i], l->edges_mlod_count))
            {
                ok = 0;
                break;
            }
        }
    }
    else ok = 0;
    // Face records are 10 + 2 * n bytes; sections (in any order) are byte ranges starting on records.
    uint32_t* starts = ARENA_ARRAY(TEST_ARENA, uint32_t, l->face_count + 1);
    uint32_t size = 0;
    for (size_t i = 0; i < l->face_count; i++)
    {
        const P3d_Odol7_Face* f = &l->faces[i];
        starts[i] = size;
        size += 10 + 2 * (uint32_t)f->count;
        for (int k = 0; k < f->count; k++)
        {
            if (!TEST_EXPECTF(f->indices[k] < nv, SV_FMT ": face vertex %u of %zu", SV_ARG(name), f->indices[k], nv)) return 0;
        }
        ok &= TEST_EXPECTF(f->texture < (int64_t)l->texture_count, SV_FMT ": texture %d", SV_ARG(name), f->texture);
    }
    starts[l->face_count] = size;
    ok &= TEST_EXPECTF(l->faces_size == size, SV_FMT ": face size %u, records %u", SV_ARG(name), l->faces_size, size);
    uint32_t covered = 0;
    for (size_t i = 0; i < l->section_count; i++)
    {
        const P3d_Odol7_Section* s = &l->sections[i];
        // `starts` is increasing: binary search for both ends.
        bool start_ok = false, end_ok = false;
        size_t lo = 0, hi = l->face_count + 1;
        while (lo < hi)
        {
            size_t mid = (lo + hi) / 2;
            if (starts[mid] < s->face_start) lo = mid + 1;
            else hi = mid;
        }
        start_ok = lo <= l->face_count && starts[lo] == s->face_start;
        lo = 0, hi = l->face_count + 1;
        while (lo < hi)
        {
            size_t mid = (lo + hi) / 2;
            if (starts[mid] < s->face_end) lo = mid + 1;
            else hi = mid;
        }
        end_ok = lo <= l->face_count && starts[lo] == s->face_end;
        ok &= TEST_EXPECTF(s->face_end > s->face_start && start_ok && end_ok, SV_FMT ": section %u..%u", SV_ARG(name),
                           s->face_start, s->face_end);
        covered += s->face_end - s->face_start;
    }
    ok &= TEST_EXPECTF(covered == size, SV_FMT ": sections cover %u of %u", SV_ARG(name), covered, size);
    for (size_t i = 0; i < l->selection_count; i++)
    {
        const P3d_Odol7_Selection* s = &l->selections[i];
        for (size_t k = 0; k < s->face_count; k++) ok &= TEST_EXPECTF(s->faces[k] < l->face_count, SV_FMT ": selection face", SV_ARG(name));
        for (size_t k = 0; k < s->vertex_count; k++) ok &= TEST_EXPECTF(s->vertices[k] < nv, SV_FMT ": selection vertex", SV_ARG(name));
        for (size_t k = 0; k < s->section_count; k++)
            ok &= TEST_EXPECTF(s->sections[k] < l->section_count, SV_FMT ": selection section", SV_ARG(name));
        ok &= TEST_EXPECT(s->weight_count == 0 || s->weight_count == s->vertex_count);
    }
    for (size_t i = 0; i < l->frame_count; i++)
    {
        ok &= TEST_EXPECTF(l->frames[i].bone_count == nv, SV_FMT ": frame of %zu points", SV_ARG(name), l->frames[i].bone_count);
    }
    for (size_t i = 0; i < l->proxy_count; i++)
    {
        ok &= TEST_EXPECTF(l->proxies[i].named_selection < (int64_t)l->selection_count, SV_FMT ": proxy selection", SV_ARG(name));
    }
    return ok;
}

/*
Every CWA model: all of them must parse to the end, and their indices must be in range: face vertices,
textures, selections, sections (byte offsets, 18 per face) and proxy selections.
*/
TEST_CASE(test_cwa_all)
{
    char* dir;
    REQUIRE_DATA(dir, DATA_ROOT_CWA, "");
    int odol7 = 0, mlod = 0, sp3x = 0;
    size_t proxies = 0, frames = 0;
    Fs_Walker w;
    fs_walker_open(&w, dir);
    Fs_Entry fe;
    while (fs_walker_next(&w, &fe))
    {
        if (fe.is_dir || !sv_ends_with_fold(string_view_s((char*)fe.name), SV(".pbo"))) continue;
        Arena arena = {0}; // one per archive: the models of all of them do not fit at once
        Pbo p;
        if (pbo_open(&arena, fe.path, &p) != ARMA_OK)
        {
            arena_free(&arena);
            continue;
        }
        for (size_t i = 0; i < p.entry_count; i++)
        {
            Pbo_Entry* e = &p.entries[i];
            if (!sv_ends_with_fold(e->name, SV(".p3d"))) continue;
            uint8_t* data;
            size_t size;
            if (pbo_read_entry(&p, e, &arena, &data, &size) != ARMA_OK) continue;
            P3d_Model m;
            Arma_Error err = p3d_load(&arena, data, size, true, &m);
            if (!TEST_EXPECTF(err == ARMA_OK, "%s::" SV_FMT ": %s", fe.path, SV_ARG(e->name), arma_error_name(err))) continue;
            switch (m.kind)
            {
            case P3D_MLOD:
                mlod++;
                if (m.mlod.lods[0].sp3x) sp3x++;
                break;
            case P3D_ODOL7:
                odol7++;
                for (size_t li = 0; li < m.odol7.lod_count; li++)
                {
                    check_odol7_lod(&m.odol7.lods[li], e->name);
                    proxies += m.odol7.lods[li].proxy_count;
                    frames += m.odol7.lods[li].frame_count;
                }
                break;
            case P3D_ODOL:
                TEST_EXPECTF(false, SV_FMT ": ODOL v%u in CWA", SV_ARG(e->name), m.odol.version);
                break;
            }
        }
        pbo_close(&p);
        arena_free(&arena);
    }
    fs_walker_close(&w);
    TEST_EXPECT_INT(odol7, 2794);
    TEST_EXPECT_INT(mlod, 6);
    TEST_EXPECT_INT(sp3x, 6);
    TEST_EXPECTF(proxies > 1000, "%zu proxies", proxies);
    TEST_EXPECT_UINT(frames, 590);
    TEST_PASS();
}

// ---- writing ----

// A cube: 8 points, 6 quads, one normal per face.
static P3d_Mlod_Lod cube_lod(float resolution, float size)
{
    P3d_Mlod_Lod lod;
    memset(&lod, 0, sizeof(lod));
    lod.resolution = resolution;
    lod.point_count = 8;
    lod.points = ARENA_ARRAY(TEST_ARENA, P3d_Mlod_Point, 8);
    for (int i = 0; i < 8; i++)
    {
        lod.points[i].position[0] = (float)(i & 1) * size - size / 2;
        lod.points[i].position[1] = (float)((i >> 1) & 1) * size;
        lod.points[i].position[2] = (float)((i >> 2) & 1) * size - size / 2;
    }
    static const uint32_t QUADS[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
    static const float NORMALS[6][3] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
    static const float UV[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    lod.normal_count = 6;
    lod.normals = (float(*)[3])ARENA_ARRAY(TEST_ARENA, float, 18);
    lod.face_count = 6;
    lod.faces = ARENA_ARRAY(TEST_ARENA, P3d_Mlod_Face, 6);
    for (int i = 0; i < 6; i++)
    {
        memcpy(lod.normals[i], NORMALS[i], sizeof(NORMALS[i]));
        P3d_Mlod_Face* f = &lod.faces[i];
        f->sides = 4;
        for (int k = 0; k < 4; k++)
        {
            f->vertices[k].point = QUADS[i][k];
            f->vertices[k].normal = (uint32_t)i;
            f->vertices[k].u = UV[k][0];
            f->vertices[k].v = UV[k][1];
        }
        f->texture = resolution < 1000 ? SV("a3\\data_f\\white_ca.paa") : SV("");
        f->material = SV("");
    }
    return lod;
}

/*
A model built in code: written, read back unchanged, written again to the same bytes, and accepted by Binarize,
whose ODOL has its faces, selections, mass and class.
*/
TEST_CASE(test_write_mlod)
{
    P3d_Mlod m;
    memset(&m, 0, sizeof(m));
    m.lod_count = 2;
    m.lods = ARENA_ARRAY(TEST_ARENA, P3d_Mlod_Lod, 2);
    m.lods[0] = cube_lod(1, 2);
    m.lods[1] = cube_lod(1e13f, 2);
    P3d_Mlod_Lod* visual = &m.lods[0];
    size_t ncorners = p3d_corners(visual);
    float(*uvs)[2] = (float(*)[2])ARENA_ARRAY(TEST_ARENA, float, ncorners * 2);
    size_t k = 0;
    for (size_t i = 0; i < visual->face_count; i++)
    {
        for (uint32_t s = 0; s < visual->faces[i].sides; s++, k++)
        {
            uvs[k][0] = visual->faces[i].vertices[s].u;
            uvs[k][1] = visual->faces[i].vertices[s].v;
        }
    }
    const float weights[8] = {1, 1, 0.5f, 0.5f, 0, 0, 0, 0};
    const bool door_faces[6] = {true, false, false, false, false, false};
    visual->tagg_count = 2;
    visual->taggs = ARENA_ARRAY(TEST_ARENA, P3d_Mlod_Tagg, 2);
    visual->taggs[0] = p3d_make_uv_set_tagg(TEST_ARENA, 0, (const float(*)[2])uvs, ncorners);
    visual->taggs[1] = p3d_make_selection_tagg(TEST_ARENA, SV("door"), weights, 8, door_faces, 6);
    P3d_Mlod_Lod* geometry = &m.lods[1];
    const float masses[8] = {10, 10, 10, 10, 10, 10, 10, 10};
    const float ones[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    const bool all_faces[6] = {true, true, true, true, true, true};
    geometry->tagg_count = 3;
    geometry->taggs = ARENA_ARRAY(TEST_ARENA, P3d_Mlod_Tagg, 3);
    geometry->taggs[0] = p3d_make_mass_tagg(TEST_ARENA, masses, 8);
    TEST_ASSERT(p3d_make_property_tagg(TEST_ARENA, SV("class"), SV("house"), &geometry->taggs[1]) == ARMA_OK);
    geometry->taggs[2] = p3d_make_selection_tagg(TEST_ARENA, SV("Component01"), ones, 8, all_faces, 6);

    uint8_t* data;
    size_t size;
    TEST_ASSERT(p3d_write_mlod(&m, TEST_ARENA, &data, &size) == ARMA_OK);
    P3d_Model back;
    TEST_ASSERT(p3d_load(TEST_ARENA, data, size, true, &back) == ARMA_OK);
    P3d_Mlod* bm = &back.mlod;
    TEST_EXPECT_UINT(bm->lod_count, 2);
    P3d_Selection sel;
    if (TEST_EXPECT(p3d_named_selection(&bm->lods[0], SV("DOOR"), &sel)))
    {
        TEST_EXPECT_FLOAT(p3d_weight_from_byte(sel.points[2]), 0.5019608f);
    }
    String_View v = SV_NULL;
    p3d_mlod_property(&bm->lods[1], SV("class"), &v);
    TEST_EXPECT_STR(v, "house");
    TEST_EXPECT_FLOAT(mlod_mass(bm), 80);
    uint8_t* again;
    size_t again_size;
    TEST_EXPECT_ERR(p3d_write_mlod(bm, TEST_ARENA, &again, &again_size), ARMA_OK);
    TEST_EXPECTF(again_size == size && memcmp(again, data, size) == 0, "rewrite differs");

    char* tool;
    REQUIRE_DATA(tool, DATA_ROOT_ARMA3_TOOLS, "Binarize\\binarize_x64.exe");
    char why[1024];
    char* out_file = run_binarize(tool, "arma_c_write_p3d_test", "cube.p3d", data, size, why, sizeof(why));
    TEST_ASSERTF(out_file != NULL, "%s", why);
    P3d_Model bin;
    TEST_ASSERT(p3d_load_file(TEST_ARENA, out_file, true, &bin) == ARMA_OK);
    TEST_ASSERT(bin.kind == P3D_ODOL);
    P3d_Odol* o = &bin.odol;
    check_odol(o, "binarized cube");
    TEST_EXPECT_UINT(o->lod_count, 2);
    int64_t vi = p3d_odol_lod_index(o, 1);
    if (TEST_EXPECT(vi >= 0))
    {
        TEST_EXPECT_UINT(o->lods[vi].face_count, 6);
        TEST_EXPECTF(p3d_lod_selection(&o->lods[vi], SV("door")) != NULL, "no door selection");
    }
    TEST_EXPECTF(fabsf(o->info.mass - 80) < 0.01f, "mass %g", o->info.mass);
    TEST_EXPECT_STR(o->info.property_class, "house");
    TEST_PASS();
}

/*
SP3X (OFP's MLOD) with faces: 32-byte texture field before each face, no material, 64-byte tagg names, and the
optional 32-byte default path at the end. Binarize reads SP3X, so its output checks the face layout.
*/
TEST_CASE(test_write_sp3x)
{
    P3d_Mlod m;
    memset(&m, 0, sizeof(m));
    m.lod_count = 1;
    m.lods = ARENA_ARRAY(TEST_ARENA, P3d_Mlod_Lod, 1);
    m.lods[0] = cube_lod(1, 2);
    m.lods[0].sp3x = true;
    const float weights[8] = {1, 1, 0.5f, 0.5f, 0, 0, 0, 0};
    const bool door_faces[6] = {true, false, false, false, false, false};
    m.lods[0].tagg_count = 1;
    m.lods[0].taggs = ARENA_ARRAY(TEST_ARENA, P3d_Mlod_Tagg, 1);
    m.lods[0].taggs[0] = p3d_make_selection_tagg(TEST_ARENA, SV("door"), weights, 8, door_faces, 6);
    uint8_t* path = ARENA_ARRAY(TEST_ARENA, uint8_t, P3D_SP3X_DEFAULT_PATH_SIZE);
    memcpy(path, "p:\\ofp\\", 7);
    m.default_path = path;

    uint8_t* data;
    size_t size;
    TEST_ASSERT(p3d_write_mlod(&m, TEST_ARENA, &data, &size) == ARMA_OK);
    // header 12, LOD header 28, points 8*16, normals 6*12, faces 6*(32+4+64+4), TAGG, tagg 64+4+14, EOF 64+4, res 4, path 32
    TEST_EXPECT_UINT(size, 12 + 28 + 128 + 72 + 6 * 104 + 4 + 82 + 68 + 4 + 32);
    TEST_EXPECT(memcmp(data + 12 + 28 + 128 + 72, "a3\\data_f\\white_ca.paa", 22) == 0);
    P3d_Model back;
    TEST_ASSERT(p3d_load(TEST_ARENA, data, size, true, &back) == ARMA_OK);
    P3d_Mlod* bm = &back.mlod;
    TEST_ASSERT(bm->default_path != NULL);
    TEST_EXPECT_STR(string_view_s((char*)bm->default_path), "p:\\ofp\\");
    P3d_Mlod_Lod* l = &bm->lods[0];
    TEST_ASSERT(l->face_count == 6);
    TEST_EXPECT_STR(l->faces[5].texture, "a3\\data_f\\white_ca.paa");
    TEST_EXPECT_UINT(l->faces[5].vertices[3].point, 3);
    P3d_Selection sel;
    TEST_EXPECT(p3d_named_selection(l, SV("door"), &sel));
    uint8_t* again;
    size_t again_size;
    TEST_EXPECT_ERR(p3d_write_mlod(bm, TEST_ARENA, &again, &again_size), ARMA_OK);
    TEST_EXPECTF(again_size == size && memcmp(again, data, size) == 0, "rewrite differs");

    l->faces[0].material = SV("x.rvmat");
    TEST_EXPECT_ERR(p3d_write_mlod(bm, TEST_ARENA, &again, &again_size), ARMA_ERR_INVALID_DATA);

    char* tool;
    REQUIRE_DATA(tool, DATA_ROOT_ARMA3_TOOLS, "Binarize\\binarize_x64.exe");
    char why[1024];
    char* out_file = run_binarize(tool, "arma_c_write_sp3x_test", "cube.p3d", data, size, why, sizeof(why));
    TEST_ASSERTF(out_file != NULL, "%s", why);
    P3d_Model bin;
    TEST_ASSERT(p3d_load_file(TEST_ARENA, out_file, true, &bin) == ARMA_OK);
    TEST_ASSERT(bin.kind == P3D_ODOL);
    P3d_Odol* o = &bin.odol;
    TEST_ASSERT(o->lod_count == 1);
    TEST_EXPECT_UINT(o->lods[0].face_count, 6);
    bool has_texture = false;
    for (size_t i = 0; i < o->lods[0].texture_count; i++)
    {
        if (sv_eq_c(o->lods[0].textures[i], "a3\\data_f\\white_ca.paa")) has_texture = true;
    }
    TEST_EXPECTF(has_texture, "texture lost");
    TEST_EXPECTF(p3d_lod_selection(&o->lods[0], SV("door")) != NULL, "no door selection");
    TEST_PASS();
}

static bool face_data_eq(const P3d_Face_Data* a, const P3d_Face_Data* b)
{
    return a->header_face_count == b->header_face_count && a->color == b->color && a->special == b->special &&
           a->or_hints == b->or_hints && a->has_skeleton == b->has_skeleton && a->vertex_count == b->vertex_count &&
           a->face_area == b->face_area;
}

// ODOL: the header is written from its fields, LOD bodies are moved with it.
TEST_CASE(test_write_odol)
{
    uint8_t* data;
    size_t size;
    READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\signs_f.pbo", "a3\\signs_f\\SignC\\SignC_01_1.p3d", data, size);
    P3d_Model m;
    TEST_ASSERT(p3d_load(TEST_ARENA, data, size, true, &m) == ARMA_OK);
    TEST_ASSERT(m.kind == P3D_ODOL);
    P3d_Odol* o = &m.odol;
    uint8_t* out;
    size_t out_size;
    TEST_EXPECT_ERR(p3d_write_odol(o, TEST_ARENA, &out, &out_size), ARMA_OK);
    TEST_EXPECTF(out_size == size && memcmp(out, data, size) == 0, "written back differs");

    // Edit the header: class, mass array, face data stored for LOD 0, an animation.
    o->info.property_class = SV("house");
    o->info.mass = 55;
    float* masses = ARENA_ARRAY(TEST_ARENA, float, 300);
    for (int i = 0; i < 300; i++) masses[i] = (float)i;
    o->info.mass_array = masses;
    o->info.mass_array_count = 300;
    o->use_defaults[0] = false;
    P3d_Face_Data fd = {0};
    fd.header_face_count = 2779;
    fd.color = 0xFF808080;
    fd.special = 1;
    fd.has_skeleton = true;
    fd.vertex_count = 4095;
    fd.face_area = 2.5f;
    o->face_defaults[0] = fd;
    o->has_anims = true;
    P3d_Animation_Class* cls = ARENA_NEW(TEST_ARENA, P3d_Animation_Class);
    cls->type = P3D_ANIM_HIDE;
    cls->name = SV("hide_sign");
    cls->source = SV("damage");
    cls->max_phase = 1;
    cls->max_value = 1;
    cls->hide_value = 0.5f;
    o->animations.classes = cls;
    o->animations.class_count = 1;
    o->animations.bones2anims = ARENA_ARRAY(TEST_ARENA, P3d_Lod_Bones_Anims, o->lod_count);
    o->animations.bones2anims_count = o->lod_count;
    o->animations.anims2bones = ARENA_ARRAY(TEST_ARENA, P3d_Anim_Bone*, o->lod_count);
    o->animations.anims2bones_count = o->lod_count;
    for (size_t i = 0; i < o->lod_count; i++)
    {
        o->animations.anims2bones[i] = ARENA_NEW(TEST_ARENA, P3d_Anim_Bone);
        o->animations.anims2bones[i]->bone = -1;
    }
    TEST_ASSERT(p3d_write_odol(o, TEST_ARENA, &out, &out_size) == ARMA_OK);
    P3d_Model m2;
    TEST_ASSERT(p3d_load(TEST_ARENA, out, out_size, true, &m2) == ARMA_OK);
    P3d_Odol* b = &m2.odol;
    TEST_EXPECT_STR(b->info.property_class, "house");
    TEST_EXPECT_FLOAT(b->info.mass, 55);
    TEST_EXPECT(b->info.mass_array_count == 300 && memcmp(b->info.mass_array, masses, 300 * sizeof(float)) == 0);
    TEST_EXPECT(face_data_eq(&b->face_defaults[0], &o->face_defaults[0]));
    TEST_ASSERT(b->animations.class_count == 1);
    TEST_EXPECT_FLOAT(b->animations.classes[0].hide_value, 0.5f);
    uint32_t min_start = UINT32_MAX;
    for (size_t i = 0; i < b->lod_count; i++)
        if (b->lod_start[i] < min_start) min_start = b->lod_start[i];
    TEST_EXPECT_UINT(b->header_end, min_start);
    for (size_t i = 0; i < b->lod_count; i++)
    {
        TEST_EXPECT_UINT(b->lods[i].end, b->lod_end[i]);
        TEST_EXPECT_UINT(b->lods[i].face_count, o->lods[i].face_count);
    }
    TEST_EXPECT_UINT(b->lods[0].vertex_array_count, 4095);

    // Written again from what was read: the same bytes (the new mass array is kept as written).
    uint8_t* again;
    size_t again_size;
    TEST_EXPECT_ERR(p3d_write_odol(b, TEST_ARENA, &again, &again_size), ARMA_OK);
    TEST_EXPECTF(again_size == out_size && memcmp(again, out, out_size) == 0, "written again differs");

    o->version = 7;
    TEST_EXPECT_ERR(p3d_write_odol(o, TEST_ARENA, &out, &out_size), ARMA_ERR_UNSUPPORTED_VERSION);
    TEST_PASS();
}

TEST_CASE(test_resolution_name)
{
    TEST_EXPECT(strcmp(p3d_resolution_name(1, TEST_ARENA), "1.000") == 0);
    TEST_EXPECT(strcmp(p3d_resolution_name(1e13f, TEST_ARENA), "Geometry") == 0);
    TEST_EXPECT(strcmp(p3d_resolution_name(1202, TEST_ARENA), "View Cargo 2.000") == 0);
    TEST_EXPECT(strcmp(p3d_resolution_name(10000, TEST_ARENA), "ShadowVolume 0.000") == 0);
    TEST_PASS();
}

TEST_SUITE(test_mlod_synthetic, test_samples_mlod, test_match_binarize, test_arma3_odol, test_cwa_odol7, test_cwa_all,
           test_write_mlod, test_write_sp3x, test_write_odol, test_resolution_name)
