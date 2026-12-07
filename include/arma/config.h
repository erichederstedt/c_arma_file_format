/*
Arma configs: the shared tree used for text configs (config.cpp, .hpp, .rvmat, description.ext ...) and
binarised raP files (config.bin, binarised .rvmat, .bisurf ...).

Load with `cfg_load`, which detects raP (ArmA, OFP, LZSS-wrapped) and otherwise treats the data as text; text
is run through the preprocessor first (see `Cfg_Preprocessor`).

Names in configs are case-insensitive; every lookup here ignores case. Everything a `Config` holds lives in
the arena it was loaded into; strings may also point into the loaded data.
*/

#ifndef ARMA_CONFIG_H
#define ARMA_CONFIG_H

#include "arma/common.h"
#include "arma/utils/str_map.h"

typedef enum Cfg_Value_Type
{
    CFG_NONE,
    CFG_STRING,
    CFG_FLOAT,
    CFG_INT,      // i32
    CFG_INT64,
    CFG_VARIABLE, // raP value subtype 4: an expression kept as text
    CFG_ARRAY,
} Cfg_Value_Type;

typedef struct Cfg_Value Cfg_Value;

typedef struct Cfg_Array
{
    Cfg_Value* items;
    size_t count;
} Cfg_Array;

struct Cfg_Value
{
    Cfg_Value_Type type;
    union
    {
        String_View str; // CFG_STRING and CFG_VARIABLE
        float f;
        int32_t i;
        int64_t i64;
        Cfg_Array array;
    } as;
};

typedef enum Cfg_Entry_Kind
{
    CFG_ENTRY_CLASS,        // class Name: Parent { ... };
    CFG_ENTRY_EXTERN,       // class Name;
    CFG_ENTRY_DELETE,       // delete Name;
    CFG_ENTRY_VALUE,        // name = value;
    CFG_ENTRY_ARRAY,        // name[] = { ... };
    CFG_ENTRY_ARRAY_APPEND, // name[] += { ... };
    CFG_ENTRY_ARRAY_REMOVE, // name[] -= { ... };
} Cfg_Entry_Kind;

typedef struct Cfg_Class Cfg_Class;

typedef struct Cfg_Entry
{
    Cfg_Entry_Kind kind;
    String_View name;
    Cfg_Value value;    // for VALUE and ARRAY* kinds (ARRAY kinds always hold an array)
    Cfg_Class* cls;     // for CLASS
    uint32_t rap_flags; // raP entry type 5: the stored flags, when not the plain 1 (+=) or 2 (-=)
} Cfg_Entry;

struct Cfg_Class
{
    String_View name;
    String_View parent; // empty when the class does not inherit
    Cfg_Entry* entries;
    size_t entry_count, entry_cap;
    Cfg_Class* outer;   // the enclosing class; NULL for the root
};

typedef struct Cfg_Enum
{
    String_View name;
    int32_t value;
} Cfg_Enum;

typedef enum Cfg_Source
{
    CFG_SOURCE_TEXT,
    CFG_SOURCE_RAP,     // ArmA / Arma 2 / Arma 3 binarised
    CFG_SOURCE_RAP_OFP, // Operation Flashpoint / Cold War Assault binarised
} Cfg_Source;

typedef struct Config
{
    Cfg_Class* root; // name: the source file name for OFP raP; parent: the "inherited classname" of ArmA raP
    Cfg_Enum* enums;
    size_t enum_count, enum_cap;
    // The enum count a raP file stored (a few store more than they hold); written back when larger.
    // -1: OFP file without the count.
    int64_t rap_enum_count;
    bool has_rap_signature;
    uint8_t rap_signature[20]; // OFP: Elite (Xbox) raP: the authentication signature after the magic, as stored
    Cfg_Source source;
} Config;

#define CFG_MAX_DEPTH 256

// ---- the preprocessor ----

/*
The Real Virtuality preprocessor, for text configs.

Supports `#define` (object-like and with arguments), `#undef`, `#include`, `#ifdef`, `#ifndef`, `#if`,
`#else`, `#endif`, `#`, `##`, `__LINE__`, `__FILE__`, `__COUNTER__`, `__has_include` in `#if`.
`__EVAL` and `__EXEC` are left in the text for the parser.

Arma rules that differ from C:
- macro arguments are expanded before they are substituted, also for `#` and `##`
- double-quoted strings are never expanded; single-quoted strings are
- only parentheses group commas in macro arguments; `[]` and `{}` do not
- a `#` in a macro body not followed by a parameter name is dropped
- `##` only glues: `a##b` gives `ab`, and whitespace around it is kept
*/
typedef struct Cfg_Preprocessor Cfg_Preprocessor;

