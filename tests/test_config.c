#include "arma_test.h"

#include <math.h>
#include <stdlib.h>

// ---- helpers ----

static String_View pre(const char* src)
{
    Cfg_Preprocessor pp;
    cfg_preprocessor_init(&pp, TEST_ARENA);
    String_View out;
    if (cfg_preprocess(&pp, string_view_s((char*)src), SV(""), &out) != ARMA_OK) return SV("<error>");
    return sv_trim_space(out);
}

static Config parse_text(const char* src, Arma_Error* err)
{
    Cfg_Preprocessor pp;
    cfg_preprocessor_init(&pp, TEST_ARENA);
    Config cfg;
    *err = cfg_load_text(&pp, string_view_s((char*)src), SV(""), TEST_ARENA, &cfg);
    return cfg;
}

#define PARSE_OK(cfg, src) \
    Config cfg; \
    do { \
        Arma_Error parse__err; \
        cfg = parse_text((src), &parse__err); \
        TEST_ASSERTF(parse__err == ARMA_OK, "parse failed: %s", arma_error_name(parse__err)); \
    } while (0)

static Cfg_Value value_of(const Config* cfg, const char* path)
{
    Cfg_Entry* e = cfg_lookup(cfg->root, string_view_s((char*)path));
    if (e) return e->value;
    Cfg_Value none;
    memset(&none, 0, sizeof(none));
    return none;
}

static const char* value_text(Cfg_Value v)
{
    Writer w = writer_make(TEST_ARENA, 64);
    static const char* const TYPES[] = {"none", "string", "f32", "i32", "i64", "variable", "array"};
    write_str(&w, TYPES[v.type]);
    write_u8(&w, ' ');
    cfg_print_value(v, &w);
    write_u8(&w, 0);
    return (const char*)w.buf;
}

