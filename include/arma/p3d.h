/*
P3D models: MLOD (editable, Object Builder) and ODOL (binarised, what the games ship).

`p3d_load` reads either by its signature. ODOL v28..75 is read in full (Arma, Arma 2, Arma 3); ODOL v7 (OFP /
Cold War Assault) by `p3d_load_odol7`.

MLOD: editable models, what Object Builder saves and Binarize makes ODOL from. Little endian.

    "MLOD" u32 0x101 u32 lod count, then each LOD to the end of the file:
    "P3DM" u32 0x1C (header size) u32 0x100, u32 points, normals, faces, u32 flags
    points  * (vec3 position, u32 flags)
    normals * vec3
    faces   * (u32 sides (3 or 4), 4 * (u32 point, u32 normal, f32 u, f32 v), u32 flags, cstring texture,
               cstring material)
    "TAGG" then taggs until #EndOfFile#: u8 active (1), cstring name, u32 size, data
    f32 resolution

Taggs whose name does not start with '#' are named selections: one byte per point (0, or a weight (256 - b) / 255)
then one per face. Object Builder ignores the size stored for #UVSet#: its data is always u32 id + one u, v per
used vertex of each face, in face order.

SP3X LODs (OFP's editable format, version 0x99) share the header and point/normal layout. Their faces start with
a 32-byte NUL-padded texture name and have no texture/material cstrings:
    char texture[32], u32 sides, 4 * vertex, u32 flags
and their taggs have a fixed 64-byte NUL-padded name instead of the active byte and cstring. An OFP file may end
with a 32-byte default path after the last LOD (wiki: "SP3X_DefaultPath"). Not read: the headerless single-LOD
"SP3D" files of the 2001 OFP demo.

ODOL v28..75: binarised models (Arma, Arma 2, Arma 3). Little endian:

    "ODOL" u32 version
    v75: u32, u32 (must be 0, else the engine refuses the file)
    v59: u32 app id      v58: cstring prefix
    u32 lod count, lod count * f32 resolution
    model info (see P3d_Model_Info), u8 has animations (v30), animations
    lod count * u32 start address, lod count * u32 end address, lod count * u8 use defaults,
    face data (one P3d_Face_Data per LOD whose use defaults is not set)
    LOD bodies at their start addresses (see P3d_Lod)

Arrays marked "compressed" are a u32 count then the data: LZSS (unsigned checksum) when >= 1024 bytes before v44;
LZO from v44 (>= 1024 bytes, or with a u8 flag before each array from v64). "Condensed" arrays have a u8
default-fill flag: one element repeated, or a compressed array.

An ODOL LOD body (v28..75):

    proxies, lod items, bone links, [v50 vertex count | <v50 condensed clip flags], [v51 face area]
    or/and hints, bbox min/max/center, radius, textures, materials, edges (2 index arrays),
    u32 face count, u32 offset to sections, u16 0, faces (u8 n + n indices),
    sections, named selections, named properties, frames, icon/selected colour, special,
    u8 vertex bone ref is simple, u32 size of rest, [v50 condensed clip flags], UV sets,
    vertices (compressed vec3), normals (condensed; packed 10:10:10 from v45), ST (tangents),
    vertex bone refs, neighbour bone refs, [v67 u32] [v68 u8]

Vertex indices are u16 before v69, u32 from it.

ODOL v7: binarised models of OFP / Cold War Assault. There is no reference implementation or specification at
hand: this layout was worked out from the CWA models and is validated by all 2794 of them parsing exactly to
their end. "array" is a u32 count and the elements; a "packed array" is LZSS-compressed (unsigned checksum) when
the elements take 1024 bytes or more, raw otherwise. Points and normals are never packed.

    "ODOL" u32 7 u32 lod count
    lod count * LOD:
        packed u32 vertex flags, packed (f32 u, v), array vec3 points, array vec3 normals
        u32 or hints, u32 and hints, vec3 bbox min, vec3 bbox max, vec3 center, f32 radius
        u32 count + cstring textures
        edges: packed u16 MLOD index table, packed u16 per vertex (index into the first)
        u32 face count, u32 face data size (10 + 2n per face), faces: u32 flags, i16 texture, u8 n, n * u16 vertex
        u32 count + sections (u32 face start, u32 face end (byte offsets into the faces, any order),
                    u32 common point flags, i16 texture, u32 flags)
        u32 count + named selections (cstring, packed u16 faces, u32 0, packed u32 face byte offsets, u8 sectional,
                    packed u32 sections, packed u16 vertices, packed u8 weights)
        u32 count + named properties (cstring name, cstring value)
        u32 count + frames (f32 time, u32 count + vec3 per vertex)
        u32 icon colour, u32 selected colour, u32 special
        u32 count + proxies (cstring model, 4 * vec3 transform, i32 sequence id, i32 named selection)
    lod count * f32 resolution
    model info (see P3d_Odol7_Info): as later ODOL's up to the mass, then 12 special LOD index bytes

Writing:
- MLOD: a loaded model comes back byte for byte: taggs keep their data, a #UVSet# size that disagrees with its
  data and SP3X name and texture fields are written as stored. An SP3X face cannot have a material, and its
  texture must fit in 31 bytes. Taggs for a model built in code come from the `p3d_make_*_tagg` functions.
- ODOL v28..75, limited to the header: the resolutions, model info, animations and face defaults are written from
  their fields; the LOD bodies are copied as loaded, moved by however much the header grew or shrank. So a loaded
  model comes back byte for byte, and header edits can be saved, but edits to `lods` are not written. The mass
  array keeps its stored bytes while unchanged; otherwise it is compressed again. ODOL v7 is not written.
*/

