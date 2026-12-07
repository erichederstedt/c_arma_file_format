/* Helpers shared by the P3D sources. */

#ifndef ARMA_P3D_INTERNAL_H
#define ARMA_P3D_INTERNAL_H

#include "arma/p3d.h"

#include <string.h>

static inline void p3d_read_matrix(Reader* r, P3d_Matrix m)
{
    for (int i = 0; i < 4; i++) read_vec3(r, m[i]);
}

static inline void p3d_read_color(Reader* r, uint8_t out[4])
{
    const uint8_t* b = reader_take(r, 4);
    if (b) memcpy(out, b, 4);
    else memset(out, 0, 4);
}

static inline void p3d_read_vec4(Reader* r, float out[4])
{
    for (int i = 0; i < 4; i++) out[i] = read_f32(r);
}

// The bytes up to the first NUL.
static inline String_View p3d_cut_nul(const uint8_t* b, size_t n)
{
    size_t i = 0;
    while (i < n && b[i]) i++;
    return string_view((char*)b, i);
}

// Properties and frames have the same layout in every ODOL version.
static inline Arma_Error p3d_read_properties(Reader* r, Arena* arena, P3d_Property** out, size_t* count)
{
    size_t n = read_count(r, 2);
    TRY(r->err);
    *out = ARENA_ARRAY(arena, P3d_Property, n);
    *count = n;
    for (size_t i = 0; i < n; i++)
    {
        (*out)[i].name = read_cstring(r);
        (*out)[i].value = read_cstring(r);
    }
    return r->err;
}

static inline Arma_Error p3d_read_frames(Reader* r, Arena* arena, P3d_Frame** out, size_t* count)
{
    size_t n = read_count(r, 8);
    TRY(r->err);
    *out = ARENA_ARRAY(arena, P3d_Frame, n);
    *count = n;
    for (size_t i = 0; i < n; i++)
    {
        P3d_Frame* f = &(*out)[i];
        f->time = read_f32(r);
        size_t nb = read_count(r, 12);
        TRY(r->err);
        f->bone_count = nb;
        f->bone_positions = (float(*)[3])ARENA_ARRAY(arena, float, nb * 3);
        for (size_t k = 0; k < nb; k++) read_vec3(r, f->bone_positions[k]);
    }
    return r->err;
}

#endif // ARMA_P3D_INTERNAL_H