#define EXPECT_V(got, want) \
    TEST_EXPECTF(cfg_equal_value((got), (want), 0), "%s: got %s, want %s", #got, value_text(got), value_text(want))

static Cfg_Value array_item(Cfg_Value v, size_t i)
{
    Cfg_Value none;
    memset(&none, 0, sizeof(none));
    return v.type == CFG_ARRAY && i < v.as.array.count ? v.as.array.items[i] : none;
}

// ---- preprocessor ----

TEST_CASE(test_preprocessor_macros)
{
    TEST_EXPECT_STR(pre("#define A 1\nx = A;"), "x = 1;");
    TEST_EXPECT_STR(pre("#define ADD(a,b) a+b\nx = ADD(1,2);"), "x = 1+2;");
    TEST_EXPECT_STR(pre("#define Q(x) #x\nx = Q(hello);"), "x = \"hello\";");
    TEST_EXPECT_STR(pre("#define CAT(a,b) a##b\nCAT(foo,bar)"), "foobar");
    TEST_EXPECT_STR(pre("#define CLS(n) class ##n {};\nCLS(Car)"), "class Car {};");
    // Arguments are expanded before #.
    TEST_EXPECT_STR(pre("#define V 5\n#define Q(x) #x\nQ(V)"), "\"5\"");
    // No expansion inside double quotes, expansion inside single quotes.
    TEST_EXPECT_STR(pre("#define A 1\n\"A\" 'A'"), "\"A\" '1'");
    // Only parentheses group commas.
    TEST_EXPECT_STR(pre("#define F(a,b) [a|b]\nF((1,2),{3)"), "[(1,2)|{3]");
    // Whitespace inside arguments is kept, the wrong argument count expands to nothing.
    TEST_EXPECT_STR(pre("#define F(a) <a>\nF( x )"), "< x >");
    TEST_EXPECT_STR(pre("#define F(a,b) a\nx F(1) y"), "x  y");
    // Line continuation, comments, undef, recursion guard.
    TEST_EXPECT_STR(pre("#define L 1 \\\n + 2\nL // c\n/* x */"), "1  + 2");
    TEST_EXPECT_STR(pre("#define A 1\n#undef A\nA"), "A");
    TEST_EXPECT_STR(pre("#define A A\nA"), "A");
    // Object-like macro bodies keep tabs (CfgConvert does).
    TEST_EXPECT_STR(pre("#define\tA\t1\t// c\n(A)"), "(\t1\t)");
    TEST_PASS();
}

TEST_CASE(test_preprocessor_conditionals)
{
    const char* src = "#define ON\n#ifdef ON\na\n#else\nb\n#endif\n#ifndef ON\nc\n#else\nd\n#endif\n#if 1 && !0\ne\n#endif\n#if defined(OFF)\nf\n#endif";
    String_View out = pre(src);
    // The words, single-spaced.
    Writer w = writer_make(TEST_ARENA, 32);
    bool space = false;
    for (size_t i = 0; i < out.length; i++)
    {
        char c = out.buffer[i];
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r')
        {
            space = w.len > 0;
            continue;
        }
        if (space) write_u8(&w, ' ');
        space = false;
        write_u8(&w, (uint8_t)c);
    }
    TEST_EXPECT_STR(string_view((char*)w.buf, w.len), "a d e");

    Cfg_Preprocessor pp;
    cfg_preprocessor_init(&pp, TEST_ARENA);
    String_View result;
    TEST_EXPECT_ERR(cfg_preprocess(&pp, SV("#ifdef X\nunterminated"), SV(""), &result), ARMA_ERR_INVALID_DATA);
    TEST_PASS();
}

typedef struct Mem_File
{
    const char* path;
    const char* text;
} Mem_File;

static const Mem_File MEM_FILES[] = {
    {"mod\\common.hpp", "#define VALUE 42"},
    {"mod\\sub\\config.cpp", "#include \"..\\common.hpp\"\nx = VALUE;"},
    {"mod\\sub\\missing.cpp", "#include \"nope.hpp\""},
};

static bool mem_resolver(Cfg_Preprocessor* pp, String_View include, String_View from, Arena* arena, String_View* path,
                         String_View* contents)
{
    (void)pp;
    String_View p = pbo_join_game_path(arena, include, from);
    for (int i = 0; i < 3; i++)
    {
        if (sv_eq_c(p, MEM_FILES[i].path))
        {
            *path = p;
            *contents = string_view_s((char*)MEM_FILES[i].text);
            return true;
        }
    }
    return false;
}

TEST_CASE(test_preprocessor_include)
{
    Cfg_Preprocessor pp;
    cfg_preprocessor_init(&pp, TEST_ARENA);
    pp.resolver = mem_resolver;
    Config cfg;
    TEST_EXPECT_ERR(cfg_load_text(&pp, string_view_s((char*)MEM_FILES[1].text), SV("mod\\sub\\config.cpp"), TEST_ARENA, &cfg), ARMA_OK);
    EXPECT_V(value_of(&cfg, "x"), cfg_int(42));

    Cfg_Preprocessor pp2;
    cfg_preprocessor_init(&pp2, TEST_ARENA);
    pp2.resolver = mem_resolver;
    TEST_EXPECT_ERR(cfg_load_text(&pp2, string_view_s((char*)MEM_FILES[2].text), SV("mod\\sub\\missing.cpp"), TEST_ARENA, &cfg),
                    ARMA_ERR_NOT_FOUND);
    TEST_PASS();
}

// ---- parser ----

TEST_CASE(test_parse_structure)
{
    PARSE_OK(cfg, "\n"
                  "class CfgVehicles {\n"
                  "    class Land;\n"
                  "    class Car: Land {\n"
                  "        maxSpeed = 120;\n"
                  "        name = \"A \"\"quoted\"\" car\";\n"
                  "        wheels[] = {\"FL\", \"FR\", {1, 2.5}};\n"
                  "        class Turrets {};\n"
                  "    };\n"
                  "    class Truck: Car {\n"
                  "        maxSpeed = 80;\n"
                  "        wheels[] += {\"RL\"};\n"
                  "        wheels[] -= {\"FL\"};\n"
                  "        delete Turrets;\n"
                  "    };\n"
                  "};\n");
    Cfg_Class* vehicles = cfg_find_class(cfg.root, SV("cfgvehicles"));
    TEST_ASSERT(vehicles != NULL);
    TEST_EXPECT(cfg_find_entry(vehicles, SV("Land"))->kind == CFG_ENTRY_EXTERN);
    Cfg_Class* truck = cfg_find_class(vehicles, SV("Truck"));
    TEST_ASSERT(truck != NULL);
    TEST_EXPECT_STR(truck->parent, "Car");
    TEST_EXPECT(cfg_resolve_parent(truck) == cfg_find_class(vehicles, SV("Car")));

    EXPECT_V(value_of(&cfg, "CfgVehicles/Truck/maxSpeed"), cfg_int(80));
    // Inherited from Car.
    String_View name;
    cfg_as_string(value_of(&cfg, "CfgVehicles/Truck/name"), &name);
    TEST_EXPECT_STR(name, "A \"quoted\" car");
    Cfg_Array wheels;
    cfg_as_array(value_of(&cfg, "CfgVehicles/Car/wheels"), &wheels);
    TEST_EXPECT_UINT(wheels.count, 3);
    EXPECT_V(array_item(array_item(value_of(&cfg, "CfgVehicles/Car/wheels"), 2), 1), cfg_float(2.5f));
    TEST_EXPECT(cfg_find_entry(truck, SV("wheels"))->kind == CFG_ENTRY_ARRAY_APPEND);
    TEST_EXPECT(truck->entries[2].kind == CFG_ENTRY_ARRAY_REMOVE);
    TEST_EXPECT(cfg_find_entry(truck, SV("Turrets"))->kind == CFG_ENTRY_DELETE);
    TEST_PASS();
}

// Expected values come from running CfgConvert on the same input.
TEST_CASE(test_value_classification)
{
    struct { const char* src; Cfg_Value want; } cases[] = {
        {"1/2", cfg_string(SV("1/2"))},
        {"2 + 3.0", cfg_string(SV("2 + 3.0"))},
        {"0x10", cfg_int(16)},
        {"0xFFFF0001", cfg_int(-65535)},
        {"1e3", cfg_float(1000)},
        {"3000000000", cfg_int64(3000000000LL)},
        {"-5", cfg_int(-5)},
        {"abc def", cfg_string(SV("abc def"))},
        {".5", cfg_float(0.5f)},
        {"5.", cfg_float(5)},
        {"db-20", cfg_float(0.099999994f)},
        {"db-12", cfg_float(0.25118864f)},
        {"true", cfg_string(SV("true"))},
        {"-2147483648", cfg_int(INT32_MIN)},
        {"2147483648", cfg_int64(2147483648LL)},
        {"(1)", cfg_string(SV("(1)"))},
        {"01", cfg_int(1)},
        {"__EVAL(1+2)", cfg_int(3)},
        {"__EVAL(7/2)", cfg_float(3.5f)},
        {"__EVAL(\"a\" + \"b\")", cfg_string(SV("ab"))},
        {"__EVAL(1) + 0.16", cfg_float(1.16f)},
        {"__EVAL(sin 30)", cfg_float(0.5f)},
        {"__EVAL(undefinedVar * 3)", cfg_string(SV("scalar NaN"))},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++)
    {
        char* src = arena_printf(TEST_ARENA, "x = %s;", cases[i].src);
        Arma_Error err;
        Config cfg = parse_text(src, &err);
        TEST_EXPECTF(err == ARMA_OK, "%s: %s", cases[i].src, arma_error_name(err));
        if (err != ARMA_OK) continue;
        Cfg_Value got = value_of(&cfg, "x");
        TEST_EXPECTF(cfg_equal_value(got, cases[i].want, 0), "%s: got %s, want %s", cases[i].src, value_text(got),
                     value_text(cases[i].want));
    }
    // Inside arrays, integers beyond i32 become floats.
    PARSE_OK(cfg, "x[] = {3000000000, +3, db-5};");
    Cfg_Value arr = value_of(&cfg, "x");
    EXPECT_V(array_item(arr, 0), cfg_float(3e9f));
    EXPECT_V(array_item(arr, 1), cfg_int(3));
    EXPECT_V(array_item(arr, 2), cfg_float(0.56234133f));
    TEST_PASS();
}

TEST_CASE(test_parse_leniency)
{
    // Things shipped game data does that the parser must accept.
    PARSE_OK(cfg, "a = \"x\"\nb = 2\nc[] = {1; 2};\nd = \"line 1\" \\n \"line 2\";\n};");
    EXPECT_V(value_of(&cfg, "b"), cfg_int(2));
    TEST_EXPECT_UINT(value_of(&cfg, "c").as.array.count, 2);
    String_View d;
    cfg_as_string(value_of(&cfg, "d"), &d);
    TEST_EXPECT_STR(d, "line 1\nline 2");

    PARSE_OK(cfg2, "__EXEC(w = 2; _h = w * 3.25)\nsize = __EVAL(w * _h);\nenum Named { A, B = 5, C };");
    EXPECT_V(value_of(&cfg2, "size"), cfg_int(13));
    // Local __EXEC variables join the enums after them, rounded, as CfgConvert binarises them.
    TEST_ASSERT(cfg2.enum_count == 4);
    TEST_EXPECT(sv_eq_c(cfg2.enums[2].name, "C") && cfg2.enums[2].value == 6);
    TEST_EXPECT(sv_eq_c(cfg2.enums[3].name, "_h") && cfg2.enums[3].value == 7);

    Arma_Error err;
    parse_text("class A { x = 1;", &err);
    TEST_EXPECT_ERR(err, ARMA_ERR_INVALID_DATA);

    // Control bytes before the first text of a line are skipped, as CfgConvert does; after text on the same line,
    // CfgConvert rejects them and so do we.
    PARSE_OK(cfg3, "a=1;\n\x01" "b=2;\n  \x05 class C {\n\x01\x02x=3;};\n\x01");
    EXPECT_V(value_of(&cfg3, "b"), cfg_int(2));
    TEST_EXPECTF(cfg_find_class(cfg3.root, SV("C")) != NULL, "class after control bytes lost");
    const char* bad[] = {"a=1; \x01", "a=1;\nb=2;\x01\n"};
    for (int i = 0; i < 2; i++)
    {
        Config c;
        TEST_EXPECTF(cfg_parse(TEST_ARENA, string_view_s((char*)bad[i]), &c, NULL) != ARMA_OK, "bad input %d parsed", i);
    }
    // 0 bytes are dropped anywhere, even inside strings, as CfgConvert does.
    static const char nul_src[] = "class O {\nclass A {x=1;};\0\0\n\tclass C {z=3;};\n};\na=\"x\0y\";\nb=1;\0c=2;";
    Config cfg4;
    TEST_ASSERT(cfg_load(TEST_ARENA, (const uint8_t*)nul_src, sizeof(nul_src) - 1, &cfg4) == ARMA_OK);
    TEST_EXPECTF(cfg_lookup(cfg4.root, SV("O/C/z")) != NULL, "class after 0 bytes lost");
    String_View a;
    cfg_as_string(value_of(&cfg4, "a"), &a);
    TEST_EXPECT_STR(a, "xy");
    EXPECT_V(value_of(&cfg4, "c"), cfg_int(2));
    TEST_PASS();
}

// ---- raP ----

static void put_cstr(Writer* w, const char* s)
{
    write_cstring(w, string_view_s((char*)s));
}

// ArmA raP bytes for: class A { v = 1.5; s = "str"; arr[] = {1, {"x"}}; arr[] += {2}; class B; delete C; };
static void build_arma_rap(uint8_t** out, size_t* size)
{
    Writer b = writer_make(TEST_ARENA, 64);
    write_bytes(&b, "\0raP", 4);
    write_u32(&b, 0);
    write_u32(&b, 8);
    size_t enum_at = b.len;
    write_u32(&b, 0); // enum offset, patched below
    // root body
    put_cstr(&b, "");
    write_u8(&b, 1);
    write_u8(&b, 0); // class
    put_cstr(&b, "A");
    size_t body_at = b.len;
    write_u32(&b, 0); // patched
    write_u32(&b, 0); // end-of-body offset
    // class A body
    size_t a_body = b.len;
    put_cstr(&b, "");
    write_u8(&b, 6);
    write_u8(&b, 1);
    write_u8(&b, 1);
    put_cstr(&b, "v");
    write_f32(&b, 1.5f);
    write_u8(&b, 1);
    write_u8(&b, 0);
    put_cstr(&b, "s");
    put_cstr(&b, "str");
    write_u8(&b, 2);
    put_cstr(&b, "arr");
    write_u8(&b, 2); // 2 items
    write_u8(&b, 2);
    write_u32(&b, 1);
    write_u8(&b, 3);
    write_u8(&b, 1);
    write_u8(&b, 0);
    put_cstr(&b, "x");
    write_u8(&b, 5);
    write_u32(&b, 1);
    put_cstr(&b, "arr");
    write_u8(&b, 1);
    write_u8(&b, 2);
    write_u32(&b, 2);
    write_u8(&b, 3);
    put_cstr(&b, "B");
    write_u8(&b, 4);
    put_cstr(&b, "C");
    write_u32(&b, 0);
    size_t enums = b.len;
    write_u32(&b, 1);
    put_cstr(&b, "e");
    write_u32(&b, 7);
    writer_patch_u32(&b, body_at, (uint32_t)a_body);
    writer_patch_u32(&b, enum_at, (uint32_t)enums);
    *out = b.buf;
    *size = b.len;
}

TEST_CASE(test_rap_arma)
{
    uint8_t* data;
    size_t size;
    build_arma_rap(&data, &size);
    Config cfg;
    TEST_ASSERT(cfg_load(TEST_ARENA, data, size, &cfg) == ARMA_OK);
    TEST_EXPECT(cfg.source == CFG_SOURCE_RAP);
    Cfg_Class* a = cfg_find_class(cfg.root, SV("A"));
    TEST_ASSERT(a && a->entry_count == 6);
    EXPECT_V(value_of(&cfg, "A/v"), cfg_float(1.5f));
    EXPECT_V(value_of(&cfg, "A/s"), cfg_string(SV("str")));
    EXPECT_V(array_item(value_of(&cfg, "A/arr"), 0), cfg_int(1));
    TEST_EXPECT(a->entries[3].kind == CFG_ENTRY_ARRAY_APPEND);
    TEST_EXPECT(a->entries[4].kind == CFG_ENTRY_EXTERN);
    TEST_EXPECT(a->entries[5].kind == CFG_ENTRY_DELETE);
    TEST_EXPECT(cfg.enum_count == 1 && sv_eq_c(cfg.enums[0].name, "e") && cfg.enums[0].value == 7);

    // The same config as text gives the same tree.
    PARSE_OK(text, "class A { v = 1.5; s = \"str\"; arr[] = {1, {\"x\"}}; arr[] += {2}; class B; delete C; };");
    TEST_EXPECT(cfg_equal_class(cfg.root, text.root, 0));

    // LZSS-wrapped.
    uint8_t* packed;
    size_t packed_size;
    lzss_compress(TEST_ARENA, data, size, LZSS_CHECKSUM_UNSIGNED, &packed, &packed_size);
    Config wrapped;
    TEST_EXPECT_ERR(cfg_load(TEST_ARENA, packed, packed_size, &wrapped), ARMA_OK);
    TEST_EXPECT(cfg_equal_class(cfg.root, wrapped.root, 0));

    // Every truncation fails cleanly.
    for (size_t n = 0; n < size - 8; n++)
    {
        Config t;
        TEST_EXPECTF(cfg_load_rap(TEST_ARENA, data, n, &t) != ARMA_OK, "truncated to %zu bytes parsed", n);
    }
    TEST_PASS();
}

TEST_CASE(test_rap_ofp)
{
    // root "R.cpp" { class A { v = 2; s = "A"; arr[] = {"A", 1.5}; }; }; enum e = 3
    static const uint8_t data[] = {
        0, 'r', 'a', 'P', 4, 0, 0, 0,
        0, 'R', '.', 'c', 'p', 'p', 0, // name 0 = "R.cpp"
        0, // parent ""
        1, // 1 entry
        0, 1, 'A', 0, 0, 3, // class, name 1 = "A", parent "", 3 entries
        1, 2, 2, 'v', 0, 2, 0, 0, 0, // value long, name 2 = "v", 2
        1, 0, 3, 's', 0, 1, // value string, name 3 = "s", string = table[1] = "A"
        2, 4, 'a', 'r', 'r', 0, 2, 0, 1, 1, 0, 0, 0xC0, 0x3F, // array "arr" {table[1], 1.5}
        1, 0, 0, 0, 'e', 0, 3, 0, 0, 0, // enums
    };
    Config cfg;
    TEST_ASSERT(cfg_load(TEST_ARENA, data, sizeof(data), &cfg) == ARMA_OK);
    TEST_EXPECT(cfg.source == CFG_SOURCE_RAP_OFP);
    TEST_EXPECT_STR(cfg.root->name, "R.cpp");
    EXPECT_V(value_of(&cfg, "A/v"), cfg_int(2));
    EXPECT_V(value_of(&cfg, "A/s"), cfg_string(SV("A")));
    EXPECT_V(array_item(value_of(&cfg, "A/arr"), 0), cfg_string(SV("A")));
    EXPECT_V(array_item(value_of(&cfg, "A/arr"), 1), cfg_float(1.5f));
    TEST_EXPECT(cfg.enum_count == 1 && sv_eq_c(cfg.enums[0].name, "e") && cfg.enums[0].value == 3);

    // The enum count may be missing (the file ends after the classes); written back the same way.
    size_t short_size = sizeof(data) - 10;
    Config c2;
    TEST_EXPECT_ERR(cfg_load(TEST_ARENA, data, short_size, &c2), ARMA_OK);
    TEST_EXPECT_UINT(c2.enum_count, 0);
    Cfg_Rap_Options ofp = {true, false};
    uint8_t* out;
    size_t out_size;
    TEST_EXPECT_ERR(cfg_write_rap(&c2, &ofp, TEST_ARENA, &out, &out_size), ARMA_OK);
    TEST_EXPECT(out_size == short_size && memcmp(out, data, short_size) == 0);

    // A string-table index past the end is corrupt data.
    uint8_t* bad = (uint8_t*)arena_copy(TEST_ARENA, data, sizeof(data));
    bad[18] = 9;
    Config c3;
    TEST_EXPECT_ERR(cfg_load(TEST_ARENA, bad, sizeof(data), &c3), ARMA_ERR_INVALID_DATA);
    TEST_PASS();
}

TEST_CASE(test_inheritance_scopes)
{
    PARSE_OK(cfg, "class Base { class Turrets { class Main { gun = \"base\"; }; }; };\n"
                  "class Derived: Base {\n"
                  "    class Turrets: Turrets { class Main: Main { ammo = 5; }; };\n"
                  "};");
    Cfg_Entry* main_entry = cfg_lookup(cfg.root, SV("Derived/Turrets/Main"));
    TEST_ASSERT(main_entry != NULL);
    // Main: Main resolves to Base/Turrets/Main through the enclosing class's parent.
    Cfg_Entry* gun = cfg_get(main_entry->cls, SV("gun"), NULL);
    TEST_ASSERT(gun != NULL);
    String_View s;
    cfg_as_string(gun->value, &s);
    TEST_EXPECT_STR(s, "base");
    TEST_PASS();
}

// ---- printing ----

TEST_CASE(test_print_round_trip)
{
    const char* src = "enum { E = 4 }; class A: B { f = 0.1; g = 1e-7; i = -3; l = 3000000000; s = \"q\"\"q\"; "
                      "a[] = {1, {2.5, \"x\"}, {}}; a[] += {1}; class C; delete D; class E {}; };";
    PARSE_OK(cfg, src);
    String_View text = cfg_to_text(&cfg, TEST_ARENA);
    PARSE_OK(back, text.buffer);
    TEST_EXPECT(cfg_equal_class(cfg.root, back.root, 0));
    TEST_EXPECT(back.enum_count == 1 && sv_eq_c(back.enums[0].name, "E") && back.enums[0].value == 4);
    TEST_PASS();
}

// The shortest float form, as Odin's strconv prints it ('g', shortest, f32).
TEST_CASE(test_float_format)
{
    struct { float f; const char* want; } cases[] = {
        {0.1f, "0.1"}, {1e-7f, "1e-07"}, {1.0f, "1"}, {-2.5f, "-2.5"}, {0.0f, "0"}, {123456.0f, "123456"},
        {1234567.0f, "1.234567e+06"}, {1e6f, "1e+06"}, {0.0001f, "0.0001"}, {0.00001f, "1e-05"},
        {3.4028235e38f, "3.4028235e+38"}, {1.4e-45f, "1e-45"}, {16777216.0f, "1.6777216e+07"},
        {0.3f, "0.3"}, {2.0f / 3.0f, "0.6666667"}, {100.0f, "100"}, {1.17549435e-38f, "1.1754944e-38"},
        {9.999999e-5f, "9.999999e-05"}, {-0.0f, "-0"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++)
    {
        char buf[48];
        size_t n = cfg_format_float_shortest(cases[i].f, buf);
        TEST_EXPECTF(sv_eq_c(string_view(buf, n), cases[i].want), "%.9g: got %s, want %s", (double)cases[i].f, buf,
                     cases[i].want);
    }
    Writer w = writer_make(TEST_ARENA, 16);
    cfg_print_float(3.0f, &w);
    cfg_print_float(1e10f, &w);
    cfg_print_float(NAN, &w);
    TEST_EXPECT_STR(string_view((char*)w.buf, w.len), "3.01e+10NaN.0");

    // Every float in a sweep prints so that it reads back exactly, in the fewest digits.
    uint32_t bits = 1;
    for (int k = 0; k < 200000; k++)
    {
        bits = bits * 1664525u + 1013904223u;
        float f;
        memcpy(&f, &bits, 4);
        if (f != f || isinf(f)) continue;
        char buf[48];
        cfg_format_float_shortest(f, buf);
        TEST_ASSERTF(strtof(buf, NULL) == f, "%s does not read back as %.9g", buf, (double)f);
    }
    TEST_PASS();
}

// ---- real data ----

TEST_CASE(test_real_cwa_config)
{
    char* path;
    REQUIRE_DATA(path, DATA_ROOT_CWA, "BIN\\CONFIG.BIN");
    Config cfg;
    TEST_ASSERT(cfg_load_file(TEST_ARENA, path, &cfg) == ARMA_OK);
    TEST_EXPECT(cfg.source == CFG_SOURCE_RAP_OFP);
    TEST_EXPECT_STR(cfg.root->name, "CONFIG.cpp");
    TEST_EXPECT_UINT(cfg.enum_count, 102);
    TEST_EXPECT(sv_eq_c(cfg.enums[0].name, "cpcommander") && cfg.enums[0].value == 2);
    EXPECT_V(value_of(&cfg, "CfgExperience/destroyYourUnit"), cfg_float(-0.2f));
    Cfg_Entry* man = cfg_lookup(cfg.root, SV("CfgVehicles/Man"));
    TEST_ASSERT(man != NULL);
    TEST_EXPECT_STR(man->cls->parent, "Land");
    TEST_PASS();
}

TEST_CASE(test_real_arma3_config)
{
    char* path;
    REQUIRE_DATA(path, DATA_ROOT_ARMA3, "Addons\\3den.pbo");
    Pbo p;
    TEST_ASSERT(pbo_open(TEST_ARENA, path, &p) == ARMA_OK);
    uint8_t* data;
    size_t size;
    TEST_ASSERT(pbo_read_file(&p, SV("config.bin"), TEST_ARENA, &data, &size) == ARMA_OK);
    Config cfg;
    TEST_EXPECT_ERR(cfg_load(TEST_ARENA, data, size, &cfg), ARMA_OK);
    TEST_EXPECT(cfg.source == CFG_SOURCE_RAP);
    // This file's enum table says 24 entries but holds 14.
    TEST_EXPECT_UINT(cfg.enum_count, 14);
    TEST_EXPECT(cfg_lookup(cfg.root, SV("CfgPatches/A3_3DEN")) != NULL);
    pbo_close(&p);
    TEST_PASS();
}

static bool same_enums(const Config* a, const Config* b)
{
    if (a->enum_count != b->enum_count) return false;
    for (size_t i = 0; i < a->enum_count; i++)
    {
        bool found = false;
        for (size_t k = 0; k < b->enum_count && !found; k++)
        {
            found = sv_eq_fold(a->enums[i].name, b->enums[k].name) && a->enums[i].value == b->enums[k].value;
        }
        if (!found) return false;
    }
    return true;
}

static bool loose_equal_value(Cfg_Value a, Cfg_Value b);

// Like `cfg_equal_class`, but an f32 holding a whole number equals the same i32.
static bool loose_equal_class(const Cfg_Class* a, const Cfg_Class* b)
{
    if ((a == NULL) != (b == NULL)) return false;
    if (!a) return true;
    if (!sv_eq_fold(a->parent, b->parent) || a->entry_count != b->entry_count) return false;
    for (size_t i = 0; i < a->entry_count; i++)
    {
        const Cfg_Entry* x = &a->entries[i];
        const Cfg_Entry* y = &b->entries[i];
        if (x->kind != y->kind || !sv_eq_fold(x->name, y->name)) return false;
        if (x->kind == CFG_ENTRY_CLASS)
        {
            if (!loose_equal_class(x->cls, y->cls)) return false;
        }
        else if (!loose_equal_value(x->value, y->value))
        {
            return false;
        }
    }
    return true;
}

static bool whole(Cfg_Value v, int64_t* out)
{
    if (v.type == CFG_INT)
    {
        *out = v.as.i;
        return true;
    }
    if (v.type == CFG_FLOAT && (float)(int64_t)v.as.f == v.as.f)
    {
        *out = (int64_t)v.as.f;
        return true;
    }
    return false;
}

static bool loose_equal_value(Cfg_Value a, Cfg_Value b)
{
    int64_t x, y;
    if (whole(a, &x)) return whole(b, &y) && x == y;
    // CfgConvert prints floats with 9 significant digits, which can come back one unit in the last place off.
    if (a.type == CFG_FLOAT && b.type == CFG_FLOAT)
    {
        float m = fabsf(a.as.f) > fabsf(b.as.f) ? fabsf(a.as.f) : fabsf(b.as.f);
        return fabsf(a.as.f - b.as.f) <= 1e-6f * m;
    }
    if (a.type == CFG_ARRAY && b.type == CFG_ARRAY)
    {
        if (a.as.array.count != b.as.array.count) return false;
        for (size_t i = 0; i < a.as.array.count; i++)
        {
            if (!loose_equal_value(a.as.array.items[i], b.as.array.items[i])) return false;
        }
        return true;
    }
    return cfg_equal_value(a, b, 0);
}

static int run_tool(const char* tool, const char* a, const char* b, const char* c, const char* d, String_View* output)
{
    const char* argv[] = {tool, a, b, c, d};
    int exit_code = -1;
    unsigned long e = fs_run(TEST_ARENA, argv, 5, NULL, &exit_code, output);
    return e == 0 ? exit_code : -1;
}

/*
The sample addons' config.cpp files, parsed by us, must equal what BI's CfgConvert binarises them to; our
binarisation must be byte-identical to CfgConvert's (when the trees are exactly equal), and CfgConvert must turn
our binary back into text that parses to the same tree.
*/
TEST_CASE(test_samples_match_cfgconvert)
{
    char *tool, *addons;
    REQUIRE_DATA(tool, DATA_ROOT_ARMA3_TOOLS, "CfgConvert\\CfgConvert.exe");
    REQUIRE_DATA(addons, DATA_ROOT_ARMA3_SAMPLES, "Addons");
    char* out_dir = fs_join(TEST_ARENA, fs_temp_dir(TEST_ARENA), "arma_c_cfgconvert_test");
    fs_make_dir_all(out_dir);

    int compared = 0, identical = 0;
    Fs_Walker w;
    Fs_Entry e;
    fs_walker_open(&w, addons);
    while (fs_walker_next(&w, &e))
    {
        if (!e.is_dir) continue;
        fs_walker_skip(&w);
        char* name = arena_strdup(TEST_ARENA, e.name);
        char* cpp = fs_join(TEST_ARENA, e.path, "config.cpp");
        if (!fs_exists(cpp)) continue;
        char* theirs_path = fs_join(TEST_ARENA, out_dir, arena_printf(TEST_ARENA, "%s.theirs.bin", name));
        char* ours_path = fs_join(TEST_ARENA, out_dir, arena_printf(TEST_ARENA, "%s.ours.bin", name));
        char* back_path = fs_join(TEST_ARENA, out_dir, arena_printf(TEST_ARENA, "%s.back.cpp", name));
        String_View output;
        if (!TEST_EXPECTF(run_tool(tool, "-bin", "-dst", theirs_path, cpp, &output) == 0, "CfgConvert failed on %s: " SV_FMT,
                          cpp, SV_ARG(output)))
            continue;

        Config ours, theirs;
        Arma_Error err = cfg_load_file(TEST_ARENA, cpp, &ours);
        if (!TEST_EXPECTF(err == ARMA_OK, "%s: %s", cpp, arma_error_name(err))) continue;
        uint8_t* theirs_bin;
        size_t theirs_size;
        TEST_ASSERT(arma_read_file(TEST_ARENA, theirs_path, &theirs_bin, &theirs_size) == ARMA_OK);
        err = cfg_load(TEST_ARENA, theirs_bin, theirs_size, &theirs);
        if (!TEST_EXPECTF(err == ARMA_OK, "%s: %s", theirs_path, arma_error_name(err))) continue;
        // One __EVAL'd sine differs from MSVC's sinf in the last bit, hence the tolerance.
        TEST_EXPECTF(cfg_equal_class(ours.root, theirs.root, 1e-5f), "%s differs from CfgConvert's output", name);

        uint8_t* bin;
        size_t bin_size;
        if (!TEST_EXPECT(cfg_write_rap(&ours, NULL, TEST_ARENA, &bin, &bin_size) == ARMA_OK)) continue;
        if (cfg_equal_class(ours.root, theirs.root, 0))
        {
            // The class bodies are byte-identical; CfgConvert writes the enum table lowercased in its own hash
            // order, so that is compared as a set.
            uint32_t enums_at;
            memcpy(&enums_at, theirs_bin + 12, 4);
            TEST_EXPECTF(bin_size == theirs_size && memcmp(bin, theirs_bin, enums_at) == 0, "%s: our raP differs from CfgConvert's",
                         name);
            TEST_EXPECTF(same_enums(&ours, &theirs), "%s: enum tables differ", name);
            identical++;
        }

        TEST_ASSERT(fs_write_file(ours_path, bin, bin_size) == 0);
        if (!TEST_EXPECTF(run_tool(tool, "-txt", "-dst", back_path, ours_path, &output) == 0, "CfgConvert cannot read our %s: " SV_FMT,
                          ours_path, SV_ARG(output)))
            continue;
        Config back;
        err = cfg_load_file(TEST_ARENA, back_path, &back);
        // CfgConvert prints whole floats without a decimal point, so they come back as integers.
        TEST_EXPECTF(err == ARMA_OK && loose_equal_class(back.root, ours.root), "%s: CfgConvert's text of our raP differs", name);
        compared++;
    }
    fs_walker_close(&w);
    TEST_EXPECTF(compared >= 10, "expected the sample addons to contain config.cpp files (%d)", compared);
    TEST_EXPECTF(identical >= compared - 1, "too few byte-identical outputs (%d of %d)", identical, compared);
    TEST_PASS();
}

TEST_CASE(test_write_rap_round_trip)
{
    const char* src = "\n"
                      "enum { A = 1, B = 5 };\n"
                      "class Base { x = 1; };\n"
                      "class Thing: Base {\n"
                      "\tname = \"a \"\"quoted\"\" name\";\n"
                      "\tf = 1.5;\n"
                      "\tbig = 12345678901;\n"
                      "\texpr = __EVAL(1+1);\n"
                      "\tarr[] = {1, \"two\", {3.5, {}}};\n"
                      "\tarr2[] += {4};\n"
                      "\tclass Inner { delete Gone; class Ext; };\n"
                      "};\n";
    Config cfg;
    TEST_ASSERT(cfg_load(TEST_ARENA, (const uint8_t*)src, strlen(src), &cfg) == ARMA_OK);
    for (int ofp = 0; ofp < 2; ofp++)
    {
        for (int compressed = 0; compressed < 2; compressed++)
        {
            Cfg_Rap_Options options = {ofp != 0, compressed != 0};
            uint8_t* bin;
            size_t size;
            Arma_Error werr = cfg_write_rap(&cfg, &options, TEST_ARENA, &bin, &size);
            if (ofp)
            {
                // OFP has no delete, extern or += entries.
                TEST_EXPECT_ERR(werr, ARMA_ERR_UNSUPPORTED_FEATURE);
                continue;
            }
            if (!TEST_EXPECT(werr == ARMA_OK)) continue;
            TEST_EXPECT_INT(cfg_is_compressed_rap(bin, size), compressed);
            Config back;
            TEST_EXPECT_ERR(cfg_load_rap(TEST_ARENA, bin, size, &back), ARMA_OK);
            TEST_EXPECTF(cfg_equal_class(cfg.root, back.root, 0), "raP round trip changed the tree");
            TEST_EXPECT_UINT(back.enum_count, 2);
        }
    }
    // OFP: plain classes, values and arrays only.
    const char* simple = "class A { s = \"x\"; n = 2; a[] = {\"x\", 1.5, {2}}; class B { s = \"x\"; }; };";
    Config scfg;
    TEST_ASSERT(cfg_load(TEST_ARENA, (const uint8_t*)simple, strlen(simple), &scfg) == ARMA_OK);
    scfg.root->name = SV("config.cpp");
    Cfg_Rap_Options ofp = {true, false};
    uint8_t* bin;
    size_t size;
    TEST_EXPECT_ERR(cfg_write_rap(&scfg, &ofp, TEST_ARENA, &bin, &size), ARMA_OK);
    Config back;
    TEST_EXPECT_ERR(cfg_load_rap(TEST_ARENA, bin, size, &back), ARMA_OK);
    TEST_EXPECT(back.source == CFG_SOURCE_RAP_OFP);
    TEST_EXPECT(cfg_equal_class(scfg.root, back.root, 0));
    TEST_EXPECT_STR(back.root->name, "config.cpp");
    TEST_PASS();
}

// Entry type 5: the engine tests flags & 1, other bits are arbitrary. Elite: a signature after the magic.
TEST_CASE(test_rap_flags_and_elite)
{
    uint8_t* built;
    size_t built_size;
    build_arma_rap(&built, &built_size);
    Config base;
    TEST_ASSERT(cfg_load(TEST_ARENA, built, built_size, &base) == ARMA_OK);
    uint8_t* data;
    size_t size;
    TEST_ASSERT(cfg_write_rap(&base, NULL, TEST_ARENA, &data, &size) == ARMA_OK); // canonical (the built file has no end offsets)
    size_t at = 0;
    for (size_t i = 0; i + 8 < size; i++)
    {
        if (data[i] == 5 && data[i + 1] == 1 && memcmp(data + i + 5, "arr", 3) == 0) at = i + 1;
    }
    TEST_ASSERT(at > 0);
    uint32_t flag_cases[] = {0x101, 0x100};
    for (int k = 0; k < 2; k++)
    {
        uint8_t* d = (uint8_t*)arena_copy(TEST_ARENA, data, size);
        memcpy(d + at, &flag_cases[k], 4);
        Config cfg;
        if (!TEST_EXPECT(cfg_load(TEST_ARENA, d, size, &cfg) == ARMA_OK)) continue;
        Cfg_Class* a = cfg_find_class(cfg.root, SV("A"));
        TEST_EXPECT(a->entries[3].kind == ((flag_cases[k] & 1) ? CFG_ENTRY_ARRAY_APPEND : CFG_ENTRY_ARRAY));
        uint8_t* out;
        size_t out_size;
        TEST_EXPECT_ERR(cfg_write_rap(&cfg, NULL, TEST_ARENA, &out, &out_size), ARMA_OK);
        TEST_EXPECTF(out_size == size && memcmp(out, d, size) == 0, "flags %x not written back", flag_cases[k]);
    }

    Config cfg;
    TEST_ASSERT(cfg_load(TEST_ARENA, data, size, &cfg) == ARMA_OK);
    for (int i = 0; i < 20; i++) cfg.rap_signature[i] = (uint8_t)(i * 13 + 1);
    cfg.has_rap_signature = true;
    uint8_t* elite;
    size_t elite_size;
    TEST_EXPECT_ERR(cfg_write_rap(&cfg, NULL, TEST_ARENA, &elite, &elite_size), ARMA_OK);
    TEST_EXPECT_UINT(elite_size, size + 20);
    Config back;
    TEST_ASSERT(cfg_load(TEST_ARENA, elite, elite_size, &back) == ARMA_OK);
    TEST_EXPECT(back.has_rap_signature && memcmp(back.rap_signature, cfg.rap_signature, 20) == 0);
    TEST_EXPECT(cfg_equal_class(cfg.root, back.root, 0));
    TEST_EXPECT(back.enum_count == 1 && sv_eq_c(back.enums[0].name, "e") && back.enums[0].value == 7);
    uint8_t* again;
    size_t again_size;
    cfg_write_rap(&back, NULL, TEST_ARENA, &again, &again_size);
    TEST_EXPECT(again_size == elite_size && memcmp(again, elite, elite_size) == 0);
    TEST_PASS();
}

// Integers past i64, as CfgConvert reads them (e.g. meta.cpp's timestamp).
TEST_CASE(test_large_integers)
{
    PARSE_OK(cfg, "a = 9876432101234567890; b = -9876432101234567890; c = 0x1FFFFFFFFFFFFFFFF; d = -9223372036854775808; "
                  "e[] = {9876432101234567890, 5000000000, -2147483648}; f = 0xFFFFFFFF;");
    EXPECT_V(value_of(&cfg, "a"), cfg_int64(INT64_MAX));
    EXPECT_V(value_of(&cfg, "b"), cfg_int64(INT64_MIN));
    EXPECT_V(value_of(&cfg, "c"), cfg_int(-1));
    EXPECT_V(value_of(&cfg, "d"), cfg_int64(INT64_MIN));
    EXPECT_V(value_of(&cfg, "f"), cfg_int(-1));
    Cfg_Value arr = value_of(&cfg, "e");
    EXPECT_V(array_item(arr, 0), cfg_float(9876432101234567890.0f));
    EXPECT_V(array_item(arr, 1), cfg_float(5000000000.0f));
    EXPECT_V(array_item(arr, 2), cfg_int(INT32_MIN));
    TEST_PASS();
}

TEST_SUITE(test_preprocessor_macros, test_preprocessor_conditionals, test_preprocessor_include, test_parse_structure,
           test_value_classification, test_parse_leniency, test_rap_arma, test_rap_ofp, test_inheritance_scopes,
           test_print_round_trip, test_float_format, test_real_cwa_config, test_real_arma3_config,
           test_samples_match_cfgconvert, test_write_rap_round_trip, test_rap_flags_and_elite, test_large_integers)
