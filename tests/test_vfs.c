#include "arma_test.h"

#include <string.h>

static int bytes_eq(const uint8_t* a, size_t a_len, const uint8_t* b, size_t b_len)
{
    return a_len == b_len && (a_len == 0 || memcmp(a, b, a_len) == 0);
}

static String_View file_sv(const uint8_t* data, size_t size)
{
    return string_view((char*)(data ? data : (const uint8_t*)""), size);
}

static uint8_t g_big[5000];

static void write_text(const char* base, const char* rel, const char* text)
{
    fs_write_file(fs_join(TEST_ARENA, base, rel), text, strlen(text));
}

/*
The test tree, in a temp folder:
    a.pbo        prefix x\test        config.cpp, data\big.txt (compressed), data\empty.txt, data\small.bin
    b.pbo        prefix x\test\data   small.bin ("BBB"; wins over a.pbo's by its longer prefix)
    loose\       mounted as p         sub\l.txt
    over\        mounted as x\test    config.cpp (loses to a.pbo, mounted first), extra.txt
*/
static char* make_tree(Vfs* v)
{
    char* base = fs_join(TEST_ARENA, fs_temp_dir(TEST_ARENA), "arma_c_vfs_test");
    fs_remove_all(base);
    fs_make_dir_all(fs_join(TEST_ARENA, base, "pbos"));
    fs_make_dir_all(fs_join(TEST_ARENA, base, "loose\\sub"));
    fs_make_dir_all(fs_join(TEST_ARENA, base, "over"));
    write_text(base, "loose\\sub\\l.txt", "loose");
    write_text(base, "over\\config.cpp", "loses");
    write_text(base, "over\\extra.txt", "extra");

    for (int i = 0; i < 5000; i++) g_big[i] = (uint8_t)('a' + (i / 3) % 7);
    static const uint8_t small_a[] = {1, 2, 3};
    const char* cfg = "class CfgPatches {};\n";
    Pbo_Pack_File files[] = {
        {.name = SV("config.cpp"), .data = (const uint8_t*)cfg, .size = strlen(cfg), .timestamp = 1700000000},
        {.name = SV("data\\big.txt"), .data = g_big, .size = sizeof(g_big), .compress = true},
        {.name = SV("data\\empty.txt")},
        {.name = SV("data\\small.bin"), .data = small_a, .size = 3},
    };
    Pbo_Pack_File only = {.name = SV("small.bin"), .data = (const uint8_t*)"BBB", .size = 3};
    Pbo_Property outer[] = {{SV("prefix"), SV("x\\test")}};
    Pbo_Property inner[] = {{SV("prefix"), SV("x\\test\\data")}};
    Pbo_Pack_Options o1 = {outer, 1, true}, o2 = {inner, 1, true};
    uint8_t *d1, *d2;
    size_t s1, s2;
    pbo_pack(files, 4, &o1, TEST_ARENA, &d1, &s1);
    pbo_pack(&only, 1, &o2, TEST_ARENA, &d2, &s2);
    fs_write_file(fs_join(TEST_ARENA, base, "pbos\\a.pbo"), d1, s1);
    fs_write_file(fs_join(TEST_ARENA, base, "pbos\\b.pbo"), d2, s2);

    memset(v, 0, sizeof(*v));
    v->arena = TEST_ARENA;
    vfs_mount_pbo(v, fs_join(TEST_ARENA, base, "pbos\\a.pbo"), NULL);
    vfs_mount_pbo(v, fs_join(TEST_ARENA, base, "pbos\\b.pbo"), NULL);
    vfs_mount_loose(v, fs_join(TEST_ARENA, base, "loose"), "\\p\\");
    vfs_mount_loose(v, fs_join(TEST_ARENA, base, "over"), "X\\Test");
    return base;
}

