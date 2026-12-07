#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "utils/fs.h"

#include <stdlib.h>
#include <string.h>

// UTF-8 -> UTF-16, malloc'd. For paths, '/' becomes '\'.
static wchar_t* widen_ex(const char* s, int path)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) n = 1;
    wchar_t* w = (wchar_t*)malloc(sizeof(wchar_t) * (size_t)n);
    if (!w) abort();
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n) <= 0) w[0] = 0;
    for (int i = 0; path && w[i]; i++)
    {
        if (w[i] == L'/') w[i] = L'\\';
    }
    return w;
}

static wchar_t* widen(const char* s)
{
    return widen_ex(s, 1);
}

// UTF-16 -> UTF-8, malloc'd.
static char* narrow(const wchar_t* w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) n = 1;
    char* s = (char*)malloc((size_t)n);
    if (!s) abort();
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL) <= 0) s[0] = 0;
    return s;
}

unsigned long fs_read_file(Arena* arena, const char* path, uint8_t** data, size_t* size)
{
    *data = NULL;
    *size = 0;
    wchar_t* wpath = widen(path);
    HANDLE h = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    free(wpath);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    LARGE_INTEGER li;
    if (!GetFileSizeEx(h, &li))
    {
        DWORD e = GetLastError();
        CloseHandle(h);
        return e;
    }
    size_t n = (size_t)li.QuadPart;
    uint8_t* buf = (uint8_t*)arena_alloc_raw(arena, n + 1);
    size_t done = 0;
    while (done < n)
    {
        DWORD chunk = (DWORD)((n - done) > 0x40000000 ? 0x40000000 : (n - done));
        DWORD got = 0;
        if (!ReadFile(h, buf + done, chunk, &got, NULL) || got == 0)
        {
            DWORD e = GetLastError();
            CloseHandle(h);
            return e ? e : ERROR_HANDLE_EOF;
        }
        done += got;
    }
    CloseHandle(h);
    buf[n] = 0;
    *data = buf;
    *size = n;
    return 0;
}

unsigned long fs_map_file(const char* path, uint8_t** data, size_t* size)
{
    *data = NULL;
    *size = 0;
    wchar_t* wpath = widen(path);
    HANDLE h = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wpath);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    LARGE_INTEGER li;
    if (!GetFileSizeEx(h, &li))
    {
        DWORD e = GetLastError();
        CloseHandle(h);
        return e;
    }
    if (li.QuadPart == 0)
    {
        CloseHandle(h);
        return 0;
    }
    HANDLE m = CreateFileMappingW(h, NULL, PAGE_READONLY, 0, 0, NULL);
    DWORD e = m ? 0 : GetLastError();
    CloseHandle(h);
    if (!m) return e;
    void* view = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
    e = view ? 0 : GetLastError();
    CloseHandle(m);
    if (!view) return e;
    *data = (uint8_t*)view;
    *size = (size_t)li.QuadPart;
    return 0;
}

void fs_unmap_file(uint8_t* data)
{
    if (data) UnmapViewOfFile(data);
}

unsigned long fs_write_file(const char* path, const void* data, size_t size)
{
    wchar_t* wpath = widen(path);
    HANDLE h = CreateFileW(wpath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wpath);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    size_t done = 0;
    while (done < size)
    {
        DWORD chunk = (DWORD)((size - done) > 0x40000000 ? 0x40000000 : (size - done));
        DWORD wrote = 0;
        if (!WriteFile(h, (const uint8_t*)data + done, chunk, &wrote, NULL))
        {
            DWORD e = GetLastError();
            CloseHandle(h);
            return e;
        }
        done += wrote;
    }
    CloseHandle(h);
    return 0;
}

static DWORD attributes(const char* path)
{
    wchar_t* wpath = widen(path);
    DWORD a = GetFileAttributesW(wpath);
    free(wpath);
    return a;
}

int fs_exists(const char* path)
{
    return attributes(path) != INVALID_FILE_ATTRIBUTES;
}

