/* Helpers shared by the WRP sources. */

#ifndef ARMA_WRP_INTERNAL_H
#define ARMA_WRP_INTERNAL_H

#include "arma/wrp.h"

#include <string.h>

static inline void wrp_read_matrix(Reader* r, Wrp_Matrix m)
{
    for (int i = 0; i < 4; i++) read_vec3(r, m[i]);
}

static inline void wrp_write_matrix(Writer* w, const Wrp_Matrix m)
{
    for (int i = 0; i < 4; i++) write_vec3(w, m[i]);
}

#endif // ARMA_WRP_INTERNAL_H
