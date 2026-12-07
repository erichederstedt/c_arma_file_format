#include "arma_test.h"

#include <math.h>

// ---- quad trees ----

TEST_CASE(test_quad_tree)
{
    {
        // u8, 8 x 8: a root node of 16 leaves, each 2 x 2 bytes.
        Writer b = writer_make(TEST_ARENA, 128);
        write_u8(&b, 1);
        write_u16(&b, 0);
        for (int i = 0; i < 16; i++)
            for (int k = 0; k < 4; k++) write_u8(&b, (uint8_t)(i * 4 + k));
        Reader r = reader_make(b.buf, b.len);
        uint8_t* g = wrp_read_quad_tree(&r, 1, 8, 8, TEST_ARENA);
        TEST_EXPECT_ERR(r.err, ARMA_OK);
        TEST_EXPECT(reader_at_end(&r));
        TEST_ASSERT(g != NULL);
        bool same = true;
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++)
            {
                int leaf = (y / 2) * 4 + x / 2;
                same &= g[y * 8 + x] == (uint8_t)(leaf * 4 + (y & 1) * 2 + (x & 1));
            }
        TEST_EXPECT(same);
    }
    {
        // u16, 6 x 3 (not a power of two): a single leaf repeats its 2 x 1 block over the whole grid.
        Writer b = writer_make(TEST_ARENA, 16);
        write_u8(&b, 0);
        write_u16(&b, 7);
        write_u16(&b, 9);
        Reader r = reader_make(b.buf, b.len);
        uint16_t* g = wrp_read_quad_tree(&r, 2, 6, 3, TEST_ARENA);
        TEST_EXPECT(reader_at_end(&r));
        TEST_ASSERT(g != NULL);
        for (int i = 0; i < 18; i++) TEST_EXPECT_UINT(g[i], (i % 6) % 2 == 0 ? 7 : 9);
    }
    {
        // u32, 16 x 16: root node, child 5 is a node of 16 values, the other children are uniform.
        Writer b = writer_make(TEST_ARENA, 256);
        write_u8(&b, 1);
        write_u16(&b, 1 << 5);
        for (uint32_t i = 0; i < 16; i++)
        {
            if (i == 5)
            {
                write_u16(&b, 0);
                for (uint32_t j = 0; j < 16; j++) write_u32(&b, 1000 + j);
            }
            else write_u32(&b, i);
        }
        Reader r = reader_make(b.buf, b.len);
        uint32_t* g = wrp_read_quad_tree(&r, 4, 16, 16, TEST_ARENA);
        TEST_EXPECT(reader_at_end(&r));
        TEST_ASSERT(g != NULL);
        TEST_EXPECT_UINT(g[0], 0);
        TEST_EXPECT_UINT(g[15 * 16 + 15], 15);
        TEST_EXPECT_UINT(g[4 * 16 + 4], 1000); // child 5 covers x, y 4..7
        TEST_EXPECT_UINT(g[7 * 16 + 6], 1000 + 3 * 4 + 2);
        TEST_EXPECT_UINT(g[4 * 16 + 8], 6);
    }
    {
        // The natural size of a u8 tree is what its depth covers: 2 levels of nodes give 32 x 32.
        Writer b = writer_make(TEST_ARENA, 256);
        write_u8(&b, 1);
        write_u16(&b, 1);
        write_u16(&b, 0);
        for (int i = 0; i < 16; i++) write_u32(&b, 0x04030201);
        for (int i = 0; i < 15; i++) write_u32(&b, 0);
        Reader r = reader_make(b.buf, b.len);
        size_t side;
        uint8_t* g = wrp_read_quad_tree_natural(&r, TEST_ARENA, &side);
        TEST_EXPECT(reader_at_end(&r));
        TEST_ASSERT(g != NULL);
        TEST_EXPECT_UINT(side, 32);
        TEST_EXPECT_UINT(g[1 * 32 + 1], 4);
        TEST_EXPECT_UINT(g[31 * 32 + 31], 0);
    }
    {
        // A node where the grid is too small for one is corrupt.
        Writer b = writer_make(TEST_ARENA, 16);
        write_u8(&b, 1);
        write_u16(&b, 1);
        write_u16(&b, 0);
        Reader r = reader_make(b.buf, b.len);
        wrp_read_quad_tree(&r, 4, 4, 4, TEST_ARENA);
        TEST_EXPECT_ERR(r.err, ARMA_ERR_INVALID_DATA);
    }
    TEST_PASS();
}

static bool round_trip(size_t elem, size_t sx, size_t sy, uint32_t seed)
{
    uint8_t* g = arena_alloc(TEST_ARENA, sx * sy * elem);
    uint32_t s = seed;
    for (size_t i = 0; i < sx * sy; i++)
    {
        // Patches of equal values, so that some regions collapse into leaves.
        size_t x = i % sx, y = i / sx;
        s = s * 1664525 + 1013904223;
        uint32_t v = (s >> 28) != 0 ? (uint32_t)((x / 8 + y / 8 * 3) % 5) : s >> 20;
        memcpy(g + i * elem, &v, elem); // little endian: the low bytes
    }
    Writer w = writer_make(TEST_ARENA, 64);
    if (wrp_write_quad_tree(&w, g, elem, sx, sy, 0) != ARMA_OK) return false;
    Reader r = reader_make(w.buf, w.len);
    uint8_t* back = wrp_read_quad_tree(&r, elem, sx, sy, TEST_ARENA);
    return back && reader_at_end(&r) && r.err == ARMA_OK && memcmp(back, g, sx * sy * elem) == 0;
}

TEST_CASE(test_write_quad_tree)
{
    const size_t sizes[][2] = {{1, 1}, {2, 2}, {6, 3}, {8, 8}, {16, 16}, {5, 9}, {100, 37}, {256, 256}};
    for (int i = 0; i < 8; i++)
    {
        TEST_EXPECTF(round_trip(1, sizes[i][0], sizes[i][1], 1), "u8 %zux%zu", sizes[i][0], sizes[i][1]);
        TEST_EXPECTF(round_trip(2, sizes[i][0], sizes[i][1], 2), "u16 %zux%zu", sizes[i][0], sizes[i][1]);
        TEST_EXPECTF(round_trip(4, sizes[i][0], sizes[i][1], 3), "u32 %zux%zu", sizes[i][0], sizes[i][1]);
    }

    // A uniform grid is one leaf; a 16 x 16 u32 grid with one varied 4 x 4 corner is the tree read by test_quad_tree.
    {
        uint16_t g[8 * 4];
        for (int i = 0; i < 32; i++) g[i] = i % 2 == 0 ? 7 : 9;
        Writer w = writer_make(TEST_ARENA, 16);
        TEST_EXPECT_ERR(wrp_write_quad_tree(&w, g, 2, 8, 4, 0), ARMA_OK);
        TEST_EXPECT(w.len == 5 && memcmp(w.buf, "\x00\x07\x00\x09\x00", 5) == 0);
    }
    {
        uint32_t g[16 * 16];
        for (uint32_t y = 0; y < 16; y++)
            for (uint32_t x = 0; x < 16; x++)
            {
                g[y * 16 + x] = (y / 4) * 4 + x / 4;
                if (x / 4 == 1 && y / 4 == 1) g[y * 16 + x] = 1000 + (y % 4) * 4 + x % 4;
            }
        Writer w = writer_make(TEST_ARENA, 256);
        TEST_EXPECT_ERR(wrp_write_quad_tree(&w, g, 4, 16, 16, 0), ARMA_OK);
        TEST_EXPECT_UINT(w.len, 1 + 2 + 15 * 4 + 2 + 16 * 4);
        TEST_EXPECT_UINT(w.buf[0], 1);
        TEST_EXPECT_UINT((uint16_t)(w.buf[1] | w.buf[2] << 8), 1 << 5);
    }
    TEST_PASS();
}