int fs_is_file(const char* path)
{
    DWORD a = attributes(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

int fs_is_dir(const char* path)
{
    DWORD a = attributes(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

int fs_make_dir_all(const char* path)
{
    if (fs_is_dir(path)) return 1;
    size_t n = strlen(path);
    char* p = (char*)malloc(n + 1);
    if (!p) abort();
    memcpy(p, path, n + 1);
    for (size_t i = 0; i < n; i++)
    {
        if (p[i] == '/') p[i] = '\\';
    }
    // Create each parent in turn (skipping a drive root like "C:\").
    for (size_t i = 1; i <= n; i++)
    {
        if (i == n || p[i] == '\\')
        {
            char saved = p[i];
            p[i] = 0;
            if (!(i == 2 && p[1] == ':') && !fs_is_dir(p))
            {
                wchar_t* w = widen(p);
                CreateDirectoryW(w, NULL);
                free(w);
            }
            p[i] = saved;
        }
    }
    free(p);
    return fs_is_dir(path);
}

static int remove_tree(const wchar_t* path)
{
    DWORD a = GetFileAttributesW(path);
    if (a == INVALID_FILE_ATTRIBUTES) return 1;
    if (!(a & FILE_ATTRIBUTE_DIRECTORY))
    {
        SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
        return DeleteFileW(path) != 0;
    }
    size_t n = wcslen(path);
    wchar_t* pattern = (wchar_t*)malloc(sizeof(wchar_t) * (n + 3));
    if (!pattern) abort();
    memcpy(pattern, path, sizeof(wchar_t) * n);
    pattern[n] = L'\\';
    pattern[n + 1] = L'*';
    pattern[n + 2] = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    free(pattern);
    int ok = 1;
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            size_t m = wcslen(fd.cFileName);
            wchar_t* child = (wchar_t*)malloc(sizeof(wchar_t) * (n + m + 2));
            if (!child) abort();
            memcpy(child, path, sizeof(wchar_t) * n);
            child[n] = L'\\';
            memcpy(child + n + 1, fd.cFileName, sizeof(wchar_t) * (m + 1));
            ok &= remove_tree(child);
            free(child);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return ok && RemoveDirectoryW(path) != 0;
}

int fs_remove_all(const char* path)
{
    wchar_t* w = widen(path);
    int ok = remove_tree(w);
    free(w);
    return ok;
}

static int is_sep(char c)
{
    return c == '\\' || c == '/';
}

char* fs_join(Arena* arena, const char* a, const char* b)
{
    if (b[0] && (is_sep(b[0]) || (b[0] && b[1] == ':'))) return arena_strdup(arena, b);
    size_t na = strlen(a);
    while (na > 0 && is_sep(a[na - 1])) na--;
    if (na == 0) return arena_strdup(arena, b);
    return arena_printf(arena, "%.*s\\%s", (int)na, a, b);
}

static long long last_sep(String_View path)
{
    for (size_t i = path.length; i > 0; i--)
    {
        if (is_sep(path.buffer[i - 1])) return (long long)(i - 1);
    }
    return -1;
}

String_View fs_dir(String_View path)
{
    long long i = last_sep(path);
    return i < 0 ? sv_slice(path, 0, 0) : sv_slice(path, 0, (size_t)i);
}

String_View fs_base(String_View path)
{
    long long i = last_sep(path);
    return i < 0 ? path : sv_from(path, (size_t)i + 1);
}

String_View fs_ext(String_View path)
{
    String_View base = fs_base(path);
    long long dot = sv_last_index_byte(base, '.');
    return dot < 0 ? sv_slice(base, base.length, base.length) : sv_from(base, (size_t)dot);
}

String_View fs_stem(String_View path)
{
    String_View base = fs_base(path);
    long long dot = sv_last_index_byte(base, '.');
    return dot <= 0 ? base : sv_slice(base, 0, (size_t)dot);
}

// ---- walking ----

typedef struct Walk_Dir
{
    HANDLE find;
    char* path; // malloc'd UTF-8 directory path
} Walk_Dir;

typedef struct Walk_State
{
    Walk_Dir* stack;
    size_t count, cap;
    char* entry_path; // the last returned entry's strings (malloc'd)
    char* pending_dir; // a directory returned last, to descend into on the next call
} Walk_State;

static void walk_push(Walk_State* s, const char* dir)
{
    if (s->count == s->cap)
    {
        s->cap = s->cap ? s->cap * 2 : 16;
        s->stack = (Walk_Dir*)realloc(s->stack, sizeof(Walk_Dir) * s->cap);
        if (!s->stack) abort();
    }
    Walk_Dir* d = &s->stack[s->count++];
    d->find = INVALID_HANDLE_VALUE;
    size_t n = strlen(dir);
    d->path = (char*)malloc(n + 1);
    if (!d->path) abort();
    memcpy(d->path, dir, n + 1);
}

static void walk_pop(Walk_State* s)
{
    Walk_Dir* d = &s->stack[--s->count];
    if (d->find != INVALID_HANDLE_VALUE) FindClose(d->find);
    free(d->path);
}

void fs_walker_open(Fs_Walker* w, const char* root)
{
    Walk_State* s = (Walk_State*)calloc(1, sizeof(Walk_State));
    if (!s) abort();
    size_t n = strlen(root);
    while (n > 0 && is_sep(root[n - 1])) n--;
    char* r = (char*)malloc(n + 1);
    if (!r) abort();
    memcpy(r, root, n);
    r[n] = 0;
    walk_push(s, r);
    free(r);
    w->state = s;
}

int fs_walker_next(Fs_Walker* w, Fs_Entry* entry)
{
    Walk_State* s = (Walk_State*)w->state;
    if (!s) return 0;
    if (s->pending_dir)
    {
        walk_push(s, s->pending_dir);
        free(s->pending_dir);
        s->pending_dir = NULL;
    }
    while (s->count > 0)
    {
        Walk_Dir* d = &s->stack[s->count - 1];
        WIN32_FIND_DATAW fd;
        int got;
        if (d->find == INVALID_HANDLE_VALUE)
        {
            char* pattern = (char*)malloc(strlen(d->path) + 3);
            if (!pattern) abort();
            strcpy(pattern, d->path);
            strcat(pattern, "\\*");
            wchar_t* wp = widen(pattern);
            free(pattern);
            d->find = FindFirstFileExW(wp, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
            free(wp);
            got = d->find != INVALID_HANDLE_VALUE;
        }
        else
        {
            got = FindNextFileW(d->find, &fd) != 0;
        }
        if (!got)
        {
            walk_pop(s);
            continue;
        }
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        char* name = narrow(fd.cFileName);
        size_t np = strlen(d->path), nn = strlen(name);
        free(s->entry_path);
        s->entry_path = (char*)malloc(np + nn + 2);
        if (!s->entry_path) abort();
        memcpy(s->entry_path, d->path, np);
        s->entry_path[np] = '\\';
        memcpy(s->entry_path + np + 1, name, nn + 1);
        free(name);
        entry->path = s->entry_path;
        entry->name = s->entry_path + np + 1;
        entry->is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        entry->size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        // Reparse points (junctions) are not followed.
        if (entry->is_dir && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
            size_t n = strlen(s->entry_path);
            s->pending_dir = (char*)malloc(n + 1);
            if (!s->pending_dir) abort();
            memcpy(s->pending_dir, s->entry_path, n + 1);
        }
        return 1;
    }
    return 0;
}

void fs_walker_skip(Fs_Walker* w)
{
    Walk_State* s = (Walk_State*)w->state;
    if (s && s->pending_dir)
    {
        free(s->pending_dir);
        s->pending_dir = NULL;
    }
}

void fs_walker_close(Fs_Walker* w)
{
    Walk_State* s = (Walk_State*)w->state;
    if (!s) return;
    while (s->count > 0) walk_pop(s);
    free(s->stack);
    free(s->entry_path);
    free(s->pending_dir);
    free(s);
    w->state = NULL;
}

// ---- processes ----

// Appends one argument quoted as CommandLineToArgvW reads it.
static void append_arg(char** buf, size_t* len, size_t* cap, const char* arg)
{
    size_t n = strlen(arg);
    size_t need = *len + n * 2 + 4;
    if (need > *cap)
    {
        *cap = need * 2;
        *buf = (char*)realloc(*buf, *cap);
        if (!*buf) abort();
    }
    char* out = *buf + *len;
    int quote = n == 0 || strpbrk(arg, " \t\"") != NULL;
    if (*len > 0) *out++ = ' ';
    if (!quote)
    {
        memcpy(out, arg, n);
        out += n;
    }
    else
    {
        *out++ = '"';
        size_t slashes = 0;
        for (size_t i = 0; i < n; i++)
        {
            char c = arg[i];
            if (c == '\\')
            {
                slashes++;
                *out++ = c;
                continue;
            }
            if (c == '"')
            {
                for (size_t k = 0; k < slashes + 1; k++) *out++ = '\\';
            }
            slashes = 0;
            *out++ = c;
        }
        for (size_t k = 0; k < slashes; k++) *out++ = '\\';
        *out++ = '"';
    }
    *out = 0;
    *len = (size_t)(out - *buf);
}

unsigned long fs_run(Arena* arena, const char* const* argv, int argc, const char* cwd, int* exit_code, String_View* output)
{
    *exit_code = -1;
    if (output) *output = string_view(NULL, 0);
    char* cmd = NULL;
    size_t len = 0, cap = 0;
    for (int i = 0; i < argc; i++) append_arg(&cmd, &len, &cap, argv[i]);
    if (!cmd) return ERROR_INVALID_PARAMETER;

    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE read_pipe = NULL, write_pipe = NULL;
    if (output)
    {
        if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0))
        {
            free(cmd);
            return GetLastError();
        }
        SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    }
    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (output)
    {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = write_pipe;
        si.hStdError = write_pipe;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    }
    PROCESS_INFORMATION pi;
    wchar_t* wcmd = widen_ex(cmd, 0);
    wchar_t* wcwd = cwd ? widen(cwd) : NULL;
    BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, output ? TRUE : FALSE, CREATE_NO_WINDOW, NULL, wcwd, &si, &pi);
    DWORD err = ok ? 0 : GetLastError();
    free(wcmd);
    free(wcwd);
    free(cmd);
    if (output) CloseHandle(write_pipe);
    if (!ok)
    {
        if (output) CloseHandle(read_pipe);
        return err;
    }
    if (output)
    {
        char* buf = NULL;
        size_t n = 0, bcap = 0;
        for (;;)
        {
            char chunk[4096];
            DWORD got = 0;
            if (!ReadFile(read_pipe, chunk, sizeof(chunk), &got, NULL) || got == 0) break;
            if (n + got > bcap)
            {
                bcap = (n + got) * 2;
                buf = (char*)realloc(buf, bcap);
                if (!buf) abort();
            }
            memcpy(buf + n, chunk, got);
            n += got;
        }
        CloseHandle(read_pipe);
        *output = string_view(arena_strndup(arena, buf ? buf : "", n), n);
        free(buf);
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    *exit_code = (int)code;
    return 0;
}

char* fs_getenv(Arena* arena, const char* name)
{
    wchar_t* wname = widen(name);
    DWORD n = GetEnvironmentVariableW(wname, NULL, 0);
    if (n == 0)
    {
        free(wname);
        return NULL;
    }
    wchar_t* value = (wchar_t*)malloc(sizeof(wchar_t) * n);
    if (!value) abort();
    GetEnvironmentVariableW(wname, value, n);
    free(wname);
    char* s = narrow(value);
    free(value);
    char* out = s[0] ? arena_strdup(arena, s) : NULL;
    free(s);
    return out;
}

char* fs_temp_dir(Arena* arena)
{
    char* t = fs_getenv(arena, "TEMP");
    return t ? t : arena_strdup(arena, "C:\\Windows\\Temp");
}
