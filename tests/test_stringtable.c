#include "arma_test.h"

static bool expect_text(const Stringtable* st, const char* id, const char* language, const char* want, int line)
{
    String_View got;
    bool ok = stringtable_get(st, string_view_s((char*)id), string_view_s((char*)language), &got);
    if (ok && sv_eq_c(got, want)) return true;
    test__report(__FILE__, (unsigned)line, "%s/%s: got \"" SV_FMT "\" (%d), want \"%s\"", id, language, SV_ARG(got), ok, want);
    return false;
}
#define EXPECT_TEXT(st, id, lang, want) expect_text((st), (id), (lang), (want), __LINE__)

static Arma_Error load_str(const char* s, Stringtable* st)
{
    return stringtable_load(TEST_ARENA, (const uint8_t*)s, strlen(s), st);
}

TEST_CASE(test_xml)
{
    const char* src = "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                      "<!-- comment <Key ID=\"nope\"> -->\n"
                      "<Project name=\"Test\">\n"
                      "  <Package name='Pkg'>\n"
                      "    <Key ID=\"STR_Top\"><Original>top</Original></Key>\n"
                      "    <Container name=\"Outer\">\n"
                      "      <Container name=\"Inner\">\n"
                      "        <Key ID=\"str_esc\">\n"
                      "          <Original>a &lt;b&gt; &amp; &quot;c&quot; &#65;&#x42;</Original>\n"
                      "          <English><![CDATA[<raw> & text]]></English>\n"
                      "          <German/>\n"
                      "          <French>x<br/>y</French>\n"
                      "        </Key>\n"
                      "      </Container>\n"
                      "      <Key ID=\"str_after\"><English>after</English><Czech>a\xC5\xBE</Czech></Key>\n"
                      "    </Container>\n"
                      "  </Package>\n"
                      "</Project>";
    Stringtable st;
    TEST_EXPECT_ERR(load_str(src, &st), ARMA_OK);
    TEST_EXPECT_INT(st.source, STRINGTABLE_XML);
    TEST_EXPECT_STR(st.project, "Test");
    TEST_EXPECT_UINT(st.key_count, 3);
    TEST_EXPECT_UINT(st.language_count, 5); // Original English German French Czech

    Stringtable_Key* k = stringtable_find(&st, SV("STR_ESC"));
    if (TEST_EXPECT(k != NULL))
    {
        TEST_EXPECT_STR(k->package_name, "Pkg");
        TEST_EXPECT_STR(k->container, "Inner");
        TEST_EXPECT_UINT(k->translation_count, 4);
    }
    TEST_ASSERT(stringtable_find(&st, SV("str_after")) && stringtable_find(&st, SV("str_top")));
    TEST_EXPECT_STR(stringtable_find(&st, SV("str_after"))->container, "Outer");
    TEST_EXPECT_STR(stringtable_find(&st, SV("str_top"))->container, "");
    TEST_EXPECT(stringtable_find(&st, SV("nope")) == NULL);

    EXPECT_TEXT(&st, "str_esc", "Original", "a <b> & \"c\" AB");
    EXPECT_TEXT(&st, "str_esc", "English", "<raw> & text");
    EXPECT_TEXT(&st, "str_esc", "French", "x<br/>y");
    // Empty German falls back to Original; `$` prefix as used in configs.
    EXPECT_TEXT(&st, "$str_esc", "German", "a <b> & \"c\" AB");
    // No Original: falls back to English.
    EXPECT_TEXT(&st, "str_after", "Polish", "after");
    EXPECT_TEXT(&st, "str_after", "czech", "a\xC5\xBE");
    String_View v;
    TEST_EXPECT(!stringtable_get(&st, SV("str_missing"), SV("English"), &v));
    TEST_PASS();
}

TEST_CASE(test_xml_errors)
{
    const char* bad[] = {
        "<Project><Package><Key ID=\"a\"><English>x</Key>",
        "<Project><Package><Container name=\"c\"><Key ID=\"a\"></Key>",
        "<Project><Package><Key ID=\"a",
        "<Project><Package><Key ID=\"a\"><English>x<!-- </English></Key>",
    };
    for (int i = 0; i < 4; i++)
    {
        Stringtable st;
        TEST_EXPECTF(load_str(bad[i], &st) != ARMA_OK, "parsed %s", bad[i]);
    }
    TEST_PASS();
}

