#include "vfs_internal.h"

#include "utils/fs.h"

#include <string.h>

static String_View trim_backslashes(String_View s)
{
    while (s.length > 0 && s.buffer[0] == '\\') s = sv_from(s, 1);
    while (s.length > 0 && s.buffer[s.length - 1] == '\\') s.length--;
    return s;
}

String_View vfs_normalize_path(Arena* arena, String_View path)
{
    return trim_backslashes(pbo_normalize_path(arena, path));
}

// ---- mounting ----

static void add_mount(Vfs* v, Vfs_Mount m)
{
    // Keep longer prefixes first so the most specific mount wins; among equal ones, the first mounted.
    size_t i = 0;
    while (i < v->mount_count && v->mounts[i].prefix.length >= m.prefix.length) i++;
    ARRAY_RESERVE(v->arena, v->mounts, v->mount_cap, v->mount_count + 1);
    memmove(v->mounts + i + 1, v->mounts + i, (v->mount_count - i) * sizeof(*v->mounts));
    v->mounts[i] = m;
    v->mount_count++;
    vfs_drop_index(v);
}

void vfs_destroy(Vfs* v)
{
    for (size_t i = 0; i < v->archive_count; i++) pbo_close(v->archives[i]);
    vfs_drop_index(v);
    Arena* arena = v->arena;
    memset(v, 0, sizeof(*v));
    v->arena = arena;
}

Arma_Error vfs_mount_pbo(Vfs* v, const char* path, const char* prefix_override)
{
    Pbo* a = ARENA_NEW(v->arena, Pbo);
    TRY(pbo_open(v->arena, path, a));
    if (a->encrypted)
    {
        pbo_close(a);
        return ARMA_OK;
    }
    *ARRAY_PUSH(v->arena, v->archives, v->archive_count, v->archive_cap) = a;
    String_View pre = prefix_override && prefix_override[0] ? string_view_s((char*)prefix_override) : pbo_prefix(a);
    if (pre.length == 0)
    {
        // OFP PBOs have no prefix: the game uses the file name.
        pre = fs_stem(string_view_s((char*)path));
    }
    Vfs_Mount m = {0};
    m.prefix = vfs_normalize_path(v->arena, pre);
    m.archive = a;
    add_mount(v, m);
    return ARMA_OK;
}

int vfs_mount_dir(Vfs* v, const char* dir)
{
    int count = 0;
    Fs_Walker w;
    Fs_Entry e;
    fs_walker_open(&w, dir);
    while (fs_walker_next(&w, &e))
    {
        if (e.is_dir) continue;
        if (sv_eq_fold(fs_ext(string_view_s((char*)e.path)), SV(".pbo")))
        {
            if (vfs_mount_pbo(v, e.path, NULL) == ARMA_OK) count++;
        }
    }
    fs_walker_close(&w);
    return count;
}

void vfs_mount_loose(Vfs* v, const char* dir, const char* prefix)
{
    Vfs_Mount m = {0};
    m.prefix = vfs_normalize_path(v->arena, string_view_s((char*)(prefix ? prefix : "")));
    m.dir = arena_strdup(v->arena, dir);
    add_mount(v, m);
}

// ---- reading ----

static bool strip_prefix(String_View key, String_View prefix, String_View* rel)
{
    if (prefix.length == 0)
    {
        *rel = key;
        return true;
    }
    if (key.length > prefix.length && sv_starts_with(key, prefix) && key.buffer[prefix.length] == '\\')
    {
        *rel = sv_from(key, prefix.length + 1);
        return true;
    }
    return false;
}

bool vfs_resolve(const Vfs* v, String_View path, Arena* scratch, Vfs_Hit* hit)
{
    memset(hit, 0, sizeof(*hit));
    String_View key = vfs_normalize_path(scratch, path);
    if (key.length == 0) return false;
    for (size_t i = 0; i < v->mount_count; i++)
    {
        const Vfs_Mount* m = &v->mounts[i];
        String_View rel;
        if (!strip_prefix(key, m->prefix, &rel)) continue;
        if (m->archive)
        {
            Pbo_Entry* e = pbo_find_normalized(m->archive, rel);
            if (e)
            {
                hit->mount = m;
                hit->entry = e;
                return true;
            }
        }
        else
        {
            char* full = fs_join(scratch, m->dir, arena_strndup(scratch, rel.buffer, rel.length));
            if (fs_is_file(full))
            {
                hit->mount = m;
                hit->disk_path = full;
                return true;
            }
        }
    }
    return false;
}

