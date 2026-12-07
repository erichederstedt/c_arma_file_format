/*
WRP terrains: OPRW (binarised; Arma v12+ and OFP v2/v3), 8WVR (editable Arma terrain, what Terrain Builder
exports) with its 9VBW (VBS) and 0WZD (DayZ) variants, 4WVR (editable OFP terrain) and 1WVR (the CWC demo's).
`wrp_load` reads any of them by its signature. Strings and some grids borrow from the loaded bytes.

OPRW v12+: binarised terrains of Arma and later (Arma 3 ships v25). OFP's v2 and v3 are read into the same
structure. Little endian. Compressed blocks are LZSS (< v23) or LZO (>= v23), raw below 1024 bytes. The whole file
may also be LZSS-packed (then it does not start with "OPRW").

    "OPRW" u32 version, v25: u32 app id
    u32 layer x, y (cells of the texture layer), u32 map x, y (terrain grid), f32 layer cell size
    quad tree u16 geography (layer), quad tree u8 sound map (size from the game config: see sound_map_side)
    u32 count + vec3 mountain peaks
    quad tree u16 material index (layer)
    < v21: compressed u16 random (layer); v18: compressed u8 grass (map); v22: compressed u8 primary texture (map)
    compressed f32 elevation (map)
    u32 count + materials (cstring rvmat, u8 major)
    u32 count + cstring models
    v15: u32 count + entities (cstring class, cstring model, vec3 position, u32 object id)
    quad tree u32 object offsets (layer), u32 objects size
    quad tree u32 map object offsets (layer), u32 map info size
    compressed u8 persistent (layer), compressed u8 subdivision hints (map)
    u32 max object id, u32 road net size
    per layer cell: u32 count + road links (u16 n, n vec3, v24: n u8 types, u32 flags,
                                             v16: cstring model, 4 * vec3 transform)
    objects size / 60 * object (u32 id, u32 model index, 4 * vec3 transform, v14: u32 shape params)
    map infos to the end: u32 type, then data by type (see Wrp_Map_Info)

OPRW v2 (OFP retail: Abel, Cain, Eden, Intro) and v3 (later OFP terrains, e.g. Noe). No specification was at hand:
this layout was worked out from the CWA terrains, which all parse exactly to their end. Compressed blocks are LZSS
with no count before them.

    "OPRW" u32 version, v3: u32 layer x, y, map x, y (v2: always 256)
    compressed u32 geography (layer), compressed u8 sound map (layer)
    u32 count + vec3 mountain peaks
    compressed u16 material index (layer), compressed 4 bytes per cell (layer: random)
    compressed f32 elevation (map)
    u32 count + materials (cstring texture, u8 major), u32 count + cstring models
    objects (u32 id, u32 model index, 4 * vec3 transform) until an id of 0xFFFFFFFF

Quad trees: OPRW stores some per-cell grids as quad trees: a bool (the root is a node) then the root. A node is a
u16 bit mask and 16 children in 4 x 4 order (bit i set: child i is a node, else a 4-byte leaf). A leaf holds the
lowest block of the grid: 2 x 2 bytes, 2 x 1 u16 or one u32. A leaf above the lowest level fills its whole area
with that block repeated, which is how uniform regions are stored compactly. The tree covers a square of side
2^(2 * levels + leaf bits) cells, the smallest that holds the grid.

8WVR: editable Arma terrain. Little endian, no compression.

    "8WVR" u32 layer x, y, u32 map x, y, f32 layer cell size
    map x * y * f32 elevation, layer x * y * u16 material index
    u32 material count, per material: strings (u32 length + chars) until a 0 length
    objects to the end: 4 * vec3 transform, u32 id, u32 length + model path
    (the last object is a dummy with an empty model and NaN transform)

Chernarus (Arma 2 samples) has no dummy: its last object is followed by 12 zero bytes. Zero bytes too few for an
object at the end are kept in `trailer` and written back. Two variants from the wiki, with no sample files:
- 9VBW (VBS, Visitor 4): several material layers, each a material count and materials as above, ended by a layer
  of 0 materials. The first layer is `materials`, the others `extra_layers`. Names may include their 0 byte; they
  are kept as stored.
- 0WZD (DayZ Terrain Builder, persistent object ids): 8WVR with another signature.

4WVR: editable OFP terrain (WrpTool, Visitor 2). Little endian, no compression. From the wiki only: no sample
files exist in the game data, and Arma 3's Binarize no longer loads 4WVR.

    "4WVR" u32 x, y (256)
    x * y elevations, x * y u16 texture index (1..511; index 0 is never used)
    512 * 32-byte texture names (ASCIIZ; the first empty one ends the list)
    128-byte objects to the end: 4 * vec3 transform, u32 id, 76-byte model name

The wiki is unsure of the elevation type ("CompressedFloats", "in centimetres", `height = value * 0.05`). Both
readings are read: signed 16-bit units of 0.05 m (I16), or f32 metres (F32). The two cannot be told apart by the
file size (they differ by 1024 objects), so the loader picks the layout whose texture table and object names read
as text, preferring I16. Elevations are kept in metres either way.

1WVR: the CWC demo's terrain, 128 x 128, with u16 elevations (as above) and texture indices, 256 texture names
that may repeat and have gaps, 64-byte objects without ids, and road nets after the objects:

    "1WVR" u32 x, y
    x * y i16 elevation, x * y u16 texture index (0-based), 256 * 32-byte texture names
    64-byte objects: vec3 position in cells (y relative to the ground), f32 heading in degrees, 48-byte model
    nets: 24-byte name, 5 * u32, u32 type, vec3, f32 scale, then subnets until x = y = 0
          (subnet: f32 x, y, vec3, f32 stepping, 2 * u32); the last net is "EndOfNets" with no subnets

Nothing says where the objects end and the nets begin: a 64-byte record whose bytes 16.. hold a model name (ending
in .p3d) is an object, else one whose first 24 bytes hold a name is a net. Names in fixed-size records are kept up
to their first 0 byte.

Writing, in the layout a terrain was loaded from: 8WVR, 4WVR and 1WVR field by field. OPRW in its `version`'s
layout. Quad trees and compressed grids that are unchanged since loading (by a hash of their content) keep their
stored bytes, so a loaded file comes back byte for byte. Changed ones are encoded again: quad trees in their
smallest form (`wrp_write_quad_tree`), which is what BI writes (every quad tree of the game's terrains comes out
byte for byte, with the object offset trees padded with 0xFFFFFFFF outside the grid and the others with 0); grids
compressed as `write_compressed` does (LZSS before v23, LZO from v23; neither byte-identical to BI's compressors,
both read back the same). The byte sizes before the objects, the map infos and the road net are recomputed. The
object offsets and `max_object_id` are written as they are: after changing objects, keep them consistent.
*/