#ifndef ARMA_P3D_H
#define ARMA_P3D_H

#include "arma/common.h"

typedef float P3d_Matrix[4][3]; // rows: aside, up, dir, position

typedef struct P3d_U32_List
{
    uint32_t* items;
    size_t count;
} P3d_U32_List;

typedef struct P3d_Property
{
    String_View name, value;
} P3d_Property;

typedef struct P3d_Frame
{
    float time;
    float (*bone_positions)[3];
    size_t bone_count;
} P3d_Frame;

// ---- MLOD ----

#define P3D_MLOD_VERSION 0x101
#define P3D_P3DM_HEADER_SIZE 0x1Cu
#define P3D_P3DM_VERSION 0x100u
#define P3D_SP3X_VERSION 0x99u
#define P3D_SP3X_TAGG_NAME_SIZE 64
#define P3D_SP3X_TEXTURE_SIZE 32
#define P3D_SP3X_DEFAULT_PATH_SIZE 32
#define P3D_PROPERTY_LEN 64

typedef struct P3d_Mlod_Point
{
    float position[3];
    uint32_t flags; // POINT_* of Object Builder's flags.inc; 0x0100_0000 is hidden
} P3d_Mlod_Point;

typedef struct P3d_Mlod_Vertex
{
    uint32_t point, normal;
    float u, v;
} P3d_Mlod_Vertex;

typedef struct P3d_Mlod_Face
{
    uint32_t sides; // 3 or 4: how many of `vertices` are used
    P3d_Mlod_Vertex vertices[4];
    uint32_t flags;
    String_View texture;
    String_View material;         // P3DM only
    const uint8_t* texture_bytes; // SP3X: the 32-byte texture field as stored (junk after the NUL); NULL otherwise
} P3d_Mlod_Face;

typedef enum P3d_Tagg_Kind
{
    P3D_TAGG_UNKNOWN, // other names, or a first byte other than 1
    P3D_TAGG_NAMED_SELECTION,
    P3D_TAGG_SHARP_EDGES,
    P3D_TAGG_PROPERTY,
    P3D_TAGG_MASS,
    P3D_TAGG_UV_SET,
    P3D_TAGG_ANIMATION,
    P3D_TAGG_SELECTED,
    P3D_TAGG_HIDDEN,
    P3D_TAGG_LOCK,
} P3d_Tagg_Kind;

