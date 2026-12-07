/*
RTM skeletal animations. Two formats share the extension, both little endian.

Plain (what Oxygen, Object Builder and FBXToRTM export; samples, CWA):

    ["RTM_MDAT" u32 count + count * (str8 key, str8 value)            optional metadata block
                u32 count + count * (f32 time, str8 name, str8 value)]  keystones (animation events)
    "RTM_0101" vec3 step      ("RTM_0100": only f32 step z)
    u32 frame count, u32 bone count
    bone count * char[32]     bone names, NUL terminated (bytes after the NUL are junk, kept as they are)
    frame count * (f32 time, bone count * (char[32] bone, 4 * vec3 matrix rows: aside, up, dir, position))

    str8 = u8 length + bytes, no NUL.

Binarised ("BMTR", what the game ships):

    "BMTR" u32 version (3..5), u8 flipped_xz, vec3 step, u32 frame count, u32 preload, u32 bone count,
    u32 name count + names (cstring)
    v4+: u32 count + count * cstring metadata values (indexed by Rtm_Anim_Metadata)
         u32 count + count * (i32 kind, cstring name, f32 time, cstring value)    keystones
    array of f32 frame times
    frame count * array of transforms (4 * i16 quaternion x y z w scaled by 16384, 3 * f16 translation)

    array = u32 count, then (if count > 0) v5: u8 flag (0 raw, 2 LZO1X); v3/4: LZO1X when >= 1024 bytes.

Binarize turns transforms by 180 degrees around y (negates x and z) and sets `flipped_xz`; `rtm_bmtr_matrix`
undoes it, so both formats give matrices in the same space.

Writing: plain RTM is written field by field; a loaded file comes back byte for byte (bone names keep their bytes
after the NUL). BMTR arrays unchanged since loading keep their stored bytes, so a loaded file also comes back byte
for byte. Other arrays are compressed with our LZO1X-1 (Binarize uses LZO1X-999, whose output is not reproduced;
both decode the same). v3/v4 arrays are compressed from 1024 bytes up; v5 arrays whenever that is smaller.
*/

#ifndef ARMA_RTM_H
#define ARMA_RTM_H

#include "arma/common.h"

#define RTM_NAME_SIZE 32
#define RTM_BMTR_MIN_VERSION 3
#define RTM_BMTR_VERSION 5
#define RTM_BMTR_ROTATION_SCALE 16384.0f

// Rows: aside (x), up (y), direction (z) axes, then the position.
typedef float Rtm_Matrix[4][3];

extern const Rtm_Matrix RTM_IDENTITY;

typedef enum Rtm_Plain_Version
{
    RTM_0101,
    RTM_0100, // step has only z
} Rtm_Plain_Version;

typedef struct Rtm_Metadata_Value
{
    String_View key, value;
} Rtm_Metadata_Value;

typedef struct Rtm_Keystone
{
    float time; // phase 0..1
    String_View name;
    String_View value;
    int32_t kind; // BMTR only: 0 StepSound, -1 unknown name
} Rtm_Keystone;

typedef struct Rtm_Transform
{
    uint8_t bone[RTM_NAME_SIZE]; // bytes after the NUL kept for byte-exact writing
    Rtm_Matrix transform;
} Rtm_Transform;

typedef struct Rtm_Frame
{
    float time;
    Rtm_Transform* transforms; // one per bone, in header order
} Rtm_Frame;

typedef struct Rtm
{
    Rtm_Plain_Version version;
    bool has_metadata; // an RTM_MDAT block came first
    Rtm_Metadata_Value* metadata;
    size_t metadata_count;
    Rtm_Keystone* keystones;
    size_t keystone_count;
    float step[3];
    uint8_t (*bones)[RTM_NAME_SIZE];
    size_t bone_count;
    Rtm_Frame* frames;
    size_t frame_count;
} Rtm;

// Indices of `Rtm_Bmtr.metadata`.
typedef enum Rtm_Anim_Metadata
{
    RTM_META_WALK_CYCLES = 0,
    RTM_META_ANIM_LENGTH = 1,
} Rtm_Anim_Metadata;

typedef struct Rtm_Bmtr_Transform
{
    int16_t rotation[4];     // quaternion x, y, z, w; identity is {0, 0, 0, 16384}
    uint16_t translation[3]; // IEEE half floats
} Rtm_Bmtr_Transform;