/*
Finds the file named by `#include`. `include` is the path as written (no quotes), `from` the path of the
including file ("" for top-level text without a path). Sets the resolved path (used for nested includes and
`__FILE__`) and the contents (decoded with `cfg_decode_text`), allocated in `arena`.
*/
typedef bool (*Cfg_Include_Resolver)(Cfg_Preprocessor* pp, String_View include, String_View from, Arena* arena,
                                     String_View* path, String_View* contents);

typedef struct Cfg_Macro
{
    String_View* params;
    size_t param_count;
    String_View body;
    bool function_like;
} Cfg_Macro;

struct Cfg_Preprocessor
{
    Arena* arena;            // macros and the output
    Str_Map defines;         // name -> index in `macros`
    Cfg_Macro* macros;
    size_t macro_count, macro_cap;
    Cfg_Include_Resolver resolver;
    char** include_dirs;     // for `cfg_fs_resolver`: where absolute paths (`\a3\...`) are looked up
    size_t include_dir_count, include_dir_cap;
    void* user_data;         // for custom resolvers
    int counter;
    int depth;
    int error_line;          // line of the first error, for messages
    String_View error_file;
    Arena* scratch;          // while preprocessing
};

// Sets up a preprocessor that keeps its macros in `arena`, with __ARMA__ and __ARMA3__ defined.
void cfg_preprocessor_init(Cfg_Preprocessor* pp, Arena* arena);
// Defines a macro as `#define` would: `cfg_define(&pp, "ADD(a,b)", "a+b")`.
void cfg_define(Cfg_Preprocessor* pp, const char* name, const char* body);
void cfg_add_include_dir(Cfg_Preprocessor* pp, const char* dir);
// Preprocesses `source`. The result is allocated in the preprocessor's arena.
Arma_Error cfg_preprocess(Cfg_Preprocessor* pp, String_View source, String_View file_name, String_View* result);

/*
Resolves includes on the file system: relative paths next to the including file, absolute paths (`\a3\...`) in
`pp->include_dirs`, and drive paths as they are.
*/
bool cfg_fs_resolver(Cfg_Preprocessor* pp, String_View include, String_View from, Arena* arena, String_View* path,
                     String_View* contents);
/*
Resolves includes through a `Vfs` (set `pp->user_data` to the `Vfs*`). `from` and the returned paths are game
paths such as `a3\ui_f\config.cpp`.
*/
bool cfg_vfs_resolver(Cfg_Preprocessor* pp, String_View include, String_View from, Arena* arena, String_View* path,
                      String_View* contents);

/*
Returns config text as UTF-8: UTF-16 (LE or BE, with BOM) is converted, and a UTF-8 BOM is dropped. 0 bytes are
dropped too, wherever they are (even inside strings), as CfgConvert does.
*/
String_View cfg_decode_text(Arena* arena, const uint8_t* data, size_t size);

// ---- expressions (#if and __EVAL) ----

typedef struct Cfg_Eval_Value
{
    double number;
    String_View str;
    bool is_string;
} Cfg_Eval_Value;

typedef bool (*Cfg_Eval_Lookup)(void* user, String_View name, Cfg_Eval_Value* value);

/*
Evaluates a small expression language: numbers, "strings", identifiers (through `lookup`, unknown = 0),
`! - +` unary, `* / %`, `+ -` (string + string concatenates), comparisons, `&& ||`, parentheses, and SQF's
math commands. Strings are allocated in `arena`.
*/
bool cfg_eval_expression(String_View s, Cfg_Eval_Lookup lookup, void* user, Arena* arena, Cfg_Eval_Value* out);

// ---- loading ----

typedef struct Cfg_Parse_Info
{
    int line; // 1-based line of the first error
    const char* message;
} Cfg_Parse_Info;

/*
Loads a config from memory: raP (any supported variant, LZSS-wrapped or not) or text. Text is preprocessed with
a preprocessor that cannot resolve includes; use `cfg_load_text` to pass one that can.
*/
Arma_Error cfg_load(Arena* arena, const uint8_t* data, size_t size, Config* out);
// Loads a config file from disk. Text configs resolve `#include` relative to the file.
Arma_Error cfg_load_file(Arena* arena, const char* path, Config* out);
// Preprocesses and parses a text config.
Arma_Error cfg_load_text(Cfg_Preprocessor* pp, String_View source, String_View file_name, Arena* arena, Config* out);
// Parses preprocessed config text. `info` (may be NULL) gets the line of the first error.
Arma_Error cfg_parse(Arena* arena, String_View text, Config* out, Cfg_Parse_Info* info);