// A tagg as stored. Decode its data with the `p3d_tagg_*` functions.
typedef struct P3d_Mlod_Tagg
{
    P3d_Tagg_Kind kind;
    uint8_t active;
    String_View name;
    const uint8_t* data; // borrowed from the input
    size_t size;
    bool has_stored_size; // a #UVSet# size that differs from its data (some mod models), kept for writing
    uint32_t stored_size;
    const uint8_t* name_bytes; // SP3X: the 64-byte name field as stored (junk after the NUL); NULL otherwise
} P3d_Mlod_Tagg;

typedef struct P3d_Mlod_Lod
{
    bool sp3x; // OFP's SP3X layout
    float resolution;
    uint32_t flags;
    P3d_Mlod_Point* points;
    size_t point_count;
    float (*normals)[3];
    size_t normal_count;
    P3d_Mlod_Face* faces;
    size_t face_count;
    P3d_Mlod_Tagg* taggs; // file order, without #EndOfFile#
    size_t tagg_count, tagg_cap;
    const uint8_t* end_tagg; // SP3X: the #EndOfFile# name field as stored
} P3d_Mlod_Lod;

typedef struct P3d_Mlod
{
    P3d_Mlod_Lod* lods;
    size_t lod_count;
    const uint8_t* default_path; // OFP: the optional 32 bytes after the last LOD, NULL when absent
} P3d_Mlod;

// ---- ODOL v28..75 ----

#define P3D_ODOL_MIN_VERSION 28
#define P3D_ODOL_MAX_VERSION 75

typedef struct P3d_Skeleton_Bone
{
    String_View name, parent;
} P3d_Skeleton_Bone;

typedef struct P3d_Skeleton
{
    String_View name;
    bool is_discrete;
    P3d_Skeleton_Bone* bones;
    size_t bone_count;
    String_View pivots_name; // obsolete (v41+)
} P3d_Skeleton;

typedef struct P3d_Model_Info
{
    uint32_t index;
    float mem_lod_sphere;
    float geo_lod_sphere;
    uint32_t remarks;
    uint32_t and_hints, or_hints;
    float aiming_center[3];
    uint8_t map_icon_color[4];
    uint8_t map_selected_color[4];
    float view_density;
    float bbox_min[3], bbox_max[3];
    float lod_density_coef;   // v70
    float draw_importance;    // v71
    float bbox_min_visual[3]; // v52
    float bbox_max_visual[3]; // v52
    float bounding_center[3];
    float geometry_center[3];
    float center_of_mass[3];
    float inv_inertia[3][3];
    bool auto_center;
    bool lock_auto_center;
    bool can_occlude;
    bool can_be_occluded;
    bool ai_covers;       // v73
    float ht_min, ht_max; // v42 (thermal)
    float af_max, mf_max; // v42
    float m_fact, t_body; // v43
    bool force_not_alpha; // v33
    int32_t sb_source;    // v37: 0 visual, 1 shadow volume, 2 explicit, 3 none, 4 visual ex
    bool prefer_shadow_volume; // v37
    float shadow_offset;       // v48
    bool animated;
    P3d_Skeleton skeleton;
    uint8_t map_type;
    float* mass_array;
    size_t mass_array_count;
    float mass, inv_mass;
    float armor, inv_armor;
    float explosion_shielding; // v72
    uint8_t geometry_simple;   // v53
    uint8_t geometry_phys;     // v54
    // LOD indices of the special LODs (255 = none)
    uint8_t memory, geometry, geometry_fire, geometry_view, geometry_view_pilot, geometry_view_gunner;
    int8_t unknown_i8;
    uint8_t geometry_view_cargo, land_contact, roadway, paths, hitpoints;
    uint32_t min_shadow;
    bool can_blend; // v38
    String_View property_class;
    String_View property_damage;
    bool property_frequent;
    String_View* unknown_strings; // v31
    size_t unknown_string_count;
    int32_t* preferred_shadow_volume_lod; // v57, per LOD
    int32_t* preferred_shadow_buffer_lod;
    int32_t* preferred_shadow_buffer_lod_visible;
    // The mass array as stored (written back while `mass_array` is unchanged).
    const uint8_t* mass_array_stored;
    size_t mass_array_stored_size;
    uint64_t mass_array_hash;
} P3d_Model_Info;

