/*
 * test_resp.c — Tests for RESP protocol parser
 */
#include "../src/sds.h"
#include "../src/resp.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int tests_run = 0;
static int tests_pass = 0;

#define TEST(name) \
    printf("  [TEST] %-30s ", #name); tests_run++; do { void test_##name(); test_##name();

#define ENDTEST \
    tests_pass++; printf("PASS\n"); } while(0);

void test_resp_simple_string() {
    const char *buf = "+OK\r\n";
    resp_value *v = NULL;
    int n = resp_parse(buf, strlen(buf), &v);
    assert(n == 5);
    assert(v->type == RESP_STRING);
    assert(strcmp(v->data, "OK") == 0);
    resp_free(v);
}

void test_resp_error() {
    const char *buf = "-ERR unknown\r\n";
    resp_value *v = NULL;
    int n = resp_parse(buf, strlen(buf), &v);
    assert(n == 14);
    assert(v->type == RESP_ERROR);
    resp_free(v);
}

void test_resp_integer() {
    const char *buf = ":42\r\n";
    resp_value *v = NULL;
    int n = resp_parse(buf, strlen(buf), &v);
    assert(n == 5);
    assert(v->type == RESP_INTEGER);
    assert(v->integer == 42);
    resp_free(v);
}

void test_resp_bulk() {
    const char *buf = "$5\r\nhello\r\n";
    resp_value *v = NULL;
    int n = resp_parse(buf, strlen(buf), &v);
    assert(n == 11);
    assert(v->type == RESP_BULK);
    assert(SDS_LEN(v->data) == 5);
    assert(strcmp(v->data, "hello") == 0);
    resp_free(v);
}

void test_resp_nil_bulk() {
    const char *buf = "$-1\r\n";
    resp_value *v = NULL;
    int n = resp_parse(buf, strlen(buf), &v);
    assert(n == 5);
    assert(v->type == RESP_NIL);
    resp_free(v);
}

void test_resp_array() {
    /* *2\r\n$3\r\nfoo\r\n$3\r\nbar\r\n */
    const char *buf = "*2\r\n$3\r\nfoo\r\n$3\r\nbar\r\n";
    resp_value *v = NULL;
    int n = resp_parse(buf, strlen(buf), &v);
    assert(n == 22);
    assert(v->type == RESP_ARRAY);
    assert(v->count == 2);
    assert(strcmp(v->elements[0]->data, "foo") == 0);
    assert(strcmp(v->elements[1]->data, "bar") == 0);
    resp_free(v);
}

void test_resp_incomplete() {
    const char *buf = "$5\r\nhel";
    resp_value *v = NULL;
    int n = resp_parse(buf, strlen(buf), &v);
    assert(n == 0); /* incomplete */
    assert(v == NULL);
}

void test_resp_command() {
    /* Simulates: SET key value */
    const char *buf = "*3\r\n$3\r\nSET\r\n$3\r\nkey\r\n$5\r\nvalue\r\n";
    resp_value *v = NULL;
    int n = resp_parse(buf, strlen(buf), &v);
    assert(n > 0);
    assert(v->type == RESP_ARRAY);
    assert(v->count == 3);
    assert(strcmp(v->elements[0]->data, "SET") == 0);
    resp_free(v);
}

int main() {
    printf("=== RESP Tests ===\n");
    TEST(resp_simple_string) ENDTEST
    TEST(resp_error) ENDTEST
    TEST(resp_integer) ENDTEST
    TEST(resp_bulk) ENDTEST
    TEST(resp_nil_bulk) ENDTEST
    TEST(resp_array) ENDTEST
    TEST(resp_incomplete) ENDTEST
    TEST(resp_command) ENDTEST
    printf("\n%d/%d tests passed.\n", tests_pass, tests_run);
    return tests_pass == tests_run ? 0 : 1;
}
