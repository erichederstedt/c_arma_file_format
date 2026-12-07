/* Shared by the test executables: the test framework, the library and game-data helpers. */

#ifndef ARMA_TEST_H
#define ARMA_TEST_H

#include "utils/test.h"
#include "utils/fs.h"
#include "arma.h"
#include "testdata.h"

/*
Sets `path_var` (a char*) to a file below a data root, or skips the test when it is not on this machine:

    char* path;
    REQUIRE_DATA(path, DATA_ROOT_CWA, "Worlds\abel.wrp");
*/
#define REQUIRE_DATA(path_var, root, rel) \
    do { \
        if (!data_path(TEST_ARENA, (root), (rel), &(path_var))) { \
            char test__why[512]; \
            snprintf(test__why, sizeof(test__why), "%s file %s not found", data_root_name(root), (rel)); \
            TEST_SKIP(test__why); \
        } \
    } while (0)

// A whole file as bytes (the test fails when it cannot be read).
#define READ_TEST_FILE(path, data_var, size_var) \
    TEST_ASSERTF(arma_read_file(TEST_ARENA, (path), &(data_var), &(size_var)) == ARMA_OK, "cannot read %s", (path))

// A file from a PBO below a data root; false when the PBO is missing or the entry cannot be read.
static inline bool test_read_from_pbo(Data_Root root, const char* archive, const char* entry, uint8_t** data, size_t* size)
{
    char* path;
    if (!data_path(TEST_ARENA, root, archive, &path)) return false;
    Pbo a;
    if (pbo_open(TEST_ARENA, path, &a) != ARMA_OK) return false;
    Arma_Error e = pbo_read_file(&a, string_view_s((char*)entry), TEST_ARENA, data, size);
    pbo_close(&a);
    return e == ARMA_OK;
}

// `test_read_from_pbo`, skipping the test when the PBO is not on this machine and failing it when the entry is missing.
#define READ_FROM_PBO(root, archive, entry, data, size) \
    do { \
        char* test__p; \
        REQUIRE_DATA(test__p, (root), (archive)); \
        TEST_ASSERTF(test_read_from_pbo((root), (archive), (entry), &(data), &(size)), "cannot read %s from %s", (entry), \
                     (archive)); \
    } while (0)

#define TEST_EXPECT_ERR(_ACTUAL_, _EXPECTED_) \
    TEST_EXPECTF((_ACTUAL_) == (_EXPECTED_), "%s: got %s, want %s", #_ACTUAL_, arma_error_name(_ACTUAL_), arma_error_name(_EXPECTED_))

#endif // ARMA_TEST_H
