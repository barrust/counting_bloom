/* C99 plus POSIX (dup, fileno, clock_gettime in minunit); must come before any include */
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <math.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <openssl/evp.h>
#include <openssl/md5.h>

#include "minunit.h"
#include "../src/counting_bloom.h"


static int calculate_md5sum(const char* filename, char* digest);
static off_t fsize(const char* filename);

CountingBloom cb;

void test_setup(void) {
    counting_bloom_init(&cb, 50000, 0.01);
}

void test_teardown(void) {
    counting_bloom_destroy(&cb);
}


/*******************************************************************************
*   Test setup
*******************************************************************************/
MU_TEST(test_bloom_version) {
    /* the version macros said 1.0.3 after 1.1.0 was released */
    char version[32] = {0};
    snprintf(version, sizeof(version), "%d.%d.%d", COUNTING_BLOOMFILTER_MAJOR, COUNTING_BLOOMFILTER_MINOR, COUNTING_BLOOMFILTER_REVISION);
    mu_assert_string_eq(version, counting_bloom_get_version());
    mu_assert_string_eq("1.1.0", counting_bloom_get_version());
}

MU_TEST(test_bloom_setup) {
    mu_assert_int_eq(50000, cb.estimated_elements);
    float fpr = 0.01;
    mu_assert_double_eq(fpr, cb.false_positive_probability);
    mu_assert_int_eq(7, cb.number_hashes);
    mu_assert_int_eq(479253, cb.number_bits);
    mu_assert_int_eq(0, cb.elements_added);

    mu_assert_null(cb.filepointer);
    mu_assert_not_null(cb.hash_function);
}

MU_TEST(test_bloom_setup_returns) {
    CountingBloom bf;
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init(&bf, 0, 0.01));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init(&bf, 50000, 1.01));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init(&bf, 50000, -0.01));
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_init(&bf, 50000, 0.01));
    counting_bloom_destroy(&bf);
}

MU_TEST(test_bloom_on_disk_setup) {
    char filepath[] = "./dist/test_bloom_on_disk_setup.blm";

    CountingBloom bf;
    int r = counting_bloom_init_on_disk(&bf, 50000, 0.01, filepath);

    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, r);
    mu_assert_int_eq(50000, bf.estimated_elements);
    float fpr = 0.01;
    mu_assert_double_eq(fpr, bf.false_positive_probability);
    mu_assert_int_eq(7, bf.number_hashes);
    mu_assert_int_eq(479253, cb.number_bits);
    mu_assert_int_eq(0, bf.elements_added);

    mu_assert_not_null(bf.filepointer);
    mu_assert_not_null(bf.hash_function);

    counting_bloom_destroy(&bf);
    remove(filepath);
}

MU_TEST(test_bloom_on_disk_setup_returns) {
    char filepath[] = "./dist/test_bloom_on_disk_setup_returns.blm";
    CountingBloom bf;
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init_on_disk(&bf, 0, 0.01, filepath));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init_on_disk(&bf, 50000, 1.01, filepath));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init_on_disk(&bf, 50000, -0.01, filepath));
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_init_on_disk(&bf, 50000, 0.01, filepath));
    counting_bloom_destroy(&bf);
    remove(filepath);
}

/*******************************************************************************
*   Test hashing
*******************************************************************************/
MU_TEST(test_bloom_hashes_values) {
    uint64_t vals[] = {15902901984413996407ULL, 13757982394814800524ULL, 14025518860217559917ULL, 5646210032526140290ULL, 6127913770875964707ULL};
    uint64_t* hashes = counting_bloom_calculate_hashes(&cb, "foo", 5);
    for (int i = 0; i < 5; ++i)
        mu_assert_int_eq(vals[i], hashes[i]);
    free(hashes);
}

MU_TEST(test_bloom_hashes_start_collisions) {
    // see https://github.com/barrust/pyprobables/issues/62#issue-913502606
    // the hashes start the same, but we want them to diverge for everything else
    uint64_t* hashes_foo = counting_bloom_calculate_hashes(&cb, "gMPflVXtwGDXbIhP73TX", 5);
    uint64_t* hashes_bar = counting_bloom_calculate_hashes(&cb, "LtHf1prlU1bCeYZEdqWf", 5);
    mu_assert_int_eq(hashes_foo[0], hashes_bar[0]);
    for (int i = 1; i < 5; ++i)
        mu_assert_int_not_eq(hashes_foo[i], hashes_bar[i]);
    free(hashes_foo);
    free(hashes_bar);
}

/* the original hash: FNV-1a of the key, one pass per hash, offset basis + 31 * seed */
static uint64_t __reference_fnv_1a(const char* key, int seed) {
    uint64_t h = 14695981039346656037ULL + (31 * (uint64_t)seed);
    for (size_t i = 0; i < strlen(key); ++i) {
        h = (h ^ (unsigned char)key[i]) * 1099511628211ULL;
    }
    return h;
}

MU_TEST(test_bloom_hashes_match_reference) {
    /* all the hashes are computed in one pass now; the values must not change
       (exported filters depend on them): check counts across the 8-lane groups
       and the stack limit, and keys of several lengths */
    const char* keys[] = {"", "a", "foo", "gMPflVXtwGDXbIhP73TX", "a much longer key with spaces and \xff bytes"};
    int errors = 0;
    for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); ++k) {
        for (unsigned int n = 1; n <= 40; ++n) {
            uint64_t* hashes = counting_bloom_calculate_hashes(&cb, keys[k], n);
            for (unsigned int i = 0; i < n; ++i) {
                errors += hashes[i] != __reference_fnv_1a(keys[k], (int)i);
            }
            free(hashes);
        }
    }
    mu_assert_int_eq(0, errors);
}

