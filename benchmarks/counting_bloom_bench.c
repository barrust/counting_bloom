/* C99 plus POSIX (gettimeofday in timing.h); must come before any include */
#define _POSIX_C_SOURCE 200809L
#include "bench.h"
#include "../src/counting_bloom.h"

/* Benchmarks for counting bloom; built (-O2) and run by `make bench` */

#define NUM_KEYS   1000000
#define DISK_KEYS  200000
#define BIG_FILTER 5000000  /* estimated elements for the init / export tests (~192 MB of counts) */
#define DISK_PATH  "./dist/bench_counting_bloom.cbm"
#define EXPORT_PATH "./dist/bench_counting_bloom_export.cbm"

static char** make_keys(int n, const char* prefix, int width) {
    char** keys = (char**)malloc(n * sizeof(char*));
    int i;
    for (i = 0; i < n; ++i) {
        keys[i] = (char*)malloc(width + 32);
        /* pad to `width` digits so key length can be varied */
        snprintf(keys[i], width + 32, "%s-%0*llu", prefix, width, (unsigned long long)bench_rand());
    }
    return keys;
}

static void free_keys(char** keys, int n) {
    int i;
    for (i = 0; i < n; ++i)
        free(keys[i]);
    free(keys);
}

int main(void) {
    printf("counting bloom\n");
    char** keys = make_keys(NUM_KEYS, "key", 8);
    char** missing = make_keys(NUM_KEYS, "missing", 8);
    char** long_keys = make_keys(NUM_KEYS / 4, "a-much-longer-key-prefix", 48);
    int i;

    /* 1% false positive rate: 7 hashes */
    CountingBloom cb;
    counting_bloom_init(&cb, NUM_KEYS, 0.01);
    BENCH("counting_bloom_add_string", NUM_KEYS,
          for (i = 0; i < NUM_KEYS; ++i) bench_sink += counting_bloom_add_string(&cb, keys[i]));
    BENCH("counting_bloom_check_string (present)", NUM_KEYS,
          for (i = 0; i < NUM_KEYS; ++i) bench_sink += counting_bloom_check_string(&cb, keys[i]));
    BENCH("counting_bloom_check_string (missing)", NUM_KEYS,
          for (i = 0; i < NUM_KEYS; ++i) bench_sink += counting_bloom_check_string(&cb, missing[i]));
    BENCH("counting_bloom_check_string (~72-char keys)", NUM_KEYS / 4,
          for (i = 0; i < NUM_KEYS / 4; ++i) bench_sink += counting_bloom_check_string(&cb, long_keys[i]));
    BENCH("counting_bloom_get_max_insertions", NUM_KEYS,
          for (i = 0; i < NUM_KEYS; ++i) bench_sink += counting_bloom_get_max_insertions(&cb, keys[i]));

    /* hashes computed once, reused for the _alt calls */
    uint64_t* h = NULL;
    BENCH("counting_bloom_calculate_hashes", NUM_KEYS,
          for (i = 0; i < NUM_KEYS; ++i) { h = counting_bloom_calculate_hashes(&cb, keys[i], cb.number_hashes); bench_sink += h[0]; free(h); });
    h = counting_bloom_calculate_hashes(&cb, keys[0], cb.number_hashes);
    BENCH("counting_bloom_check_string_alt (same hashes)", NUM_KEYS,
          for (i = 0; i < NUM_KEYS; ++i) bench_sink += counting_bloom_check_string_alt(&cb, h, cb.number_hashes));
    free(h);

    BENCH("counting_bloom_count_set_bits", cb.number_bits, bench_sink += counting_bloom_count_set_bits(&cb));

    BENCH("counting_bloom_export (file)", cb.number_bits, bench_sink += counting_bloom_export(&cb, EXPORT_PATH));
    CountingBloom imported;
    BENCH("counting_bloom_import (file)", cb.number_bits, bench_sink += counting_bloom_import(&imported, EXPORT_PATH));
    counting_bloom_destroy(&imported);
    remove(EXPORT_PATH);

    BENCH("counting_bloom_remove_string", NUM_KEYS,
          for (i = 0; i < NUM_KEYS; ++i) bench_sink += counting_bloom_remove_string(&cb, keys[i]));
    BENCH("counting_bloom_clear", cb.number_bits, bench_sink += counting_bloom_clear(&cb));
    counting_bloom_destroy(&cb);

    /* 0.01% false positive rate: 13 hashes */
    CountingBloom strict;
    counting_bloom_init(&strict, NUM_KEYS, 0.0001);
    BENCH("counting_bloom_add_string (13 hashes)", NUM_KEYS,
          for (i = 0; i < NUM_KEYS; ++i) bench_sink += counting_bloom_add_string(&strict, keys[i]));
    counting_bloom_destroy(&strict);

    /* on disk */
    CountingBloom disk;
    BENCH("counting_bloom_init_on_disk (~192 MB)", BIG_FILTER, bench_sink += counting_bloom_init_on_disk(&disk, BIG_FILTER, 0.01, DISK_PATH));
    counting_bloom_destroy(&disk);
    remove(DISK_PATH);
    counting_bloom_init_on_disk(&disk, NUM_KEYS, 0.01, DISK_PATH);
    BENCH("counting_bloom_add_string (on disk)", DISK_KEYS,
          for (i = 0; i < DISK_KEYS; ++i) bench_sink += counting_bloom_add_string(&disk, keys[i]));
    BENCH("counting_bloom_check_string (on disk)", DISK_KEYS,
          for (i = 0; i < DISK_KEYS; ++i) bench_sink += counting_bloom_check_string(&disk, keys[i]));
    BENCH("counting_bloom_remove_string (on disk)", DISK_KEYS,
          for (i = 0; i < DISK_KEYS; ++i) bench_sink += counting_bloom_remove_string(&disk, keys[i]));
    counting_bloom_destroy(&disk);
    remove(DISK_PATH);

    printf("  checksum %llu\n", (unsigned long long)bench_sink);
    free_keys(keys, NUM_KEYS);
    free_keys(missing, NUM_KEYS);
    free_keys(long_keys, NUM_KEYS / 4);
    return 0;
}