#ifndef ARMA_WRP_H
#define ARMA_WRP_H

#include "arma/common.h"

typedef float Wrp_Matrix[4][3]; // rows: aside, up, dir, position

// ---- OPRW ----

#define WRP_OPRW_MIN_VERSION 12
#define WRP_OPRW_MAX_VERSION 25

typedef struct Wrp_Material
{
    String_View name;
    uint8_t major;
} Wrp_Material;

typedef struct Wrp_Entity
{
    String_View class_name;
    String_View model;
    float position[3];
    uint32_t object_id;
} Wrp_Entity;

typedef struct Wrp_Road_Link
{
    float (*positions)[3];
    size_t position_count;
    uint8_t* types;       // v24: one per position
    uint32_t flags;       // wiki "Flags[4]" (it puts them before the types; the data says after). Not an object id.
    String_View model;    // v16
    Wrp_Matrix transform; // v16
} Wrp_Road_Link;

typedef struct Wrp_Road_Cell
{
    Wrp_Road_Link* links;
    size_t count;
} Wrp_Road_Cell;

typedef struct Wrp_Object
{
    uint32_t id;
    uint32_t model_index; // into `models`
    Wrp_Matrix transform;
    uint32_t shape_params; // v14
} Wrp_Object;

// The layouts of map (2D) symbols. Which types use which layout comes from the data.
typedef enum Wrp_Map_Layout
{
    WRP_MAP_NONE, // the type has no known layout
    WRP_MAP_POINT,
    WRP_MAP_BOX,
    WRP_MAP_BOX_COLOR,
    WRP_MAP_AREA,
    WRP_MAP_RECT,
    WRP_MAP_LINE,
    WRP_MAP_POLYGON,
} Wrp_Map_Layout;

