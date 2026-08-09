/*
 * test_dict.c — Tests for hash table
 */
#include "../src/sds.h"
#include "../src/dict.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int tests_run = 0;
static int tests_pass = 0;

#define TEST(name) \
    printf("  [TEST] %-30s ", #name); tests_run++; do { void test_##name(); test_##name();

#define ENDTEST \
    tests_pass++; printf("PASS\n"); } while(0);

void test_dict_set_get() {
    dict *d = dict_create(8, NULL);
    sds k = sds_from("key1");
    sds v = sds_from("value1");
    dict_set(d, k, v);
    sds got = (sds)dict_get(d, k);
    assert(got != NULL);
    assert(strcmp(got, "value1") == 0);
    sds_free(k); sds_free(v);
    dict_destroy(d);
}

void test_dict_del() {
    dict *d = dict_create(8, NULL);
    sds k = sds_from("key1");
    dict_set(d, k, sds_from("value1"));
    assert(dict_del(d, k) == true);
    assert(dict_get(d, k) == NULL);
    assert(dict_del(d, k) == false); /* already deleted */
    sds_free(k);
    dict_destroy(d);
}

void test_dict_many() {
    dict *d = dict_create(8, NULL);
    /* Insert 100 items — should trigger resize. */
    for (int i = 0; i < 100; i++) {
        sds k = sds_catprintf(sds_empty(), "key%d", i);
        sds v = sds_catprintf(sds_empty(), "val%d", i);
        dict_set(d, k, v);
        sds_free(k); sds_free(v);
    }
    assert(dict_size(d) == 100);
    /* Verify all. */
    for (int i = 0; i < 100; i++) {
        sds k = sds_catprintf(sds_empty(), "key%d", i);
        sds v = (sds)dict_get(d, k);
        assert(v != NULL);
        sds_free(k);
    }
    /* Delete half. */
    for (int i = 0; i < 50; i++) {
        sds k = sds_catprintf(sds_empty(), "key%d", i);
        dict_del(d, k);
        sds_free(k);
    }
    assert(dict_size(d) == 50);
    dict_destroy(d);
}

void test_dict_has() {
    dict *d = dict_create(8, NULL);
    sds k = sds_from("exists");
    dict_set(d, k, sds_from("yes"));
    assert(dict_has(d, k) == true);
    sds missing = sds_from("missing");
    assert(dict_has(d, missing) == false);
    sds_free(k); sds_free(missing);
    dict_destroy(d);
}

int main() {
    printf("=== Dict Tests ===\n");
    TEST(dict_set_get) ENDTEST
    TEST(dict_del) ENDTEST
    TEST(dict_many) ENDTEST
    TEST(dict_has) ENDTEST
    printf("\n%d/%d tests passed.\n", tests_pass, tests_run);
    return tests_pass == tests_run ? 0 : 1;
}
