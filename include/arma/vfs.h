/*
A virtual file system over PBOs and loose folders, the way the game sees them: each PBO's entries live under
its prefix, so `\a3\ui_f\hpp\defineCommon.inc` is found in the PBO with prefix `a3\ui_f`.

    Vfs vfs = {0};
    vfs.arena = &arena;
    vfs_mount_dir(&vfs, "...\\Arma 3\\Addons");     // every PBO below, recursively
    vfs_mount_loose(&vfs, "P:\\", "");              // a P: drive, or an unpacked mod under its prefix

    uint8_t* data;
    size_t size;
    err = vfs_read(&vfs, SV("\\a3\\data_f\\config.bin"), &arena, &data, &size);

    const Vfs_Dir* dir = vfs_dir_open(&vfs, SV("a3\\soft_f")); // NULL when it is not a folder
    for (size_t i = 0; i < vfs_dir_entry_count(dir); i++)
    {
        Vfs_Entry e = vfs_dir_entry(dir, i);
        ... e.name, e.size ...
        if (e.dir) ... list e.dir the same way to walk the tree ...
    }

    vfs_destroy(&vfs);

Paths are game paths: case-insensitive, '\' or '/', with or without a leading '\'. The paths the VFS gives
back are normalised: lowercase, backslash separated, no leading backslash ("a3\\soft_f\\config.bin"); the
root folder is "".

When several mounts hold the same path, one wins: the mount with the longest prefix, then the one mounted
first. Reading, finding and listing all agree on it.

Reading (`vfs_read`, `vfs_exists`, `vfs_find`) looks the path up in the mounts directly. Listing
and `vfs_entry` use a folder index of every mount, built on the first call that needs it and rebuilt after a
mount is added. Loose folders are walked on disk when it is built, so their listing is a snapshot: files that
change afterwards are read as they are now but listed as they were. A `Vfs_Dir` (and an entry's `dir`) must
not be used across a mount.
*/

#ifndef ARMA_VFS_H
#define ARMA_VFS_H

#include "arma/pbo.h"

typedef struct Vfs_Mount
{
    String_View prefix; // normalised: lowercase, backslashes, no leading/trailing backslash
    Pbo* archive;       // NULL for a loose folder mount
    char* dir;          // for loose folder mounts
} Vfs_Mount;

typedef struct Vfs_Node Vfs_Node; // a file or folder of the index
typedef struct Vfs_Node Vfs_Dir;  // a folder of the index, handed out read-only; owned by the Vfs

typedef struct Vfs
{
    Arena* arena; // set before use; the PBOs and mounts are kept in it
    Pbo** archives;
    size_t archive_count, archive_cap;
    Vfs_Mount* mounts; // in priority order: longest prefix first, then mount order
    size_t mount_count, mount_cap;
    // The folder index (see above): the root folder, NULL until it is needed, and a hash table of every node by
    // its normalised path.
    Vfs_Node* index;
    Vfs_Node** index_slots;
    size_t index_cap;
    Arena index_arena;
    size_t index_files, index_dirs;
} Vfs;

// ---- mounting ----

void vfs_destroy(Vfs* v); // unmaps the PBOs and frees the index (the arena's memory stays with the arena)
// Mounts one PBO under its prefix property (or `prefix_override` when not NULL). EBOs are skipped.
Arma_Error vfs_mount_pbo(Vfs* v, const char* path, const char* prefix_override);
// Mounts every .pbo below `dir`, recursively. Returns how many were mounted.
int vfs_mount_dir(Vfs* v, const char* dir);
// Mounts a loose folder so `prefix\x` reads `dir\x` (use prefix "" for a P: drive style root).
void vfs_mount_loose(Vfs* v, const char* dir, const char* prefix);

// ---- reading ----

// Reads a file into `arena`, from a mounted PBO (decompressed) or a loose folder.
Arma_Error vfs_read(const Vfs* v, String_View path, Arena* arena, uint8_t** out, size_t* size);
bool vfs_exists(const Vfs* v, String_View path); // a file (not a folder)
// Finds a file inside a mounted PBO; false when it is missing or the winning copy is a loose file.
bool vfs_find(const Vfs* v, String_View path, Pbo** archive, Pbo_Entry** entry);

// ---- listing ----

typedef struct Vfs_Entry
{
    String_View name;      // the last part of the path, as stored (prefix folders are lowercase)
    String_View path;      // normalised game path
    bool is_dir;
    const Vfs_Dir* dir;    // folders: the folder, for vfs_dir_entry_count and vfs_dir_entry; NULL for files
    uint64_t size;         // files: the unpacked size
    uint32_t timestamp;    // files in a PBO: the entry's timestamp (Unix time); otherwise 0
    Pbo* archive;          // files in a PBO: the archive and the entry
    Pbo_Entry* entry;
    const char* disk_path; // loose files and folders: the path on disk
} Vfs_Entry;

// A file or folder by path; false when there is none. The root folder is "".
bool vfs_entry(Vfs* v, String_View path, Vfs_Entry* out);

/*
The entries of one folder, by index, in case-insensitive name order. A `Vfs_Dir` needs no closing: it is part
of the index. The count is 0 and an entry is zeroed for a NULL folder or an index out of range.
*/
const Vfs_Dir* vfs_dir_open(Vfs* v, String_View path); // NULL when the path is not a folder
size_t vfs_dir_entry_count(const Vfs_Dir* d);
Vfs_Entry vfs_dir_entry(const Vfs_Dir* d, size_t index); // index 0 .. vfs_dir_entry_count - 1

// ---- paths ----

// Normalises a game path (lowercase, backslashes, no leading or trailing backslash) into `arena`.
String_View vfs_normalize_path(Arena* arena, String_View path);
/*
Resolves an include path the way the game does: absolute paths (`\a3\...`) as they are, relative paths
against the folder of `from` (itself a game path).
*/
String_View vfs_join_path(Arena* arena, String_View include, String_View from);

#endif // ARMA_VFS_H