TEST_CASE(test_csv)
{
    const char* src = "LANGUAGE,English,Czech\r\n,,\r\nCOMMENT,group\r\nSTR_A,\"a, \"\"quoted\"\"\",\"\xC3\xA1\"\r\n"
                      "STR_B,\"two\nlines\",\r\nSTR_C,plain,b\nSTR_D,last,";
    Stringtable st;
    TEST_EXPECT_ERR(load_str(src, &st), ARMA_OK);
    TEST_EXPECT_INT(st.source, STRINGTABLE_CSV);
    TEST_EXPECT(!st.legacy_encoding);
    TEST_EXPECT_UINT(st.language_count, 2);
    TEST_ASSERT(st.key_count == 5);
    TEST_EXPECT(st.keys[0].comment);
    TEST_EXPECT(stringtable_find(&st, SV("comment")) == NULL);
    EXPECT_TEXT(&st, "str_a", "English", "a, \"quoted\"");
    EXPECT_TEXT(&st, "str_a", "Czech", "\xC3\xA1");
    EXPECT_TEXT(&st, "str_b", "English", "two\nlines");
    EXPECT_TEXT(&st, "str_b", "Czech", "two\nlines"); // empty: English
    EXPECT_TEXT(&st, "str_c", "Czech", "b");
    EXPECT_TEXT(&st, "str_d", "English", "last");
    TEST_PASS();
}

TEST_CASE(test_csv_legacy)
{
    // 0xE8 is 'č' in cp1250 and 'è' in cp1252; 0xC1 is 'Б' in cp1251.
    const char* src = "LANGUAGE,English,French,Czech,Russian\nSTR_X,a,\xE8,\xE8" "as,\xC1\n";
    Stringtable st;
    TEST_EXPECT_ERR(load_str(src, &st), ARMA_OK);
    TEST_EXPECT(st.legacy_encoding);
    EXPECT_TEXT(&st, "STR_X", "French", "\xC3\xA8");
    EXPECT_TEXT(&st, "STR_X", "Czech", "\xC4\x8D" "as");
    EXPECT_TEXT(&st, "STR_X", "Russian", "\xD0\x91");

    // "čas€ ☃"
    String_View back = stringtable_utf8_to_legacy(SV("\xC4\x8D" "as\xE2\x82\xAC \xE2\x98\x83"), STRINGTABLE_CP1250, TEST_ARENA);
    TEST_EXPECT(sv_eq(back, SV("\xE8" "as\x80 ?")));
    TEST_PASS();
}

TEST_CASE(test_cwa_csv)
{
    char* path;
    REQUIRE_DATA(path, DATA_ROOT_CWA, "BIN\\STRINGTABLE.CSV");
    Stringtable st;
    TEST_EXPECT_ERR(stringtable_load_file(TEST_ARENA, path, &st), ARMA_OK);
    TEST_EXPECT(st.legacy_encoding);
    TEST_ASSERT(st.language_count == 6);
    TEST_EXPECT_STR(st.languages[0], "English");
    EXPECT_TEXT(&st, "STR_SUNDAY", "English", "Sun");
    EXPECT_TEXT(&st, "STR_SUNDAY", "Czech", "Ne");
    EXPECT_TEXT(&st, "STR_WEDNESDAY", "Spanish", "Mi\xC3\xA9");
    EXPECT_TEXT(&st, "STR_FRIDAY", "Czech", "P\xC3\xA1");
    EXPECT_TEXT(&st, "str_march", "German", "M\xC3\xA4r");
    TEST_EXPECT(st.index.count > 1000);
    TEST_PASS();
}

TEST_CASE(test_cwa_utf8_csv)
{
    char* path;
    REQUIRE_DATA(path, DATA_ROOT_CWA, "Remastered\\BIN\\STRINGTABLE_MAP.utf8.csv");
    Stringtable st;
    TEST_EXPECT_ERR(stringtable_load_file(TEST_ARENA, path, &st), ARMA_OK);
    TEST_EXPECT(!st.legacy_encoding);
    TEST_EXPECT_UINT(st.language_count, 8);
    EXPECT_TEXT(&st, "STR_MAP_CONTOUR_INTERVAL", "English", "CONTOUR INTERVAL %g m");
    EXPECT_TEXT(&st, "STR_MAP_CONTOUR_INTERVAL", "French", "\xC3\x89QUIDISTANCE %g m");
    TEST_PASS();
}