typedef struct Wrp_Map_Info
{
    uint32_t type;
    Wrp_Map_Layout layout; // must be `wrp_map_layout(type)` for writing
    union
    {
        struct
        {
            uint32_t object_id;
            float x, y;
        } point;
        struct
        {
            uint32_t object_id;
            float corners[4][2];
        } box;
        struct
        {
            uint32_t object_id;
            float corners[4][2];
            uint8_t color[4];
        } box_color;
        struct
        {
            uint32_t color, indicator;
            float floats[4];
        } area;
        struct
        {
            uint32_t object_id;
            float floats[4];
        } rect;
        struct
        {
            uint32_t object_id;
            float line[6];
            uint8_t unknown;
        } line;
        struct
        {
            uint32_t object_id;
            float (*points)[2];
            size_t point_count;
        } polygon;
    } data;
} Wrp_Map_Info;

// The layout of a map info type.
Wrp_Map_Layout wrp_map_layout(uint32_t type);

// The blocks of an OPRW whose stored bytes are kept: quad trees and compressed grids.
typedef enum Wrp_Oprw_Block
{
    WRP_BLOCK_GEOGRAPHY,
    WRP_BLOCK_SOUND_MAP,
    WRP_BLOCK_MATERIAL_INDEX,
    WRP_BLOCK_RANDOM,
    WRP_BLOCK_GRASS,
    WRP_BLOCK_PRIMARY_TEXTURE,
    WRP_BLOCK_ELEVATION,
    WRP_BLOCK_OBJECT_OFFSETS,
    WRP_BLOCK_MAP_OBJECT_OFFSETS,
    WRP_BLOCK_PERSISTENT,
    WRP_BLOCK_SUBDIVISION_HINTS,
    WRP_BLOCK_COUNT,
} Wrp_Oprw_Block;

// A block's bytes in the file and a hash of what they decoded to (see `wrp_write_oprw`).
typedef struct Wrp_Stored_Block
{
    bool kept;
    const uint8_t* data;
    size_t size;
    uint64_t hash;
} Wrp_Stored_Block;

typedef struct Wrp_Oprw
{
    uint32_t version;
    uint32_t app_id; // v25
    size_t layer_x, layer_y;
    size_t map_x, map_y;
    float layer_cell_size;
    uint32_t* geography;   // layer, row-major: u16 values (see Wrp_Geography) from v12, u32 in OFP
    uint8_t* sound_map;    // sound_map_side squared, row-major
    size_t sound_map_side; // the side its quad tree covers: the layer times a coefficient from the game config
    float (*mountains)[3];
    size_t mountain_count;
    uint16_t* material_index; // layer, into `materials`
    uint8_t* random;          // < v21: u16 per layer cell; OFP: 4 bytes per cell
    uint8_t* grass;           // v18: map
    uint8_t* primary_texture; // v22: map
    float* elevation;         // map, row-major
    Wrp_Material* materials;
    size_t material_count;
    String_View* models;
    size_t model_count;
    Wrp_Entity* entities; // v15
    size_t entity_count;
    uint32_t* object_offsets; // layer
    uint32_t objects_size;
    uint32_t* map_object_offsets; // layer
    uint32_t map_info_size;
    uint8_t* persistent;        // layer
    uint8_t* subdivision_hints; // map
    uint32_t max_object_id;
    uint32_t road_net_size;
    Wrp_Road_Cell* road_net; // per layer cell
    Wrp_Object* objects;
    size_t object_count;
    Wrp_Map_Info* map_infos;
    size_t map_info_count;
    const uint8_t* data; // what was parsed (decompressed copy for LZSS-packed files)
    size_t size;
    bool lzss_packed; // the whole file was LZSS-compressed
    Wrp_Stored_Block stored[WRP_BLOCK_COUNT]; // as loaded, for writing unchanged blocks back as they were
} Wrp_Oprw;