typedef enum P3d_Anim_Type
{
    P3D_ANIM_ROTATION,
    P3D_ANIM_ROTATION_X,
    P3D_ANIM_ROTATION_Y,
    P3D_ANIM_ROTATION_Z,
    P3D_ANIM_TRANSLATION,
    P3D_ANIM_TRANSLATION_X,
    P3D_ANIM_TRANSLATION_Y,
    P3D_ANIM_TRANSLATION_Z,
    P3D_ANIM_DIRECT,
    P3D_ANIM_HIDE,
} P3d_Anim_Type;

typedef struct P3d_Animation_Class
{
    P3d_Anim_Type type;
    String_View name, source;
    float min_phase, max_phase;
    float min_value, max_value;
    float period, init_phase;               // v56
    uint32_t source_address;                // 0 clamp, 1 loop, 2 mirror
    float angle0, angle1;                   // rotations
    float offset0, offset1;                 // translations
    float axis_pos[3], axis_dir[3];         // direct
    float axis_angle, axis_offset;          // direct
    float hide_value;                       // hide
    float unknown_hide;                     // hide, v55
} P3d_Animation_Class;

typedef struct P3d_Anim_Bone
{
    int32_t bone;                   // skeleton bone index, -1 none
    float axis_pos[3], axis_dir[3]; // not for direct/hide animations or bone -1
} P3d_Anim_Bone;

typedef struct P3d_Lod_Bones_Anims
{
    P3d_U32_List* bones; // per bone: animation class indices
    size_t bone_count;
} P3d_Lod_Bones_Anims;

typedef struct P3d_Animations
{
    P3d_Animation_Class* classes;
    size_t class_count;
    P3d_Lod_Bones_Anims* bones2anims; // per LOD
    size_t bones2anims_count;
    P3d_Anim_Bone** anims2bones; // per LOD, `class_count` entries each
    size_t anims2bones_count;
} P3d_Animations;

typedef struct P3d_Face_Data
{
    uint32_t header_face_count;
    uint32_t color;
    int32_t special;
    uint32_t or_hints;
    bool has_skeleton;    // v39
    int32_t vertex_count; // v51
    float face_area;      // v51
} P3d_Face_Data;

typedef struct P3d_Proxy
{
    String_View model;
    P3d_Matrix transform;
    int32_t sequence_id;
    int32_t named_selection;
    int32_t bone;
    int32_t section; // v40
} P3d_Proxy;

typedef struct P3d_Stage_Texture
{
    uint32_t render_flags; // material v5
    String_View texture;
    uint32_t stage;     // material v8
    bool use_world_env; // material v11
} P3d_Stage_Texture;

typedef struct P3d_Stage_Transform
{
    uint32_t uv_source;
    P3d_Matrix transform;
} P3d_Stage_Transform;

// A material embedded in the LOD (from the .rvmat at binarisation).
typedef struct P3d_Lod_Material
{
    String_View name;
    uint32_t version;
    float emissive[4];
    float ambient[4];
    float diffuse[4];
    float forced_diffuse[4];
    float specular[4];
    float specular2[4];
    float specular_power;
    int32_t pixel_shader;
    int32_t vertex_shader;
    int32_t main_light;
    int32_t fog_mode;
    String_View surface;        // v6
    uint32_t render_flag_count; // v4
    uint32_t render_flags;      // v4
    P3d_Stage_Texture* stage_textures;
    size_t stage_texture_count;
    P3d_Stage_Transform* stage_transforms;
    size_t stage_transform_count;
    P3d_Stage_Texture dummy_stage; // v10
} P3d_Lod_Material;