TEST_CASE(test_read)
{
    Vfs v;
    char* base = make_tree(&v);
    uint8_t* got;
    size_t n;
    TEST_EXPECT_ERR(vfs_read(&v, SV("\\X\\Test\\config.cpp"), TEST_ARENA, &got, &n), ARMA_OK);
    TEST_EXPECT_STR(file_sv(got, n), "class CfgPatches {};\n");
    TEST_EXPECT_ERR(vfs_read(&v, SV("x/test/data/small.bin"), TEST_ARENA, &got, &n), ARMA_OK);
    TEST_EXPECT_STR(file_sv(got, n), "BBB");
    TEST_EXPECT_ERR(vfs_read(&v, SV("x\\test\\data\\big.txt"), TEST_ARENA, &got, &n), ARMA_OK);
    TEST_EXPECT(bytes_eq(got, n, g_big, sizeof(g_big)));
    TEST_EXPECT_ERR(vfs_read(&v, SV("p\\sub\\l.txt"), TEST_ARENA, &got, &n), ARMA_OK);
    TEST_EXPECT_STR(file_sv(got, n), "loose");
    TEST_EXPECT_ERR(vfs_read(&v, SV("x\\test\\extra.txt"), TEST_ARENA, &got, &n), ARMA_OK);
    TEST_EXPECT_STR(file_sv(got, n), "extra");
    TEST_EXPECT_ERR(vfs_read(&v, SV("x\\test\\data\\empty.txt"), TEST_ARENA, &got, &n), ARMA_OK);
    TEST_EXPECT_UINT(n, 0);
    TEST_EXPECT_ERR(vfs_read(&v, SV("x\\test\\nothing"), TEST_ARENA, &got, &n), ARMA_ERR_NOT_FOUND);
    TEST_EXPECT_ERR(vfs_read(&v, SV("x\\test"), TEST_ARENA, &got, &n), ARMA_ERR_NOT_FOUND);

    TEST_EXPECT(vfs_exists(&v, SV("p\\sub\\L.TXT")));
    TEST_EXPECT(!vfs_exists(&v, SV("x\\test\\nothing")));
    TEST_EXPECT(!vfs_exists(&v, SV("p\\sub"))); // a folder
    Pbo* a;
    Pbo_Entry* e;
    TEST_EXPECT(vfs_find(&v, SV("x\\test\\data\\small.bin"), &a, &e) && e->data_size == 3 && a == v.archives[1]);
    TEST_EXPECT(!vfs_find(&v, SV("p\\sub\\l.txt"), &a, &e));
    vfs_destroy(&v);
    fs_remove_all(base);
    TEST_PASS();
}

TEST_CASE(test_entry)
{
    Vfs v;
    char* base = make_tree(&v);
    const Vfs_Entry* e = vfs_entry(&v, SV(""));
    TEST_EXPECT(e && e->is_dir && !e->parent); // the root
    e = vfs_entry(&v, SV("\\"));
    TEST_EXPECT(e && e->is_dir && e->path.length == 0);
    TEST_EXPECT(vfs_entry(&v, SV("x"))->is_dir);
    TEST_EXPECT(vfs_entry(&v, SV("X/Test/Data/"))->is_dir);
    TEST_EXPECT(!vfs_entry(&v, SV("x\\test\\config.cpp"))->is_dir);
    TEST_EXPECT(!vfs_entry(&v, SV("x\\nothing")));
    // The same path gives the same entry.
    TEST_EXPECT(vfs_entry(&v, SV("x\\test")) == vfs_entry(&v, SV("X/TEST/")));

    e = vfs_entry(&v, SV("\\X\\TEST\\DATA\\BIG.TXT"));
    TEST_ASSERT(e);
    TEST_EXPECT(!e->is_dir);
    TEST_EXPECT_STR(e->path, "x\\test\\data\\big.txt");
    TEST_EXPECT_STR(e->name, "big.txt");
    TEST_EXPECT_UINT(e->size, 5000);
    TEST_EXPECT(e->archive == v.archives[0] && e->entry && !e->disk_path);
    TEST_EXPECT_STR(vfs_entry_ext(e), ".txt");
    TEST_EXPECT(sv_eq_fold(vfs_entry_ext(e), SV(".TXT")));
    TEST_EXPECT_STR(vfs_entry_ext(vfs_entry(&v, SV("x\\test\\data"))), ""); // a folder
    TEST_EXPECT_STR(vfs_entry_ext(NULL), "");

    e = vfs_entry(&v, SV("x\\test\\config.cpp"));
    TEST_ASSERT(e);
    TEST_EXPECT(e->archive == v.archives[0]); // a.pbo was mounted before over\ (same prefix)
    TEST_EXPECT_UINT(e->timestamp, 1700000000);

    e = vfs_entry(&v, SV("x\\test\\extra.txt"));
    TEST_ASSERT(e);
    TEST_EXPECT(!e->archive && e->disk_path && e->size == 5);
    e = vfs_entry(&v, SV("p\\sub"));
    TEST_ASSERT(e);
    TEST_EXPECT(e->is_dir && e->disk_path);
    vfs_destroy(&v);
    fs_remove_all(base);
    TEST_PASS();
}

static String_View list(Vfs* v, const char* path)
{
    const Vfs_Entry* d = vfs_entry(v, string_view_s((char*)path));
    if (!d || !d->is_dir) return SV("(none)");
    char* out = arena_strdup(TEST_ARENA, "");
    for (size_t i = 0; i < vfs_sub_entry_count(d); i++)
    {
        const Vfs_Entry* e = vfs_sub_entry(d, i);
        out = arena_printf(TEST_ARENA, "%s%s" SV_FMT "%s", out, out[0] ? " " : "", SV_ARG(e->name), e->is_dir ? "/" : "");
    }
    return string_view_s(out);
}