// The bits of a geography value.
typedef struct Wrp_Geography
{
    uint8_t min_water_depth; // 2 bits
    bool full;
    bool forest;
    bool road;
    uint8_t max_water_depth;  // 2 bits
    uint8_t how_many_objects; // 2 bits
    uint8_t how_many_hard;    // 2 bits
    uint8_t gradient;         // 3 bits
    bool some_roadway;
    bool some_objects;
} Wrp_Geography;

Wrp_Geography wrp_geography(uint32_t value);

Arma_Error wrp_load_oprw(Arena* arena, const uint8_t* data, size_t size, Wrp_Oprw* out);
Arma_Error wrp_write_oprw(const Wrp_Oprw* o, Arena* arena, uint8_t** out, size_t* size);
// The elevation at grid point (x, y), row-major as stored.
float wrp_elevation_at(const Wrp_Oprw* o, size_t x, size_t y);

/*
Expands a quad tree of 1, 2 or 4-byte elements into a row-major grid of `size_x * size_y` (NULL on error, recorded
in the reader).
*/
void* wrp_read_quad_tree(Reader* r, size_t elem_size, size_t size_x, size_t size_y, Arena* arena);
/*
A u8 quad tree whose grid size is not known from the file (the sound map: its size is the layer size times a
coefficient from the game config). The grid is taken as the square the tree's depth covers.
*/
uint8_t* wrp_read_quad_tree_natural(Reader* r, Arena* arena, size_t* side);
/*
Writes a grid as a quad tree in its smallest form: a region becomes a leaf when its block repeats over all of it.
Cells of the tree's square outside the grid count as `pad`.
*/
Arma_Error wrp_write_quad_tree(Writer* w, const void* grid, size_t elem_size, size_t size_x, size_t size_y, uint32_t pad);

// ---- 8WVR, 9VBW, 0WZD ----

typedef enum Wrp_Wvr8_Kind
{
    WRP_WVR8, // "8WVR"
    WRP_VBW9, // "9VBW"
    WRP_WZD0, // "0WZD"
} Wrp_Wvr8_Kind;

extern const char* const WRP_WVR8_MAGICS[3];

typedef struct Wrp_Wvr8_Object
{
    Wrp_Matrix transform;
    uint32_t id;
    String_View model;
} Wrp_Wvr8_Object;

// One material: its names (usually one; none for no material).
typedef struct Wrp_Names
{
    String_View* names;
    size_t count;
} Wrp_Names;

typedef struct Wrp_Material_Layer
{
    Wrp_Names* materials;
    size_t count;
} Wrp_Material_Layer;

typedef struct Wrp_Wvr8
{
    Wrp_Wvr8_Kind kind;
    size_t layer_x, layer_y;
    size_t map_x, map_y;
    float layer_cell_size;
    float* elevation;
    uint16_t* material_index;
    Wrp_Names* materials;
    size_t material_count;
    Wrp_Material_Layer* extra_layers; // 9VBW: the material layers after the first
    size_t extra_layer_count;
    Wrp_Wvr8_Object* objects; // with the trailing dummy
    size_t object_count;
    const uint8_t* trailer; // zero bytes after the objects, too few for one (Chernarus)
    size_t trailer_size;
} Wrp_Wvr8;

// The variant a signature names, if it is one of 8WVR, 9VBW, 0WZD.
bool wrp_wvr8_kind(const uint8_t* data, size_t size, Wrp_Wvr8_Kind* kind);
Arma_Error wrp_load_wvr8(Arena* arena, const uint8_t* data, size_t size, Wrp_Wvr8* out);
Arma_Error wrp_write_wvr8(const Wrp_Wvr8* e, Arena* arena, uint8_t** out, size_t* size);

// ---- 4WVR, 1WVR ----

#define WRP_WVR4_TEXTURES 512
#define WRP_WVR1_TEXTURES 256
#define WRP_WVR_NAME_SIZE 32
#define WRP_WVR4_OBJECT_SIZE 128
#define WRP_WVR4_MODEL_SIZE 76
#define WRP_WVR1_RECORD_SIZE 64
#define WRP_WVR1_MODEL_SIZE 48
#define WRP_WVR1_NET_NAME_SIZE 24
#define WRP_WVR_ELEVATION_STEP 0.05f // metres per unit of a 16-bit elevation
#define WRP_WVR1_END_OF_NETS "EndOfNets"

