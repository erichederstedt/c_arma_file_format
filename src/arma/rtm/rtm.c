#include "arma/rtm.h"

#include <math.h>
#include <string.h>

const Rtm_Matrix RTM_IDENTITY = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}};

#define TRANSFORM_SIZE 14

static String_View read_str8(Reader* r)
{
    size_t n = read_u8(r);
    uint8_t* p = reader_take(r, n);
    return p ? string_view((char*)p, n) : SV_NULL;
}

static uint16_t le16(const uint8_t* b)
{
    return (uint16_t)(b[0] | b[1] << 8);
}

static uint32_t le32(const uint8_t* b)
{
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

Arma_Error rtm_load(Arena* arena, const uint8_t* data, size_t size, Rtm_Animation* out)
{
    memset(out, 0, sizeof(*out));
    if (size >= 4 && memcmp(data, "BMTR", 4) == 0)
    {
        out->is_bmtr = true;
        return rtm_load_bmtr(arena, data, size, &out->bmtr);
    }
    return rtm_load_plain(arena, data, size, &out->rtm);
}

Arma_Error rtm_load_file(Arena* arena, const char* path, Rtm_Animation* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return rtm_load(arena, data, size, out);
}

Arma_Error rtm_load_plain(Arena* arena, const uint8_t* data, size_t size, Rtm* out)
{
    memset(out, 0, sizeof(*out));
    Reader r = reader_make((uint8_t*)data, size);
    Rtm rtm;
    memset(&rtm, 0, sizeof(rtm));
    if (reader_peek_magic(&r, "RTM_MDAT"))
    {
        reader_skip(&r, 8);
        rtm.has_metadata = true;
        rtm.metadata_count = read_count(&r, 2);
        rtm.metadata = ARENA_ARRAY(arena, Rtm_Metadata_Value, rtm.metadata_count);
        for (size_t i = 0; i < rtm.metadata_count; i++)
        {
            rtm.metadata[i].key = read_str8(&r);
            rtm.metadata[i].value = read_str8(&r);
        }
        rtm.keystone_count = read_count(&r, 6);
        rtm.keystones = ARENA_ARRAY(arena, Rtm_Keystone, rtm.keystone_count);
        for (size_t i = 0; i < rtm.keystone_count; i++)
        {
            rtm.keystones[i].time = read_f32(&r);
            rtm.keystones[i].name = read_str8(&r);
            rtm.keystones[i].value = read_str8(&r);
        }
        TRY(r.err);
    }
    if (reader_remaining(&r) < 8) return rtm.has_metadata ? ARMA_ERR_UNEXPECTED_EOF : ARMA_ERR_BAD_MAGIC;
    const uint8_t* magic = reader_take(&r, 8);
    if (memcmp(magic, "RTM_0101", 8) == 0)
    {
        rtm.version = RTM_0101;
        read_vec3(&r, rtm.step);
    }
    else if (memcmp(magic, "RTM_0100", 8) == 0)
    {
        rtm.version = RTM_0100;
        rtm.step[2] = read_f32(&r);
    }
    else
    {
        return ARMA_ERR_BAD_MAGIC;
    }
    uint32_t frame_count = read_u32(&r);
    size_t bone_count = read_count(&r, RTM_NAME_SIZE);
    TRY(r.err);
    size_t frame_size = 4 + bone_count * (RTM_NAME_SIZE + 48);
    size_t frames = reader_check_count(&r, (int64_t)frame_count, frame_size > 1 ? frame_size : 1);
    TRY(r.err);
    rtm.bone_count = bone_count;
    rtm.bones = (uint8_t(*)[RTM_NAME_SIZE])reader_read_array(&r, bone_count, RTM_NAME_SIZE, arena);
    rtm.frame_count = frames;
    rtm.frames = ARENA_ARRAY(arena, Rtm_Frame, frames);
    for (size_t f = 0; f < frames; f++)
    {
        Rtm_Frame* fr = &rtm.frames[f];
        fr->time = read_f32(&r);
        fr->transforms = ARENA_ARRAY(arena, Rtm_Transform, bone_count);
        for (size_t b = 0; b < bone_count; b++)
        {
            Rtm_Transform* t = &fr->transforms[b];
            const uint8_t* name = reader_take(&r, RTM_NAME_SIZE);
            if (name) memcpy(t->bone, name, RTM_NAME_SIZE);
            for (int row = 0; row < 4; row++) read_vec3(&r, t->transform[row]);
        }
        TRY(r.err);
    }
    *out = rtm;
    return ARMA_OK;
}

// A u32 count, then the elements (`count * elem_size` bytes), maybe LZO-compressed. Returns the bytes.
static const uint8_t* read_array(Reader* r, Arena* arena, uint32_t version, size_t elem_size, Rtm_Stored_Array* stored,
                                 size_t* count_out)
{
    size_t count = read_count(r, 0);
    *count_out = count;
    if (r->err != ARMA_OK || count == 0) return NULL;
    if (count > ((size_t)1 << 28) / elem_size)
    {
        reader_fail(r, ARMA_ERR_INVALID_DATA);
        *count_out = 0;
        return NULL;
    }
    size_t size = count * elem_size;
    bool compressed;
    if (version >= 5)
    {
        uint8_t flag = read_u8(r);
        if (r->err != ARMA_OK) return NULL;
        if (flag == 0) compressed = false;
        else if (flag == 2) compressed = true;
        else
        {
            reader_fail(r, ARMA_ERR_INVALID_DATA);
            *count_out = 0;
            return NULL;
        }
    }
    else
    {
        compressed = size >= 1024;
    }
    if (!compressed)
    {
        const uint8_t* block = reader_take(r, size);
        if (!block) return NULL;
        stored->data = block;
        stored->size = size;
        stored->compressed = false;
        stored->decoded = block;
        stored->decoded_size = size;
        return block;
    }
    // LZO1X expands at most ~ 255x; a size far beyond what is left is corrupt.
    if (size / 256 > reader_remaining(r))
    {
        reader_fail(r, ARMA_ERR_INVALID_DATA);
        *count_out = 0;
        return NULL;
    }
    uint8_t* out = (uint8_t*)arena_alloc_raw(arena, size);
    size_t used;
    Arma_Error e = lzo1x_decompress(r->data + r->pos, reader_remaining(r), out, size, &used);
    if (e != ARMA_OK)
    {
        reader_fail(r, e);
        *count_out = 0;
        return NULL;
    }
    stored->data = r->data + r->pos;
    stored->size = used;
    stored->compressed = true;
    stored->decoded = out;
    stored->decoded_size = size;
    r->pos += used;
    return out;
}

Arma_Error rtm_load_bmtr(Arena* arena, const uint8_t* data, size_t size, Rtm_Bmtr* out)
{
    memset(out, 0, sizeof(*out));
    Reader r = reader_make((uint8_t*)data, size);
    reader_expect_magic(&r, "BMTR");
    TRY(r.err);
    Rtm_Bmtr b;
    memset(&b, 0, sizeof(b));
    b.version = read_u32(&r);
    TRY(r.err);
    if (b.version < RTM_BMTR_MIN_VERSION || b.version > RTM_BMTR_VERSION) return ARMA_ERR_UNSUPPORTED_VERSION;
    b.flipped_xz = read_u8(&r) != 0;
    read_vec3(&r, b.step);
    uint32_t frame_count = read_u32(&r);
    b.preload = read_u32(&r) != 0;
    uint32_t bone_count = read_u32(&r);
    size_t name_count = read_count(&r, 1);
    TRY(r.err);
    // Without frames Binarize writes 0 bones but still the names.
    if (name_count != bone_count && !(bone_count == 0 && frame_count == 0)) return ARMA_ERR_INVALID_DATA;
    b.bone_count = name_count;
    b.bones = ARENA_ARRAY(arena, String_View, name_count);
    for (size_t i = 0; i < name_count; i++) b.bones[i] = read_cstring(&r);
    if (b.version >= 4)
    {
        b.metadata_count = read_count(&r, 1);
        b.metadata = ARENA_ARRAY(arena, String_View, b.metadata_count);
        for (size_t i = 0; i < b.metadata_count; i++) b.metadata[i] = read_cstring(&r);
        b.keystone_count = read_count(&r, 10);
        b.keystones = ARENA_ARRAY(arena, Rtm_Keystone, b.keystone_count);
        for (size_t i = 0; i < b.keystone_count; i++)
        {
            Rtm_Keystone* k = &b.keystones[i];
            k->kind = read_i32(&r);
            k->name = read_cstring(&r);
            k->time = read_f32(&r);
            k->value = read_cstring(&r);
        }
    }
    TRY(r.err);

    size_t n;
    const uint8_t* times = read_array(&r, arena, b.version, 4, &b.times, &n);
    TRY(r.err);
    if (n != frame_count) return ARMA_ERR_INVALID_DATA;
    b.frame_count = frame_count;
    b.frames = ARENA_ARRAY(arena, Rtm_Bmtr_Frame, frame_count);
    for (size_t i = 0; i < frame_count; i++)
    {
        Rtm_Bmtr_Frame* f = &b.frames[i];
        uint32_t bits = le32(times + i * 4);
        memcpy(&f->time, &bits, 4);
        size_t count;
        const uint8_t* block = read_array(&r, arena, b.version, TRANSFORM_SIZE, &f->stored, &count);
        TRY(r.err);
        if (count != bone_count) return ARMA_ERR_INVALID_DATA;
        f->transform_count = count;
        f->transforms = ARENA_ARRAY(arena, Rtm_Bmtr_Transform, count);
        for (size_t j = 0; j < count; j++)
        {
            const uint8_t* s = block + j * TRANSFORM_SIZE;
            for (int c = 0; c < 4; c++) f->transforms[j].rotation[c] = (int16_t)le16(s + 2 * c);
            for (int c = 0; c < 3; c++) f->transforms[j].translation[c] = le16(s + 8 + 2 * c);
        }
    }
    *out = b;
    return ARMA_OK;
}

// ---- access shared by both formats ----

size_t rtm_frame_count(const Rtm_Animation* a)
{
    return a->is_bmtr ? a->bmtr.frame_count : a->rtm.frame_count;
}

size_t rtm_bone_count(const Rtm_Animation* a)
{
    return a->is_bmtr ? a->bmtr.bone_count : a->rtm.bone_count;
}

String_View rtm_bone_name(const Rtm_Animation* a, size_t i)
{
    return a->is_bmtr ? a->bmtr.bones[i] : rtm_name_string(a->rtm.bones[i]);
}

int64_t rtm_bone_index(const Rtm_Animation* a, String_View name)
{
    size_t n = rtm_bone_count(a);
    for (size_t i = 0; i < n; i++)
    {
        if (sv_eq_fold(rtm_bone_name(a, i), name)) return (int64_t)i;
    }
    return -1;
}

float rtm_frame_time(const Rtm_Animation* a, size_t frame)
{
    return a->is_bmtr ? a->bmtr.frames[frame].time : a->rtm.frames[frame].time;
}

void rtm_step(const Rtm_Animation* a, float out[3])
{
    memcpy(out, a->is_bmtr ? a->bmtr.step : a->rtm.step, sizeof(float) * 3);
}

const Rtm_Keystone* rtm_keystones(const Rtm_Animation* a, size_t* count)
{
    *count = a->is_bmtr ? a->bmtr.keystone_count : a->rtm.keystone_count;
    return a->is_bmtr ? a->bmtr.keystones : a->rtm.keystones;
}

void rtm_bone_matrix(const Rtm_Animation* a, size_t frame, size_t bone, Rtm_Matrix out)
{
    if (a->is_bmtr) rtm_bmtr_matrix(a->bmtr.frames[frame].transforms[bone], a->bmtr.flipped_xz, out);
    else memcpy(out, a->rtm.frames[frame].transforms[bone].transform, sizeof(Rtm_Matrix));
}

String_View rtm_name_string(const uint8_t name[RTM_NAME_SIZE])
{
    size_t n = 0;
    while (n < RTM_NAME_SIZE && name[n]) n++;
    return string_view((char*)name, n);
}

String_View rtm_bmtr_metadata(const Rtm_Bmtr* b, Rtm_Anim_Metadata key)
{
    return (size_t)key < b->metadata_count ? b->metadata[key] : SV_NULL;
}

void rtm_bmtr_rotation(Rtm_Bmtr_Transform t, float out[4])
{
    for (int c = 0; c < 4; c++) out[c] = (float)t.rotation[c] / RTM_BMTR_ROTATION_SCALE;
}

float rtm_f16_to_f32(uint16_t h)
{
    uint32_t sign = (uint32_t)(h & 0x8000) << 16;
    uint32_t e = (h >> 10) & 0x1F;
    uint32_t m = h & 0x3FF;
    uint32_t bits;
    if (e == 0)
    {
        if (m == 0) bits = sign;
        else
        {
            // Subnormal: normalise.
            int shift = 0;
            while (!(m & 0x400))
            {
                m <<= 1;
                shift++;
            }
            m &= 0x3FF;
            bits = sign | (uint32_t)(127 - 15 + 1 - shift) << 23 | m << 13;
        }
    }
    else if (e == 31)
    {
        bits = sign | 0x7F800000u | m << 13;
    }
    else
    {
        bits = sign | (e - 15 + 127) << 23 | m << 13;
    }
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

void rtm_bmtr_matrix(Rtm_Bmtr_Transform t, bool flipped_xz, Rtm_Matrix out)
{
    float q[4];
    rtm_bmtr_rotation(t, q);
    double x = q[0], y = q[1], z = q[2], w = q[3];
    double m[3][3] = {
        {w * w + x * x - y * y - z * z, 2 * (x * y - w * z), 2 * (x * z + w * y)},
        {2 * (x * y + w * z), w * w - x * x + y * y - z * z, 2 * (y * z - w * x)},
        {2 * (x * z - w * y), 2 * (y * z + w * x), w * w - x * x - y * y + z * z},
    };
    static const double FLIP[3] = {-1, 1, -1};
    static const double NONE[3] = {1, 1, 1};
    const double* sign = flipped_xz ? FLIP : NONE;
    for (int i = 0; i < 3; i++)
    {
        for (int j = 0; j < 3; j++) out[i][j] = (float)(m[i][j] * sign[i] * sign[j]);
        out[3][i] = (float)((double)rtm_f16_to_f32(t.translation[i]) * sign[i]);
    }
}

float rtm_matrix_distance(const Rtm_Matrix a, const Rtm_Matrix b)
{
    float d = 0;
    for (int i = 0; i < 4; i++)
    {
        for (int j = 0; j < 3; j++)
        {
            float v = fabsf(a[i][j] - b[i][j]);
            if (v > d) d = v;
        }
    }
    return d;
}
