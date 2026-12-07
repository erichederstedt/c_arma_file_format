/*
A minimal test framework. One test executable per package:

    TEST_CASE(test_a) {
        TEST_ASSERT(a == 1);              // stops the test when false
        TEST_EXPECT(b == 2);              // records a failure and carries on
        TEST_EXPECT_INT(count, 3);        // prints both values on failure
        TEST_PASS();
    }

    TEST_SUITE(test_a, test_b)

Every test runs, even after one fails; the summary counts passed, failed and skipped tests and the exit code
is the number of failures. A test that needs missing game data or a missing tool calls TEST_SKIP("why").
Arguments name the tests to run (`test_pbo.exe test_write test_vfs`); with none, all run.

Each test gets a fresh arena, `TEST_ARENA`, released when it ends.

Include this header in exactly one file per executable (it defines the runner).
*/

#ifndef TEST_H
#define TEST_H

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "arma/utils/arena.h"
#include "arma/utils/string_view.h"

typedef struct Test_State
{
    const char* name;
    int failed;  // the current test recorded a failure
    Arena arena;
} Test_State;

static Test_State test__state;

#define TEST_ARENA (&test__state.arena)

#define TEST_RESULT_PASS 0
#define TEST_RESULT_FAIL -1
#define TEST_RESULT_SKIP 1

static void test__report(const char* file, unsigned line, const char* fmt, ...)
{
    va_list args;
    test__state.failed = 1;
    fprintf(stderr, "  FAIL %s (%s:%u): ", test__state.name, file, line);
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fputc('\n', stderr);
}

#define TEST_CASE(_NAME_) static int _NAME_(void)

#define TEST_ASSERT(_CONDITION_) \
    do { \
        if (!(_CONDITION_)) { \
            test__report(__FILE__, __LINE__, "%s", #_CONDITION_); \
            return TEST_RESULT_FAIL; \
        } \
    } while (0)

// Like TEST_ASSERT with a printf-style message.
#define TEST_ASSERTF(_CONDITION_, ...) \
    do { \
        if (!(_CONDITION_)) { \
            test__report(__FILE__, __LINE__, __VA_ARGS__); \
            return TEST_RESULT_FAIL; \
        } \
    } while (0)

// Records a failure and carries on. An expression: true when the condition held.
#define TEST_EXPECT(_CONDITION_) \
    ((_CONDITION_) ? 1 : (test__report(__FILE__, __LINE__, "%s", #_CONDITION_), 0))

#define TEST_EXPECTF(_CONDITION_, ...) \
    ((_CONDITION_) ? 1 : (test__report(__FILE__, __LINE__, __VA_ARGS__), 0))

static int test__expect_int(long long actual, long long expected, const char* expr, const char* file, unsigned line)
{
    if (actual == expected) return 1;
    test__report(file, line, "%s: got %lld, want %lld", expr, actual, expected);
    return 0;
}

static int test__expect_uint(unsigned long long actual, unsigned long long expected, const char* expr, const char* file, unsigned line)
{
    if (actual == expected) return 1;
    test__report(file, line, "%s: got %llu (0x%llx), want %llu (0x%llx)", expr, actual, actual, expected, expected);
    return 0;
}

static int test__expect_double(double actual, double expected, const char* expr, const char* file, unsigned line)
{
    if (actual == expected) return 1;
    test__report(file, line, "%s: got %.9g, want %.9g", expr, actual, expected);
    return 0;
}

static int test__expect_sv(String_View actual, String_View expected, const char* expr, const char* file, unsigned line)
{
    if (sv_eq(actual, expected)) return 1;
    test__report(file, line, "%s: got \"%.*s\", want \"%.*s\"", expr, (int)actual.length, actual.buffer ? actual.buffer : "",
                 (int)expected.length, expected.buffer ? expected.buffer : "");
    return 0;
}

#define TEST_EXPECT_INT(_ACTUAL_, _EXPECTED_) \
    test__expect_int((long long)(_ACTUAL_), (long long)(_EXPECTED_), #_ACTUAL_, __FILE__, __LINE__)
#define TEST_EXPECT_UINT(_ACTUAL_, _EXPECTED_) \
    test__expect_uint((unsigned long long)(_ACTUAL_), (unsigned long long)(_EXPECTED_), #_ACTUAL_, __FILE__, __LINE__)
#define TEST_EXPECT_FLOAT(_ACTUAL_, _EXPECTED_) \
    test__expect_double((double)(_ACTUAL_), (double)(_EXPECTED_), #_ACTUAL_, __FILE__, __LINE__)
// A String_View against a String_View.
#define TEST_EXPECT_SV(_ACTUAL_, _EXPECTED_) \
    test__expect_sv((_ACTUAL_), (_EXPECTED_), #_ACTUAL_, __FILE__, __LINE__)
// A String_View against a C string.
#define TEST_EXPECT_STR(_ACTUAL_, _EXPECTED_) \
    test__expect_sv((_ACTUAL_), string_view_s((char*)(_EXPECTED_)), #_ACTUAL_, __FILE__, __LINE__)

#define TEST_PASS() return TEST_RESULT_PASS

#define TEST_SKIP(_REASON_) \
    do { \
        fprintf(stderr, "  SKIP %s: %s\n", test__state.name, (_REASON_)); \
        return TEST_RESULT_SKIP; \
    } while (0)

typedef int (*Test_Fn)(void);

// Runs the tests; `names` is the stringified list of their names ("test_a, test_b").
static int test__run(Test_Fn const* tests, size_t count, const char* names, int argc, char** argv)
{
    int passed = 0, failed = 0, skipped = 0;
    const char* p = names;
    for (size_t i = 0; i < count; i++)
    {
        // The next name in the list.
        while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        const char* start = p;
        while (*p && *p != ',' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        char name[256];
        size_t n = (size_t)(p - start) < sizeof(name) - 1 ? (size_t)(p - start) : sizeof(name) - 1;
        memcpy(name, start, n);
        name[n] = 0;

        if (argc > 1)
        {
            int wanted = 0;
            for (int a = 1; a < argc; a++)
            {
                if (strcmp(argv[a], name) == 0) wanted = 1;
            }
            if (!wanted) continue;
        }

        test__state.name = name;
        test__state.failed = 0;
        int result = tests[i]();
        arena_free(&test__state.arena);
        if (result == TEST_RESULT_SKIP && !test__state.failed)
        {
            skipped++;
        }
        else if (result != TEST_RESULT_PASS || test__state.failed)
        {
            failed++;
            fprintf(stderr, "[FAIL] %s\n", name);
        }
        else
        {
            passed++;
            printf("[ ok ] %s\n", name);
        }
        fflush(stdout);
    }
    printf("%d passed, %d failed, %d skipped\n", passed, failed, skipped);
    return failed;
}

#define TEST_SUITE(...) \
    int main(int argc, char** argv) \
    { \
        static Test_Fn const TESTS[] = { __VA_ARGS__ }; \
        return test__run(TESTS, sizeof(TESTS) / sizeof(*TESTS), #__VA_ARGS__, argc, argv); \
    }

#endif // TEST_H
