/* C99 plus POSIX (clock_gettime in minunit); must come before any include */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "minunit.h"
#include "../src/counting_bloom.h"
#include "alloc_fail.h"

/* Allocation-failure tests for counting bloom; built and run by `make test-alloc` */

#define NUM_KEYS 24
#define EXPORT_PATH "./dist/alloc_test_counting_bloom.cbm"

static void key_name(int i, char* buf, size_t size) {
    snprintf(buf, size, "key-%d", i);
}

/*  checking reports COUNTING_BLOOM_FAILURE ("not present") when it can't
    allocate the hashes; otherwise a key that was added must be found */
static int __missing(const CountingBloom* cb, const char* key) {
    long before = cu_alloc_injected();
    int r = counting_bloom_check_string(cb, key);
    return r != COUNTING_BLOOM_SUCCESS && cu_alloc_injected() == before;
}

/* counting_bloom_init returns COUNTING_BLOOM_FAILURE, or a usable filter */
static int op_init(void* p) {
    (void)p;
    CountingBloom t;
    if (counting_bloom_init(&t, 100, 0.01) != COUNTING_BLOOM_SUCCESS)
        return 0;
    int bad = t.bloom == NULL;
    if (!bad && counting_bloom_add_string(&t, "x") == COUNTING_BLOOM_SUCCESS)
        bad |= __missing(&t, "x");
    counting_bloom_destroy(&t);
    return bad;
}

typedef struct {
    CountingBloom cb;
    int ok;
} cb_ctx;

static void setup_empty(void* p) {
    cb_ctx* c = (cb_ctx*)p;
    c->ok = counting_bloom_init(&c->cb, 1000, 0.01) == COUNTING_BLOOM_SUCCESS;
}

/* more hashes than add / check / remove keep on the stack, so they allocate them */
static void setup_many_hashes(void* p) {
    cb_ctx* c = (cb_ctx*)p;
    c->ok = counting_bloom_init(&c->cb, 1000, 1e-10f) == COUNTING_BLOOM_SUCCESS;
}

static void teardown(void* p) {
    cb_ctx* c = (cb_ctx*)p;
    if (c->ok)
        counting_bloom_destroy(&c->cb);
}

/*  each add / remove succeeds, or fails with COUNTING_BLOOM_FAILURE and leaves
    the filter as it was; every key still added is found and counted */
static int op_add_check_remove(void* p) {
    cb_ctx* c = (cb_ctx*)p;
    if (!c->ok)
        return 0;
    char added[NUM_KEYS] = {0};
    uint64_t count = 0;
    int i, bad = 0;
    char key[32];
    for (i = 0; i < NUM_KEYS; ++i) {
        key_name(i, key, sizeof(key));
        uint64_t bits = counting_bloom_count_set_bits(&c->cb);
        if (counting_bloom_add_string(&c->cb, key) == COUNTING_BLOOM_SUCCESS) {
            added[i] = 1;
            ++count;
        } else {
            bad |= counting_bloom_count_set_bits(&c->cb) != bits;  /* nothing was set */
        }
        bad |= c->cb.elements_added != count;
    }
    for (i = 0; i < NUM_KEYS; i += 2) {  /* remove every other key */
        key_name(i, key, sizeof(key));
        if (added[i] && counting_bloom_remove_string(&c->cb, key) == COUNTING_BLOOM_SUCCESS) {
            added[i] = 0;
            --count;
        }
        bad |= c->cb.elements_added != count;
    }
    for (i = 0; i < NUM_KEYS; ++i) {
        key_name(i, key, sizeof(key));
        if (!added[i])
            continue;
        bad |= __missing(&c->cb, key);
        long before = cu_alloc_injected();
        int n = counting_bloom_get_max_insertions(&c->cb, key);
        if (cu_alloc_injected() == before)
            bad |= n < 1;  /* it was added at least once */
    }
    return bad;
}


/* importing a file into memory returns COUNTING_BLOOM_FAILURE, or the same filter */
static void setup_file(void* p) {
    cb_ctx* c = (cb_ctx*)p;
    setup_empty(p);
    if (!c->ok)
        return;
    char key[32];
    int i;
    for (i = 0; i < 5; ++i) {
        key_name(i, key, sizeof(key));
        counting_bloom_add_string(&c->cb, key);
    }
    c->ok = counting_bloom_export(&c->cb, EXPORT_PATH) == COUNTING_BLOOM_SUCCESS;
}

static int op_file_import(void* p) {
    cb_ctx* c = (cb_ctx*)p;
    if (!c->ok)
        return 0;
    CountingBloom t;
    if (counting_bloom_import(&t, EXPORT_PATH) != COUNTING_BLOOM_SUCCESS)
        return 0;
    int bad = t.bloom == NULL || t.number_bits != c->cb.number_bits ||
              t.number_hashes != c->cb.number_hashes || t.elements_added != c->cb.elements_added ||
              memcmp(t.bloom, c->cb.bloom, c->cb.number_bits * sizeof(uint32_t)) != 0;
    counting_bloom_destroy(&t);
    return bad;
}


MU_TEST(test_init) {
    mu_assert_alloc_sweep(NULL, op_init, NULL, NULL);
}

MU_TEST(test_add_check_remove) {
    cb_ctx c;
    mu_assert_alloc_sweep(setup_many_hashes, op_add_check_remove, teardown, &c);
}

MU_TEST(test_file_import) {
    cb_ctx c;
    mu_assert_alloc_sweep(setup_file, op_file_import, teardown, &c);
    remove(EXPORT_PATH);
}


MU_TEST_SUITE(test_suite) {
    MU_RUN_TEST(test_init);
    MU_RUN_TEST(test_add_check_remove);
    MU_RUN_TEST(test_file_import);
}

int main(void) {
    printf("\nRunning counting bloom allocation-failure tests...\n");
    MU_RUN_SUITE(test_suite);
    MU_REPORT();
    printf("Number failed tests: %d\n", minunit_fail);
    return minunit_fail;
}
