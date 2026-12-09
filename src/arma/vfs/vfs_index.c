/*
The folder index behind listing and vfs_entry: one node per file and folder of every mount, in a tree, and a
map from normalised path to node. Mounts are visited in priority order and a path already in the index is
not added again, so the index holds the same copy of each file that reading gets.
*/

#include "vfs_internal.h"

#include "utils/fs.h"

#include <stdlib.h>
#include <string.h>

typedef struct Builder
{
    Vfs* v;
    Arena* arena;
    Vfs_Node** dirs; // every folder, for sorting at the end
    size_t dir_count, dir_cap;
} Builder;

// ---- the hash table: open addressing, keyed by the nodes' own paths (no copies) ----

static size_t slot_of(const Vfs* v, String_View key)
{
    return (size_t)arma_fnv1a64(key.buffer, key.length) & (v->index_cap - 1);
}

static Vfs_Node* lookup(const Vfs* v, String_View key)
{
    if (!v->index_cap) return NULL;
    for (size_t i = slot_of(v, key);; i = (i + 1) & (v->index_cap - 1))
    {
        Vfs_Node* n = v->index_slots[i];
        if (!n) return NULL;
        if (sv_eq(n->path, key)) return n;
    }
}

static void insert(Vfs* v, Vfs_Node* n)
{
    size_t count = v->index_files + v->index_dirs + 1; // the root too
    if ((count + 1) * 2 > v->index_cap)
    {
        // Grow to keep the table at most half full.
        size_t cap = v->index_cap ? v->index_cap * 2 : 1024;
        Vfs_Node** old = v->index_slots;
        size_t old_cap = v->index_cap;
        v->index_slots = (Vfs_Node**)calloc(cap, sizeof(*v->index_slots));
        if (!v->index_slots) abort();
        v->index_cap = cap;
        for (size_t i = 0; i < old_cap; i++)
            if (old[i]) insert(v, old[i]);
        free(old);
    }
    size_t i = slot_of(v, n->path);
    while (v->index_slots[i]) i = (i + 1) & (v->index_cap - 1);
    v->index_slots[i] = n;
}

static void add_child(Builder* b, Vfs_Node* parent, Vfs_Node* child)
{
    *ARRAY_PUSH(b->arena, parent->children, parent->child_count, parent->child_cap) = child;
    insert(b->v, child);
}

static String_View after_last_backslash(String_View s)
{
    long long at = sv_last_index_byte(s, '\\');
    return at < 0 ? s : sv_from(s, (size_t)at + 1);
}

/*
The folder at `key` (normalised) with `display` its same-length display spelling, made along with any missing
parents. NULL when a file is in the way. Both strings must outlive the index.
*/
static Vfs_Node* folder(Builder* b, String_View key, String_View display)
{
    Vfs_Node* n = lookup(b->v, key);
    if (n) return n->is_dir ? n : NULL;

    long long at = sv_last_index_byte(key, '\\');
    Vfs_Node* parent = at < 0 ? b->v->index : folder(b, sv_slice(key, 0, (size_t)at), sv_slice(display, 0, (size_t)at));
    if (!parent) return NULL;

    n = ARENA_NEW(b->arena, Vfs_Node);
    n->is_dir = true;
    n->path = key;
    n->name = after_last_backslash(display);
    add_child(b, parent, n);
    *ARRAY_PUSH(b->arena, b->dirs, b->dir_count, b->dir_cap) = n;
    b->v->index_dirs++;
    return n;
}

// A file node, unless the path is already taken (by a mount that wins, or a folder).
static Vfs_Node* file(Builder* b, String_View key, String_View display)
{
    if (lookup(b->v, key)) return NULL;
    long long at = sv_last_index_byte(key, '\\');
    Vfs_Node* parent = at < 0 ? b->v->index : folder(b, sv_slice(key, 0, (size_t)at), sv_slice(display, 0, (size_t)at));
    if (!parent) return NULL;

    Vfs_Node* n = ARENA_NEW(b->arena, Vfs_Node);
    n->path = key;
    n->name = after_last_backslash(display);
    add_child(b, parent, n);
    b->v->index_files++;
    return n;
}

// `prefix` + '\' + `rel` with '/' turned into '\', and its normalised key, both in the index arena.
static void join(Builder* b, String_View prefix, String_View rel, String_View* display, String_View* key)
{
    size_t len = prefix.length + (prefix.length && rel.length ? 1 : 0) + rel.length;
    char* d = (char*)arena_alloc_raw(b->arena, len + 1);
    size_t o = 0;
    memcpy(d, prefix.buffer, prefix.length);
    o += prefix.length;
    if (prefix.length && rel.length) d[o++] = '\\';
    for (size_t i = 0; i < rel.length; i++) d[o++] = rel.buffer[i] == '/' ? '\\' : rel.buffer[i];
    d[o] = 0;
    *display = string_view(d, len);
    *key = pbo_normalize_path(b->arena, *display);
}

static bool usable(String_View key)
{
    // Entries with empty parts ("a\\b", "a\") would make nameless nodes.
    if (key.length == 0 || key.buffer[key.length - 1] == '\\') return false;
    for (size_t i = 1; i < key.length; i++)
        if (key.buffer[i] == '\\' && key.buffer[i - 1] == '\\') return false;
    return true;
}