// A triangle or quad: indices into the LOD's vertices.
typedef struct P3d_Lod_Face
{
    uint8_t count; // 3 or 4
    uint32_t indices[4];
} P3d_Lod_Face;

typedef struct P3d_Lod_Section
{
    uint32_t face_start, face_end; // byte offsets into the face list (see p3d_section_faces)
    uint32_t min_bone, bone_count;
    uint32_t common_point_user_value;
    int16_t common_texture;
    uint32_t common_face_flags;
    int32_t material_index;
    String_View material; // when material_index is -1
    float* stages;        // v36
    size_t stage_count;
    float unknown_floats[11]; // v67, when present (collimator sights)
    bool has_unknown_floats;
} P3d_Lod_Section;

typedef struct P3d_Lod_Selection
{
    String_View name;
    uint32_t* faces;
    size_t face_count;
    bool is_sectional;
    int32_t* sections;
    size_t section_count;
    uint32_t* vertices;
    size_t vertex_count;
    const uint8_t* vertex_weights;
    size_t vertex_weight_count;
} P3d_Lod_Selection;

typedef struct P3d_Uv_Set
{
    bool discretized; // v45: i16 per coordinate spread over min..max
    float min_u, min_v;
    float max_u, max_v;
    size_t count;
    bool default_fill;
    const uint8_t* default_value; // one value, when default_fill
    const uint8_t* data;          // count values otherwise (4 bytes discretized, 8 as f32)
    size_t data_size;
} P3d_Uv_Set;

typedef struct P3d_Bone_Weights
{
    int32_t count;       // 0..4
    uint8_t pairs[4][2]; // (bone/selection index, weight 0..255)
} P3d_Bone_Weights;

typedef struct P3d_Vertex_Neighbour
{
    uint16_t pos_a;
    uint16_t unknown_a;
    P3d_Bone_Weights weights_a;
    uint16_t pos_b;
    uint16_t unknown_b;
    P3d_Bone_Weights weights_b;
} P3d_Vertex_Neighbour;

typedef struct P3d_Lod
{
    P3d_Proxy* proxies;
    size_t proxy_count;
    uint32_t* items;
    size_t item_count;
    P3d_U32_List* bone_links;
    size_t bone_link_count;
    uint32_t vertex_count; // v50
    uint32_t* clip_old;    // < v50
    size_t clip_old_count;
    float face_area; // v51
    int32_t or_hints, and_hints;
    float bbox_min[3], bbox_max[3];
    float bbox_center[3];
    float bbox_radius;
    String_View* textures;
    size_t texture_count;
    P3d_Lod_Material* materials;
    size_t material_count;
    uint32_t* edges_mlod;
    size_t edges_mlod_count;
    uint32_t* edges_vertex;
    size_t edges_vertex_count;
    P3d_Lod_Face* faces;
    size_t face_count;
    uint32_t sections_offset;
    P3d_Lod_Section* sections;
    size_t section_count;
    P3d_Lod_Selection* selections;
    size_t selection_count;
    P3d_Property* properties;
    size_t property_count;
    P3d_Frame* frames;
    size_t frame_count;
    uint32_t icon_color;
    uint32_t selected_color;
    uint32_t special;
    bool vertex_bone_ref_is_simple;
    uint32_t size_of_rest;
    uint32_t* clip; // v50
    size_t clip_count;
    P3d_Uv_Set* uv_sets; // the default set first
    size_t uv_set_count;
    float (*vertices)[3];
    size_t vertex_array_count;
    float (*normals)[3];
    size_t normal_count;
    float (*st)[2][3]; // tangent space (s, t) per vertex
    size_t st_count;
    P3d_Bone_Weights* vertex_bone_refs;
    size_t vertex_bone_ref_count;
    P3d_Vertex_Neighbour* neighbour_bone_refs;
    size_t neighbour_bone_ref_count;
    uint32_t unknown_end;  // v67
    uint8_t unknown_end2;  // v68
    size_t end;            // file offset where the body ended
} P3d_Lod;