/*
Decides what an unquoted value is, following CfgConvert: decimal or hex integers are i32 (i64 outside that
range, or a float inside arrays), decimal floats f32, `db<n>` the gain 10^(n/20), anything else the text.
String results point into `raw`.
*/
Cfg_Value cfg_classify(String_View raw, bool in_array);

#define CFG_RAP_MAGIC "\0raP"
bool cfg_is_rap(const uint8_t* data, size_t size);
bool cfg_is_compressed_rap(const uint8_t* data, size_t size);
Arma_Error cfg_load_rap(Arena* arena, const uint8_t* data, size_t size, Config* out);

// ---- the tree ----

Cfg_Class* cfg_new_class(Arena* arena, String_View name, String_View parent, Cfg_Class* outer);
// Appends a zeroed entry to `c`.
Cfg_Entry* cfg_add_entry(Arena* arena, Cfg_Class* c);

// Direct member lookup (no inheritance), case-insensitive. Returns the first match.
Cfg_Entry* cfg_find_entry(const Cfg_Class* c, String_View name);
// Direct child class lookup (no inheritance).
Cfg_Class* cfg_find_class(const Cfg_Class* c, String_View name);
/*
Finds the class a class inherits from, the way the engine does: in the enclosing class, then in the classes the
enclosing class inherits from, then further out.
*/
Cfg_Class* cfg_resolve_parent(const Cfg_Class* c);
// Looks up a member, following inheritance. `owner` (may be NULL) gets the class that defines it.
Cfg_Entry* cfg_get(const Cfg_Class* c, String_View name, Cfg_Class** owner);
Cfg_Class* cfg_get_class(const Cfg_Class* c, String_View name);
// Follows a '/'-separated path like "CfgVehicles/Car/maxSpeed" from `c`, following inheritance at every step.
Cfg_Entry* cfg_lookup(const Cfg_Class* c, String_View path);

// Typed accessors. Numbers convert between int and float the way the engine reads them.
bool cfg_as_string(Cfg_Value v, String_View* out);
bool cfg_as_float(Cfg_Value v, float* out);
bool cfg_as_int(Cfg_Value v, int64_t* out);
bool cfg_as_array(Cfg_Value v, Cfg_Array* out);

Cfg_Value cfg_string(String_View s);
Cfg_Value cfg_float(float f);
Cfg_Value cfg_int(int32_t i);
Cfg_Value cfg_int64(int64_t i);

// Structural comparison of two trees (names case-insensitive, values exact). `float_tolerance` is relative.
bool cfg_equal_class(const Cfg_Class* a, const Cfg_Class* b, float float_tolerance);
bool cfg_equal_entry(const Cfg_Entry* a, const Cfg_Entry* b, float float_tolerance);
bool cfg_equal_value(Cfg_Value a, Cfg_Value b, float float_tolerance);

// ---- writing ----

/*
Writes a config tree as text (the format of config.cpp). Floats are written with the fewest digits that read
back to the same f32, so text -> tree -> text -> tree is lossless.
*/
void cfg_print(const Config* cfg, Writer* w);
String_View cfg_to_text(const Config* cfg, Arena* arena);
void cfg_print_value(Cfg_Value v, Writer* w);
// Shortest decimal that parses back to the same f32, always with a '.' or exponent so it stays a float.
void cfg_print_float(float f, Writer* w);
// The shortest form alone, as Odin's strconv prints it ("1e-07", "0.1", "3"). `buf` holds at least 32 bytes.
size_t cfg_format_float_shortest(float f, char* buf);

/*
raP writing. ArmA: every class body is written after the body that contains it, each class's whole subtree
before its next sibling's, which is the order BI's tools use; parent names from text are written as the class
they resolve to is spelled. A config read from a raP file is written back byte for byte.
OFP: class bodies inline, names through the growing string table.
*/
typedef struct Cfg_Rap_Options
{
    bool ofp;        // the OFP / Cold War Assault layout
    bool compressed; // LZSS-wrap the whole file (as some OFP files are)
} Cfg_Rap_Options;

Arma_Error cfg_write_rap(const Config* cfg, const Cfg_Rap_Options* options, Arena* arena, uint8_t** out, size_t* size);

#endif // ARMA_CONFIG_H