TEST_CASE(test_arma3_xml)
{
    uint8_t* data;
    size_t size;
    READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\language_f.pbo", "a3\\language_f\\stringtable.xml", data, size);
    Stringtable st;
    TEST_EXPECT_ERR(stringtable_load(TEST_ARENA, data, size, &st), ARMA_OK);
    TEST_EXPECT_STR(st.project, "Arma3");
    TEST_EXPECT_UINT(st.key_count, 3812);
    Stringtable_Key* k = stringtable_find(&st, SV("STR_A3_RADIO_B"));
    if (TEST_EXPECT(k != NULL))
    {
        TEST_EXPECT_STR(k->package_name, "Language_Alpha");
        TEST_EXPECT_STR(k->container, "PhoneticalAlphabet");
    }
    EXPECT_TEXT(&st, "str_a3_radio_b", "English", "Bravo");
    EXPECT_TEXT(&st, "str_a3_radio_b", "Russian", "\xD0\x91\xD1\x80\xD0\xB0\xD0\xB2\xD0\xBE");
    EXPECT_TEXT(&st, "str_a3_radio_b", "Japanese", "\xE3\x83\x96\xE3\x83\xA9\xE3\x83\x9C\xE3\x83\xBC");
    TEST_PASS();
}

TEST_CASE(test_cwa_remastered_legacy_csv)
{
    // Not UTF-8 despite being from the remaster: Czech/Polish columns are cp1250, Russian is cp1251.
    char* path;
    REQUIRE_DATA(path, DATA_ROOT_CWA, "Remastered\\BIN\\STRINGTABLE.CSV");
    Stringtable st;
    TEST_EXPECT_ERR(stringtable_load_file(TEST_ARENA, path, &st), ARMA_OK);
    TEST_EXPECT(st.legacy_encoding);
    EXPECT_TEXT(&st, "STR_TUESDAY", "Czech", "\xC3\x9At");
    EXPECT_TEXT(&st, "STR_TUESDAY", "Russian", "\xD0\x92\xD1\x82\xD0\xBE\xD1\x80\xD0\xBD\xD0\xB8\xD0\xBA");
    EXPECT_TEXT(&st, "STR_MARCH", "Czech", "B\xC5\x99" "e");
    TEST_PASS();
}

// Writes `st` and loads it back: the same table must come out.
static bool round_trip(const Stringtable* st, Stringtable* back)
{
    uint8_t* data;
    size_t size;
    if (stringtable_save(st, TEST_ARENA, &data, &size) != ARMA_OK) return false;
    if (stringtable_load(TEST_ARENA, data, size, back) != ARMA_OK) return false;
    return stringtable_equal(st, back);
}

TEST_CASE(test_write)
{
    const char* xml =
        "<Project name=\"P &amp; Q\"><Package name=\"Pkg\"><Key ID=\"STR_Top\"><Original>top</Original></Key>\n"
        "<Container name=\"Outer\"><Container name=\"Inner\"><Key ID=\"str_esc\"><Original>a &lt;b&gt; &amp; \"c\"</Original>\n"
        "<German/><French>x<br/>y</French></Key></Container><Key ID=\"str_after\"><English> after </English></Key></Container>\n"
        "</Package><Package name=\"Two\"><Key ID=\"str_two\"><English>2</English></Key></Package></Project>";
    Stringtable st, back;
    TEST_ASSERT(load_str(xml, &st) == ARMA_OK);
    TEST_EXPECTF(round_trip(&st, &back), "written table differs");
    TEST_EXPECT_STR(back.project, "P & Q");
    TEST_ASSERT(stringtable_find(&back, SV("str_after")) && stringtable_find(&back, SV("str_two")));
    TEST_EXPECT_STR(stringtable_find(&back, SV("str_after"))->container, "Outer");
    TEST_EXPECT_STR(stringtable_find(&back, SV("str_two"))->package_name, "Two");
    EXPECT_TEXT(&back, "str_esc", "French", "x<br/>y");

    const char* csv = "LANGUAGE,English,Czech\r\nCOMMENT,group\r\nSTR_A,\"a, \"\"quoted\"\"\",\"\xC3\xA1\"\r\n"
                      "STR_B,\"two\nlines\",\r\nSTR_C,\" edge \",b\n";
    TEST_ASSERT(load_str(csv, &st) == ARMA_OK);
    TEST_EXPECTF(round_trip(&st, &back), "written table differs");
    TEST_EXPECT(back.keys[0].comment);
    EXPECT_TEXT(&back, "str_c", "English", " edge ");

    // A legacy table goes back to its code pages.
    const char* legacy = "LANGUAGE,English,French,Czech,Russian\r\nSTR_X,a,\xE8,\xE8" "as,\xC1\r\n";
    TEST_ASSERT(load_str(legacy, &st) == ARMA_OK);
    uint8_t* data;
    size_t size;
    TEST_ASSERT(stringtable_save(&st, TEST_ARENA, &data, &size) == ARMA_OK);
    TEST_EXPECT(sv_eq(string_view((char*)data, size), string_view_s((char*)legacy)));
    TEST_ASSERT(stringtable_save_csv(&st, true, TEST_ARENA, &data, &size) == ARMA_OK);
    TEST_EXPECT(sv_eq(string_view((char*)data, size),
                      SV("LANGUAGE,English,French,Czech,Russian\r\nSTR_X,a,\xC3\xA8,\xC4\x8D" "as,\xD0\x91\r\n")));
    TEST_PASS();
}