typedef struct P3d_Odol
{
    uint32_t version;
    uint32_t app_id;    // v59
    String_View prefix; // v58
    float* resolutions;
    size_t lod_count;
    P3d_Model_Info info;
    bool has_anims;
    P3d_Animations animations;
    uint32_t* lod_start;
    uint32_t* lod_end;
    bool* use_defaults;
    P3d_Face_Data* face_defaults; // per LOD; stored only where use_defaults is false (zero elsewhere)
    P3d_Lod* lods;                // filled by the loader with read_lods, or one at a time with p3d_read_lod
    const uint8_t* data;          // the bytes LODs are read from (decompressed copy for LZSS-packed files)
    size_t size;
    size_t header_end; // where the header ends in `data` (LOD bodies follow)
    bool lzss_packed;  // the whole file was LZSS-compressed
} P3d_Odol;

// ---- ODOL v7 ----

typedef struct P3d_Odol7_Face
{
    uint32_t flags;
    int16_t texture;
    uint8_t count;
    uint16_t indices[4];
} P3d_Odol7_Face;

typedef struct P3d_Odol7_Section
{
    uint32_t face_start, face_end;
    uint32_t point_flags; // wiki: CommonPointsUserValue
    int16_t texture;
    uint32_t flags;
} P3d_Odol7_Section;

typedef struct P3d_Odol7_Selection
{
    String_View name;
    uint16_t* faces;
    size_t face_count;
    uint32_t unknown;
    bool sectional;
    uint32_t* face_offsets; // sectional: byte offsets of its faces' range
    size_t face_offset_count;
    uint32_t* sections; // sectional: the LOD sections it covers
    size_t section_count;
    uint16_t* vertices;
    size_t vertex_count;
    uint8_t* weights;
    size_t weight_count;
} P3d_Odol7_Selection;

typedef struct P3d_Odol7_Proxy
{
    String_View model;
    P3d_Matrix transform;
    int32_t sequence_id;
    int32_t named_selection;
} P3d_Odol7_Proxy;

typedef struct P3d_Odol7_Lod
{
    float resolution;
    uint32_t* vertex_flags;
    size_t vertex_flag_count;
    float (*uvs)[2];
    size_t uv_count;
    float (*points)[3];
    size_t point_count;
    float (*normals)[3];
    size_t normal_count;
    uint32_t or_hints, and_hints;
    float bbox_min[3], bbox_max[3];
    float center[3];
    float radius;
    String_View* textures;
    size_t texture_count;
    uint16_t* edges_mlod; // wiki "P3D Lod Edges": the MLOD index table
    size_t edges_mlod_count;
    uint16_t* edges_vertex; // per vertex: its entry in edges_mlod (empty in some LODs)
    size_t edges_vertex_count;
    P3d_Odol7_Face* faces;
    size_t face_count;
    uint32_t faces_size;
    P3d_Odol7_Section* sections;
    size_t section_count;
    P3d_Odol7_Selection* selections;
    size_t selection_count;
    P3d_Property* properties;
    size_t property_count;
    P3d_Frame* frames;
    size_t frame_count;
    uint32_t icon_color;
    uint32_t selected_color;
    uint32_t special;
    P3d_Odol7_Proxy* proxies;
    size_t proxy_count;
} P3d_Odol7_Lod;

