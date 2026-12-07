/* File system access (Win32). Paths are UTF-8; '/' and '\' are both accepted. */

#ifndef FS_H
#define FS_H

#include <stddef.h>
#include <stdint.h>

#include "arma/utils/arena.h"
#include "arma/utils/string_view.h"

// Reads a whole file into the arena (with a NUL after the data, not counted in `size`). 0 on success,
// else a Win32 error code (ERROR_FILE_NOT_FOUND ...).
unsigned long fs_read_file(Arena* arena, const char* path, uint8_t** data, size_t* size);
// Maps a whole file read-only. 0 on success, else a Win32 error code. An empty file gives data = NULL, size = 0.
unsigned long fs_map_file(const char* path, uint8_t** data, size_t* size);
void fs_unmap_file(uint8_t* data);
unsigned long fs_write_file(const char* path, const void* data, size_t size);

int fs_exists(const char* path);
int fs_is_file(const char* path);
int fs_is_dir(const char* path);
int fs_make_dir_all(const char* path);  // like mkdir -p; 1 on success
int fs_remove_all(const char* path);    // a file, or a directory and everything in it; 1 on success

// `a` + '\' + `b` (no separator doubled; `b` absolute or drive-rooted is taken as is).
char* fs_join(Arena* arena, const char* a, const char* b);
String_View fs_dir(String_View path);   // up to the last separator, without it ("" when none)
String_View fs_base(String_View path);  // after the last separator
String_View fs_stem(String_View path);  // base without its last extension
String_View fs_ext(String_View path);   // the last extension with its dot (".pbo"), or ""

/*
Depth-first walk of a directory tree, files and directories alike (the root itself excluded):

    Fs_Walker w;
    fs_walker_open(&w, root);
    Fs_Entry e;
    while (fs_walker_next(&w, &e)) { ... e.path, e.name, e.is_dir ... }
    fs_walker_close(&w);

The entry's strings stay valid until the next call.
*/
typedef struct Fs_Entry
{
    const char* path; // full path
    const char* name; // the last component
    int is_dir;
    uint64_t size;
} Fs_Entry;

typedef struct Fs_Walker
{
    void* state;
} Fs_Walker;

void fs_walker_open(Fs_Walker* w, const char* root);
int fs_walker_next(Fs_Walker* w, Fs_Entry* entry);
// Does not descend into the directory `fs_walker_next` just returned (for a one-level listing, call it for each).
void fs_walker_skip(Fs_Walker* w);
void fs_walker_close(Fs_Walker* w);

/*
Runs a program and waits for it: `argv[0]` is the program, quoted as needed. `cwd` may be NULL. Its stdout and
stderr are captured (together) into `output` when that is not NULL. Returns 0 when the program ran (its exit
code in `exit_code`), else a Win32 error.
*/
unsigned long fs_run(Arena* arena, const char* const* argv, int argc, const char* cwd, int* exit_code, String_View* output);

// The value of an environment variable (UTF-8, in the arena), or NULL when unset or empty.
char* fs_getenv(Arena* arena, const char* name);
// %TEMP%
char* fs_temp_dir(Arena* arena);

#endif // FS_H