TEST_CASE(test_dir)
{
    Vfs v;
    char* base = make_tree(&v);
    TEST_EXPECT_STR(list(&v, ""), "p/ x/");
    TEST_EXPECT_STR(list(&v, "x"), "test/");
    TEST_EXPECT_STR(list(&v, "\\X\\test"), "config.cpp data/ extra.txt");
    TEST_EXPECT_STR(list(&v, "x/test/data"), "big.txt empty.txt small.bin");
    TEST_EXPECT_STR(list(&v, "p\\sub"), "l.txt");
    TEST_EXPECT_STR(list(&v, "x\\test\\config.cpp"), "(none)");
    TEST_EXPECT_STR(list(&v, "nothing"), "(none)");

    const Vfs_Entry* d = vfs_entry(&v, SV("x\\test\\data"));
    TEST_ASSERT(d);
    TEST_EXPECT_UINT(vfs_sub_entry_count(d), 3);
    const Vfs_Entry* e = vfs_sub_entry(d, 2);
    TEST_ASSERT(e);
    TEST_EXPECT_STR(e->path, "x\\test\\data\\small.bin");
    TEST_EXPECT(e->archive == v.archives[1] && e->size == 3);
    TEST_EXPECT(e == vfs_entry(&v, SV("x\\test\\data\\small.bin"))); // the same entry either way
    TEST_EXPECT_STR(vfs_sub_entry(d, 0)->name, "big.txt"); // in any order, as often as wanted
    TEST_EXPECT(!vfs_sub_entry(d, 3));

    // A folder's entry is the folder: list it the same way.
    e = vfs_sub_entry(vfs_entry(&v, SV("x\\test")), 1);
    TEST_EXPECT_STR(e->name, "data");
    TEST_EXPECT(e->is_dir && e == d);

    // Each entry knows its folder; the root has none.
    TEST_EXPECT(vfs_sub_entry(d, 0)->parent == d);
    TEST_EXPECT(d->parent == vfs_entry(&v, SV("x\\test")));
    TEST_EXPECT(d->parent->parent->parent == vfs_entry(&v, SV("")));
    TEST_EXPECT(!d->parent->parent->parent->parent);

    // A file, or NULL, lists as empty.
    TEST_EXPECT_UINT(vfs_sub_entry_count(vfs_entry(&v, SV("x\\test\\config.cpp"))), 0);
    TEST_EXPECT(!vfs_sub_entry(vfs_entry(&v, SV("x\\test\\config.cpp")), 0));
    TEST_EXPECT_UINT(vfs_sub_entry_count(NULL), 0);
    TEST_EXPECT(!vfs_sub_entry(NULL, 0));
    vfs_destroy(&v);
    fs_remove_all(base);
    TEST_PASS();
}

// Depth first through the entries' folders, leaving out what is below `skip`.
static void walk_into(const Vfs_Entry* d, const char* skip, char** out)
{
    for (size_t i = 0; i < vfs_sub_entry_count(d); i++)
    {
        const Vfs_Entry* e = vfs_sub_entry(d, i);
        *out = arena_printf(TEST_ARENA, "%s%s" SV_FMT "%s", *out, (*out)[0] ? " " : "", SV_ARG(e->path), e->is_dir ? "/" : "");
        if (e->is_dir && !(skip && sv_eq_c(e->path, skip))) walk_into(e, skip, out);
    }
}

static String_View walk(Vfs* v, const char* root, const char* skip)
{
    const Vfs_Entry* d = vfs_entry(v, string_view_s((char*)root));
    if (!d || !d->is_dir) return SV("(none)");
    char* out = arena_strdup(TEST_ARENA, "");
    walk_into(d, skip, &out);
    return string_view_s(out);
}

TEST_CASE(test_walk)
{
    Vfs v;
    char* base = make_tree(&v);
    TEST_EXPECT_STR(walk(&v, "", NULL), "p/ p\\sub/ p\\sub\\l.txt x/ x\\test/ x\\test\\config.cpp x\\test\\data/ "
                                         "x\\test\\data\\big.txt x\\test\\data\\empty.txt x\\test\\data\\small.bin "
                                         "x\\test\\extra.txt");
    TEST_EXPECT_STR(walk(&v, "x\\test", "x\\test\\data"), "x\\test\\config.cpp x\\test\\data/ x\\test\\extra.txt");
    TEST_EXPECT_STR(walk(&v, "", "p"), "p/ x/ x\\test/ x\\test\\config.cpp x\\test\\data/ x\\test\\data\\big.txt "
                                       "x\\test\\data\\empty.txt x\\test\\data\\small.bin x\\test\\extra.txt");
    TEST_EXPECT_STR(walk(&v, "p\\sub\\l.txt", NULL), "(none)");
    TEST_EXPECT_UINT(v.index_files, 6);
    TEST_EXPECT_UINT(v.index_dirs, 5);
    vfs_destroy(&v);
    fs_remove_all(base);
    TEST_PASS();
}