typedef struct P3d_Odol7_Info
{
    uint32_t index;
    float mem_lod_sphere;
    float geo_lod_sphere;
    uint32_t remarks;
    uint32_t and_hints, or_hints;
    float aiming_center[3];
    uint8_t map_icon_color[4];
    uint8_t map_selected_color[4];
    float view_density;
    float bbox_min[3], bbox_max[3];
    float bounding_center[3];
    float geometry_center[3];
    float center_of_mass[3];
    float inv_inertia[3][3];
    bool auto_center;
    bool lock_auto_center;
    bool can_occlude;
    bool can_be_occluded;
    bool allow_animation;
    uint8_t map_type;
    float* mass_array;
    size_t mass_array_count;
    float mass, inv_mass;
    float armor, inv_armor;
    // LOD indices of the special LODs (255 = none)
    uint8_t memory, geometry, geometry_fire, geometry_view, geometry_view_pilot, geometry_view_gunner;
    int8_t unknown_i8;
    uint8_t geometry_view_cargo, land_contact, roadway, paths, hitpoints;
} P3d_Odol7_Info;

typedef struct P3d_Odol7
{
    uint32_t version;
    P3d_Odol7_Lod* lods;
    size_t lod_count;
    P3d_Odol7_Info info;
} P3d_Odol7;

// ---- any model ----

typedef enum P3d_Kind
{
    P3D_MLOD,
    P3D_ODOL,
    P3D_ODOL7,
} P3d_Kind;

typedef struct P3d_Model
{
    P3d_Kind kind;
    P3d_Mlod mlod;   // P3D_MLOD
    P3d_Odol odol;   // P3D_ODOL
    P3d_Odol7 odol7; // P3D_ODOL7
} P3d_Model;

// Reads any P3D by its signature; `read_lods` false leaves ODOL v28+ LOD bodies unread.
Arma_Error p3d_load(Arena* arena, const uint8_t* data, size_t size, bool read_lods, P3d_Model* out);
Arma_Error p3d_load_file(Arena* arena, const char* path, bool read_lods, P3d_Model* out);
// The resolutions of the model's LODs, in file order.
float* p3d_resolutions(const P3d_Model* m, Arena* arena, size_t* count);
/*
A readable name of a LOD resolution: graphical LODs by number ("1.000"), the special LODs by name ("Geometry",
"Memory", "View Cargo 2", "ShadowVolume 1000" ...).
*/
char* p3d_resolution_name(float res, Arena* arena);

// ---- MLOD ----

Arma_Error p3d_load_mlod(Arena* arena, const uint8_t* data, size_t size, P3d_Mlod* out);
// The first LOD with a resolution, or NULL.
P3d_Mlod_Lod* p3d_mlod_lod(const P3d_Mlod* m, float resolution);
// Number of used face vertices (the length of a UV set).
size_t p3d_corners(const P3d_Mlod_Lod* lod);
P3d_Tagg_Kind p3d_tagg_kind(uint8_t active, String_View name);

// A selection: one byte per point (0 = not selected, else weight (256 - b) / 255) and one per face.
typedef struct P3d_Selection
{
    const uint8_t* points;
    size_t point_count;
    const uint8_t* faces;
    size_t face_count;
} P3d_Selection;