MU_TEST(test_bloom_many_hashes) {
    /* more hashes than fit on the stack: add / check / remove allocate the hashes */
    CountingBloom c, alt;
    counting_bloom_init(&c, 1000, 1e-10f);
    counting_bloom_init(&alt, 1000, 1e-10f);
    mu_check(c.number_hashes > 32);
    int errors = 0;
    for (int i = 0; i < 500; ++i) {
        char key[16] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_add_string(&c, key) != COUNTING_BLOOM_SUCCESS;
        uint64_t* h = counting_bloom_calculate_hashes(&alt, key, alt.number_hashes);
        errors += counting_bloom_add_string_alt(&alt, h, alt.number_hashes) != COUNTING_BLOOM_SUCCESS;
        free(h);
    }
    for (int i = 0; i < 500; ++i) {
        char key[16] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_check_string(&c, key) != COUNTING_BLOOM_SUCCESS;
        errors += counting_bloom_get_max_insertions(&c, key) < 1;
    }
    mu_assert_int_eq(0, errors);
    mu_assert_int_eq(0, memcmp(c.bloom, alt.bloom, c.number_bits * sizeof(uint32_t)));  /* same counts either way */
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_remove_string(&c, "0"));
    mu_assert_int_eq(499, c.elements_added);
    counting_bloom_destroy(&c);
    counting_bloom_destroy(&alt);
}

