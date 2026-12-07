/*
Shared building blocks of every format: errors, a bounds-checked reader, a writer, BI's LZSS and LZO
compression and their "compressed block" conventions, and the locations of the game data used by tests.
*/

#ifndef ARMA_COMMON_H
#define ARMA_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "arma/utils/arena.h"
#include "arma/utils/string_view.h"

// ---- errors ----

typedef enum Arma_Error
{
    ARMA_OK = 0,
    ARMA_ERR_UNEXPECTED_EOF,       // tried to read past the end of the data
    ARMA_ERR_BAD_MAGIC,            // the file does not start with the expected signature
    ARMA_ERR_UNSUPPORTED_VERSION,  // the signature matched, but the version is not handled
    ARMA_ERR_INVALID_DATA,         // a value is out of range or contradicts another value
    ARMA_ERR_CHECKSUM_MISMATCH,    // a stored checksum or hash does not match the data
    ARMA_ERR_DECOMPRESSION_FAILED, // LZSS/LZO stream is corrupt
    ARMA_ERR_ENCRYPTED,            // the data is encrypted (EBO) and cannot be read
    ARMA_ERR_NOT_FOUND,            // a requested entry or file does not exist
    ARMA_ERR_UNSUPPORTED_FEATURE,  // valid data using a feature this library does not implement
    ARMA_ERR_IO,                   // the operating system failed to read or write a file
    ARMA_ERR_COUNT,
} Arma_Error;

// "Unexpected_EOF", "Bad_Magic" ... (the names the Odin library printed, kept for the corpus reports).
const char* arma_error_name(Arma_Error e);

// Returns from the calling function when `expr` (an Arma_Error) is not ARMA_OK.
#define TRY(expr) \
    do { \
        Arma_Error try__err = (expr); \
        if (try__err != ARMA_OK) return try__err; \
    } while (0)

// Reads a whole file into the arena. ARMA_ERR_NOT_FOUND when it does not exist, ARMA_ERR_IO on other failures.
Arma_Error arma_read_file(Arena* arena, const char* path, uint8_t** data, size_t* size);

// ---- reader ----

/*
A bounds-checked little-endian cursor over an in-memory buffer.

Errors are sticky: the first failed read records `err`, and from then on every read returns a zero value and
does nothing. Parsers read a group of fields and check `r->err` once, instead of checking every field. Strings
and byte slices returned by the reader point into `data` and live as long as it does.

`version`, `lzo` and `compression_flag` give the context that BI's "compressed array" reads need, set by the
format being parsed (ODOL, OPRW, BMTR ...).
*/
typedef struct Reader
{
    uint8_t* data;
    size_t len;
    size_t pos;
    Arma_Error err;
    uint32_t version;
    bool lzo;              // compressed blocks use LZO instead of LZSS
    bool compression_flag; // each compressed block is preceded by a bool saying whether it is compressed
} Reader;

Reader reader_make(uint8_t* data, size_t len);
void reader_fail(Reader* r, Arma_Error e); // records an error; only the first one is kept
size_t reader_remaining(Reader* r);
bool reader_at_end(Reader* r);

// The next `n` bytes (pointing into the buffer), or NULL with an error recorded when there are fewer.
uint8_t* reader_take(Reader* r, size_t n);
void reader_skip(Reader* r, size_t n);
void reader_seek(Reader* r, size_t pos);

uint8_t read_u8(Reader* r);
int8_t read_i8(Reader* r);
uint16_t read_u16(Reader* r);
int16_t read_i16(Reader* r);
uint32_t read_u24(Reader* r);
uint32_t read_u32(Reader* r);
int32_t read_i32(Reader* r);
uint64_t read_u64(Reader* r);
int64_t read_i64(Reader* r);
float read_f32(Reader* r);
double read_f64(Reader* r);
bool read_bool(Reader* r);
void read_vec3(Reader* r, float out[3]);

// A NUL-terminated string; the terminator is consumed but not part of the result.
String_View read_cstring(Reader* r);
// Exactly `n` bytes, cut at the first NUL if there is one.
String_View read_fixed_string(Reader* r, size_t n);
// Reads `strlen(magic)` bytes and records ARMA_ERR_BAD_MAGIC if they differ.
bool reader_expect_magic(Reader* r, const char* magic);
bool reader_peek_magic(Reader* r, const char* magic);
// BI "compact integer": 7 bits per byte, low bits first, high bit set when another byte follows.
uint32_t read_compact_int(Reader* r);