// ---- 8WVR and Binarize ----

static void put_matrix(Writer* b, const float m[4][3])
{
    for (int i = 0; i < 4; i++) write_vec3(b, m[i]);
}

static void put_str32(Writer* b, const char* s)
{
    write_u32(b, (uint32_t)strlen(s));
    write_str(b, s);
}

#define HOUSE "a3\\structures_f\\mil\\cargo\\cargo_house_v1_f.p3d"

// A 32 x 32 layer, 64 x 64 terrain, two materials, two objects and the dummy.
static Writer synthetic_wvr8(void)
{
    Writer b = writer_make(TEST_ARENA, 1 << 15);
    write_str(&b, "8WVR");
    write_u32(&b, 32);
    write_u32(&b, 32);
    write_u32(&b, 64);
    write_u32(&b, 64);
    write_f32(&b, 20);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) write_f32(&b, 10 + (float)x * 0.5f + (float)y * 0.25f);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) write_u16(&b, x < 16 ? 1 : 2);
    write_u32(&b, 3);
    write_u32(&b, 0);
    put_str32(&b, "w\\a.rvmat");
    write_u32(&b, 0);
    put_str32(&b, "w\\b.rvmat");
    write_u32(&b, 0);
    const float m1[4][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {100, 12, 200}};
    put_matrix(&b, m1);
    write_u32(&b, 1);
    put_str32(&b, HOUSE);
    const float m2[4][3] = {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}, {300, 15, 400}};
    put_matrix(&b, m2);
    write_u32(&b, 2);
    put_str32(&b, HOUSE);
    float nan[4][3];
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 3; k++) nan[i][k] = NAN;
    put_matrix(&b, (const float(*)[3])nan);
    write_u32(&b, 0x7FFFFFFF);
    put_str32(&b, "");
    return b;
}