static void index_archive(Builder* b, const Vfs_Mount* m)
{
    Pbo* a = m->archive;
    String_View top_display, top_key;
    join(b, m->prefix, SV(""), &top_display, &top_key);
    if (top_key.length) folder(b, top_key, top_display);

    // The lookup holds each name once (the first of duplicates, as the game reads).
    for (size_t i = 0; i < a->lookup_count; i++)
    {
        Pbo_Entry* e = &a->entries[a->lookup[i].index];
        String_View rel = e->name;
        while (rel.length && (rel.buffer[0] == '\\' || rel.buffer[0] == '/')) rel = sv_from(rel, 1);
        String_View display, key;
        join(b, m->prefix, rel, &display, &key);
        if (!usable(key)) continue;
        Vfs_Node* n = file(b, key, display);
        if (!n) continue;
        n->archive = a;
        n->entry = e;
        n->size = pbo_is_compressed(e) ? e->original_size : e->data_size;
        n->timestamp = e->timestamp;
    }
}

static void index_loose(Builder* b, const Vfs_Mount* m)
{
    String_View top_display, top_key;
    join(b, m->prefix, SV(""), &top_display, &top_key);
    Vfs_Node* top = top_key.length ? folder(b, top_key, top_display) : b->v->index;
    if (top && !top->disk_path) top->disk_path = m->dir;

    size_t root_len = strlen(m->dir);
    Fs_Walker w;
    Fs_Entry e;
    fs_walker_open(&w, m->dir);
    while (fs_walker_next(&w, &e))
    {
        String_View rel = sv_from(string_view_s((char*)e.path), root_len);
        while (rel.length && (rel.buffer[0] == '\\' || rel.buffer[0] == '/')) rel = sv_from(rel, 1);
        String_View display, key;
        join(b, m->prefix, rel, &display, &key);
        if (!usable(key)) continue;
        if (e.is_dir)
        {
            Vfs_Node* n = folder(b, key, display);
            if (n && !n->disk_path) n->disk_path = arena_strdup(b->arena, e.path);
            else if (!n) fs_walker_skip(&w); // a file of a winning mount has this name
        }
        else
        {
            Vfs_Node* n = file(b, key, display);
            if (!n) continue;
            n->disk_path = arena_strdup(b->arena, e.path);
            n->size = e.size;
        }
    }
    fs_walker_close(&w);
}

static int node_compare(const void* x, const void* y)
{
    const Vfs_Node* a = *(const Vfs_Node* const*)x;
    const Vfs_Node* b = *(const Vfs_Node* const*)y;
    return sv_compare(a->path, b->path);
}

static void sort_children(Vfs_Node* n)
{
    if (n->child_count > 1) qsort(n->children, n->child_count, sizeof(*n->children), node_compare);
}

static void build_index(Vfs* v)
{
    if (v->index) return;
    Builder b = {0};
    b.v = v;
    b.arena = &v->index_arena;
    v->index_files = v->index_dirs = 0;

    v->index = ARENA_NEW(b.arena, Vfs_Node);
    v->index->is_dir = true;
    v->index->path = v->index->name = SV("");
    insert(v, v->index);

    for (size_t i = 0; i < v->mount_count; i++)
    {
        if (v->mounts[i].archive) index_archive(&b, &v->mounts[i]);
        else index_loose(&b, &v->mounts[i]);
    }
    sort_children(v->index);
    for (size_t i = 0; i < b.dir_count; i++) sort_children(b.dirs[i]);
}

void vfs_drop_index(Vfs* v)
{
    arena_free(&v->index_arena);
    free(v->index_slots);
    v->index = NULL;
    v->index_slots = NULL;
    v->index_cap = 0;
    v->index_files = v->index_dirs = 0;
}

static const Vfs_Node* find_node(Vfs* v, String_View path)
{
    build_index(v);
    Arena scratch = {0};
    const Vfs_Node* n = lookup(v, vfs_normalize_path(&scratch, path));
    arena_free(&scratch);
    return n;
}

static void fill(const Vfs_Node* n, Vfs_Entry* out)
{
    out->name = n->name;
    out->path = n->path;
    out->is_dir = n->is_dir;
    out->dir = n->is_dir ? n : NULL;
    out->size = n->size;
    out->timestamp = n->timestamp;
    out->archive = n->archive;
    out->entry = n->entry;
    out->disk_path = n->disk_path;
}

bool vfs_entry(Vfs* v, String_View path, Vfs_Entry* out)
{
    const Vfs_Node* n = find_node(v, path);
    if (n) fill(n, out);
    return n != NULL;
}

// ---- one folder ----

const Vfs_Dir* vfs_dir_open(Vfs* v, String_View path)
{
    const Vfs_Node* n = find_node(v, path);
    return n && n->is_dir ? n : NULL;
}

size_t vfs_dir_entry_count(const Vfs_Dir* d)
{
    return d ? d->child_count : 0;
}

Vfs_Entry vfs_dir_entry(const Vfs_Dir* d, size_t index)
{
    Vfs_Entry e = {0};
    if (d && index < d->child_count) fill(d->children[index], &e);
    return e;
}