/*******************************************************************************
*   Test set and check
*******************************************************************************/
MU_TEST(test_bloom_set) {
    int errors = 0;
    for (int i = 0; i < 3000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_add_string(&cb, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(0, errors);
    mu_assert_int_eq(3000, cb.elements_added);

    errors = 0;
    for (int i = 0; i < 3000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_check_string(&cb, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(0, errors);
}

MU_TEST(test_bloom_set_failure) {
    uint64_t* hashes = counting_bloom_calculate_hashes(&cb, "three", 3); // we want too few!
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_add_string_alt(&cb, hashes, 3));
    free(hashes);
}

MU_TEST(test_bloom_set_on_disk) {
    /*  set on disk is different than in memory because some values have to be
        updated on disk; so this must be tested seperately */
    char filepath[] = "./dist/test_bloom_set_on_disk.blm";

    CountingBloom bf;
    counting_bloom_init_on_disk(&bf, 50000, 0.01, filepath);

    int errors = 0;
    for (int i = 0; i < 3000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_add_string(&bf, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(0, errors);
    mu_assert_int_eq(3000, bf.elements_added);

    errors = 0;
    for (int i = 0; i < 3000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_check_string(&bf, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(0, errors);
    counting_bloom_destroy(&bf);

    // make sure elements added is correct!
    counting_bloom_import(&bf, filepath);
    mu_assert_int_eq(3000, bf.elements_added);
    counting_bloom_destroy(&bf);
    remove(filepath);
}

MU_TEST(test_bloom_check) {
    int errors = 0;
    for (int i = 0; i < 3000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_add_string(&cb, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }

    /* check things that are not present */
    errors = 0;
    for (int i = 3000; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_check_string(&cb, key) == COUNTING_BLOOM_FAILURE ? 0 : 1;
    }
    mu_assert_int_eq(0, errors);
}

MU_TEST(test_bloom_check_false_positive) {
    int errors = 0;
    for (int i = 0; i < 50000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_add_string(&cb, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }

    /* check things that are not present */
    errors = 0;
    for (int i = 50000; i < 51000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_check_string(&cb, key) == COUNTING_BLOOM_FAILURE ? 0 : 1;
    }
    mu_assert_int_eq(5, errors);  // there are 5 false positives!
}

MU_TEST(test_bloom_check_failure) {
    uint64_t* hashes = counting_bloom_calculate_hashes(&cb, "three", 3); // we want too few!
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_check_string_alt(&cb, hashes, 3));
    free(hashes);
}

MU_TEST(test_bloom_get_max_insertions) {
    int errors = 0;
    for (int i = 0; i < 3000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_add_string(&cb, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
        if (i % 2 == 0)
            errors += counting_bloom_add_string(&cb, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(0, errors);
    mu_assert_int_eq(4500, cb.elements_added);

    errors = 0;
    for (int i = 0; i < 3000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        int res = counting_bloom_get_max_insertions(&cb, key);
        if (i % 2 == 0)
            errors += res == 2 ? 0 : 1;  // should be there twice!
        else
            errors += res == 1 ? 0 : 1;  // should be there once!
    }
    mu_assert_int_eq(0, errors);
}

MU_TEST(test_bloom_get_max_insertions_missing) {
    int errors = 0;
    for (int i = 0; i < 1500; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_add_string(&cb, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
        errors += counting_bloom_add_string(&cb, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(0, errors);
    mu_assert_int_eq(3000, cb.elements_added);

    for (int i = 0; i < 3000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);

        int res = counting_bloom_get_max_insertions(&cb, key);

        if (i < 1500) {
            errors += res == 2 ? 0 : 1;  // check we got the insertion
        } else {
            errors += res == 0 ? 0 : 1;  // check we got nothing returned
        }
    }

    mu_assert_int_eq(0, errors);
}

MU_TEST(test_bloom_get_max_insertions_large_counts) {
    /* counts above INT_MAX came back negative: a saturated count (UINT32_MAX)
       as -1, the same as COUNTING_BLOOM_FAILURE; they are now INT_MAX ("at least") */
    uint64_t* hashes = counting_bloom_calculate_hashes(&cb, "test", cb.number_hashes);
    uint32_t counts[] = {5, (uint32_t)INT_MAX, (uint32_t)INT_MAX + 1, UINT32_MAX};
    int expected[] = {5, INT_MAX, INT_MAX, INT_MAX};
    for (int c = 0; c < 4; ++c) {
        for (unsigned int i = 0; i < cb.number_hashes; ++i) {
            cb.bloom[hashes[i] % cb.number_bits] = counts[c];
        }
        mu_assert_int_eq(expected[c], counting_bloom_get_max_insertions(&cb, "test"));
        mu_assert_int_eq(expected[c], counting_bloom_get_max_insertions_alt(&cb, hashes, cb.number_hashes));
    }
    free(hashes);
}

MU_TEST(test_bloom_remove) {
    int errors = 0;
    for (int i = 0; i < 3000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_add_string(&cb, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
        if (i % 2 == 0)
            errors += counting_bloom_add_string(&cb, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(0, errors);
    mu_assert_int_eq(4500, cb.elements_added);

    errors = 0;
    for (int i = 0; i < 1500; i+=2) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        int res = counting_bloom_get_max_insertions(&cb, key);
        errors += res == 2 ? 0 : 1;  // should be there twice!

        res = counting_bloom_remove_string(&cb, key);
        errors += res == COUNTING_BLOOM_SUCCESS ? 0 : 1;  // check we got success

        res = counting_bloom_get_max_insertions(&cb, key);
        errors += res == 1 ? 0 : 1;  // should be there once!
    }
    mu_assert_int_eq(0, errors);
}

MU_TEST(test_bloom_remove_fail) {
    int errors = 0;
    for (int i = 0; i < 1500; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_add_string(&cb, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(0, errors);
    mu_assert_int_eq(1500, cb.elements_added);

    for (int i = 0; i < 3000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);

        int res = counting_bloom_remove_string(&cb, key);

        if (i < 1500) {
            errors += res == COUNTING_BLOOM_SUCCESS ? 0 : 1;  // check we got success
        } else {
            errors += res == COUNTING_BLOOM_FAILURE ? 0 : 1;  // check we got success
        }
    }

    mu_assert_int_eq(0, errors);
    mu_assert_int_eq(0, cb.elements_added);
}

/* "12" hashes to indices 27, 53, 27, and 50 in a filter for 10 elements at 0.05, so index 27
   is decremented twice when it is removed */
static void __key_twelve_indices(const CountingBloom* c, uint64_t* idx) {
    uint64_t* hashes = counting_bloom_calculate_hashes(c, "12", c->number_hashes);
    for (unsigned int i = 0; i < c->number_hashes; ++i) {
        idx[i] = hashes[i] % c->number_bits;
    }
    free(hashes);
}

MU_TEST(test_bloom_remove_repeated_index_fail) {
    CountingBloom c;
    counting_bloom_init(&c, 10, 0.05);
    mu_assert_int_eq(63, c.number_bits);
    mu_assert_int_eq(4, c.number_hashes);
    uint64_t idx[4];
    __key_twelve_indices(&c, idx);
    mu_assert_int_eq(27, idx[0]);
    mu_assert_int_eq(53, idx[1]);
    mu_assert_int_eq(27, idx[2]);
    mu_assert_int_eq(50, idx[3]);

    /* "12" was not added (adding it puts 2 in index 27), but other keys make it look present: a false
       positive. Removing it would take index 27 below zero, so it must fail and change nothing */
    c.bloom[27] = 1;
    c.bloom[53] = 5;
    c.bloom[50] = 5;
    c.elements_added = 3;
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_remove_string(&c, "12"));
    mu_assert_int_eq(1, c.bloom[27]);  /* it went 1, 0, then wrapped around to UINT32_MAX */
    mu_assert_int_eq(5, c.bloom[53]);
    mu_assert_int_eq(5, c.bloom[50]);
    mu_assert_int_eq(3, c.elements_added);
    counting_bloom_destroy(&c);
}

MU_TEST(test_bloom_remove_repeated_index) {
    CountingBloom c;
    counting_bloom_init(&c, 10, 0.05);
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_add_string(&c, "12"));
    mu_assert_int_eq(2, c.bloom[27]);  /* once per appearance in the hashes */
    mu_assert_int_eq(1, c.bloom[53]);
    mu_assert_int_eq(1, c.bloom[50]);

    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_remove_string(&c, "12"));
    uint64_t total = 0;
    for (uint64_t i = 0; i < c.number_bits; ++i) {
        total += c.bloom[i];
    }
    mu_assert_int_eq(0, total);
    mu_assert_int_eq(0, c.elements_added);
    counting_bloom_destroy(&c);
}

MU_TEST(test_bloom_remove_elements_added_zero) {
    CountingBloom c;
    counting_bloom_init(&c, 10, 0.05);
    counting_bloom_add_string(&c, "12");
    c.elements_added = 0;  /* e.g. a filter built from data without its count */
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_remove_string(&c, "12"));
    mu_assert(c.elements_added == 0, "elements_added wrapped around");
    counting_bloom_destroy(&c);
}

/* a hash function that cannot allocate its results */
static uint64_t* __null_hash(int num_hashes, const char* str) {
    (void)num_hashes;
    (void)str;
    return NULL;
}

MU_TEST(test_bloom_hash_allocation_failure) {
    CountingBloom c;
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_init_alt(&c, 100, 0.05, __null_hash));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_add_string(&c, "test"));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_check_string(&c, "test"));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_get_max_insertions(&c, "test"));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_remove_string(&c, "test"));
    mu_assert_int_eq(0, c.elements_added);
    counting_bloom_destroy(&c);
}

MU_TEST(test_bloom_init_zero_hashes) {
    CountingBloom c;
    /* a false positive rate above about 0.7 gives 0 hashes, and every check would succeed */
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init(&c, 1000, 0.9));
    char filepath[] = "./dist/test_counting_bloom_init_zero_hashes.cbm";
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init_on_disk(&c, 1000, 0.9, filepath));
    struct stat st;
    mu_assert_int_eq(-1, stat(filepath, &st));  /* no file is created */

    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_init(&c, 1000, 0.5));
    mu_assert_int_eq(1, c.number_hashes);
    counting_bloom_destroy(&c);
}

MU_TEST(test_bloom_init_too_large) {
    /* the bit count overflowed and the failed allocation went unchecked:
       init reported success with no counts array */
    CountingBloom c;
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init(&c, (uint64_t)1 << 62, 0.01));
    counting_bloom_destroy(&c);
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init(&c, UINT64_MAX, 0.01));
    counting_bloom_destroy(&c);
}

MU_TEST(test_bloom_destroy_after_failed_init) {
    /* init used to return before setting any field, so destroy freed (or closed) garbage */
    CountingBloom c;
    memset(&c, 0xAB, sizeof(c));  /* like an uninitialised stack variable */
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init(&c, 0, 0.01));
    counting_bloom_destroy(&c);
    memset(&c, 0xAB, sizeof(c));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init_on_disk(&c, 0, 0.01, "./dist/unused.cbm"));
    counting_bloom_destroy(&c);
    memset(&c, 0xAB, sizeof(c));  /* the file can't be created */
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init_on_disk(&c, 100, 0.01, "./dist/no_such_dir/x.cbm"));
    counting_bloom_destroy(&c);
}