TEST_CASE(test_wvr8)
{
    Writer data = synthetic_wvr8();
    Wrp w;
    TEST_ASSERT(wrp_load(TEST_ARENA, data.buf, data.len, &w) == ARMA_OK);
    TEST_ASSERT(w.kind == WRP_WVR8_FAMILY);
    Wrp_Wvr8* e = &w.wvr8;
    TEST_EXPECT_UINT(e->layer_x, 32);
    TEST_EXPECT_UINT(e->map_y, 64);
    TEST_EXPECT_FLOAT(e->layer_cell_size, 20);
    TEST_EXPECT_FLOAT(e->elevation[64 * 2 + 4], 10 + 2 + 0.5f);
    TEST_EXPECT_UINT(e->material_index[31], 2);
    TEST_EXPECT_UINT(e->materials[0].count, 0);
    TEST_EXPECT_STR(e->materials[2].names[0], "w\\b.rvmat");
    TEST_ASSERT(e->object_count == 3);
    TEST_EXPECT(e->objects[1].transform[3][0] == 300 && e->objects[1].transform[3][1] == 15 && e->objects[1].transform[3][2] == 400);
    TEST_EXPECT_STR(e->objects[2].model, "");

    const size_t cuts[] = {3, 20, 1000, data.len - 3};
    for (int i = 0; i < 4; i++)
    {
        Wrp c;
        TEST_EXPECTF(wrp_load(TEST_ARENA, data.buf, cuts[i], &c) != ARMA_OK, "cut at %zu parsed", cuts[i]);
    }
    TEST_PASS();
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

// Binarize turns the synthetic 8WVR into OPRW v25: the grids, materials and objects must come back the same.
TEST_CASE(test_match_binarize)
{
    char* tool;
    REQUIRE_DATA(tool, DATA_ROOT_ARMA3_TOOLS, "Binarize\\binarize_x64.exe");
    Writer data = synthetic_wvr8();
    Wrp_Wvr8 src;
    TEST_ASSERT(wrp_load_wvr8(TEST_ARENA, data.buf, data.len, &src) == ARMA_OK);

    char why[1024];
    char* out_file = run_binarize(tool, "arma_c_binarize_wrp_test", "test.wrp", data.buf, data.len, why, sizeof(why));
    TEST_ASSERTF(out_file != NULL, "%s", why);
    Wrp w;
    TEST_ASSERT(wrp_load_file(TEST_ARENA, out_file, &w) == ARMA_OK);
    TEST_ASSERT(w.kind == WRP_OPRW);
    Wrp_Oprw* o = &w.oprw;
    TEST_EXPECT_UINT(o->version, 25);
    TEST_EXPECT_UINT(o->layer_x, src.layer_x);
    TEST_EXPECT_UINT(o->layer_y, src.layer_y);
    TEST_EXPECT_UINT(o->map_x, src.map_x);
    TEST_EXPECT_UINT(o->map_y, src.map_y);
    TEST_EXPECT_FLOAT(o->layer_cell_size, src.layer_cell_size);
    bool same = true;
    for (size_t i = 0; i < src.map_x * src.map_y; i++) same &= o->elevation[i] == src.elevation[i];
    TEST_EXPECTF(same, "elevation differs");
    for (size_t i = 0; i < src.layer_x * src.layer_y; i++)
    {
        Wrp_Names* names = &src.materials[src.material_index[i]];
        String_View want = names->count > 0 ? names->names[0] : SV("");
        String_View got = o->materials[o->material_index[i]].name;
        if (!sv_eq(got, want))
        {
            TEST_EXPECTF(false, "cell %zu: material " SV_FMT ", want " SV_FMT, i, SV_ARG(got), SV_ARG(want));
            break;
        }
    }
    TEST_EXPECT_UINT(o->object_count, src.object_count - 1);
    for (size_t i = 0; i + 1 < src.object_count; i++)
    {
        Wrp_Wvr8_Object* s = &src.objects[i];
        bool found = false;
        for (size_t k = 0; k < o->object_count; k++)
        {
            Wrp_Object* obj = &o->objects[k];
            if (obj->id != s->id) continue;
            found = true;
            TEST_EXPECT(sv_eq(o->models[obj->model_index], s->model));
            TEST_EXPECT(memcmp(obj->transform, s->transform, sizeof(Wrp_Matrix)) == 0);
        }
        TEST_EXPECTF(found, "object %u missing", s->id);
    }
    TEST_EXPECT_UINT(o->max_object_id, 2);
    TEST_PASS();
}

// ---- game data ----

TEST_CASE(test_arma3_stratis)
{
    uint8_t* data;
    size_t size;
    READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\map_stratis.pbo", "a3\\map_stratis\\Stratis.wrp", data, size);
    Wrp w;
    TEST_ASSERT(wrp_load(TEST_ARENA, data, size, &w) == ARMA_OK);
    TEST_ASSERT(w.kind == WRP_OPRW);
    Wrp_Oprw* o = &w.oprw;
    TEST_EXPECT_UINT(o->version, 25);
    TEST_EXPECT_UINT(o->app_id, 107410);
    TEST_EXPECT_UINT(o->layer_x, 256);
    TEST_EXPECT_UINT(o->map_x, 2048);
    TEST_EXPECT_FLOAT(o->layer_cell_size, 32);
    TEST_EXPECT_UINT(o->sound_map_side, 2048);
    TEST_EXPECT_UINT(o->mountain_count, 1408);
    TEST_EXPECT_UINT(o->material_count, 479);
    TEST_EXPECT_UINT(o->model_count, 350);
    TEST_EXPECT_UINT(o->entity_count, 1272);
    TEST_EXPECT_STR(o->models[0], "a3\\rocks_f\\water\\w_sharpstone_03.p3d");
    TEST_EXPECT_UINT(o->max_object_id, 163952);
    TEST_EXPECT_UINT(o->object_count * 60, o->objects_size);
    TEST_EXPECT_FLOAT(wrp_elevation_at(o, 0, 0), -142.91f);
    for (size_t i = 0; i < o->layer_x * o->layer_y; i++)
    {
        if (o->material_index[i] >= o->material_count)
        {
            TEST_EXPECTF(false, "material index out of range");
            break;
        }
    }
    size_t roads = 0;
    uint8_t max_type = 0;
    bool types_ok = true;
    for (size_t c = 0; c < o->layer_x * o->layer_y; c++)
    {
        roads += o->road_net[c].count;
        // v24+ road links: n per-position bytes, then the u32 the wiki calls Flags[4] (it puts them first). In this
        // order the per-position bytes are all small values; in the wiki's they would take bytes of the u32.
        for (size_t i = 0; i < o->road_net[c].count; i++)
        {
            Wrp_Road_Link* l = &o->road_net[c].links[i];
            types_ok &= l->position_count == 0 || l->types != NULL;
            for (size_t k = 0; k < l->position_count && l->types; k++)
                if (l->types[k] > max_type) max_type = l->types[k];
        }
    }
    TEST_EXPECT(roads > 0);
    TEST_EXPECT(o->map_info_count > 0);
    TEST_EXPECT(types_ok);
    TEST_EXPECTF(max_type < 8, "road link type %u", max_type);
    TEST_PASS();
}

TEST_CASE(test_cwa)
{
    {
        char* path;
        REQUIRE_DATA(path, DATA_ROOT_CWA, "Worlds\\abel.wrp");
        Wrp w;
        TEST_ASSERT(wrp_load_file(TEST_ARENA, path, &w) == ARMA_OK);
        TEST_ASSERT(w.kind == WRP_OPRW);
        Wrp_Oprw* o = &w.oprw;
        TEST_EXPECT_UINT(o->version, 2);
        TEST_EXPECT_UINT(o->layer_x, 256);
        TEST_EXPECT(o->geography != NULL);
        TEST_EXPECT_UINT(o->mountain_count, 227);
        TEST_EXPECT_UINT(o->material_count, 190);
        TEST_EXPECT_UINT(o->model_count, 248);
        TEST_EXPECT_STR(o->models[0], "data3d\\krovi3.p3d");
        TEST_ASSERT(o->object_count == 103114);
        TEST_EXPECT_UINT(o->max_object_id, 104265);
        TEST_EXPECT_UINT(o->objects[0].id, 0x69A3);
        TEST_EXPECT_UINT(o->objects[1].model_index, 1);
        for (size_t i = 0; i < o->object_count; i++)
        {
            if (o->objects[i].model_index >= o->model_count)
            {
                TEST_EXPECTF(false, "model index out of range");
                break;
            }
        }
    }
    {
        char* path;
        REQUIRE_DATA(path, DATA_ROOT_CWA, "Worlds\\intro.wrp");
        Wrp w;
        TEST_ASSERT(wrp_load_file(TEST_ARENA, path, &w) == ARMA_OK);
        Wrp_Oprw* o = &w.oprw;
        TEST_EXPECT_UINT(o->object_count, 0);
        TEST_ASSERT(o->material_count == 138);
        TEST_EXPECT_STR(o->materials[1].name, "landtext\\s3.paa");
        TEST_EXPECT_UINT(o->materials[1].major, 1);
    }
    {
        uint8_t* data;
        size_t size;
        READ_FROM_PBO(DATA_ROOT_CWA, "AddOns\\Noe.pbo", "noe.wrp", data, size);
        Wrp w;
        TEST_ASSERT(wrp_load(TEST_ARENA, data, size, &w) == ARMA_OK);
        Wrp_Oprw* o = &w.oprw;
        TEST_EXPECT_UINT(o->version, 3);
        TEST_EXPECT_UINT(o->map_x, 256);
        TEST_EXPECT_UINT(o->mountain_count, 484);
        TEST_EXPECT_UINT(o->model_count, 345);
        TEST_EXPECT_UINT(o->object_count, 177224);
    }
    TEST_PASS();
}

TEST_CASE(test_errors)
{
    Wrp w;
    const uint8_t v9[] = {'O', 'P', 'R', 'W', 9, 0, 0, 0};
    TEST_EXPECT_ERR(wrp_load(TEST_ARENA, v9, sizeof(v9), &w), ARMA_ERR_UNSUPPORTED_VERSION);
    const uint8_t v2[] = {'O', 'P', 'R', 'W', 2, 0, 0, 0, 0xFF};
    TEST_EXPECT(wrp_load(TEST_ARENA, v2, sizeof(v2), &w) != ARMA_OK);
    TEST_EXPECT_ERR(wrp_load(TEST_ARENA, (const uint8_t*)"8WVR", 4, &w), ARMA_ERR_UNEXPECTED_EOF);
    TEST_PASS();
}

// ---- writing ----

TEST_CASE(test_write_wvr8)
{
    Writer data = synthetic_wvr8();
    Wrp_Wvr8 w;
    TEST_ASSERT(wrp_load_wvr8(TEST_ARENA, data.buf, data.len, &w) == ARMA_OK);
    uint8_t* out;
    size_t size;
    TEST_EXPECT_ERR(wrp_write_wvr8(&w, TEST_ARENA, &out, &size), ARMA_OK);
    TEST_EXPECTF(size == data.len && memcmp(out, data.buf, size) == 0, "8WVR written back differs");

    w.elevation = NULL; // C arrays carry no length: a missing grid is what can be refused
    TEST_EXPECT_ERR(wrp_write_wvr8(&w, TEST_ARENA, &out, &size), ARMA_ERR_INVALID_DATA);
    TEST_PASS();
}

static const float IDENT[4][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {10, 0, 20}};

// A small terrain built in code, with something in every section.
static Wrp_Oprw small_oprw(uint32_t version)
{
    Wrp_Oprw o;
    memset(&o, 0, sizeof(o));
    o.version = version;
    o.app_id = 107410;
    o.layer_x = o.layer_y = 8;
    o.map_x = o.map_y = 16;
    o.layer_cell_size = 40;
    size_t layer = 64, grid = 256;
    o.geography = ARENA_ARRAY(TEST_ARENA, uint32_t, layer);
    o.material_index = ARENA_ARRAY(TEST_ARENA, uint16_t, layer);
    o.object_offsets = ARENA_ARRAY(TEST_ARENA, uint32_t, layer);
    o.map_object_offsets = ARENA_ARRAY(TEST_ARENA, uint32_t, layer);
    o.persistent = ARENA_ARRAY(TEST_ARENA, uint8_t, layer);
    o.road_net = ARENA_ARRAY(TEST_ARENA, Wrp_Road_Cell, layer);
    for (size_t i = 0; i < layer; i++)
    {
        o.geography[i] = (uint32_t)(i % 3) << 4;
        o.material_index[i] = (uint16_t)(i / 32);
        o.persistent[i] = (uint8_t)(i & 1);
    }
    o.sound_map_side = 8;
    o.sound_map = ARENA_ARRAY(TEST_ARENA, uint8_t, 64);
    for (int i = 0; i < 64; i++) o.sound_map[i] = (uint8_t)(i / 16);
    o.mountain_count = 2;
    o.mountains = (float(*)[3])ARENA_ARRAY(TEST_ARENA, float, 6);
    for (int i = 0; i < 6; i++) o.mountains[i / 3][i % 3] = (float)(i + 1);
    o.random = ARENA_ARRAY(TEST_ARENA, uint8_t, layer * 2);
    for (size_t i = 0; i < layer * 2; i++) o.random[i] = (uint8_t)(i * 7);
    o.elevation = ARENA_ARRAY(TEST_ARENA, float, grid);
    o.subdivision_hints = ARENA_ARRAY(TEST_ARENA, uint8_t, grid);
    for (size_t i = 0; i < grid; i++) o.elevation[i] = (float)i * 0.5f;
    o.grass = ARENA_ARRAY(TEST_ARENA, uint8_t, grid);
    for (size_t i = 0; i < grid; i++) o.grass[i] = (uint8_t)i;
    o.primary_texture = ARENA_ARRAY(TEST_ARENA, uint8_t, grid);
    o.material_count = 2;
    o.materials = ARENA_ARRAY(TEST_ARENA, Wrp_Material, 2);
    o.materials[0] = (Wrp_Material){SV("t\\a.rvmat"), 0};
    o.materials[1] = (Wrp_Material){SV("t\\b.rvmat"), 1};
    o.model_count = 2;
    o.models = ARENA_ARRAY(TEST_ARENA, String_View, 2);
    o.models[0] = SV("m\\house.p3d");
    o.models[1] = SV("m\\road.p3d");
    o.entity_count = 1;
    o.entities = ARENA_NEW(TEST_ARENA, Wrp_Entity);
    o.entities[0].class_name = SV("Land_House");
    o.entities[0].model = SV("m\\house.p3d");
    o.entities[0].position[0] = 10;
    o.entities[0].position[2] = 20;
    o.entities[0].object_id = 1;
    o.object_count = 2;
    o.objects = ARENA_ARRAY(TEST_ARENA, Wrp_Object, 2);
    o.objects[0].id = 1;
    o.objects[0].shape_params = 3;
    memcpy(o.objects[0].transform, IDENT, sizeof(IDENT));
    o.objects[1].id = 2;
    o.objects[1].model_index = 1;
    memcpy(o.objects[1].transform, IDENT, sizeof(IDENT));
    o.max_object_id = 2;
    Wrp_Road_Link* l = ARENA_NEW(TEST_ARENA, Wrp_Road_Link);
    l->position_count = 2;
    l->positions = (float(*)[3])ARENA_ARRAY(TEST_ARENA, float, 6);
    l->positions[1][0] = 5;
    l->positions[1][2] = 5;
    l->types = ARENA_ARRAY(TEST_ARENA, uint8_t, 2);
    l->types[0] = 1;
    l->types[1] = 2;
    l->flags = 2;
    l->model = SV("m\\road.p3d");
    memcpy(l->transform, IDENT, sizeof(IDENT));
    o.road_net[9].links = l;
    o.road_net[9].count = 1;
    o.map_info_count = 4;
    o.map_infos = ARENA_ARRAY(TEST_ARENA, Wrp_Map_Info, 4);
    Wrp_Map_Info* m = o.map_infos;
    m[0].type = 0;
    m[0].layout = WRP_MAP_POINT;
    m[0].data.point.object_id = 1;
    m[0].data.point.x = 10;
    m[0].data.point.y = 20;
    m[1].type = 24;
    m[1].layout = WRP_MAP_BOX;
    m[1].data.box.object_id = 2;
    const float corners[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    memcpy(m[1].data.box.corners, corners, sizeof(corners));
    m[2].type = 35;
    m[2].layout = WRP_MAP_LINE;
    m[2].data.line.object_id = 2;
    for (int i = 0; i < 6; i++) m[2].data.line.line[i] = (float)(i + 1);
    m[2].data.line.unknown = 1;
    m[3].type = 44;
    m[3].layout = WRP_MAP_POLYGON;
    m[3].data.polygon.object_id = 1;
    m[3].data.polygon.point_count = 3;
    m[3].data.polygon.points = (float(*)[2])ARENA_ARRAY(TEST_ARENA, float, 6);
    m[3].data.polygon.points[1][0] = 3;
    m[3].data.polygon.points[2][1] = 3;
    return o;
}

// Every version's layout: written, then read back the same.
TEST_CASE(test_write_oprw_versions)
{
    for (uint32_t v = WRP_OPRW_MIN_VERSION; v <= WRP_OPRW_MAX_VERSION; v++)
    {
        Wrp_Oprw o = small_oprw(v);
        uint8_t* out;
        size_t size;
        Arma_Error err = wrp_write_oprw(&o, TEST_ARENA, &out, &size);
        if (!TEST_EXPECTF(err == ARMA_OK, "v%u: %s", v, arma_error_name(err))) continue;
        Wrp w;
        err = wrp_load(TEST_ARENA, out, size, &w);
        if (!TEST_EXPECTF(err == ARMA_OK, "v%u: reading back: %s", v, arma_error_name(err))) continue;
        Wrp_Oprw* b = &w.oprw;
        TEST_EXPECT_UINT(b->version, v);
        TEST_EXPECT_UINT(b->app_id, v >= 25 ? 107410 : 0);
        TEST_EXPECT(memcmp(b->geography, o.geography, 64 * 4) == 0);
        TEST_EXPECT(b->sound_map_side == 8 && memcmp(b->sound_map, o.sound_map, 64) == 0);
        TEST_EXPECT(memcmp(b->elevation, o.elevation, 256 * 4) == 0);
        if (v < 21) TEST_EXPECT(memcmp(b->random, o.random, 128) == 0);
        else TEST_EXPECT(b->random == NULL);
        if (v >= 18) TEST_EXPECT(memcmp(b->grass, o.grass, 256) == 0);
        else TEST_EXPECT(b->grass == NULL);
        TEST_EXPECT_UINT(b->entity_count, v >= 15 ? 1 : 0);
        TEST_ASSERT(b->object_count == 2);
        TEST_EXPECT_UINT(b->objects[0].shape_params, v >= 14 ? 3 : 0);
        TEST_EXPECT(memcmp(b->objects[1].transform, o.objects[1].transform, sizeof(Wrp_Matrix)) == 0);
        TEST_ASSERT(b->road_net[9].count == 1);
        TEST_EXPECT(b->road_net[9].links[0].positions[1][0] == 5 && b->road_net[9].links[0].positions[1][2] == 5);
        TEST_EXPECT_STR(b->road_net[9].links[0].model, v >= 16 ? "m\\road.p3d" : "");
        TEST_ASSERT(b->map_info_count == 4);
        TEST_EXPECT(b->map_infos[3].layout == WRP_MAP_POLYGON && b->map_infos[3].data.polygon.point_count == 3 &&
                    b->map_infos[3].data.polygon.points[2][0] == 0 && b->map_infos[3].data.polygon.points[2][1] == 3);

        // Written again from what was read: the same bytes (stored blocks reused).
        uint8_t* again;
        size_t again_size;
        TEST_EXPECT_ERR(wrp_write_oprw(b, TEST_ARENA, &again, &again_size), ARMA_OK);
        TEST_EXPECTF(again_size == size && memcmp(again, out, size) == 0, "v%u: written again differs", v);
    }

    // A map info whose data does not fit its type is refused.
    Wrp_Oprw o = small_oprw(25);
    o.map_infos[0].type = 24;
    uint8_t* out;
    size_t size;
    TEST_EXPECT_ERR(wrp_write_oprw(&o, TEST_ARENA, &out, &size), ARMA_ERR_INVALID_DATA);
    TEST_PASS();
}

// OFP's layouts, and a whole-file LZSS-packed terrain.
TEST_CASE(test_write_oprw_ofp)
{
    const uint32_t versions[] = {2, 3};
    for (int i = 0; i < 2; i++)
    {
        uint32_t v = versions[i];
        Wrp_Oprw o = small_oprw(25);
        o.version = v;
        uint8_t* out;
        size_t size;
        if (v == 2)
        {
            // v2 is always 256 x 256.
            TEST_EXPECT_ERR(wrp_write_oprw(&o, TEST_ARENA, &out, &size), ARMA_ERR_INVALID_DATA);
            continue;
        }
        o.sound_map_side = 8;
        o.random = ARENA_ARRAY(TEST_ARENA, uint8_t, 64 * 4);
        o.geography[5] = 0x12345; // u32 in OFP
        Arma_Error err = wrp_write_oprw(&o, TEST_ARENA, &out, &size);
        if (!TEST_EXPECT_ERR(err, ARMA_OK)) continue;
        Wrp w;
        err = wrp_load(TEST_ARENA, out, size, &w);
        if (!TEST_EXPECT_ERR(err, ARMA_OK)) continue;
        Wrp_Oprw* b = &w.oprw;
        TEST_EXPECT_UINT(b->geography[5], 0x12345);
        TEST_EXPECT(memcmp(b->elevation, o.elevation, 256 * 4) == 0);
        TEST_EXPECT_UINT(b->object_count, 2);
        TEST_EXPECT_UINT(b->max_object_id, 2);
    }
    Wrp_Oprw o = small_oprw(25);
    o.lzss_packed = true;
    uint8_t* out;
    size_t size;
    TEST_ASSERT(wrp_write_oprw(&o, TEST_ARENA, &out, &size) == ARMA_OK);
    TEST_EXPECT(memcmp(out, "OPRW", 4) != 0);
    Wrp w;
    TEST_EXPECT_ERR(wrp_load(TEST_ARENA, out, size, &w), ARMA_OK);
    TEST_EXPECT(w.oprw.lzss_packed);
    TEST_PASS();
}

// Stratis: edits come back, unchanged blocks keep their bytes.
TEST_CASE(test_write_stratis)
{
    uint8_t* data;
    size_t size;
    READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\map_stratis.pbo", "a3\\map_stratis\\Stratis.wrp", data, size);
    Wrp w;
    TEST_ASSERT(wrp_load(TEST_ARENA, data, size, &w) == ARMA_OK);
    Wrp_Oprw* o = &w.oprw;
    uint8_t* out;
    size_t out_size;
    TEST_EXPECT_ERR(wrp_write_oprw(o, TEST_ARENA, &out, &out_size), ARMA_OK);
    TEST_EXPECTF(out_size == size && memcmp(out, data, size) == 0, "Stratis written back differs");

    // Raise a corner, move an object, drop the last map info.
    o->elevation[0] += 10;
    o->objects[0].transform[3][1] += 1;
    size_t n = o->map_info_count;
    o->map_info_count = n - 1;
    TEST_ASSERT(wrp_write_oprw(o, TEST_ARENA, &out, &out_size) == ARMA_OK);
    Wrp w2;
    TEST_ASSERT(wrp_load(TEST_ARENA, out, out_size, &w2) == ARMA_OK);
    Wrp_Oprw* b = &w2.oprw;
    TEST_EXPECT_FLOAT(b->elevation[0], o->elevation[0]);
    TEST_EXPECT_FLOAT(b->elevation[1], o->elevation[1]);
    TEST_EXPECT(memcmp(b->objects[0].transform, o->objects[0].transform, sizeof(Wrp_Matrix)) == 0);
    TEST_EXPECT_UINT(b->map_info_count, n - 1);
    for (int blk = 0; blk < WRP_BLOCK_COUNT; blk++)
    {
        if (blk == WRP_BLOCK_ELEVATION) continue;
        const Wrp_Stored_Block* x = &b->stored[blk];
        const Wrp_Stored_Block* y = &o->stored[blk];
        TEST_EXPECTF(x->size == y->size && (x->size == 0 || memcmp(x->data, y->data, x->size) == 0), "block %d changed", blk);
    }
    TEST_PASS();
}

// ---- 4WVR, 1WVR ----

static Wrp_Wvr4 synthetic_wvr4(Wrp_Elevation_Encoding encoding)
{
    Wrp_Wvr4 w;
    memset(&w, 0, sizeof(w));
    w.size_x = 64;
    w.size_y = 32;
    w.encoding = encoding;
    w.elevation = ARENA_ARRAY(TEST_ARENA, float, 64 * 32);
    w.texture_index = ARENA_ARRAY(TEST_ARENA, uint16_t, 64 * 32);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 64; x++)
        {
            w.elevation[y * 64 + x] = encoding == WRP_ELEVATION_I16 ? (float)(x * 20 - y * 7) * WRP_WVR_ELEVATION_STEP
                                                                    : (float)x * 1.37f - (float)y * 0.29f;
            w.texture_index[y * 64 + x] = x < 32 ? 1 : 2;
        }
    w.texture_count = 4;
    w.textures = ARENA_ARRAY(TEST_ARENA, String_View, 4);
    w.textures[0] = SV("data\\pi.pac");
    w.textures[1] = SV("data\\pi.pac");
    w.textures[2] = SV("data\\pa.pac");
    w.textures[3] = SV("data\\more.paa");
    w.object_count = 2;
    w.objects = ARENA_ARRAY(TEST_ARENA, Wrp_Wvr4_Object, 2);
    const float t0[4][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1000, 5, 2000}};
    const float t1[4][3] = {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}, {1500, 8.5f, 300}};
    memcpy(w.objects[0].transform, t0, sizeof(t0));
    w.objects[0].id = 7;
    w.objects[0].model = SV("data3d\\kasna.p3d");
    memcpy(w.objects[1].transform, t1, sizeof(t1));
    w.objects[1].id = 8;
    w.objects[1].model = SV("data3d\\a_very_long_folder_name\\and_a_long_model_name_too_x.p3d");
    return w;
}

