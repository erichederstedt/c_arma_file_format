/*
PBO archives (and EBO, their encrypted variant).

Layout: a header of entries, each `name: asciiz, method: u32, original_size: u32, reserved: u32,
timestamp: u32, data_size: u32`. The first entry may be the product entry (empty name, method 'Vers')
followed by `key\0value\0` property pairs ending with an empty key. An entry with an empty name ends the
header. The entries' data follows in header order. Arma PBOs end with a 0 byte and the SHA1 of everything
before it, OFP: Elite (Xbox) PBOs with a 0 byte and a u32 checksum; OFP PBOs have no trailer. An entry is
compressed (BI's LZSS) when its method is 'Cprs' and its two sizes differ.

EBOs share the product entry and properties in plain text; the rest of the header is encrypted. Loading an EBO
gives the properties with `encrypted = true` and no entries.

Everything a `Pbo` owns comes from the arena given to `pbo_load` / `pbo_open`; `pbo_close` only unmaps a file
opened with `pbo_open`.
*/

#ifndef ARMA_PBO_H
#define ARMA_PBO_H

#include "arma/common.h"

// The packing method field, compared as a little-endian u32 of the stored 4 bytes.
#define PBO_METHOD_STORED 0u
#define PBO_METHOD_COMPRESSED 0x43707273u // "srpC" on disk, "Cprs" as an integer
#define PBO_METHOD_PRODUCT 0x56657273u    // "sreV" on disk
#define PBO_METHOD_ENCRYPTED 0x456e6372u  // "rcnE" on disk

typedef struct Pbo_Entry
{
    String_View name;       // as stored: backslash separated, original case
    uint32_t method;
    uint32_t original_size; // unpacked size; 0 when stored
    uint32_t reserved;      // called "offset" by some tools; normally 0
    uint32_t timestamp;
    uint32_t data_size;     // bytes in the file
    size_t data_offset;     // start of the data in `Pbo.data`
} Pbo_Entry;

typedef struct Pbo_Property
{
    String_View key, value;
} Pbo_Property;

typedef struct Pbo_Lookup
{
    String_View key; // normalised (lowercase, backslash) name
    size_t index;
} Pbo_Lookup;

typedef struct Pbo
{
    uint8_t* data; // the whole file; borrowed, or mapped when opened with `pbo_open`
    size_t size;
    Pbo_Property* properties;
    size_t property_count;
    Pbo_Entry* entries;
    size_t entry_count;
    bool has_product_entry;
    Pbo_Entry product_entry; // the 'Vers' entry, if present (its fields are kept for writing)
    size_t header_size;      // bytes up to and including the terminating entry
    size_t data_end;         // end of the last entry's data
    uint8_t hash[20];        // SHA1 stored at the end (Arma PBOs)
    bool has_hash;
    bool has_elite_checksum;
    uint32_t elite_checksum; // OFP: Elite trailer (kept as stored; how it is computed is not documented)
    Pbo_Entry terminator;    // the empty entry that ends the header (some tools put values in it)
    bool encrypted;          // EBO: only `properties` could be read
    bool mapped;
    Pbo_Lookup* lookup;      // sorted by key; the first of duplicate names only, like the game
    size_t lookup_count;
} Pbo;

/*
Parses a PBO held in memory. `data` must outlive the result: entry names and stored entry data point into it.
*/
Arma_Error pbo_load(Arena* arena, uint8_t* data, size_t size, Pbo* out);
// Memory-maps a PBO or EBO file and parses it. Call `pbo_close` to unmap.
Arma_Error pbo_open(Arena* arena, const char* path, Pbo* out);
void pbo_close(Pbo* p);

// Lowercases and converts '/' to '\', the form the game uses for lookups.
String_View pbo_normalize_path(Arena* arena, String_View path);

bool pbo_property(const Pbo* p, const char* key, String_View* value);
// The "prefix" property: the virtual folder the PBO's entries live in (e.g. `a3\map_altis`).
String_View pbo_prefix(const Pbo* p);

/*
Finds an entry by path, ignoring case and slash direction. The path may be relative to the PBO or include
its prefix. NULL when absent.
*/
Pbo_Entry* pbo_find(const Pbo* p, String_View path);
// An entry of a normalised key (no leading backslash), NULL when absent.
Pbo_Entry* pbo_find_normalized(const Pbo* p, String_View key);

// 'Cprs' with differing sizes (an entry whose sizes match is stored as is, whatever its method says).
bool pbo_is_compressed(const Pbo_Entry* e);
// The bytes stored in the file for an entry (still compressed if it is compressed). Borrowed from `p->data`.
uint8_t* pbo_entry_bytes(const Pbo* p, const Pbo_Entry* e);
// An entry's contents, decompressed, in a new allocation of `arena`.
Arma_Error pbo_read_entry(const Pbo* p, const Pbo_Entry* e, Arena* arena, uint8_t** out, size_t* size);
// Finds an entry by path and returns its decompressed contents.
Arma_Error pbo_read_file(const Pbo* p, String_View path, Arena* arena, uint8_t** out, size_t* size);
// Checks the SHA1 at the end of the file. False if there is no hash or it does not match.
bool pbo_verify_hash(const Pbo* p);

/*
Writing. `pbo_save` writes a loaded PBO back: the header exactly as it was read (product entry, properties,
entries and terminator with all their fields), the stored entry data, and for Arma PBOs the 0 byte and a
freshly computed SHA1. A PBO loaded and saved unchanged comes back byte-identical.

`pbo_pack` builds a new PBO from files: product entry and properties when there are any, entries in the order
given (optionally LZSS-compressed, when that makes them smaller), and the SHA1 trailer unless `hash` is off.
*/
Arma_Error pbo_write_header(const Pbo* p, Arena* arena, uint8_t** out, size_t* size);
Arma_Error pbo_save(const Pbo* p, Arena* arena, uint8_t** out, size_t* size);

typedef struct Pbo_Pack_File
{
    String_View name; // path inside the PBO, backslash separated
    const uint8_t* data;
    size_t size;
    uint32_t timestamp;
    bool compress;    // store LZSS-compressed (OFP-style); Arma tools normally store files as they are
} Pbo_Pack_File;

typedef struct Pbo_Pack_Options
{
    const Pbo_Property* properties; // written after a product entry when not empty (put "prefix" here)
    size_t property_count;
    bool hash;                      // the Arma SHA1 trailer
} Pbo_Pack_Options;

Arma_Error pbo_pack(const Pbo_Pack_File* files, size_t count, const Pbo_Pack_Options* options, Arena* arena,
                    uint8_t** out, size_t* size);

#endif // ARMA_PBO_H
