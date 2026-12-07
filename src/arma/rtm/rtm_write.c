#include "arma/rtm.h"

#include <math.h>
#include <string.h>

#define TRANSFORM_SIZE 14

Arma_Error rtm_write(const Rtm_Animation* a, Arena* arena, uint8_t** out, size_t* size)
{
    return a->is_bmtr ? rtm_write_bmtr(&a->bmtr, arena, out, size) : rtm_write_plain(&a->rtm, arena, out, size);
}

static bool write_str8(Writer* w, String_View s)
{
    if (s.length > 255) return false;
    write_u8(w, (uint8_t)s.length);
    write_sv(w, s);
    return true;
}

Arma_Error rtm_write_plain(const Rtm* a, Arena* arena, uint8_t** out, size_t* size)
{
    Writer w = writer_make(arena, 64 + a->frame_count * (4 + a->bone_count * (RTM_NAME_SIZE + 48)));
    if (a->has_metadata)
    {
        write_bytes(&w, "RTM_MDAT", 8);
        write_u32(&w, (uint32_t)a->metadata_count);
        for (size_t i = 0; i < a->metadata_count; i++)
        {
            if (!write_str8(&w, a->metadata[i].key) || !write_str8(&w, a->metadata[i].value)) return ARMA_ERR_INVALID_DATA;
        }
        write_u32(&w, (uint32_t)a->keystone_count);
        for (size_t i = 0; i < a->keystone_count; i++)
        {
            write_f32(&w, a->keystones[i].time);
            if (!write_str8(&w, a->keystones[i].name) || !write_str8(&w, a->keystones[i].value)) return ARMA_ERR_INVALID_DATA;
        }
    }
    if (a->version == RTM_0101)
    {
        write_bytes(&w, "RTM_0101", 8);
        write_vec3(&w, a->step);
    }
    else
    {
        write_bytes(&w, "RTM_0100", 8);
        write_f32(&w, a->step[2]);
    }
    write_u32(&w, (uint32_t)a->frame_count);
    write_u32(&w, (uint32_t)a->bone_count);
    for (size_t i = 0; i < a->bone_count; i++) write_bytes(&w, a->bones[i], RTM_NAME_SIZE);
    for (size_t f = 0; f < a->frame_count; f++)
    {
        const Rtm_Frame* fr = &a->frames[f];
        write_f32(&w, fr->time);
        for (size_t b = 0; b < a->bone_count; b++)
        {
            write_bytes(&w, fr->transforms[b].bone, RTM_NAME_SIZE);
            for (int row = 0; row < 4; row++) write_vec3(&w, fr->transforms[b].transform[row]);
        }
    }
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

static void write_array(Writer* w, uint32_t version, const uint8_t* data, size_t data_size, size_t count,
                        const Rtm_Stored_Array* stored, Arena* scratch)
{
    write_u32(w, (uint32_t)count);
    if (count == 0) return;
    // Unchanged since loading: the stored bytes.
    if (stored->data && stored->decoded_size == data_size && memcmp(stored->decoded, data, data_size) == 0)
    {
        if (version >= 5) write_u8(w, stored->compressed ? 2 : 0);
        write_bytes(w, stored->data, stored->size);
        return;
    }
    uint8_t* packed;
    size_t packed_size;
    if (version < 5)
    {
        // No flag: the reader decides by size.
        if (data_size < 1024)
        {
            write_bytes(w, data, data_size);
        }
        else
        {
            lzo1x_compress(scratch, data, data_size, &packed, &packed_size);
            write_bytes(w, packed, packed_size);
        }
        return;
    }
    // v5: compressed whenever that is smaller.
    lzo1x_compress(scratch, data, data_size, &packed, &packed_size);
    if (packed_size < data_size)
    {
        write_u8(w, 2);
        write_bytes(w, packed, packed_size);
    }
    else
    {
        write_u8(w, 0);
        write_bytes(w, data, data_size);
    }
}

Arma_Error rtm_write_bmtr(const Rtm_Bmtr* a, Arena* arena, uint8_t** out, size_t* size)
{
    if (a->version < RTM_BMTR_MIN_VERSION || a->version > RTM_BMTR_VERSION) return ARMA_ERR_UNSUPPORTED_VERSION;
    size_t bone_count = a->frame_count > 0 ? a->frames[0].transform_count : 0;
    Writer w = writer_make(arena, 64 + a->frame_count * (8 + bone_count * TRANSFORM_SIZE));
    write_bytes(&w, "BMTR", 4);
    write_u32(&w, a->version);
    write_u8(&w, a->flipped_xz ? 1 : 0);
    write_vec3(&w, a->step);
    write_u32(&w, (uint32_t)a->frame_count);
    write_u32(&w, a->preload ? 1 : 0);
    write_u32(&w, (uint32_t)bone_count);
    write_u32(&w, (uint32_t)a->bone_count);
    for (size_t i = 0; i < a->bone_count; i++) write_cstring(&w, a->bones[i]);
    if (a->version >= 4)
    {
        write_u32(&w, (uint32_t)a->metadata_count);
        for (size_t i = 0; i < a->metadata_count; i++) write_cstring(&w, a->metadata[i]);
        write_u32(&w, (uint32_t)a->keystone_count);
        for (size_t i = 0; i < a->keystone_count; i++)
        {
            const Rtm_Keystone* k = &a->keystones[i];
            write_i32(&w, k->kind);
            write_cstring(&w, k->name);
            write_f32(&w, k->time);
            write_cstring(&w, k->value);
        }
    }
    Arena scratch = {0};
    uint8_t* times = (uint8_t*)arena_alloc(&scratch, a->frame_count * 4 + 1);
    for (size_t i = 0; i < a->frame_count; i++) memcpy(times + i * 4, &a->frames[i].time, 4);
    write_array(&w, a->version, times, a->frame_count * 4, a->frame_count, &a->times, &scratch);
    uint8_t* block = (uint8_t*)arena_alloc(&scratch, bone_count * TRANSFORM_SIZE + 1);
    for (size_t f = 0; f < a->frame_count; f++)
    {
        const Rtm_Bmtr_Frame* fr = &a->frames[f];
        if (fr->transform_count != bone_count)
        {
            arena_free(&scratch);
            return ARMA_ERR_INVALID_DATA;
        }
        for (size_t j = 0; j < bone_count; j++)
        {
            uint8_t* s = block + j * TRANSFORM_SIZE;
            const Rtm_Bmtr_Transform* t = &fr->transforms[j];
            for (int c = 0; c < 4; c++)
            {
                uint16_t v = (uint16_t)t->rotation[c];
                s[2 * c] = (uint8_t)v;
                s[2 * c + 1] = (uint8_t)(v >> 8);
            }
            for (int c = 0; c < 3; c++)
            {
                s[8 + 2 * c] = (uint8_t)t->translation[c];
                s[9 + 2 * c] = (uint8_t)(t->translation[c] >> 8);
            }
        }
        write_array(&w, a->version, block, bone_count * TRANSFORM_SIZE, bone_count, &fr->stored, &scratch);
    }
    arena_free(&scratch);
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

// f32 to f16 rounding toward zero and flushing subnormals to zero, as Binarize converts translations.
static uint16_t f16_truncate(float v)
{
    uint32_t bits;
    memcpy(&bits, &v, 4);
    uint16_t sign = (uint16_t)(bits >> 16) & 0x8000;
    int e = (int)((bits >> 23) & 0xFF) - 127 + 15;
    uint32_t mant = bits & 0x7FFFFF;
    if (e >= 31) return sign | 0x7BFF; // largest finite
    if (e <= 0) return sign;           // no subnormals
    return (uint16_t)(sign | (uint16_t)e << 10 | (uint16_t)(mant >> 13));
}

static double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

Rtm_Bmtr_Transform rtm_matrix_to_bmtr(const Rtm_Matrix m)
{
    Rtm_Bmtr_Transform t;
    // Turn around y: negate the x and z rows and columns.
    static const double sign[3] = {-1, 1, -1};
    double r[3][3];
    for (int i = 0; i < 3; i++)
    {
        for (int j = 0; j < 3; j++) r[i][j] = (double)m[i][j] * sign[i] * sign[j];
        t.translation[i] = f16_truncate(m[3][i] * (float)sign[i]);
    }
    // Rotation matrix to quaternion (Shepperd); `rtm_bmtr_matrix` builds r[i][j] with this convention.
    double q[4]; // x y z w
    double tr = r[0][0] + r[1][1] + r[2][2];
    if (tr > 0)
    {
        double s = sqrt(tr + 1) * 2;
        q[0] = (r[2][1] - r[1][2]) / s;
        q[1] = (r[0][2] - r[2][0]) / s;
        q[2] = (r[1][0] - r[0][1]) / s;
        q[3] = s / 4;
    }
    else if (r[0][0] > r[1][1] && r[0][0] > r[2][2])
    {
        double s = sqrt(1 + r[0][0] - r[1][1] - r[2][2]) * 2;
        q[0] = s / 4;
        q[1] = (r[0][1] + r[1][0]) / s;
        q[2] = (r[0][2] + r[2][0]) / s;
        q[3] = (r[2][1] - r[1][2]) / s;
    }
    else if (r[1][1] > r[2][2])
    {
        double s = sqrt(1 + r[1][1] - r[0][0] - r[2][2]) * 2;
        q[0] = (r[0][1] + r[1][0]) / s;
        q[1] = s / 4;
        q[2] = (r[1][2] + r[2][1]) / s;
        q[3] = (r[0][2] - r[2][0]) / s;
    }
    else
    {
        double s = sqrt(1 + r[2][2] - r[0][0] - r[1][1]) * 2;
        q[0] = (r[0][2] + r[2][0]) / s;
        q[1] = (r[1][2] + r[2][1]) / s;
        q[2] = s / 4;
        q[3] = (r[1][0] - r[0][1]) / s;
    }
    for (int c = 0; c < 4; c++) t.rotation[c] = (int16_t)clampd(round(q[c] * RTM_BMTR_ROTATION_SCALE), -32768, 32767);
    return t;
}

Arma_Error rtm_to_bmtr(const Rtm* a, Arena* arena, Rtm_Bmtr* out)
{
    Rtm_Bmtr b;
    memset(&b, 0, sizeof(b));
    b.version = RTM_BMTR_VERSION;
    b.flipped_xz = true;
    b.preload = true;
    memcpy(b.step, a->step, sizeof(b.step));
    b.bone_count = a->bone_count;
    b.bones = ARENA_ARRAY(arena, String_View, a->bone_count);
    for (size_t i = 0; i < a->bone_count; i++)
    {
        String_View n = rtm_name_string(a->bones[i]);
        char* s = arena_strndup(arena, n.buffer, n.length);
        for (size_t k = 0; k < n.length; k++) s[k] = sv_lower_char(s[k]);
        b.bones[i] = string_view(s, n.length);
    }
    b.keystone_count = a->keystone_count;
    b.keystones = ARENA_ARRAY(arena, Rtm_Keystone, a->keystone_count);
    for (size_t i = 0; i < a->keystone_count; i++)
    {
        const Rtm_Keystone* k = &a->keystones[i];
        b.keystones[i].time = k->time;
        b.keystones[i].name = k->name;
        b.keystones[i].value = k->value;
        b.keystones[i].kind = sv_eq_fold(k->name, SV("StepSound")) ? 0 : -1;
    }
    b.frame_count = a->frame_count;
    b.frames = ARENA_ARRAY(arena, Rtm_Bmtr_Frame, a->frame_count);
    for (size_t i = 0; i < a->frame_count; i++)
    {
        b.frames[i].time = a->frames[i].time;
        b.frames[i].transform_count = a->bone_count;
        b.frames[i].transforms = ARENA_ARRAY(arena, Rtm_Bmtr_Transform, a->bone_count);
        for (size_t j = 0; j < a->bone_count; j++) b.frames[i].transforms[j] = rtm_matrix_to_bmtr(a->frames[i].transforms[j].transform);
    }
    *out = b;
    return ARMA_OK;
}