TEST_CASE(test_wvr4)
{
    for (int enc = 0; enc < 2; enc++)
    {
        Wrp_Elevation_Encoding encoding = (Wrp_Elevation_Encoding)enc;
        Wrp_Wvr4 src = synthetic_wvr4(encoding);
        uint8_t* data;
        size_t size;
        TEST_ASSERT(wrp_write_wvr4(&src, TEST_ARENA, &data, &size) == ARMA_OK);
        size_t n = 64 * 32;
        TEST_EXPECT_UINT(size, 12 + n * (encoding == WRP_ELEVATION_I16 ? 4 : 6) + 512 * 32 + 2 * 128);
        Wrp w;
        TEST_ASSERT(wrp_load(TEST_ARENA, data, size, &w) == ARMA_OK);
        TEST_ASSERTF(w.kind == WRP_WVR4, "not a 4WVR");
        Wrp_Wvr4* e = &w.wvr4;
        TEST_EXPECT_INT(e->encoding, encoding); // detected from the layout
        TEST_EXPECT_UINT(e->size_x, 64);
        TEST_EXPECTF(memcmp(e->elevation, src.elevation, n * 4) == 0, "elevation differs");
        TEST_EXPECT_FLOAT(wrp_wvr4_elevation_at(e, 3, 2), src.elevation[2 * 64 + 3]);
        TEST_EXPECT_UINT(e->texture_index[40], 2);
        TEST_EXPECT_UINT(e->texture_count, 512);
        TEST_EXPECT_STR(e->textures[3], "data\\more.paa");
        TEST_EXPECT_STR(e->textures[4], "");
        TEST_ASSERT(e->object_count == 2);
        TEST_EXPECT(memcmp(e->objects[1].transform, src.objects[1].transform, sizeof(Wrp_Matrix)) == 0);
        TEST_EXPECT_UINT(e->objects[1].id, 8);
        TEST_EXPECT(sv_eq(e->objects[1].model, src.objects[1].model));
        uint8_t* again;
        size_t again_size;
        TEST_EXPECT_ERR(wrp_write(&w, TEST_ARENA, &again, &again_size), ARMA_OK);
        TEST_EXPECTF(again_size == size && memcmp(again, data, size) == 0, "save differs");
        const size_t cuts[] = {3, 11, 100, size - 1, size - 127};
        for (int i = 0; i < 5; i++)
        {
            Wrp c;
            TEST_EXPECTF(wrp_load(TEST_ARENA, data, cuts[i], &c) != ARMA_OK, "%d cut at %zu parsed", enc, cuts[i]);
        }
    }
    // Names that do not fit their records, heights out of range.
    uint8_t* out;
    size_t size;
    Wrp_Wvr4 bad = synthetic_wvr4(WRP_ELEVATION_I16);
    char long_model[128];
    snprintf(long_model, sizeof(long_model), "data3d\\%065d.p3d", 0);
    bad.objects[0].model = string_view_s(long_model);
    TEST_EXPECTF(wrp_write_wvr4(&bad, TEST_ARENA, &out, &size) != ARMA_OK, "76-character model written");
    bad = synthetic_wvr4(WRP_ELEVATION_I16);
    bad.textures[1] = SV("landtext\\a_name_of_32_chars_.paa");
    TEST_EXPECTF(wrp_write_wvr4(&bad, TEST_ARENA, &out, &size) != ARMA_OK, "32-character texture written");
    bad = synthetic_wvr4(WRP_ELEVATION_I16);
    bad.elevation[0] = 2000; // above 32767 * 0.05
    TEST_EXPECTF(wrp_write_wvr4(&bad, TEST_ARENA, &out, &size) != ARMA_OK, "2000 m written as 16 bits");
    TEST_PASS();
}

