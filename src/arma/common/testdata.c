#include "arma/common.h"

#include "utils/fs.h"

static const char* const DATA_ROOT_NAMES[DATA_ROOT_COUNT] = {
    "Arma3",
    "Arma3_Samples",
    "Arma3_Tools",
    "CWA",
    "Arma12_Samples",
};

static const char* const DATA_ROOT_ENV[DATA_ROOT_COUNT] = {
    "ARMA3_DIR",
    "ARMA3_SAMPLES_DIR",
    "ARMA3_TOOLS_DIR",
    "ARMA_CWA_DIR",
    "ARMA12_SAMPLES_DIR",
};

static const char* const DATA_ROOT_DEFAULT[DATA_ROOT_COUNT] = {
    "F:\\SteamLibrary\\steamapps\\common\\Arma 3",
    "D:\\SteamLibrary\\steamapps\\common\\Arma 3 Samples",
    "E:\\SteamLibrary\\steamapps\\common\\Arma 3 Tools",
    "E:\\SteamLibrary\\steamapps\\common\\ARMA Cold War Assault",
    "E:\\ArmaWork\\Arma 1 & 2 Samples",
};

const char* data_root_name(Data_Root root)
{
    return (unsigned)root < DATA_ROOT_COUNT ? DATA_ROOT_NAMES[root] : "?";
}

bool data_root(Arena* arena, Data_Root root, char** dir)
{
    char* v = fs_getenv(arena, DATA_ROOT_ENV[root]);
    *dir = v ? v : arena_strdup(arena, DATA_ROOT_DEFAULT[root]);
    return fs_is_dir(*dir) != 0;
}

bool data_path(Arena* arena, Data_Root root, const char* rel, char** path)
{
    char* dir;
    *path = NULL;
    if (!data_root(arena, root, &dir)) return false;
    *path = fs_join(arena, dir, rel);
    return fs_exists(*path) != 0;
}
