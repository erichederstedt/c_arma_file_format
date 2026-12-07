/*
Where the game installs are on this machine, for the tests and the corpus tool (not part of the library).
Each root is read from its environment variable, falling back to the default in testdata.c; tests that need a
missing install skip themselves.
*/

#ifndef ARMA_TESTDATA_H
#define ARMA_TESTDATA_H

#include "arma/common.h"

typedef enum Data_Root
{
    DATA_ROOT_ARMA3,          // ARMA3_DIR
    DATA_ROOT_ARMA3_SAMPLES,  // ARMA3_SAMPLES_DIR
    DATA_ROOT_ARMA3_TOOLS,    // ARMA3_TOOLS_DIR
    DATA_ROOT_CWA,            // ARMA_CWA_DIR (Arma: Cold War Assault, the OFP-era formats)
    DATA_ROOT_ARMA12_SAMPLES, // ARMA12_SAMPLES_DIR (BI's Arma 1 and 2 sample data, unpacked)
    DATA_ROOT_COUNT,
} Data_Root;

const char* data_root_name(Data_Root root); // "Arma3", "Arma3_Samples" ...
// The directory of a data root (in the arena) and whether it exists on this machine.
bool data_root(Arena* arena, Data_Root root, char** dir);
// A path below a data root; false when the root or the file does not exist.
bool data_path(Arena* arena, Data_Root root, const char* rel, char** path);

#endif // ARMA_TESTDATA_H