MU_TEST(test_bloom_current_false_positive_rate_large) {
    CountingBloom c;
    counting_bloom_init(&c, 10, 0.05);
    /*  The rate only uses these values, so use those of a filter for a billion elements at 0.01
        holding 400 million, without allocating it: 7 * 400 million does not fit in an int */
    unsigned int hashes = c.number_hashes;
    c.number_hashes = 7;
    c.number_bits = 9585058378ULL;
    c.elements_added = 400000000ULL;
    double expected = pow(1 - exp(-7.0 * 400000000.0 / 9585058378.0), 7);
    mu_assert_double_between(expected * 0.999, expected * 1.001, counting_bloom_current_false_positive_rate(&c));
    c.number_hashes = hashes;
    c.number_bits = 63;
    counting_bloom_destroy(&c);
}

MU_TEST(test_bloom_remove_on_disk_with_failures) {
    /*  set on disk is different than in memory because some values have to be
        updated on disk; so this must be tested seperately */
    char filepath[] = "./dist/test_bloom_set_on_disk.blm";
    int errors = 0;
    CountingBloom bf;
    counting_bloom_init_on_disk(&bf, 50000, 0.01, filepath);

    for (int i = 0; i < 1500; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_add_string(&bf, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(0, errors);
    mu_assert_int_eq(1500, bf.elements_added);

    for (int i = 0; i < 3000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);

        int res = counting_bloom_remove_string(&bf, key);

        if (i < 1500) {
            errors += res == COUNTING_BLOOM_SUCCESS ? 0 : 1;  // check we got success
        } else {
            errors += res == COUNTING_BLOOM_FAILURE ? 0 : 1;  // check we got success
        }
    }

    mu_assert_int_eq(0, errors);
    mu_assert_int_eq(0, bf.elements_added);

    counting_bloom_destroy(&bf);

    // re-import the counting bloom filter to see if elements added was correctly set!
    counting_bloom_import(&bf, filepath);
    mu_assert_int_eq(0, bf.elements_added);
    counting_bloom_destroy(&bf);

    remove(filepath);
}

/*******************************************************************************
*   Test clear/reset
*******************************************************************************/
MU_TEST(test_bloom_clear) {
    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        counting_bloom_add_string(&cb, key);
    }
    mu_assert_int_eq(5000, cb.elements_added);

    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_clear(&cb));

    mu_assert_int_eq(0, cb.elements_added);

    int errors = 0;
    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_check_string(&cb, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(5000, errors);
}

MU_TEST(test_bloom_clear_on_disk) {
    char filepath[] = "./dist/test_bloom_set_on_disk.blm";
    CountingBloom bf;
    counting_bloom_init_on_disk(&bf, 50000, 0.01, filepath);
    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        counting_bloom_add_string(&bf, key);
    }
    mu_assert_int_eq(5000, bf.elements_added);

    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_clear(&bf));

    mu_assert_int_eq(0, bf.elements_added);

    int errors = 0;
    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_check_string(&bf, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(5000, errors);

    counting_bloom_destroy(&bf);

    // re-import the counting bloom filter to see if elements added was correctly set!
    counting_bloom_import(&bf, filepath);
    mu_assert_int_eq(0, bf.elements_added);
    counting_bloom_destroy(&bf);

    remove(filepath);
}

/*******************************************************************************
*   Test statistics
*******************************************************************************/
MU_TEST(test_bloom_current_false_positive_rate) {
    mu_assert_double_eq(0.00000, counting_bloom_current_false_positive_rate(&cb));

    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        counting_bloom_add_string(&cb, key);
    }

    mu_assert_double_between(0.0000, 0.0010, counting_bloom_current_false_positive_rate(&cb));

    for (int i = 5000; i < 50000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        counting_bloom_add_string(&cb, key);
    }

    mu_assert_double_between(0.00990, 0.01010, counting_bloom_current_false_positive_rate(&cb));
}

MU_TEST(test_bloom_count_set_bits) {
    mu_assert_int_eq(0, counting_bloom_count_set_bits(&cb));

    counting_bloom_add_string(&cb, "a");
    mu_assert_int_eq(cb.number_hashes, counting_bloom_count_set_bits(&cb));

    /* add a few keys */
    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        counting_bloom_add_string(&cb, key);
    }
    mu_assert_int_eq(32931, counting_bloom_count_set_bits(&cb));
}