bool vfs_find(const Vfs* v, String_View path, Pbo** archive, Pbo_Entry** entry)
{
    Arena scratch = {0};
    Vfs_Hit hit;
    bool found = vfs_resolve(v, path, &scratch, &hit) && hit.entry;
    if (found)
    {
        if (archive) *archive = hit.mount->archive;
        if (entry) *entry = hit.entry;
    }
    arena_free(&scratch);
    return found;
}

Arma_Error vfs_read(const Vfs* v, String_View path, Arena* arena, uint8_t** out, size_t* size)
{
    *out = NULL;
    *size = 0;
    Arena scratch = {0};
    Vfs_Hit hit;
    Arma_Error result = ARMA_ERR_NOT_FOUND;
    if (vfs_resolve(v, path, &scratch, &hit))
    {
        result = hit.entry ? pbo_read_entry(hit.mount->archive, hit.entry, arena, out, size)
                           : arma_read_file(arena, hit.disk_path, out, size);
    }
    arena_free(&scratch);
    return result;
}

bool vfs_exists(const Vfs* v, String_View path)
{
    Arena scratch = {0};
    Vfs_Hit hit;
    bool found = vfs_resolve(v, path, &scratch, &hit);
    arena_free(&scratch);
    return found;
}

// ---- paths ----

String_View vfs_join_path(Arena* arena, String_View include, String_View from)
{
    // Parts are slices of a backslash-normalised copy of `from` and `include`.
    char* inc = arena_strndup(arena, include.buffer ? include.buffer : "", include.length);
    for (size_t i = 0; i < include.length; i++) if (inc[i] == '/') inc[i] = '\\';
    String_View inc_sv = string_view(inc, include.length);
    if ((inc_sv.length > 0 && inc_sv.buffer[0] == '\\') || from.length == 0)
    {
        while (inc_sv.length > 0 && inc_sv.buffer[0] == '\\') inc_sv = sv_from(inc_sv, 1);
        return inc_sv;
    }
    char* fr = arena_strndup(arena, from.buffer, from.length);
    for (size_t i = 0; i < from.length; i++) if (fr[i] == '/') fr[i] = '\\';

    String_View* parts = NULL;
    size_t count = 0, cap = 0;
    String_View sources[2] = {string_view(fr, from.length), inc_sv};
    for (int s = 0; s < 2; s++)
    {
        String_View rest = sources[s];
        for (;;)
        {
            long long at = sv_index_byte(rest, '\\');
            String_View part = at < 0 ? rest : sv_slice(rest, 0, (size_t)at);
            if (s == 0)
            {
                if (part.length > 0) *ARRAY_PUSH(arena, parts, count, cap) = part;
            }
            else if (part.length == 0 || sv_eq(part, SV(".")))
            {
            }
            else if (sv_eq(part, SV("..")))
            {
                if (count > 0) count--;
            }
            else
            {
                *ARRAY_PUSH(arena, parts, count, cap) = part;
            }
            if (at < 0) break;
            rest = sv_from(rest, (size_t)at + 1);
        }
        if (s == 0 && count > 0) count--; // the file name
    }

    size_t len = 0;
    for (size_t i = 0; i < count; i++) len += parts[i].length + (i > 0);
    char* outp = (char*)arena_alloc_raw(arena, len + 1);
    size_t o = 0;
    for (size_t i = 0; i < count; i++)
    {
        if (i > 0) outp[o++] = '\\';
        memcpy(outp + o, parts[i].buffer, parts[i].length);
        o += parts[i].length;
    }
    outp[o] = 0;
    return string_view(outp, len);
}