// Every 16-bit elevation reads and writes back to the same bits (a 256 x 256 grid holds each value once).
TEST_CASE(test_wvr4_every_elevation)
{
    size_t n = 256 * 256;
    size_t size = 12 + n * 4 + 512 * 32;
    uint8_t* data = arena_alloc(TEST_ARENA, size);
    memcpy(data, "4WVR", 4);
    data[5] = 1; // 256
    data[9] = 1;
    for (size_t i = 0; i < n; i++)
    {
        uint16_t v = (uint16_t)(int16_t)((int)i - 32768);
        data[12 + 2 * i] = (uint8_t)v;
        data[12 + 2 * i + 1] = (uint8_t)(v >> 8);
        data[12 + 2 * n + 2 * i] = 1;
    }
    memcpy(data + 12 + 4 * n + 32, "data\\pi.pac", 11);
    Wrp_Wvr4 w;
    TEST_ASSERT(wrp_load_wvr4(TEST_ARENA, data, size, &w) == ARMA_OK);
    TEST_EXPECT_INT(w.encoding, WRP_ELEVATION_I16);
    TEST_EXPECT_FLOAT(w.elevation[0], -32768 * WRP_WVR_ELEVATION_STEP);
    TEST_EXPECT_FLOAT(w.elevation[32768 + 20], 1);
    uint8_t* out;
    size_t out_size;
    TEST_EXPECT_ERR(wrp_write_wvr4(&w, TEST_ARENA, &out, &out_size), ARMA_OK);
    TEST_EXPECTF(out_size == size && memcmp(out, data, size) == 0, "16-bit elevations changed");
    TEST_PASS();
}

