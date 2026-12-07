#include "arma_test.h"

// The example on the wiki page.
static const char WIKI_EXAMPLE[] = "<?xml version=\"1.0\"?>\n"
                                   "<!DOCTYPE squad SYSTEM \"squad.dtd\">\n"
                                   "<?xml-stylesheet href=\"squad.xsl\" type=\"text/xsl\"?>\n"
                                   "<squad nick=\"ESN\">\n"
                                   "\t<name>Example Squad Name</name>\n"
                                   "\t<email>email@example.com</email>\n"
                                   "\t<web>www.example.com</web>\n"
                                   "\t<picture>logo.paa</picture>\n"
                                   "\t<title>Use this e.g. for your squads name or your squads URL</title>\n"
                                   "\t<member id=\"123456\" nick=\"=[TAG]= John\">\n"
                                   "\t\t<name>John Doe</name>\n"
                                   "\t\t<email>john.doe@example.com</email>\n"
                                   "\t\t<icq>N/A</icq>\n"
                                   "\t\t<remark>Mostly harmless</remark>\n"
                                   "\t</member>\n"
                                   "</squad><!-- closing squad -->\n";

static Arma_Error load_str(const char* s, Squadxml* out)
{
    return squadxml_load(TEST_ARENA, (const uint8_t*)s, strlen(s), out);
}

static bool same_member(const Squadxml_Member* a, const Squadxml_Member* b)
{
    return sv_eq(a->id, b->id) && sv_eq(a->nick, b->nick) && sv_eq(a->name, b->name) && sv_eq(a->email, b->email) &&
           sv_eq(a->icq, b->icq) && sv_eq(a->remark, b->remark);
}

TEST_CASE(test_wiki_example)
{
    Squadxml s;
    TEST_ASSERT(load_str(WIKI_EXAMPLE, &s) == ARMA_OK);
    TEST_EXPECT_STR(s.nick, "ESN");
    TEST_EXPECT_STR(s.name, "Example Squad Name");
    TEST_EXPECT_STR(s.picture, "logo.paa");
    TEST_EXPECT_STR(s.title, "Use this e.g. for your squads name or your squads URL");
    TEST_ASSERT(s.member_count == 1);
    Squadxml_Member* m = &s.members[0];
    TEST_EXPECT_STR(m->id, "123456");
    TEST_EXPECT_STR(m->nick, "=[TAG]= John");
    TEST_EXPECT_STR(m->icq, "N/A");
    TEST_EXPECT_STR(m->remark, "Mostly harmless");
    size_t nw;
    squadxml_validate(&s, TEST_ARENA, &nw);
    TEST_EXPECT_UINT(nw, 0);

    uint8_t* out;
    size_t size;
    TEST_EXPECT_ERR(squadxml_save(&s, TEST_ARENA, &out, &size), ARMA_OK);
    Squadxml back;
    TEST_ASSERT(squadxml_load(TEST_ARENA, out, size, &back) == ARMA_OK);
    TEST_EXPECT(sv_eq(back.name, s.name));
    TEST_ASSERT(back.member_count == 1);
    TEST_EXPECT(same_member(&back.members[0], &s.members[0]));
    TEST_PASS();
}

static bool has_field(const Squadxml_Warning* ws, size_t n, const char* field)
{
    for (size_t i = 0; i < n; i++)
        if (sv_eq_c(ws[i].field, field)) return true;
    return false;
}

TEST_CASE(test_escaping_and_validation)
{
    Squadxml s;
    memset(&s, 0, sizeof(s));
    s.nick = SV("=[A&B]=");
    s.name = SV("Tom & \"Jerry\" <club>");
    s.picture = SV("logo.jpg");
    s.title = SV("x");
    Squadxml_Member* m = ARRAY_PUSH(TEST_ARENA, s.members, s.member_count, s.member_cap);
    m->id = SV("abc");
    m->nick = SV("a\"b");
    m->remark = SV("0123456789012345678901234567890123456789012345678901234567890123456789");
    uint8_t* out;
    size_t size;
    TEST_ASSERT(squadxml_save(&s, TEST_ARENA, &out, &size) == ARMA_OK);
    Squadxml back;
    TEST_ASSERT(squadxml_load(TEST_ARENA, out, size, &back) == ARMA_OK);
    TEST_EXPECT(sv_eq(back.nick, s.nick));
    TEST_EXPECT(sv_eq(back.name, s.name));
    TEST_ASSERT(back.member_count == 1);
    TEST_EXPECT_STR(back.members[0].nick, "a\"b");
    size_t n;
    Squadxml_Warning* ws = squadxml_validate(&back, TEST_ARENA, &n);
    TEST_EXPECTF(has_field(ws, n, "squad.nick"), "nick characters not reported");
    TEST_EXPECTF(has_field(ws, n, "squad.picture"), "picture type not reported");
    TEST_EXPECTF(has_field(ws, n, "member[0].id"), "member id not reported");
    TEST_EXPECTF(has_field(ws, n, "member[0].remark"), "long remark not reported");
    TEST_EXPECT_UINT(n, 4);
    TEST_PASS();
}

TEST_CASE(test_errors)
{
    Squadxml s;
    TEST_EXPECT_ERR(load_str("<?xml version=\"1.0\"?><clan nick=\"x\"></clan>", &s), ARMA_ERR_BAD_MAGIC);
    TEST_EXPECT(load_str("<squad nick=\"x\"><name>unclosed</squad>", &s) != ARMA_OK);
    TEST_EXPECT_ERR(load_str("<squad nick=\"x\"/>", &s), ARMA_OK);
    TEST_EXPECT_STR(s.nick, "x");
    TEST_EXPECT_UINT(s.name.length, 0);
    TEST_PASS();
}

TEST_SUITE(test_wiki_example, test_escaping_and_validation, test_errors)