MU_TEST(test_bloom_export_size) {  // size is in bytes
    mu_assert_int_eq(1917032, counting_bloom_export_size(&cb));

    CountingBloom bf;
    counting_bloom_init(&bf, 100000, .5);
    mu_assert_int_eq(577100, counting_bloom_export_size(&bf));
    counting_bloom_destroy(&bf);

    counting_bloom_init(&bf, 100000, .1);
    mu_assert_int_eq(1917032, counting_bloom_export_size(&bf));
    counting_bloom_destroy(&bf);

    counting_bloom_init(&bf, 100000, .05);
    mu_assert_int_eq(2494112, counting_bloom_export_size(&bf));
    counting_bloom_destroy(&bf);

    counting_bloom_init(&bf, 100000, .01);
    mu_assert_int_eq(3834044, counting_bloom_export_size(&bf));
    counting_bloom_destroy(&bf);

    counting_bloom_init(&bf, 100000, .001);
    mu_assert_int_eq(5751056, counting_bloom_export_size(&bf));
    counting_bloom_destroy(&bf);
}

MU_TEST(test_bloom_export_size_matches_file) {
    /* export_size counted the footer as 12 bytes; the file has 20 */
    char filepath[] = "./dist/test_bloom_export_size_matches_file.cbm";
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_export(&cb, filepath));
    mu_assert_int_eq(fsize(filepath), counting_bloom_export_size(&cb));
    remove(filepath);
}

// MU_TEST(test_bloom_estimate_elements) {
//     for (int i = 0; i < 5000; ++i) {
//         char key[10] = {0};
//         snprintf(key, sizeof(key), "%d", i);
//         counting_bloom_add_string(&cb, key);
//     }
//     mu_assert_int_eq(5000, b.elements_added);
//     mu_assert_int_eq(4974, counting_bloom_estimate_elements(&cb));
//
//     for (int i = 5000; i < 10000; ++i) {
//         char key[10] = {0};
//         snprintf(key, sizeof(key), "%d", i);
//         counting_bloom_add_string(&cb, key);
//     }
//     mu_assert_int_eq(10000, b.elements_added);
//     mu_assert_int_eq(9960, counting_bloom_estimate_elements(&cb));
// }

/*******************************************************************************
*   Test Import / Export
*******************************************************************************/
MU_TEST(test_bloom_export) {
    char filepath[] = "./dist/test_bloom_export.blm";
    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        counting_bloom_add_string(&cb, key);
    }

    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_export(&cb, filepath));

    char digest[33] = {0};
    calculate_md5sum(filepath, digest);
    mu_assert_string_eq("2f654476510dd72810b0cb4142caafda", digest);
    mu_assert_int_eq(1917032, fsize(filepath));
    remove(filepath);
}

MU_TEST(test_bloom_export_on_disk) {
    // exporting on disk just closes the file!
    char filepath[] = "./dist/test_bloom_export_on_disk.blm";

    CountingBloom bf;
    counting_bloom_init_on_disk(&bf, 50000, 0.01, filepath);

    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        counting_bloom_add_string(&bf, key);
    }

    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_export(&bf, filepath));

    counting_bloom_destroy(&bf);

    char digest[33] = {0};
    calculate_md5sum(filepath, digest);
    mu_assert_string_eq("2f654476510dd72810b0cb4142caafda", digest);
    mu_assert_int_eq(1917032, fsize(filepath));
    remove(filepath);
}

MU_TEST(test_bloom_export_on_disk_other_path) {
    /* exporting an on-disk filter to another path used to write nothing */
    char disk[] = "./dist/test_bloom_on_disk_src.cbm";
    char other[] = "./dist/test_bloom_on_disk_other.cbm";
    remove(other);
    CountingBloom bf;
    counting_bloom_init_on_disk(&bf, 50000, 0.01, disk);
    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        counting_bloom_add_string(&bf, key);
    }
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_export(&bf, other));
    counting_bloom_destroy(&bf);

    char digest[33] = {0};
    calculate_md5sum(other, digest);
    mu_assert_string_eq("2f654476510dd72810b0cb4142caafda", digest);  /* same as an in-memory export */
    mu_assert_int_eq(1917032, fsize(other));
    remove(disk);
    remove(other);
}

MU_TEST(test_bloom_export_write_failure) {
    /* a failed write (here: a full device, Linux only) used to be reported as success */
    FILE* full = fopen("/dev/full", "wb");
    if (full == NULL) {
        return;  /* no /dev/full on this platform */
    }
    fclose(full);
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_export(&cb, "/dev/full"));
}

MU_TEST(test_bloom_init_on_disk_file) {
    /* the empty counts are written in blocks: the file must still be the export
       size, with every count zero (479253 counts is not a whole number of blocks) */
    char filepath[] = "./dist/test_bloom_init_on_disk_file.cbm";
    CountingBloom bf;
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_init_on_disk(&bf, 50000, 0.01, filepath));
    mu_assert_int_eq(479253, bf.number_bits);
    uint64_t expected_size = counting_bloom_export_size(&bf);
    counting_bloom_destroy(&bf);
    mu_assert_int_eq(expected_size, fsize(filepath));
    FILE* f = fopen(filepath, "rb");
    uint32_t count, nonzero = 0;
    for (uint64_t i = 0; i < 479253; ++i) {
        mu_check(fread(&count, sizeof(count), 1, f) == 1);
        nonzero += count != 0;
    }
    fclose(f);
    mu_assert_int_eq(0, nonzero);
    remove(filepath);
}