/*
The CWA islands (OPRW v2, and v3 in Noe.pbo) as 4WVR: textures, objects and elevations (to the 5 cm step in
16 bits, exactly in f32) come back from the written file.
*/
TEST_CASE(test_wvr4_from_cwa)
{
    char* path;
    REQUIRE_DATA(path, DATA_ROOT_CWA, "Worlds\\abel.wrp");
    Wrp_Oprw islands[2];
    int count = 0;
    Wrp w;
    TEST_ASSERT(wrp_load_file(TEST_ARENA, path, &w) == ARMA_OK);
    islands[count++] = w.oprw;
    uint8_t* noe;
    size_t noe_size;
    if (test_read_from_pbo(DATA_ROOT_CWA, "AddOns\\Noe.pbo", "noe.wrp", &noe, &noe_size))
    {
        Wrp nw;
        Arma_Error e = wrp_load(TEST_ARENA, noe, noe_size, &nw);
        TEST_EXPECT_ERR(e, ARMA_OK);
        if (e == ARMA_OK) islands[count++] = nw.oprw;
    }
    for (int i = 0; i < count; i++)
    {
        Wrp_Oprw* o = &islands[i];
        for (int enc = 0; enc < 2; enc++)
        {
            Wrp_Elevation_Encoding encoding = (Wrp_Elevation_Encoding)enc;
            Wrp_Wvr4 e;
            Arma_Error err = wrp_wvr4_from_oprw(o, encoding, TEST_ARENA, &e);
            if (!TEST_EXPECTF(err == ARMA_OK, "v%u: %s", o->version, arma_error_name(err))) continue;
            uint8_t* data;
            size_t size;
            if (!TEST_EXPECT_ERR(wrp_write_wvr4(&e, TEST_ARENA, &data, &size), ARMA_OK)) continue;
            Wrp_Wvr4 back;
            if (!TEST_EXPECT_ERR(wrp_load_wvr4(TEST_ARENA, data, size, &back), ARMA_OK)) continue;
            TEST_EXPECT_INT(back.encoding, encoding);
            TEST_EXPECT_UINT(back.size_x, o->map_x);
            float worst = 0;
            for (size_t k = 0; k < o->map_x * o->map_y; k++)
            {
                float d = fabsf(back.elevation[k] - o->elevation[k]);
                if (d > worst) worst = d;
            }
            float limit = encoding == WRP_ELEVATION_I16 ? WRP_WVR_ELEVATION_STEP / 2 + 0.001f : 0;
            TEST_EXPECTF(worst <= limit, "v%u %d: elevation off by %g", o->version, enc, worst);
            TEST_EXPECTF(memcmp(back.texture_index, o->material_index, o->map_x * o->map_y * 2) == 0, "texture index differs");
            for (size_t k = 0; k < o->material_count; k++)
            {
                if (!sv_eq(back.textures[k], o->materials[k].name))
                {
                    TEST_EXPECTF(false, "texture %zu: " SV_FMT ", want " SV_FMT, k, SV_ARG(back.textures[k]),
                                 SV_ARG(o->materials[k].name));
                    break;
                }
            }
            TEST_ASSERT(back.object_count == o->object_count);
            for (size_t k = 0; k < o->object_count; k++)
            {
                Wrp_Wvr4_Object* b = &back.objects[k];
                Wrp_Object* obj = &o->objects[k];
                if (b->id != obj->id || memcmp(b->transform, obj->transform, sizeof(Wrp_Matrix)) != 0 ||
                    !sv_eq(b->model, o->models[obj->model_index]))
                {
                    TEST_EXPECTF(false, "object %zu differs", k);
                    break;
                }
            }
        }
    }
    TEST_PASS();
}