typedef enum Wrp_Elevation_Encoding
{
    WRP_ELEVATION_I16, // signed units of 0.05 m
    WRP_ELEVATION_F32, // metres
} Wrp_Elevation_Encoding;

typedef struct Wrp_Wvr4_Object
{
    Wrp_Matrix transform;
    uint32_t id;
    String_View model;
} Wrp_Wvr4_Object;

typedef struct Wrp_Wvr4
{
    size_t size_x, size_y;
    Wrp_Elevation_Encoding encoding;
    float* elevation;         // metres, row-major
    uint16_t* texture_index;  // into `textures`
    String_View* textures;    // WRP_WVR4_TEXTURES entries when loaded; "" for unused
    size_t texture_count;
    Wrp_Wvr4_Object* objects;
    size_t object_count;
} Wrp_Wvr4;

typedef struct Wrp_Wvr1_Object
{
    float position[3]; // in cells (x 50 m); y is relative to the ground
    float heading;     // degrees, clockwise
    String_View model;
} Wrp_Wvr1_Object;

typedef struct Wrp_Wvr1_Subnet
{
    float x, y; // in cells
    float point[3];
    float stepping;
    uint32_t unknown[2];
} Wrp_Wvr1_Subnet;

typedef struct Wrp_Wvr1_Net
{
    String_View name; // the road texture, or WRP_WVR1_END_OF_NETS for the last
    uint32_t unknown[5];
    uint32_t type; // 0, 1 or 2
    float point[3];
    float scale;
    Wrp_Wvr1_Subnet* subnets;
    size_t subnet_count;
} Wrp_Wvr1_Net;

typedef struct Wrp_Wvr1
{
    size_t size_x, size_y;
    float* elevation;        // metres, row-major
    uint16_t* texture_index; // into `textures`
    String_View* textures;   // WRP_WVR1_TEXTURES entries when loaded; "" for gaps
    size_t texture_count;
    Wrp_Wvr1_Object* objects;
    size_t object_count;
    Wrp_Wvr1_Net* nets; // the last one is "EndOfNets"
    size_t net_count;
} Wrp_Wvr1;

Arma_Error wrp_load_wvr4(Arena* arena, const uint8_t* data, size_t size, Wrp_Wvr4* out);
Arma_Error wrp_write_wvr4(const Wrp_Wvr4* e, Arena* arena, uint8_t** out, size_t* size);
Arma_Error wrp_load_wvr1(Arena* arena, const uint8_t* data, size_t size, Wrp_Wvr1* out);
// Writes the nets as they are, adding the closing "EndOfNets" when the list does not end with it.
Arma_Error wrp_write_wvr1(const Wrp_Wvr1* e, Arena* arena, uint8_t** out, size_t* size);
/*
An OPRW terrain as a 4WVR: elevation, texture (material) grid and objects. OFP terrains (v2/v3) carry over whole;
later ones only when their texture and elevation grids are the same size and they have at most 511 materials with
names under 32 characters.
*/
Arma_Error wrp_wvr4_from_oprw(const Wrp_Oprw* o, Wrp_Elevation_Encoding encoding, Arena* arena, Wrp_Wvr4* out);
// The elevation at grid point (x, y), in metres.
float wrp_wvr4_elevation_at(const Wrp_Wvr4* w, size_t x, size_t y);

// ---- any terrain ----

typedef enum Wrp_Kind
{
    WRP_OPRW,
    WRP_WVR8_FAMILY, // 8WVR, 9VBW or 0WZD (see Wrp_Wvr8.kind)
    WRP_WVR4,
    WRP_WVR1,
} Wrp_Kind;

typedef struct Wrp
{
    Wrp_Kind kind;
    Wrp_Oprw oprw;
    Wrp_Wvr8 wvr8;
    Wrp_Wvr4 wvr4;
    Wrp_Wvr1 wvr1;
} Wrp;

Arma_Error wrp_load(Arena* arena, const uint8_t* data, size_t size, Wrp* out);
Arma_Error wrp_load_file(Arena* arena, const char* path, Wrp* out);
Arma_Error wrp_write(const Wrp* w, Arena* arena, uint8_t** out, size_t* size);

#endif // ARMA_WRP_H