/*
Validates an element count against the bytes left, so a corrupt count cannot cause a huge allocation.
`min_elem_size` is the fewest bytes one element can take in the input. Returns 0 with an error recorded when
the count is impossible.
*/
size_t reader_check_count(Reader* r, int64_t count, size_t min_elem_size);
// Reads a u32 element count and validates it with `reader_check_count`.
size_t read_count(Reader* r, size_t min_elem_size);

// Copies `n` plain-data elements of `elem_size` bytes (little-endian layout) into the arena. NULL when n is 0.
void* reader_read_array(Reader* r, size_t n, size_t elem_size, Arena* arena);
// Reads a u32 count, then that many elements; the count goes to `count`.
void* reader_read_counted_array(Reader* r, size_t elem_size, Arena* arena, size_t* count);

#define READ_ARRAY(r, T, n, arena) ((T*)reader_read_array((r), (n), sizeof(T), (arena)))
#define READ_COUNTED_ARRAY(r, T, arena, count) ((T*)reader_read_counted_array((r), sizeof(T), (arena), (count)))

// ---- writer ----

/*
A little-endian byte writer, the counterpart of `Reader`, appending to a buffer in its arena.

`lzo` and `compression_flag` mirror the reader's settings for BI's "compressed" blocks: `write_compressed`
produces what `read_compressed` with the same settings reads back.
*/
typedef struct Writer
{
    Arena* arena;
    uint8_t* buf;
    size_t len;
    size_t cap;
    bool lzo;
    bool compression_flag;
} Writer;

Writer writer_make(Arena* arena, size_t capacity);

void write_bytes(Writer* w, const void* data, size_t n);
void write_u8(Writer* w, uint8_t v);
void write_i8(Writer* w, int8_t v);
void write_u16(Writer* w, uint16_t v);
void write_i16(Writer* w, int16_t v);
void write_u24(Writer* w, uint32_t v);
void write_u32(Writer* w, uint32_t v);
void write_i32(Writer* w, int32_t v);
void write_u64(Writer* w, uint64_t v);
void write_f32(Writer* w, float v);
void write_bool(Writer* w, bool v);
void write_vec3(Writer* w, const float v[3]);
void write_sv(Writer* w, String_View s);
void write_str(Writer* w, const char* s);
// The string and a terminating NUL.
void write_cstring(Writer* w, String_View s);
// A string in exactly `n` bytes: cut or padded with NULs.
void write_fixed_string(Writer* w, String_View s, size_t n);
void write_compact_int(Writer* w, uint32_t v);
void write_zeros(Writer* w, size_t n);
// Overwrites a u32 written earlier (for sizes and offsets known only later).
void writer_patch_u32(Writer* w, size_t at, uint32_t v);

/*
Writes a block as `read_compressed` reads it with the same settings: LZO (`lzo`) or LZSS when it is 1024 bytes
or more (or `force`), raw otherwise; with `compression_flag`, a bool first says whether it is compressed.
*/
void write_compressed(Writer* w, const void* data, size_t size, bool force);
// An i32 count, then the elements as one compressed block (`read_compressed_array`).
void write_counted_compressed_array(Writer* w, const void* data, size_t count, size_t elem_size);

// ---- LZSS ----

/*
BI's LZSS variant (4 KiB window, 3–18 byte matches, flag byte per 8 tokens, window pre-filled with spaces),
followed by a 4-byte checksum: the sum of all output bytes.

PBOs, raP and most binarised data use the unsigned byte sum. PAA uses the sum of the bytes as signed values.
*/
typedef enum Lzss_Checksum
{
    LZSS_CHECKSUM_UNSIGNED,
    LZSS_CHECKSUM_SIGNED,
    LZSS_CHECKSUM_NONE, // no checksum follows the data
} Lzss_Checksum;

#define LZSS_WINDOW 4096

/*
Decompresses an LZSS stream from the start of `src` until `expected_size` bytes have been produced, then reads
and checks the checksum. Returns the output and how many bytes of `src` were consumed (checksum included).
*/
Arma_Error lzss_decompress(Arena* arena, const uint8_t* src, size_t src_len, size_t expected_size, Lzss_Checksum checksum,
                           uint8_t** out, size_t* consumed);