static Wrp_Wvr1 synthetic_wvr1(void)
{
    Wrp_Wvr1 w;
    memset(&w, 0, sizeof(w));
    w.size_x = w.size_y = 16;
    w.elevation = ARENA_ARRAY(TEST_ARENA, float, 256);
    w.texture_index = ARENA_ARRAY(TEST_ARENA, uint16_t, 256);
    for (int i = 0; i < 256; i++)
    {
        w.elevation[i] = (float)(i * 3 - 100) * WRP_WVR_ELEVATION_STEP;
        w.texture_index[i] = (uint16_t)(i % 3);
    }
    w.texture_count = 4;
    w.textures = ARENA_ARRAY(TEST_ARENA, String_View, 4);
    w.textures[0] = SV("LandText\\mo.pac");
    w.textures[1] = SV("");
    w.textures[2] = SV("LandText\\pi.pac");
    w.textures[3] = SV("LandText\\mo.pac");
    w.object_count = 2;
    w.objects = ARENA_ARRAY(TEST_ARENA, Wrp_Wvr1_Object, 2);
    w.objects[0] = (Wrp_Wvr1_Object){{12.5f, 0, 40.25f}, 90, SV("Data3d\\Smrk.p3d")};
    w.objects[1] = (Wrp_Wvr1_Object){{1, 0.1f, 2}, -45, SV("Data3d\\a_rather_long_name_for_cwc\\dum.p3d")};
    w.net_count = 2;
    w.nets = ARENA_ARRAY(TEST_ARENA, Wrp_Wvr1_Net, 2);
    Wrp_Wvr1_Net* n0 = &w.nets[0];
    n0->name = SV("LandText\\Silnice.pac");
    const uint32_t u0[5] = {0x00cd9100, 0x00bfd400, 0x47, 0, 0x0069fbb0};
    memcpy(n0->unknown, u0, sizeof(u0));
    n0->type = 1;
    n0->point[0] = 0.152f;
    n0->point[1] = 0.15f;
    n0->point[2] = 0.1f;
    n0->scale = 3.5f;
    n0->subnet_count = 2;
    n0->subnets = ARENA_ARRAY(TEST_ARENA, Wrp_Wvr1_Subnet, 2);
    n0->subnets[0] = (Wrp_Wvr1_Subnet){10, 20, {0.15f, 0.15f, 0.1f}, 5, {0x0046931A, 0x00980778}};
    n0->subnets[1] = (Wrp_Wvr1_Subnet){11, 20.5f, {0.15f, 0.15f, 0.1f}, 10, {0x0046931A, 0x733760}};
    Wrp_Wvr1_Net* n1 = &w.nets[1];
    n1->name = SV("LandText\\Cesta.pac");
    const uint32_t u1[5] = {0x00d4c600, 0x00bfd400, 0x47, 0, 0x0069fbb0};
    memcpy(n1->unknown, u1, sizeof(u1));
    n1->type = 2;
    n1->scale = 4.5f;
    return w;
}

TEST_CASE(test_wvr1)
{
    Wrp_Wvr1 src = synthetic_wvr1();
    uint8_t* data;
    size_t size;
    TEST_ASSERT(wrp_write_wvr1(&src, TEST_ARENA, &data, &size) == ARMA_OK); // adds the EndOfNets
    size_t subnet_bytes = 2 * 32 + 8 + 8;
    TEST_EXPECT_UINT(size, 12 + 256 * 4 + 256 * 32 + 2 * 64 + 3 * 64 + subnet_bytes);
    Wrp w;
    TEST_ASSERT(wrp_load(TEST_ARENA, data, size, &w) == ARMA_OK);
    TEST_ASSERTF(w.kind == WRP_WVR1, "not a 1WVR");
    Wrp_Wvr1* e = &w.wvr1;
    TEST_EXPECT_FLOAT(e->elevation[5], src.elevation[5]);
    TEST_EXPECT_STR(e->textures[2], "LandText\\pi.pac");
    TEST_EXPECT_STR(e->textures[3], "LandText\\mo.pac"); // repeated names are kept
    TEST_ASSERT(e->object_count == 2);
    TEST_EXPECT(memcmp(e->objects[1].position, src.objects[1].position, 12) == 0 &&
                e->objects[1].heading == src.objects[1].heading && sv_eq(e->objects[1].model, src.objects[1].model));
    TEST_ASSERT(e->net_count == 3);
    TEST_EXPECT_STR(e->nets[0].name, "LandText\\Silnice.pac");
    TEST_EXPECT(memcmp(e->nets[0].unknown, src.nets[0].unknown, sizeof(src.nets[0].unknown)) == 0);
    TEST_ASSERT(e->nets[0].subnet_count == 2);
    TEST_EXPECT(memcmp(&e->nets[0].subnets[1], &src.nets[0].subnets[1], sizeof(Wrp_Wvr1_Subnet)) == 0);
    TEST_EXPECT_UINT(e->nets[1].subnet_count, 0);
    TEST_EXPECT_STR(e->nets[2].name, WRP_WVR1_END_OF_NETS);
    uint8_t* again;
    size_t again_size;
    TEST_EXPECT_ERR(wrp_write(&w, TEST_ARENA, &again, &again_size), ARMA_OK);
    TEST_EXPECTF(again_size == size && memcmp(again, data, size) == 0, "save differs");

    const size_t cuts[] = {3, 100, size - 64, size - 1};
    for (int i = 0; i < 4; i++)
    {
        Wrp c;
        TEST_EXPECTF(wrp_load(TEST_ARENA, data, cuts[i], &c) != ARMA_OK, "cut at %zu parsed", cuts[i]);
    }
    // Bytes after EndOfNets.
    uint8_t* extra = arena_alloc(TEST_ARENA, size + 4);
    memcpy(extra, data, size);
    Wrp x;
    TEST_EXPECTF(wrp_load(TEST_ARENA, extra, size + 4, &x) != ARMA_OK, "data after EndOfNets accepted");
    // An object whose name is not a model would read as a net.
    uint8_t* out;
    size_t out_size;
    Wrp_Wvr1 bad = synthetic_wvr1();
    bad.objects[0].model = SV("Data3d\\Smrk");
    TEST_EXPECTF(wrp_write_wvr1(&bad, TEST_ARENA, &out, &out_size) != ARMA_OK, "object without .p3d written");
    // EndOfNets before the end.
    bad = synthetic_wvr1();
    bad.nets[0].name = SV(WRP_WVR1_END_OF_NETS);
    TEST_EXPECTF(wrp_write_wvr1(&bad, TEST_ARENA, &out, &out_size) != ARMA_OK, "EndOfNets in the middle written");
    TEST_PASS();
}