MU_TEST(test_bloom_on_disk_count_persists) {
    /* the count is stored in the file's footer (through the mapping) as elements
       are added and removed, and when the filter is cleared */
    char filepath[] = "./dist/test_bloom_on_disk_count.cbm";
    CountingBloom bf;
    counting_bloom_init_on_disk(&bf, 50000, 0.01, filepath);
    for (int i = 0; i < 1234; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        counting_bloom_add_string(&bf, key);
    }
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_remove_string(&bf, "0"));
    counting_bloom_destroy(&bf);
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_import(&bf, filepath));
    mu_assert_int_eq(1233, bf.elements_added);
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_check_string(&bf, "1233"));
    counting_bloom_destroy(&bf);

    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_import_on_disk(&bf, filepath));
    counting_bloom_clear(&bf);
    counting_bloom_destroy(&bf);
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_import(&bf, filepath));
    mu_assert_int_eq(0, bf.elements_added);
    mu_assert_int_eq(0, counting_bloom_count_set_bits(&bf));
    counting_bloom_destroy(&bf);
    remove(filepath);
}

MU_TEST(test_bloom_init_on_disk_write_failure) {
    /* a failed write (here: a full device, Linux only) stops the zero-filling and fails */
    FILE* full = fopen("/dev/full", "wb");
    if (full == NULL) {
        return;  /* no /dev/full on this platform */
    }
    fclose(full);
    CountingBloom bf;
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_init_on_disk(&bf, 50000, 0.01, "/dev/full"));
    counting_bloom_destroy(&bf);
}

MU_TEST(test_bloom_import) {
    char filepath[] = "./dist/test_bloom_import.blm";
    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        counting_bloom_add_string(&cb, key);
    }

    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_export(&cb, filepath));

    // now load the file back in!
    CountingBloom bf;
    counting_bloom_import(&bf, filepath);

    mu_assert_int_eq(50000, bf.estimated_elements);
    float fpr = 0.01;
    mu_assert_double_eq(fpr, bf.false_positive_probability);
    mu_assert_int_eq(7, bf.number_hashes);
    mu_assert_int_eq(479253, bf.number_bits);
    mu_assert_int_eq(5000, bf.elements_added);
    int errors = 0;
    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_check_string(&bf, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(0, errors);
    counting_bloom_destroy(&bf);
    remove(filepath);
}

/* NOTE: apparently import does not check all possible failures! */
MU_TEST(test_bloom_import_fail) {
    char filepath[] = "./dist/test_bloom_import_fail.blm";
    CountingBloom bf;
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import(&bf, filepath));
}

MU_TEST(test_bloom_import_read_only) {
    /* importing only reads the file, so a read-only file imports (it was also opened for writing, and failed) */
    if (geteuid() == 0) {
        printf("\nskipping test_bloom_import_read_only: root can open read-only files for writing\n");
        return;
    }
    char filepath[] = "./dist/test_bloom_import_read_only.blm";
    counting_bloom_add_string(&cb, "test");
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_export(&cb, filepath));
    chmod(filepath, S_IRUSR);

    CountingBloom bf;
    int res = counting_bloom_import(&bf, filepath);
    chmod(filepath, S_IRUSR | S_IWUSR);
    remove(filepath);
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, res);
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_check_string(&bf, "test"));
    counting_bloom_destroy(&bf);
}

MU_TEST(test_bloom_import_on_disk) {
    char filepath[] = "./dist/test_bloom_import.blm";
    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        counting_bloom_add_string(&cb, key);
    }

    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_export(&cb, filepath));

    // now load the file back in!
    CountingBloom bf;
    counting_bloom_import_on_disk(&bf, filepath);

    mu_assert_int_eq(50000, bf.estimated_elements);
    float fpr = 0.01;
    mu_assert_double_eq(fpr, bf.false_positive_probability);
    mu_assert_int_eq(7, bf.number_hashes);
    mu_assert_int_eq(479253, bf.number_bits);  // same as bloom_length
    mu_assert_int_eq(5000, bf.elements_added);
    int errors = 0;
    for (int i = 0; i < 5000; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        errors += counting_bloom_check_string(&bf, key) == COUNTING_BLOOM_SUCCESS ? 0 : 1;
    }
    mu_assert_int_eq(0, errors);
    counting_bloom_destroy(&bf);
    remove(filepath);
}

MU_TEST(test_bloom_import_on_disk_fail) {
    char filepath[] = "./dist/test_bloom_import_on_disk_fail.blm";
    CountingBloom bf;
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import_on_disk(&bf, filepath));
}

static void write_bytes(const char* path, const void* data, size_t n) {
    FILE* f = fopen(path, "wb");
    fwrite(data, 1, n, f);
    fclose(f);
}

/* a 36 byte file: 16 bytes of counts and a footer claiming estimated elements / fpr */
static void write_footer_file(const char* path, uint64_t est, float fpr) {
    unsigned char buf[16 + 2 * sizeof(uint64_t) + sizeof(float)] = {0};
    uint64_t added = 0;
    memcpy(buf + 16, &est, sizeof(est));
    memcpy(buf + 24, &added, sizeof(added));
    memcpy(buf + 32, &fpr, sizeof(fpr));
    write_bytes(path, buf, sizeof(buf));
}

MU_TEST(test_bloom_import_truncated_file) {
    /* a file too short for a footer used to import "successfully" with garbage */
    char filepath[] = "./dist/test_bloom_truncated.cbm";
    write_bytes(filepath, "abc", 3);
    CountingBloom bf;
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import(&bf, filepath));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import_on_disk(&bf, filepath));
    remove(filepath);
}

MU_TEST(test_bloom_import_short_file) {
    /* a footer describing a bigger filter than the file: importing on disk
       mapped the small file and crashed (SIGBUS) on the first add */
    char filepath[] = "./dist/test_bloom_short.cbm";
    write_footer_file(filepath, 1000000, 0.01f);
    CountingBloom bf;
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import(&bf, filepath));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import_on_disk(&bf, filepath));
    remove(filepath);

    /* an export missing its last byte */
    char exported[] = "./dist/test_bloom_short_export.cbm";
    counting_bloom_add_string(&cb, "test");
    counting_bloom_export(&cb, exported);
    FILE* f = fopen(exported, "rb");
    long n = fsize(exported);
    unsigned char* data = (unsigned char*)malloc(n);
    mu_check(fread(data, 1, n, f) == (size_t)n);
    fclose(f);
    write_bytes(exported, data, n - 1);
    free(data);
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import(&bf, exported));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import_on_disk(&bf, exported));
    remove(exported);
}