TEST_CASE(test_snapshot)
{
    Vfs v;
    char* base = make_tree(&v);
    TEST_EXPECT_STR(list(&v, "p\\sub"), "l.txt");

    // Reading sees a new loose file at once; listing keeps the snapshot taken when the index was built.
    write_text(base, "loose\\sub\\new.txt", "new");
    TEST_EXPECT(vfs_exists(&v, SV("p\\sub\\new.txt")));
    TEST_EXPECT_STR(list(&v, "p\\sub"), "l.txt");

    // A new mount rebuilds the index, which then sees the new file too.
    fs_make_dir_all(fs_join(TEST_ARENA, base, "more"));
    write_text(base, "more\\m.txt", "m");
    vfs_mount_loose(&v, fs_join(TEST_ARENA, base, "more"), "p\\sub\\more");
    TEST_EXPECT_STR(list(&v, "p\\sub"), "l.txt more/ new.txt");
    TEST_EXPECT_STR(list(&v, "p\\sub\\more"), "m.txt");
    vfs_destroy(&v);
    fs_remove_all(base);
    TEST_PASS();
}

TEST_CASE(test_join_path)
{
    TEST_EXPECT_STR(vfs_join_path(TEST_ARENA, SV("\\a3\\x.hpp"), SV("b\\c\\config.cpp")), "a3\\x.hpp");
    TEST_EXPECT_STR(vfs_join_path(TEST_ARENA, SV("x.hpp"), SV("b\\c\\config.cpp")), "b\\c\\x.hpp");
    TEST_EXPECT_STR(vfs_join_path(TEST_ARENA, SV("..\\x.hpp"), SV("b/c/config.cpp")), "b\\x.hpp");
    TEST_EXPECT_STR(vfs_join_path(TEST_ARENA, SV("./d/x.hpp"), SV("\\b\\config.cpp")), "b\\d\\x.hpp");
    TEST_EXPECT_STR(vfs_join_path(TEST_ARENA, SV("x.hpp"), SV("")), "x.hpp");
    TEST_EXPECT_STR(vfs_normalize_path(TEST_ARENA, SV("\\A3/Data_F\\")), "a3\\data_f");
    TEST_PASS();
}

typedef struct Real_Walk
{
    Vfs* v;
    size_t files, dirs, misses;
} Real_Walk;

static void real_walk(Real_Walk* w, const Vfs_Entry* d)
{
    for (size_t i = 0; i < vfs_sub_entry_count(d); i++)
    {
        const Vfs_Entry* e = vfs_sub_entry(d, i);
        if (e->is_dir) w->dirs++;
        else w->files++;
        if (e->parent != d) w->misses++;
        if ((w->files + w->dirs) % 97 == 0)
        {
            if (vfs_entry(w->v, e->path) != e) w->misses++;
            if (!e->is_dir && !vfs_exists(w->v, e->path)) w->misses++;
        }
        if (e->is_dir) real_walk(w, e);
    }
}

TEST_CASE(test_real_arma3)
{
    char* addons;
    REQUIRE_DATA(addons, DATA_ROOT_ARMA3, "Addons");
    Vfs v = {0};
    v.arena = TEST_ARENA;
    TEST_EXPECT(vfs_mount_dir(&v, addons) > 100);

    const Vfs_Entry* e = vfs_entry(&v, SV("\\A3\\Soft_F\\Offroad_01\\config.bin"));
    TEST_ASSERT(e);
    TEST_EXPECT(e->archive && !e->is_dir && e->size > 0);
    TEST_EXPECT(vfs_entry(&v, SV("a3\\data_f"))->is_dir);

    // Every entry is reached once by a walk of the root, under its parent, and a lookup of its path finds it.
    Real_Walk w = {&v, 0, 0, 0};
    real_walk(&w, vfs_entry(&v, SV("")));
    TEST_EXPECT_UINT(w.files, v.index_files);
    TEST_EXPECT_UINT(w.dirs, v.index_dirs);
    TEST_EXPECT_UINT(w.misses, 0);
    printf("  %zu files, %zu folders\n", w.files, w.dirs);
    vfs_destroy(&v);
    TEST_PASS();
}

TEST_SUITE(test_read, test_entry, test_dir, test_walk, test_snapshot, test_join_path, test_real_arma3)
