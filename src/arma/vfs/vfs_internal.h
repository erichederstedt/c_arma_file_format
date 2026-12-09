#ifndef ARMA_VFS_INTERNAL_H
#define ARMA_VFS_INTERNAL_H

#include "arma/vfs.h"

// Where a file is: the winning mount and, in it, the PBO entry or the file on disk.
typedef struct Vfs_Hit
{
    const Vfs_Mount* mount;
    Pbo_Entry* entry;      // archive mounts
    const char* disk_path; // loose mounts (in the scratch arena given to vfs_resolve)
} Vfs_Hit;

bool vfs_resolve(const Vfs* v, String_View path, Arena* scratch, Vfs_Hit* hit);
// Frees the folder index; the next listing builds it again from the mounts.
void vfs_drop_index(Vfs* v);

#endif // ARMA_VFS_INTERNAL_H