MU_TEST(test_bloom_import_invalid_footer) {
    /* a zero footer used to import "successfully" with 0 hashes (undefined behavior sizing it) */
    char filepath[] = "./dist/test_bloom_bad_footer.cbm";
    CountingBloom bf;
    write_footer_file(filepath, 0, 0.0f);
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import(&bf, filepath));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import_on_disk(&bf, filepath));
    write_footer_file(filepath, 1000, 1.5f);  /* false positive rate out of range */
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import(&bf, filepath));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import_on_disk(&bf, filepath));
    remove(filepath);
}

/* import must fail (both into memory and on disk) */
static int __import_fails(const char* filepath) {
    CountingBloom bf;
    int mem = counting_bloom_import(&bf, filepath);
    counting_bloom_destroy(&bf);
    int disk = counting_bloom_import_on_disk(&bf, filepath);
    counting_bloom_destroy(&bf);
    return mem == COUNTING_BLOOM_FAILURE && disk == COUNTING_BLOOM_FAILURE;
}

MU_TEST(test_bloom_import_wrong_size) {
    /* files whose size doesn't match their footer used to load, silently
       (matches pyprobables: a file either library rejects, the other does too) */
    char exported[] = "./dist/test_bloom_wrong_size_export.cbm";
    char filepath[] = "./dist/test_bloom_wrong_size.cbm";
    counting_bloom_add_string(&cb, "test");
    mu_assert_int_eq(COUNTING_BLOOM_SUCCESS, counting_bloom_export(&cb, exported));
    long n = fsize(exported);
    unsigned char* data = (unsigned char*)calloc(n + 4, 1);
    FILE* f = fopen(exported, "rb");
    mu_check(fread(data, 1, n, f) == (size_t)n);
    fclose(f);

    write_bytes(filepath, data + 4, n - 4);  /* bytes dropped from the front */
    mu_check(__import_fails(filepath));
    write_bytes(filepath, data, n + 4);  /* extra bytes appended */
    mu_check(__import_fails(filepath));
    write_bytes(filepath, data, 0);  /* empty */
    mu_check(__import_fails(filepath));
    write_bytes(filepath, data + n - 7, 7);  /* shorter than the footer */
    mu_check(__import_fails(filepath));

    /*  a plain bloom filter export (bloom / pyprobables) of the same parameters:
        one bit per index instead of a uint32_t count, then the same footer */
    long bloom_bytes = (long)((cb.number_bits + 7) / 8);
    unsigned char* plain = (unsigned char*)calloc(bloom_bytes + 20, 1);
    memcpy(plain + bloom_bytes, data + n - 20, 20);
    write_bytes(filepath, plain, bloom_bytes + 20);
    mu_check(__import_fails(filepath));

    free(plain);
    free(data);
    remove(filepath);
    remove(exported);
}

MU_TEST(test_bloom_destroy_after_failed_import) {
    /* import used to return before setting any field, so destroy freed (or closed) garbage */
    CountingBloom bf;
    memset(&bf, 0xAB, sizeof(bf));  /* like an uninitialised stack variable */
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import(&bf, "./dist/does_not_exist.cbm"));
    counting_bloom_destroy(&bf);
    memset(&bf, 0xAB, sizeof(bf));
    mu_assert_int_eq(COUNTING_BLOOM_FAILURE, counting_bloom_import_on_disk(&bf, "./dist/does_not_exist.cbm"));
    counting_bloom_destroy(&bf);
}

/*******************************************************************************
*   Test Statistics
*******************************************************************************/
MU_TEST(test_bloom_filter_stat) {
    for (int i = 0; i < 400; ++i) {
        char key[10] = {0};
        snprintf(key, sizeof(key), "%d", i);
        counting_bloom_add_string(&cb, key);
    }

    /* save the printout to a buffer */
    int stdout_save;
    char buffer[2046] = {0};
    fflush(stdout); //clean everything first
    stdout_save = dup(STDOUT_FILENO); //save the stdout state
    freopen("output_file", "a", stdout); //redirect stdout to null pointer
    setvbuf(stdout, buffer, _IOFBF, 1024); //set buffer to stdout

    counting_bloom_stats(&cb);

    /* reset stdout */
    freopen("output_file", "a", stdout); //redirect stdout to null again
    dup2(stdout_save, STDOUT_FILENO); //restore the previous state of stdout
    setvbuf(stdout, NULL, _IONBF, 0); //disable buffer to print to screen instantly

    // Not sure this is necessary, but it cleans it up
    remove("output_file");

    mu_assert_not_null(buffer);
    mu_assert_string_eq("CountingBloom\n\
    bits: 479253\n\
    estimated elements: 50000\n\
    number hashes: 7\n\
    max false positive rate: 0.010000\n\
    elements added: 400\n\
    current false positive rate: 0.000000\n\
    is on disk: no\n\
    index fullness: 0.005792\n\
    max index usage: 2\n\
    max index id: 11460\n\
    calculated elements: 400\n", buffer);
}