// The selection data of a named selection, #Selected#, #Hide# or #Lock#; false when the size is not points + faces.
bool p3d_tagg_selection(const P3d_Mlod_Lod* lod, const P3d_Mlod_Tagg* t, P3d_Selection* out);
// The first named selection with a name (ignoring case, like the engine).
bool p3d_named_selection(const P3d_Mlod_Lod* lod, String_View name, P3d_Selection* out);
// The weight of a selection point byte: 0 is 0, else (256 - b) / 255.
float p3d_weight_from_byte(uint8_t b);
// The selection byte of a weight: 0 for 0, 1 for full weight, else 256 - round(w * 255).
uint8_t p3d_weight_to_byte(float w);
// A #Property# tagg: two NUL-padded 64-byte strings.
bool p3d_tagg_property(const P3d_Mlod_Tagg* t, String_View* name, String_View* value);
// The value of the first property with a name (ignoring case).
bool p3d_mlod_property(const P3d_Mlod_Lod* lod, String_View name, String_View* value);
// #Mass#: one f32 per point (copied, since tagg data need not be aligned).
bool p3d_tagg_mass(const P3d_Mlod_Lod* lod, const P3d_Mlod_Tagg* t, Arena* arena, float** masses, size_t* count);
// #UVSet#: the set id and one (u, v) per used vertex of each face.
bool p3d_tagg_uv_set(const P3d_Mlod_Tagg* t, Arena* arena, uint32_t* id, float (**uvs)[2], size_t* count);
// #SharpEdges#: pairs of point indices.
bool p3d_tagg_sharp_edges(const P3d_Mlod_Tagg* t, Arena* arena, uint32_t (**edges)[2], size_t* count);
// #Animation#: a time (phase) and a position per point.
bool p3d_tagg_animation(const P3d_Mlod_Lod* lod, const P3d_Mlod_Tagg* t, Arena* arena, float* time, float (**positions)[3]);

Arma_Error p3d_write_mlod(const P3d_Mlod* m, Arena* arena, uint8_t** out, size_t* size);
// A named selection (or #Selected#, #Hide#, #Lock#) from per-point weights (0..1) and selected faces.
P3d_Mlod_Tagg p3d_make_selection_tagg(Arena* arena, String_View name, const float* point_weights, size_t point_count,
                                      const bool* faces, size_t face_count);
Arma_Error p3d_make_property_tagg(Arena* arena, String_View name, String_View value, P3d_Mlod_Tagg* out);
P3d_Mlod_Tagg p3d_make_mass_tagg(Arena* arena, const float* masses, size_t count);
P3d_Mlod_Tagg p3d_make_uv_set_tagg(Arena* arena, uint32_t id, const float (*uvs)[2], size_t count);
P3d_Mlod_Tagg p3d_make_sharp_edges_tagg(Arena* arena, const uint32_t (*edges)[2], size_t count);

// ---- ODOL v28..75 ----

/*
Parses the header and, if `read_lods`, every LOD body. A file that is a byte followed by "ODOL" is an
LZSS-packed ODOL (unknown size) and is unpacked first. Strings borrow from `data` (or from `o->data`).
*/
Arma_Error p3d_load_odol(Arena* arena, const uint8_t* data, size_t size, bool read_lods, P3d_Odol* out);
// Reads LOD `index` at its start address.
Arma_Error p3d_read_lod(const P3d_Odol* o, size_t index, Arena* arena, P3d_Lod* out);
// The index of the first LOD with a resolution, -1 if none.
int64_t p3d_odol_lod_index(const P3d_Odol* o, float resolution);
// Packed normal: three signed 10-bit fields, scaled by -1/511.
void p3d_unpack_normal(int32_t v, float out[3]);
// The (u, v) of every vertex of a UV set.
float (*p3d_uv_coords(const P3d_Uv_Set* u, Arena* arena))[2];
/*
The faces of each section as a range [start, end) of `l->faces` (two entries per section); false for a section
whose byte offsets do not fall between faces. Offsets count one index-sized slot for the vertex count and one
per vertex (2 bytes before v69, 4 from it).
*/
bool p3d_section_faces(const P3d_Lod* l, uint32_t version, Arena* arena, size_t (**ranges)[2]);
// The first named selection with a name (ignoring case).
P3d_Lod_Selection* p3d_lod_selection(const P3d_Lod* l, String_View name);
// The value of a named property (ignoring case).
bool p3d_lod_property(const P3d_Lod* l, String_View name, String_View* value);

Arma_Error p3d_write_odol(const P3d_Odol* o, Arena* arena, uint8_t** out, size_t* size);

// ---- ODOL v7 ----

Arma_Error p3d_load_odol7(Arena* arena, const uint8_t* data, size_t size, P3d_Odol7* out);

#endif // ARMA_P3D_H