TEST_CASE(test_write_real)
{
    char* path;
    if (data_path(TEST_ARENA, DATA_ROOT_CWA, "BIN\\STRINGTABLE.CSV", &path))
    {
        Stringtable st, back;
        if (TEST_EXPECT_ERR(stringtable_load_file(TEST_ARENA, path, &st), ARMA_OK))
        {
            TEST_EXPECTF(round_trip(&st, &back), "CWA stringtable written differs");
            TEST_EXPECT(back.legacy_encoding);
        }
    }
    uint8_t* data;
    size_t size;
    READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\language_f.pbo", "a3\\language_f\\stringtable.xml", data, size);
    Stringtable st, back;
    if (TEST_EXPECT_ERR(stringtable_load(TEST_ARENA, data, size, &st), ARMA_OK))
    {
        TEST_EXPECTF(round_trip(&st, &back), "Arma 3 stringtable written differs");
        TEST_EXPECT_UINT(back.key_count, 3812);
    }
    TEST_PASS();
}

// The wiki's example: aligned columns are trimmed, a quoted field may follow spaces, rows not starting with STR are
// comments, and a missing text falls back to the first column.
TEST_CASE(test_csv_wiki_example)
{
    const char* src = "Language,  English,Turkish,French\n"
                      "// a comment line\n"
                      "STR_BROKEN,Broken, Bozuk,  Merde\n"
                      "STR_GOOD,  Good,   \xC4\xB0yi,    \n"
                      "STR_FIXED, Fixed,  Sabit,  \"Merde, Encore\"\n"
                      "STR_ONE,   One,    ,    Une\n"
                      "STRCAMP_X, Camp\n";
    Stringtable st;
    TEST_ASSERT(load_str(src, &st) == ARMA_OK);
    TEST_EXPECT_STR(st.languages[0], "English");
    TEST_ASSERT(st.key_count == 6);
    TEST_EXPECT(st.keys[0].comment);
    EXPECT_TEXT(&st, "STR_BROKEN", "Turkish", "Bozuk");
    EXPECT_TEXT(&st, "STR_BROKEN", "French", "Merde");
    EXPECT_TEXT(&st, "STR_GOOD", "English", "Good");
    EXPECT_TEXT(&st, "STR_GOOD", "French", "Good"); // blank: the first column
    EXPECT_TEXT(&st, "STR_FIXED", "French", "Merde, Encore");
    EXPECT_TEXT(&st, "STR_ONE", "Turkish", "One");
    EXPECT_TEXT(&st, "STR_ONE", "German", "One"); // no such column: the first column
    EXPECT_TEXT(&st, "STRCAMP_X", "English", "Camp");
    TEST_EXPECT(stringtable_find(&st, SV("// a comment line")) == NULL);
    TEST_PASS();
}

TEST_SUITE(test_xml, test_xml_errors, test_csv, test_csv_legacy, test_cwa_csv, test_cwa_utf8_csv, test_arma3_xml,
           test_cwa_remastered_legacy_csv, test_write, test_write_real, test_csv_wiki_example)