// 9VBW (several material layers) and 0WZD (another signature) read and write like 8WVR.
TEST_CASE(test_wvr8_variants)
{
    Writer src = synthetic_wvr8();
    Wrp_Wvr8 base;
    TEST_ASSERT(wrp_load_wvr8(TEST_ARENA, src.buf, src.len, &base) == ARMA_OK);
    TEST_EXPECT_INT(base.kind, WRP_WVR8);

    Wrp_Wvr8 vbs = base;
    vbs.kind = WRP_VBW9;
    // Two extra layers: {none, "w\c.rvmat\0"} and {none, "w\d.rvmat", "w\e.rvmat"}.
    static String_View c_name, d_name, e_name;
    c_name = string_view("w\\c.rvmat\0", 10);
    d_name = SV("w\\d.rvmat");
    e_name = SV("w\\e.rvmat");
    Wrp_Names* l0 = ARENA_ARRAY(TEST_ARENA, Wrp_Names, 2);
    l0[1] = (Wrp_Names){&c_name, 1};
    Wrp_Names* l1 = ARENA_ARRAY(TEST_ARENA, Wrp_Names, 3);
    l1[1] = (Wrp_Names){&d_name, 1};
    l1[2] = (Wrp_Names){&e_name, 1};
    Wrp_Material_Layer* layers = ARENA_ARRAY(TEST_ARENA, Wrp_Material_Layer, 2);
    layers[0] = (Wrp_Material_Layer){l0, 2};
    layers[1] = (Wrp_Material_Layer){l1, 3};
    vbs.extra_layers = layers;
    vbs.extra_layer_count = 2;
    uint8_t* data;
    size_t size;
    TEST_ASSERT(wrp_write_wvr8(&vbs, TEST_ARENA, &data, &size) == ARMA_OK);
    TEST_EXPECT(memcmp(data, "9VBW", 4) == 0);
    Wrp w;
    TEST_ASSERT(wrp_load(TEST_ARENA, data, size, &w) == ARMA_OK);
    Wrp_Wvr8* e = &w.wvr8;
    TEST_EXPECT_INT(e->kind, WRP_VBW9);
    TEST_EXPECT_UINT(e->material_count, 3);
    TEST_ASSERT(e->extra_layer_count == 2);
    TEST_EXPECT(sv_eq(e->extra_layers[0].materials[1].names[0], c_name)); // the 0 byte is kept
    TEST_EXPECT_STR(e->extra_layers[1].materials[2].names[0], "w\\e.rvmat");
    TEST_EXPECT_UINT(e->object_count, base.object_count);
    uint8_t* again;
    size_t again_size;
    TEST_EXPECT_ERR(wrp_write(&w, TEST_ARENA, &again, &again_size), ARMA_OK);
    TEST_EXPECTF(again_size == size && memcmp(again, data, size) == 0, "9VBW save differs");
    Wrp c;
    TEST_EXPECTF(wrp_load(TEST_ARENA, data, size - 1, &c) != ARMA_OK, "cut 9VBW parsed");

    // One layer: the empty layer still ends the list.
    vbs.extra_layers = NULL;
    vbs.extra_layer_count = 0;
    uint8_t *one, *plain;
    size_t one_size, plain_size;
    TEST_ASSERT(wrp_write_wvr8(&vbs, TEST_ARENA, &one, &one_size) == ARMA_OK);
    TEST_ASSERT(wrp_write_wvr8(&base, TEST_ARENA, &plain, &plain_size) == ARMA_OK);
    TEST_EXPECT_UINT(one_size, plain_size + 4);

    Wrp_Wvr8 dayz = base;
    dayz.kind = WRP_WZD0;
    TEST_ASSERT(wrp_write_wvr8(&dayz, TEST_ARENA, &data, &size) == ARMA_OK);
    TEST_EXPECT(memcmp(data, "0WZD", 4) == 0);
    TEST_EXPECTF(size == plain_size && memcmp(data + 4, plain + 4, size - 4) == 0, "0WZD differs from 8WVR past the signature");
    TEST_EXPECT_ERR(wrp_load(TEST_ARENA, data, size, &w), ARMA_OK);
    TEST_EXPECT_INT(w.wvr8.kind, WRP_WZD0);

    // Only 9VBW has extra layers.
    static String_View x_name;
    x_name = SV("w\\x.rvmat");
    Wrp_Names* lx = ARENA_NEW(TEST_ARENA, Wrp_Names);
    *lx = (Wrp_Names){&x_name, 1};
    Wrp_Material_Layer* xl = ARENA_NEW(TEST_ARENA, Wrp_Material_Layer);
    *xl = (Wrp_Material_Layer){lx, 1};
    base.extra_layers = xl;
    base.extra_layer_count = 1;
    TEST_EXPECTF(wrp_write_wvr8(&base, TEST_ARENA, &data, &size) != ARMA_OK, "8WVR with extra layers written");
    TEST_PASS();
}

/*
Real 8WVR terrains from BI's Arma 2 sample data: Desert_E (small) and Chernarus (the only one without the trailing
dummy object: 12 zero bytes instead) read and save byte for byte.
*/
TEST_CASE(test_wvr8_arma2_samples)
{
    static const struct
    {
        const char* rel;
        size_t layer, grid;
        size_t trailer;
        const char* last_model;
    } CASES[] = {
        {"A2SM_Data_ADPL-SA_APL-SA\\Maps\\CA\\Desert_E\\Desert_E.wrp", 64, 512, 0, ""},
        {"A2SM_Data_ADPL-SA_APL-SA\\Maps\\CA\\Chernarus\\chernarus.wrp", 512, 2048, 12, "ca\\roads2\\asf3_6konec.p3d"},
    };
    for (int i = 0; i < 2; i++)
    {
        char* path;
        REQUIRE_DATA(path, DATA_ROOT_ARMA12_SAMPLES, CASES[i].rel);
        Arena arena = {0};
        uint8_t* data;
        size_t size;
        Arma_Error err = arma_read_file(&arena, path, &data, &size);
        if (TEST_EXPECT_ERR(err, ARMA_OK))
        {
            Wrp_Wvr8 w;
            err = wrp_load_wvr8(&arena, data, size, &w);
            if (TEST_EXPECTF(err == ARMA_OK, "%s: %s", CASES[i].rel, arma_error_name(err)))
            {
                TEST_EXPECT_INT(w.kind, WRP_WVR8);
                TEST_EXPECT_UINT(w.layer_x, CASES[i].layer);
                TEST_EXPECT_UINT(w.map_x, CASES[i].grid);
                TEST_EXPECT_UINT(w.trailer_size, CASES[i].trailer);
                TEST_EXPECT_STR(w.objects[w.object_count - 1].model, CASES[i].last_model);
                uint8_t* out;
                size_t out_size;
                TEST_EXPECT_ERR(wrp_write_wvr8(&w, &arena, &out, &out_size), ARMA_OK);
                TEST_EXPECTF(out_size == size && memcmp(out, data, size) == 0, "%s: save differs", CASES[i].rel);
            }
        }
        arena_free(&arena);
    }
    TEST_PASS();
}

TEST_SUITE(test_quad_tree, test_write_quad_tree, test_wvr8, test_match_binarize, test_arma3_stratis, test_cwa, test_errors,
           test_write_wvr8, test_write_oprw_versions, test_write_oprw_ofp, test_write_stratis, test_wvr4,
           test_wvr4_every_elevation, test_wvr4_from_cwa, test_wvr1, test_wvr8_variants, test_wvr8_arma2_samples)