/*
Decompresses an LZSS stream whose output size is unknown: the compressed data is all of `src` but the last 4
bytes, which hold the checksum. Used by files that are LZSS-compressed as a whole.
*/
Arma_Error lzss_decompress_unknown_size(Arena* arena, const uint8_t* src, size_t src_len, Lzss_Checksum checksum,
                                        uint8_t** out, size_t* out_len);

/*
Compresses `src` with BI's LZSS and appends the checksum. Greedy matching with a hash chain; the output is
valid for every reader of the format but is not byte-identical to BI's tools.
*/
void lzss_compress(Arena* arena, const uint8_t* src, size_t src_len, Lzss_Checksum checksum, uint8_t** out, size_t* out_len);

// ---- LZO ----

/*
LZO1X decompression (the "safe" variant: every read and write is bounds-checked). The output size is always
known from the container, so `dst` must be exactly that size. `consumed` gets how many bytes of `src` were read.
*/
Arma_Error lzo1x_decompress(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_len, size_t* consumed);

// An LZO1X stream of literal runs only (does not shrink the data; every decoder reads it).
void lzo1x_store(Arena* arena, const uint8_t* src, size_t src_len, uint8_t** out, size_t* out_len);

/*
LZO1X-1 compression, a port of `lzo1x_1_compress` (D_BITS 14). Any LZO1X decoder reads it. BI's tools compress
with LZO1X-999, so their bytes differ; writers keep stored compressed data where they can.
*/
void lzo1x_compress(Arena* arena, const uint8_t* src, size_t src_len, uint8_t** out, size_t* out_len);

// ---- compressed blocks ----

/*
Reads a block of `expected_size` bytes that BI may have compressed, following the reader's settings:

- `lzo == false` (older ODOL/OPRW): LZSS with unsigned checksum when the block is >= 1024 bytes, raw otherwise.
- `lzo == true`: LZO1X when the block is >= 1024 bytes (or `force` is set), raw otherwise.
- `compression_flag == true` (ODOL v64+): a bool before the block says whether it is LZO-compressed.

The result points into the input when the block was stored raw, or into the arena otherwise. NULL when
`expected_size` is 0 or on error.
*/
uint8_t* read_compressed(Reader* r, size_t expected_size, bool force, Arena* arena);
// `n` elements of `elem_size` stored as one compressed block, copied into the arena.
void* read_compressed_array_n(Reader* r, size_t n, size_t elem_size, Arena* arena);
// An i32 count, then a compressed block of that many elements.
void* read_compressed_array(Reader* r, size_t elem_size, Arena* arena, size_t* count);
/*
"Condensed" array (ODOL): i32 count, bool `default_fill`. If set, a single element follows that fills the
whole array; otherwise a compressed block of all elements follows.
*/
void* read_condensed_array(Reader* r, size_t elem_size, Arena* arena, size_t* count);

// ---- hashes ----

uint64_t arma_fnv1a64(const void* data, size_t len);

// ---- game data for tests and tools ----

/*
Locations of game installs used by tests and the corpus tool. Each can be overridden with an environment
variable; tests that need a missing install skip themselves.
*/
typedef enum Data_Root
{
    DATA_ROOT_ARMA3,          // ARMA3_DIR
    DATA_ROOT_ARMA3_SAMPLES,  // ARMA3_SAMPLES_DIR
    DATA_ROOT_ARMA3_TOOLS,    // ARMA3_TOOLS_DIR
    DATA_ROOT_CWA,            // ARMA_CWA_DIR (Arma: Cold War Assault, the OFP-era formats)
    DATA_ROOT_ARMA12_SAMPLES, // ARMA12_SAMPLES_DIR (BI's Arma 1 and 2 sample data, unpacked)
    DATA_ROOT_COUNT,
} Data_Root;

const char* data_root_name(Data_Root root); // "Arma3", "Arma3_Samples" ...
// The directory of a data root (in the arena) and whether it exists on this machine.
bool data_root(Arena* arena, Data_Root root, char** dir);
// A path below a data root; false when the root or the file does not exist.
bool data_path(Arena* arena, Data_Root root, const char* rel, char** path);

#endif // ARMA_COMMON_H
