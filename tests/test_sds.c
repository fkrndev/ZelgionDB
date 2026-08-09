/*
 * test_sds.c — Tests for Simple Dynamic Strings
 */
#include "../src/sds.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int tests_run = 0;
static int tests_pass = 0;

#define TEST(name) \
    printf("  [TEST] %-30s ", #name); tests_run++; do { void test_##name(); test_##name();

#define ENDTEST \
    tests_pass++; printf("PASS\n"); } while(0);

void test_sds_from() {
    sds s = sds_from("hello");
    assert(SDS_LEN(s) == 5);
    assert(strcmp(s, "hello") == 0);
    sds_free(s);
}

void test_sds_cat() {
    sds s = sds_from("hello");
    s = sds_cat(s, " world");
    assert(SDS_LEN(s) == 11);
    assert(strcmp(s, "hello world") == 0);
    sds_free(s);
}

void test_sds_dup() {
    sds s = sds_from("original");
    sds d = sds_dup(s);
    assert(SDS_LEN(d) == SDS_LEN(s));
    assert(strcmp(d, s) == 0);
    /* Modify original — dup should be unaffected. */
    s = sds_cat(s, "!");
    assert(strcmp(d, "original") == 0);
    sds_free(s);
    sds_free(d);
}

void test_sds_len() {
    sds s = sds_empty();
    assert(SDS_LEN(s) == 0);
    s = sds_cat(s, "abc");
    assert(SDS_LEN(s) == 3);
    sds_free(s);
}

void test_sds_catprintf() {
    sds s = sds_empty();
    s = sds_catprintf(s, "value=%d", 42);
    assert(strcmp(s, "value=42") == 0);
    sds_free(s);
}

void test_sds_from_longlong() {
    sds s = sds_from_longlong(12345);
    assert(strcmp(s, "12345") == 0);
    sds_free(s);
    s = sds_from_longlong(-99);
    assert(strcmp(s, "-99") == 0);
    sds_free(s);
}

void test_sds_cmp() {
    sds a = sds_from("abc");
    sds b = sds_from("abc");
    sds c = sds_from("abd");
    assert(sds_cmp(a, b) == 0);
    assert(sds_cmp(a, c) < 0);
    sds_free(a); sds_free(b); sds_free(c);
}

void test_sds_range() {
    sds s = sds_from("hello world");
    s = sds_range(s, 0, 4);
    assert(strcmp(s, "hello") == 0);
    sds_free(s);
}

int main() {
    printf("=== SDS Tests ===\n");
    TEST(sds_from) ENDTEST
    TEST(sds_cat) ENDTEST
    TEST(sds_dup) ENDTEST
    TEST(sds_len) ENDTEST
    TEST(sds_catprintf) ENDTEST
    TEST(sds_from_longlong) ENDTEST
    TEST(sds_cmp) ENDTEST
    TEST(sds_range) ENDTEST
    printf("\n%d/%d tests passed.\n", tests_pass, tests_run);
    return tests_pass == tests_run ? 0 : 1;
}
