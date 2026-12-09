/*
Example: browse the game's files like a file system, with a Vfs.

Usage: vfs_browse <Arma 3 directory> [folder]      (folder: a3\soft_f\offroad_01 by default)

Steps:
  1. vfs_mount_dir     mounts every PBO below Addons under its prefix
  2. vfs_entry         finds the folder, listed by index (vfs_sub_entry_count, vfs_sub_entry): files and
                       subfolders, from whichever PBO (or loose folder) has them
  3. walking           each subfolder is an entry listed the same way, to total the files below by extension
  4. vfs_read          reads a file, here to look at its first bytes
*/

#include <stdio.h>
#include <string.h>

#include "arma.h"

static void list_folder(Vfs* vfs, String_View folder)
{
    // 2. One folder, by index. Entries come in case-insensitive name order; each file says where it is stored.
    const Vfs_Entry* dir = vfs_entry(vfs, folder);
    if (!dir || !dir->is_dir)
    {
        printf(SV_FMT ": no such folder\n", SV_ARG(folder));
        return;
    }
    size_t count = vfs_sub_entry_count(dir);
    printf(SV_FMT " (%zu entries)\n", SV_ARG(folder), count);
    for (size_t i = 0; i < count; i++)
    {
        const Vfs_Entry* e = vfs_sub_entry(dir, i);
        if (e->is_dir) printf("  %-40.*s %10s\n", SV_ARG(e->name), "<folder>");
        else if (e->archive)
            printf("  %-40.*s %10llu   in " SV_FMT "\n", SV_ARG(e->name), (unsigned long long)e->size,
                   SV_ARG(pbo_prefix(e->archive)));
        else printf("  %-40.*s %10llu   %s\n", SV_ARG(e->name), (unsigned long long)e->size, e->disk_path);
    }
}

typedef struct Ext_Total
{
    char ext[16];
    size_t files;
    unsigned long long bytes;
} Ext_Total;

typedef struct Totals
{
    Ext_Total ext[64];
    size_t ext_count, files, folders;
} Totals;

// 3. Everything below a folder, depth first: a subfolder's entry is listed the same way.
static void add_folder(Totals* t, const Vfs_Entry* dir)
{
    for (size_t n = 0; n < vfs_sub_entry_count(dir); n++)
    {
        const Vfs_Entry* e = vfs_sub_entry(dir, n);
        if (e->is_dir)
        {
            t->folders++;
            add_folder(t, e);
            continue;
        }
        t->files++;
        long long dot = sv_last_index_byte(e->name, '.');
        String_View ext = dot < 0 ? SV("(none)") : sv_from(e->name, (size_t)dot);
        size_t i = 0;
        while (i < t->ext_count && !sv_eq_fold(string_view_s(t->ext[i].ext), ext)) i++;
        if (i == t->ext_count && t->ext_count < 64 && ext.length < sizeof(t->ext[0].ext))
        {
            memcpy(t->ext[i].ext, ext.buffer, ext.length);
            t->ext_count++;
        }
        if (i < t->ext_count)
        {
            t->ext[i].files++;
            t->ext[i].bytes += e->size;
        }
    }
}

static void totals_by_extension(Vfs* vfs, String_View folder)
{
    Totals t = {0};
    const Vfs_Entry* dir = vfs_entry(vfs, folder);
    add_folder(&t, dir);

    printf("\nbelow " SV_FMT ": %zu files in %zu folders\n", SV_ARG(folder), t.files, t.folders);
    for (size_t i = 0; i < t.ext_count; i++)
        printf("  %-8s %6zu files %12llu bytes\n", t.ext[i].ext, t.ext[i].files, t.ext[i].bytes);
}

static Arma_Error read_header(Vfs* vfs, String_View folder, Arena* arena)
{
    // 4. Read a file: from whichever mount wins, decompressed if it was compressed in the PBO.
    String_View path = string_view_s(arena_printf(arena, SV_FMT "\\config.bin", SV_ARG(folder)));
    uint8_t* data;
    size_t size;
    Arma_Error err = vfs_read(vfs, path, arena, &data, &size);
    if (err)
    {
        printf("\n" SV_FMT ": %s\n", SV_ARG(path), arma_error_name(err));
        return ARMA_OK;
    }
    printf("\n" SV_FMT ": %zu bytes, starts with", SV_ARG(path), size);
    for (size_t i = 0; i < size && i < 4; i++) printf(" %02x", data[i]);
    printf(" (%s)\n", cfg_is_rap(data, size) ? "a binarised config" : "text");
    return ARMA_OK;
}

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "usage: vfs_browse <Arma 3 directory> [folder]\n");
        return 1;
    }
    Arena arena = {0};
    String_View folder = string_view_s(argc > 2 ? argv[2] : "a3\\soft_f\\offroad_01");

    // 1. Mount.
    Vfs vfs = {0};
    vfs.arena = &arena;
    int count = vfs_mount_dir(&vfs, arena_printf(&arena, "%s\\Addons", argv[1]));
    printf("mounted %d archives\n\n", count);

    list_folder(&vfs, folder);
    totals_by_extension(&vfs, folder);
    Arma_Error err = read_header(&vfs, folder, &arena);

    vfs_destroy(&vfs);
    arena_free(&arena);
    return err ? 1 : 0;
}
