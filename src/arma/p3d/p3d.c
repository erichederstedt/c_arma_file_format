#include "p3d_internal.h"

#include <stdio.h>
#include <stdlib.h>

Arma_Error p3d_load(Arena* arena, const uint8_t* data, size_t size, bool read_lods, P3d_Model* out)
{
    memset(out, 0, sizeof(*out));
    if (size >= 4)
    {
        if (memcmp(data, "MLOD", 4) == 0)
        {
            out->kind = P3D_MLOD;
            return p3d_load_mlod(arena, data, size, &out->mlod);
        }
        if (memcmp(data, "ODOL", 4) == 0)
        {
            if (size >= 8 && data[4] == 7 && data[5] == 0 && data[6] == 0 && data[7] == 0)
            {
                out->kind = P3D_ODOL7;
                return p3d_load_odol7(arena, data, size, &out->odol7);
            }
            out->kind = P3D_ODOL;
            return p3d_load_odol(arena, data, size, read_lods, &out->odol);
        }
    }
    if (size >= 5 && memcmp(data + 1, "ODOL", 4) == 0)
    {
        out->kind = P3D_ODOL;
        return p3d_load_odol(arena, data, size, read_lods, &out->odol);
    }
    return ARMA_ERR_BAD_MAGIC;
}

Arma_Error p3d_load_file(Arena* arena, const char* path, bool read_lods, P3d_Model* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return p3d_load(arena, data, size, read_lods, out);
}

float* p3d_resolutions(const P3d_Model* m, Arena* arena, size_t* count)
{
    switch (m->kind)
    {
    case P3D_MLOD:
    {
        float* out = ARENA_ARRAY(arena, float, m->mlod.lod_count + 1);
        for (size_t i = 0; i < m->mlod.lod_count; i++) out[i] = m->mlod.lods[i].resolution;
        *count = m->mlod.lod_count;
        return out;
    }
    case P3D_ODOL:
        *count = m->odol.lod_count;
        return m->odol.resolutions;
    case P3D_ODOL7:
    {
        float* out = ARENA_ARRAY(arena, float, m->odol7.lod_count + 1);
        for (size_t i = 0; i < m->odol7.lod_count; i++) out[i] = m->odol7.lods[i].resolution;
        *count = m->odol7.lod_count;
        return out;
    }
    }
    *count = 0;
    return NULL;
}

// Whole numbers as "n.000", others in the shortest fixed notation that reads back as the same f32.
static void fmt_float(float f, char* buf, size_t n)
{
    if (f == (float)(int64_t)f)
    {
        snprintf(buf, n, "%lld.000", (long long)(int64_t)f);
        return;
    }
    for (int prec = 1; prec < 40; prec++)
    {
        snprintf(buf, n, "%.*f", prec, (double)f);
        if (strtof(buf, NULL) == f) return;
    }
}

char* p3d_resolution_name(float res, Arena* arena)
{
    static const struct
    {
        float value;
        const char* name;
    } SPECIAL[] = {
        {1e13f, "Geometry"},
        {2e13f, "Geometry Buoyancy"},
        {4e13f, "Geometry PhysX"},
        {1e15f, "Memory"},
        {2e15f, "Land Contact"},
        {3e15f, "Roadway"},
        {4e15f, "Paths"},
        {5e15f, "Hit-points"},
        {6e15f, "View Geometry"},
        {7e15f, "Fire Geometry"},
        {8e15f, "View Cargo Geometry"},
        {9e15f, "View Cargo Fire Geometry"},
        {1e16f, "View Commander"},
        {1.1e16f, "View Commander Geometry"},
        {1.2e16f, "View Commander Fire Geometry"},
        {1.3e16f, "View Pilot Geometry"},
        {1.4e16f, "View Pilot Fire Geometry"},
        {1.5e16f, "View Gunner Geometry"},
        {1.6e16f, "View Gunner Fire Geometry"},
        {1.7e16f, "Sub Parts"},
        {1.8e16f, "ShadowVolume View Cargo"},
        {1.9e16f, "ShadowVolume View Pilot"},
        {2e16f, "ShadowVolume View Gunner"},
        {2.1e16f, "Wreck"},
    };
    for (size_t i = 0; i < sizeof(SPECIAL) / sizeof(SPECIAL[0]); i++)
    {
        if (res == SPECIAL[i].value) return arena_strdup(arena, SPECIAL[i].name);
    }
    char num[64];
    char out[96];
    if (res < 1000)
    {
        fmt_float(res, num, sizeof(num));
        return arena_strdup(arena, num);
    }
    if (res == 1000) return arena_strdup(arena, "View Gunner");
    if (res == 1100) return arena_strdup(arena, "View Pilot");
    const char* prefix = "Unknown ";
    float base = 0;
    if (res >= 1200 && res < 1300)
    {
        prefix = "View Cargo ";
        base = 1200;
    }
    else if (res >= 10000 && res < 11000)
    {
        prefix = "ShadowVolume ";
        base = 10000;
    }
    else if (res >= 11000 && res < 12000)
    {
        prefix = "ShadowBuffer ";
        base = 11000;
    }
    else if (res >= 20000 && res < 30000)
    {
        prefix = "Edit ";
        base = 20000;
    }
    fmt_float(res - base, num, sizeof(num));
    snprintf(out, sizeof(out), "%s%s", prefix, num);
    return arena_strdup(arena, out);
}