// An array as read, so a writer can keep its bytes (BI's LZO compressor is not reproduced).
typedef struct Rtm_Stored_Array
{
    const uint8_t* data; // as in the file, after the flag byte; borrowed
    size_t size;
    bool compressed;
    const uint8_t* decoded; // what it decompressed to
    size_t decoded_size;
} Rtm_Stored_Array;

typedef struct Rtm_Bmtr_Frame
{
    float time;
    Rtm_Bmtr_Transform* transforms;
    size_t transform_count;
    Rtm_Stored_Array stored; // the transforms as the file stores them
} Rtm_Bmtr_Frame;

typedef struct Rtm_Bmtr
{
    uint32_t version;
    bool flipped_xz; // transforms are rotated 180 degrees around y from the RTM ones
    float step[3];
    bool preload;
    String_View* bones; // lower case from Binarize
    size_t bone_count;
    String_View* metadata; // indexed by Rtm_Anim_Metadata; empty = not set
    size_t metadata_count;
    Rtm_Keystone* keystones;
    size_t keystone_count;
    Rtm_Bmtr_Frame* frames;
    size_t frame_count;
    Rtm_Stored_Array times; // the frame times as the file stores them
} Rtm_Bmtr;

typedef struct Rtm_Animation
{
    bool is_bmtr;
    Rtm rtm;       // when !is_bmtr
    Rtm_Bmtr bmtr; // when is_bmtr
} Rtm_Animation;

// Reads either format, by its signature. Strings borrow from `data`.
Arma_Error rtm_load(Arena* arena, const uint8_t* data, size_t size, Rtm_Animation* out);
Arma_Error rtm_load_file(Arena* arena, const char* path, Rtm_Animation* out);
Arma_Error rtm_load_plain(Arena* arena, const uint8_t* data, size_t size, Rtm* out);
Arma_Error rtm_load_bmtr(Arena* arena, const uint8_t* data, size_t size, Rtm_Bmtr* out);

// ---- access shared by both formats ----

size_t rtm_frame_count(const Rtm_Animation* a);
size_t rtm_bone_count(const Rtm_Animation* a);
String_View rtm_bone_name(const Rtm_Animation* a, size_t i);
// Index of a bone, ignoring ASCII case like the engine; -1 if absent.
int64_t rtm_bone_index(const Rtm_Animation* a, String_View name);
float rtm_frame_time(const Rtm_Animation* a, size_t frame);
void rtm_step(const Rtm_Animation* a, float out[3]);
const Rtm_Keystone* rtm_keystones(const Rtm_Animation* a, size_t* count);
// A bone's matrix in a frame, in RTM space (BMTR flips undone).
void rtm_bone_matrix(const Rtm_Animation* a, size_t frame, size_t bone, Rtm_Matrix out);

// The name up to the first NUL.
String_View rtm_name_string(const uint8_t name[RTM_NAME_SIZE]);
// A BMTR metadata value; empty when not set.
String_View rtm_bmtr_metadata(const Rtm_Bmtr* b, Rtm_Anim_Metadata key);
void rtm_bmtr_rotation(Rtm_Bmtr_Transform t, float out[4]);
/*
The RTM matrix of a BMTR transform, undoing the rotation around y if `flipped_xz`. The quaternion is not
normalised: its squared length becomes the scale.
*/
void rtm_bmtr_matrix(Rtm_Bmtr_Transform t, bool flipped_xz, Rtm_Matrix out);
// Largest absolute difference between two matrices, for comparisons.
float rtm_matrix_distance(const Rtm_Matrix a, const Rtm_Matrix b);

float rtm_f16_to_f32(uint16_t h);

// ---- writing ----

Arma_Error rtm_write(const Rtm_Animation* a, Arena* arena, uint8_t** out, size_t* size);
Arma_Error rtm_write_plain(const Rtm* a, Arena* arena, uint8_t** out, size_t* size);
Arma_Error rtm_write_bmtr(const Rtm_Bmtr* a, Arena* arena, uint8_t** out, size_t* size);
/*
Converts a plain RTM to BMTR the way Binarize does: bone names lower case, transforms turned 180 degrees around
y (`flipped_xz`), rotations as quaternions scaled by 16384 and translations as f16 (truncated), keystones
carried over and `preload` set. Arrays are compressed when written.
*/
Arma_Error rtm_to_bmtr(const Rtm* a, Arena* arena, Rtm_Bmtr* out);
// The BMTR transform of an RTM matrix (inverse of `rtm_bmtr_matrix` with `flipped_xz`).
Rtm_Bmtr_Transform rtm_matrix_to_bmtr(const Rtm_Matrix m);

#endif // ARMA_RTM_H