/*******************************************************************************
*   Testsuite
*******************************************************************************/
MU_TEST_SUITE(test_suite) {
    MU_SUITE_CONFIGURE(&test_setup, &test_teardown);

    /* setup */
    MU_RUN_TEST(test_bloom_version);
    MU_RUN_TEST(test_bloom_setup);
    MU_RUN_TEST(test_bloom_setup_returns);
    MU_RUN_TEST(test_bloom_on_disk_setup);
    MU_RUN_TEST(test_bloom_on_disk_setup_returns);

    /* hashes */
    MU_RUN_TEST(test_bloom_hashes_values);
    MU_RUN_TEST(test_bloom_hashes_start_collisions);
    MU_RUN_TEST(test_bloom_hashes_match_reference);
    MU_RUN_TEST(test_bloom_many_hashes);

    /* set and contains */
    MU_RUN_TEST(test_bloom_set);
    MU_RUN_TEST(test_bloom_set_failure);
    MU_RUN_TEST(test_bloom_set_on_disk);
    MU_RUN_TEST(test_bloom_check);
    MU_RUN_TEST(test_bloom_check_false_positive);
    MU_RUN_TEST(test_bloom_check_failure);
    MU_RUN_TEST(test_bloom_get_max_insertions);
    MU_RUN_TEST(test_bloom_get_max_insertions_missing);
    MU_RUN_TEST(test_bloom_get_max_insertions_large_counts);
    MU_RUN_TEST(test_bloom_remove);
    MU_RUN_TEST(test_bloom_remove_fail);
    MU_RUN_TEST(test_bloom_remove_on_disk_with_failures);
    MU_RUN_TEST(test_bloom_remove_repeated_index_fail);
    MU_RUN_TEST(test_bloom_remove_repeated_index);
    MU_RUN_TEST(test_bloom_remove_elements_added_zero);
    MU_RUN_TEST(test_bloom_init_zero_hashes);
    MU_RUN_TEST(test_bloom_init_too_large);
    MU_RUN_TEST(test_bloom_destroy_after_failed_init);
    MU_RUN_TEST(test_bloom_current_false_positive_rate_large);
    MU_RUN_TEST(test_bloom_hash_allocation_failure);
    // MU_RUN_TEST(test_bloom_overflow); // How? currently can't add a lot at once


    /* clear, reset */
    MU_RUN_TEST(test_bloom_clear);
    MU_RUN_TEST(test_bloom_clear_on_disk);

    /* statistics */
    MU_RUN_TEST(test_bloom_current_false_positive_rate);
    MU_RUN_TEST(test_bloom_count_set_bits);
    MU_RUN_TEST(test_bloom_export_size);
    MU_RUN_TEST(test_bloom_export_size_matches_file);
    // MU_RUN_TEST(test_bloom_estimate_elements);

    /* export, import */
    MU_RUN_TEST(test_bloom_export);
    MU_RUN_TEST(test_bloom_export_on_disk);
    MU_RUN_TEST(test_bloom_export_on_disk_other_path);
    MU_RUN_TEST(test_bloom_export_write_failure);
    MU_RUN_TEST(test_bloom_init_on_disk_file);
    MU_RUN_TEST(test_bloom_init_on_disk_write_failure);
    MU_RUN_TEST(test_bloom_on_disk_count_persists);
    MU_RUN_TEST(test_bloom_import);
    MU_RUN_TEST(test_bloom_import_fail);
    MU_RUN_TEST(test_bloom_import_read_only);
    MU_RUN_TEST(test_bloom_import_on_disk);
    MU_RUN_TEST(test_bloom_import_on_disk_fail);
    MU_RUN_TEST(test_bloom_import_truncated_file);
    MU_RUN_TEST(test_bloom_import_short_file);
    MU_RUN_TEST(test_bloom_import_invalid_footer);
    MU_RUN_TEST(test_bloom_import_wrong_size);
    MU_RUN_TEST(test_bloom_destroy_after_failed_import);

    /* Statistics */
    MU_RUN_TEST(test_bloom_filter_stat);
}


int main(void) {
    MU_RUN_SUITE(test_suite);
    MU_REPORT();
    printf("Number failed tests: %d\n", minunit_fail);
    return minunit_fail;
}




static int calculate_md5sum(const char* filename, char* digest) {
    FILE *file_ptr;
    file_ptr = fopen(filename, "r");
    if (file_ptr == NULL) {
        perror("Error opening file");
        fflush(stdout);
        return 1;
    }

    int n;
    char buf[512];
    ssize_t bytes;
    unsigned char out[MD5_DIGEST_LENGTH];
    EVP_MD_CTX *mdctx = EVP_MD_CTX_new();
    if (mdctx == NULL) {
        perror("EVP_MD_CTX_new failed");
        fclose(file_ptr);
        return 1;
    }
    if (EVP_DigestInit_ex(mdctx, EVP_md5(), NULL) != 1) {
        perror("EVP_DigestInit_ex failed");
        EVP_MD_CTX_free(mdctx);
        fclose(file_ptr);
        return 1;
    }
    do {
        bytes = fread(buf, 1, 512, file_ptr);
        if (bytes > 0) {
            if (EVP_DigestUpdate(mdctx, buf, bytes) != 1) {
                perror("EVP_DigestUpdate failed");
                EVP_MD_CTX_free(mdctx);
                fclose(file_ptr);
                return 1;
            }
        }
    } while(bytes > 0);
    if (EVP_DigestFinal_ex(mdctx, out, NULL) != 1) {
        perror("EVP_DigestFinal_ex failed");
        EVP_MD_CTX_free(mdctx);
        fclose(file_ptr);
        return 1;
    }
    EVP_MD_CTX_free(mdctx);

    for (n = 0; n < MD5_DIGEST_LENGTH; n++) {
        char hex[3] = {0};
        snprintf(hex, sizeof(hex), "%02x", out[n]);
        digest[n*2] = hex[0];
        digest[n*2+1] = hex[1];
    }

    fclose(file_ptr);

    return 0;
}

static off_t fsize(const char* filename) {
    struct stat st;

    if (stat(filename, &st) == 0)
        return st.st_size;

    return -1;
}
