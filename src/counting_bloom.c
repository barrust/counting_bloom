/*******************************************************************************
***
***	 Author: Tyler Barrus
***	 email:  barrust@gmail.com
***
***	 Version: 1.1.0
***
***	 License: MIT 2015
***
*******************************************************************************/
/* the file is C99 plus POSIX (fileno, open, mmap); with -std=c99 the C library
   only declares the POSIX functions when asked for them */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <math.h>           /* pow, exp */
#include <stdlib.h>         /* calloc, malloc */
#include <stdio.h>          /* printf */
#include <string.h>         /* strlen */
#include <stdint.h>         /* UINT32_MAX */
#include <limits.h>         /* INT_MAX */
#include <fcntl.h>          /* open, O_RDWR */
#include <unistd.h>         /* for close */
#include <sys/types.h>      /* */
#include <sys/stat.h>       /* fstat */
#include <sys/mman.h>       /* mmap, mummap */

#include "counting_bloom.h"

static const double LOG_TWO_SQUARED = 0.4804530139182;

/*******************************************************************************
***		PRIVATE FUNCTIONS
*******************************************************************************/
static uint64_t* __default_hash(int num_hashes, const char* str);
static void __default_hashes(const char* str, unsigned int num_hashes, uint64_t* out);
static uint64_t* __hashes(const CountingBloom* cb, const char* str, uint64_t* buf, unsigned int buf_len);
static void __reset(CountingBloom* cb);
static int __calculate_optimal_hashes(CountingBloom* cb);
static int __write_to_file(const CountingBloom* cb, FILE* fp, short on_disk);
static int __read_from_file(CountingBloom* cb, FILE* fp, short on_disk, const char* filename);
static void __get_additional_stats(const CountingBloom* cb, uint64_t* largest, uint64_t* largest_index,uint64_t* els_added, float *fullness);
static void __update_elements_added_on_disk(CountingBloom* cb);


/*******************************************************************************
***		PUBLIC FUNCTION DECLARATIONS
*******************************************************************************/
int counting_bloom_init_alt(CountingBloom* cb, uint64_t estimated_elements, float false_positive_rate, CountBloomHashFunction hash_function) {
    __reset(cb);  // a failed init leaves a filter that counting_bloom_destroy can take
    if (estimated_elements == 0) {
        return COUNTING_BLOOM_FAILURE;
    }
    if (false_positive_rate <= 0.0 || false_positive_rate >= 1.0 ) {
        return COUNTING_BLOOM_FAILURE;
    }
    cb->estimated_elements = estimated_elements;
    cb->false_positive_probability = false_positive_rate;
    if (__calculate_optimal_hashes(cb) != COUNTING_BLOOM_SUCCESS) {  // 0 hashes or too many bits
        return COUNTING_BLOOM_FAILURE;
    }
    if (cb->number_bits > SIZE_MAX / sizeof(uint32_t)) {  // calloc takes a size_t (32 bits on some platforms)
        return COUNTING_BLOOM_FAILURE;
    }
    cb->bloom = (uint32_t*)calloc(cb->number_bits, sizeof(uint32_t));
    if (cb->bloom == NULL) {
        return COUNTING_BLOOM_FAILURE;
    }
    cb->elements_added = 0;
    cb->__is_on_disk = 0;
    cb->hash_function = (hash_function == NULL) ? __default_hash : hash_function;
    return COUNTING_BLOOM_SUCCESS;
}


int counting_bloom_init_on_disk_alt(CountingBloom* cb, uint64_t estimated_elements, float false_positive_rate, const char* filepath, CountBloomHashFunction hash_function){
    __reset(cb);  // a failed init leaves a filter that counting_bloom_destroy can take
    if (estimated_elements == 0) {
        return COUNTING_BLOOM_FAILURE;
    }
    if (false_positive_rate <= 0.0 || false_positive_rate >= 1.0 ) {
        return COUNTING_BLOOM_FAILURE;
    }
    cb->estimated_elements = estimated_elements;
    cb->false_positive_probability = false_positive_rate;
    if (__calculate_optimal_hashes(cb) != COUNTING_BLOOM_SUCCESS) {  // 0 hashes or too many bits
        return COUNTING_BLOOM_FAILURE;
    }
    cb->elements_added = 0;
    // __is_on_disk is set once the file is mapped; until then destroy has no file to close
    cb->hash_function = (hash_function == NULL) ? __default_hash : hash_function;

    FILE* fp;
    fp = fopen(filepath, "w+b");
    if (fp == NULL) {
        fprintf(stderr, "Can't open file %s!\n", filepath);
        return COUNTING_BLOOM_FAILURE;
    }
    int written = __write_to_file(cb, fp, 1);
    if (fclose(fp) != 0 || written != COUNTING_BLOOM_SUCCESS) {  // e.g. the disk is full
        fprintf(stderr, "Can't write file %s!\n", filepath);
        return COUNTING_BLOOM_FAILURE;
    }
    return counting_bloom_import_on_disk_alt(cb, filepath, hash_function);
}

int counting_bloom_destroy(CountingBloom* cb) {
    if (cb->__is_on_disk == 0) {
        free(cb->bloom);
    } else {
        fclose(cb->filepointer);
        munmap(cb->bloom, cb->__filesize);
    }
    cb->estimated_elements = 0;
    cb->false_positive_probability = 0.0;
    cb->number_hashes = 0;
    cb->number_bits = 0;
    cb->bloom = NULL;
    cb->elements_added = 0;
    cb->hash_function = NULL;
    cb->__is_on_disk = 0;
    cb->__filesize = 0;
    cb->filepointer = NULL;
    return COUNTING_BLOOM_SUCCESS;
}

int counting_bloom_clear(CountingBloom* cb) {
    for (uint64_t i = 0; i < cb->number_bits; ++i) {  // number_bits can pass UINT32_MAX
        cb->bloom[i] = 0;
    }
    cb->elements_added = 0;
    __update_elements_added_on_disk(cb);
    return COUNTING_BLOOM_SUCCESS;
}

/* hashes for most filters fit on the stack (1% false positives needs 7) */
#define STACK_HASHES 32

int counting_bloom_add_string(CountingBloom* cb, const char* str) {
    uint64_t buf[STACK_HASHES];
    uint64_t* hashes = __hashes(cb, str, buf, STACK_HASHES);
    if (hashes == NULL) {  // the hash function could not allocate the hashes
        return COUNTING_BLOOM_FAILURE;
    }
    int r = counting_bloom_add_string_alt(cb, hashes, cb->number_hashes);
    if (hashes != buf) {
        free(hashes);
    }
    return r;
}

int counting_bloom_add_string_alt(CountingBloom* cb, const uint64_t* hashes, unsigned int number_hashes_passed) {
    if (number_hashes_passed < cb->number_hashes) {
        fprintf(stderr, "Error: Not enough hashes were passed!\n");
        return COUNTING_BLOOM_FAILURE;
    }
    /* NOTE: There are instances of "double" counting when the same idx if found multiple
            times in a single list of hashes... not sure if this is correct or if that
            should be checked for and addressed; make sure compatible with pyprobables */
    for (unsigned int i = 0; i < cb->number_hashes; ++i) {
        uint64_t idx = hashes[i] % cb->number_bits;
        if (cb->bloom[idx] < UINT32_MAX) {
            ++cb->bloom[idx];
        }
    }
    ++cb->elements_added;  // I could be convinced that if it is a duplicate than it shouldn't increment the elements added
    __update_elements_added_on_disk(cb);
    return COUNTING_BLOOM_SUCCESS;
}

int counting_bloom_check_string(const CountingBloom* cb, const char* str) {
    uint64_t buf[STACK_HASHES];
    uint64_t* hashes = __hashes(cb, str, buf, STACK_HASHES);
    if (hashes == NULL) {  // the hash function could not allocate the hashes
        return COUNTING_BLOOM_FAILURE;
    }
    int r = counting_bloom_check_string_alt(cb, hashes, cb->number_hashes);
    if (hashes != buf) {
        free(hashes);
    }
    return r;
}

int counting_bloom_check_string_alt(const CountingBloom* cb, const uint64_t* hashes, unsigned int number_hashes_passed) {
    if (number_hashes_passed < cb->number_hashes) {
        fprintf(stderr, "Error: Not enough hashes were passed!\n");
        return COUNTING_BLOOM_FAILURE;
    }
    int res = COUNTING_BLOOM_SUCCESS;
    for (unsigned int i = 0; i < cb->number_hashes; ++i) {
        uint64_t idx = hashes[i] % cb->number_bits;
        if (cb->bloom[idx] == 0) {
            res = COUNTING_BLOOM_FAILURE;
            break;
        }
    }
    return res;
}

// a better way would be to calculate the hashes only once...
int counting_bloom_get_max_insertions(const CountingBloom* cb, const char* str) {
    uint64_t buf[STACK_HASHES];
    uint64_t* hashes = __hashes(cb, str, buf, STACK_HASHES);
    if (hashes == NULL) {  // the hash function could not allocate the hashes
        return COUNTING_BLOOM_FAILURE;
    }
    int r = counting_bloom_get_max_insertions_alt(cb, hashes, cb->number_hashes);
    if (hashes != buf) {
        free(hashes);
    }
    return r;
}

int counting_bloom_get_max_insertions_alt(const CountingBloom* cb, const uint64_t* hashes, unsigned int number_hashes_passed) {
    if (counting_bloom_check_string_alt(cb, hashes, number_hashes_passed) == COUNTING_BLOOM_FAILURE) {
        return 0; // this means it isn't present; fail-quick
    }
    uint32_t res = UINT32_MAX; // set this to the max and work down
    for (unsigned int i = 0; i < cb->number_hashes; ++i) {
        uint64_t idx = hashes[i] % cb->number_bits;
        // if (cb->bloom[idx] == 0)
        //     return 0;  // not present, no need to continue
        if (cb->bloom[idx] < res) {
            res = cb->bloom[idx];
        }
    }
    // the int return can't hold counts above INT_MAX: report those as INT_MAX ("at
    // least"), so they can't come back negative or as COUNTING_BLOOM_FAILURE (-1)
    return res > INT_MAX ? INT_MAX : (int)res;
}

int counting_bloom_remove_string(CountingBloom* cb, const char* str) {
    uint64_t buf[STACK_HASHES];
    uint64_t* hashes = __hashes(cb, str, buf, STACK_HASHES);
    if (hashes == NULL) {  // the hash function could not allocate the hashes
        return COUNTING_BLOOM_FAILURE;
    }
    int r = counting_bloom_remove_string_alt(cb, hashes, cb->number_hashes);
    if (hashes != buf) {
        free(hashes);
    }
    return r;
}

int counting_bloom_remove_string_alt(CountingBloom* cb, const uint64_t* hashes, unsigned int number_hashes_passed) {
    if (counting_bloom_check_string_alt(cb, hashes, number_hashes_passed) == COUNTING_BLOOM_FAILURE) {
        return COUNTING_BLOOM_FAILURE; // this means it isn't present; fail-quick
    }
    /* An index is decremented once for each time it appears in the hashes (as it is incremented
       when added), so make sure every index can be before changing any; otherwise a key that was
       not added (a false positive) can take an index below zero and wrap it around to UINT32_MAX */
    for (unsigned int i = 0; i < cb->number_hashes; ++i) {
        uint64_t idx = hashes[i] % cb->number_bits;
        if (cb->bloom[idx] == UINT32_MAX) {
            continue;  // saturated indices are not decremented
        }
        uint32_t times = 0;
        for (unsigned int j = 0; j < cb->number_hashes; ++j) {
            if (hashes[j] % cb->number_bits == idx) {
                ++times;
            }
        }
        if (cb->bloom[idx] < times) {
            return COUNTING_BLOOM_FAILURE;
        }
    }
    for (unsigned int i = 0; i < cb->number_hashes; ++i) {
        uint64_t idx = hashes[i] % cb->number_bits;
        if (cb->bloom[idx] != UINT32_MAX) {
            --cb->bloom[idx];
        }
    }
    if (cb->elements_added > 0) {
        --cb->elements_added;
    }
    __update_elements_added_on_disk(cb);
    return COUNTING_BLOOM_SUCCESS;
}

uint64_t* counting_bloom_calculate_hashes(const CountingBloom* cb, const char* str, unsigned int number_hashes) {
    // the hash function type takes an int; any float false positive rate gives fewer than 200 hashes
    return cb->hash_function((int)number_hashes, str);
}

float counting_bloom_current_false_positive_rate(const CountingBloom* cb) {
    // in floating point: the product of the hashes and elements added can be larger than an int
    double num = (double)cb->number_hashes * (double)cb->elements_added;
    double d = -num / (double)cb->number_bits;
    double e = exp(d);
    return (float)pow((1 - e), cb->number_hashes);
}

int counting_bloom_export(const CountingBloom* cb, const char* filepath) {
    if (cb->__is_on_disk == 1) {
        // an on-disk filter exported to its own file is already there; opening
        // that file for writing would truncate it while it is mapped
        struct stat target, own;
        if (stat(filepath, &target) == 0 && fstat(fileno(cb->filepointer), &own) == 0 &&
                target.st_dev == own.st_dev && target.st_ino == own.st_ino) {
            return fflush(cb->filepointer) == 0 ? COUNTING_BLOOM_SUCCESS : COUNTING_BLOOM_FAILURE;
        }
        // any other path: write it out like an in-memory filter (cb->bloom is the mapping)
    }
    FILE* fp;
    fp = fopen(filepath, "w+b");
    if (fp == NULL) {
        fprintf(stderr, "Can't open file %s!\n", filepath);
        return COUNTING_BLOOM_FAILURE;
    }
    int written = __write_to_file(cb, fp, 0);
    if (fclose(fp) != 0 || written != COUNTING_BLOOM_SUCCESS) {  // e.g. the disk is full
        fprintf(stderr, "Can't write file %s!\n", filepath);
        return COUNTING_BLOOM_FAILURE;
    }
    return COUNTING_BLOOM_SUCCESS;
}

int counting_bloom_import_alt(CountingBloom* cb, const char* filepath, CountBloomHashFunction hash_function) {
    __reset(cb);  // a failed import leaves a filter that counting_bloom_destroy can take
    FILE* fp;
    fp = fopen(filepath, "rb");  // only read: read-only files can be imported
    if (fp == NULL) {
        fprintf(stderr, "Can't open file %s!\n", filepath);
        return COUNTING_BLOOM_FAILURE;
    }
    int res = __read_from_file(cb, fp, 0, NULL);
    fclose(fp);
    if (res != COUNTING_BLOOM_SUCCESS) {
        fprintf(stderr, "Can't import file %s: not a valid counting bloom filter\n", filepath);
        return COUNTING_BLOOM_FAILURE;
    }
    cb->__is_on_disk = 0;  // not on disk
    cb->hash_function = (hash_function == NULL) ? __default_hash : hash_function;
    return COUNTING_BLOOM_SUCCESS;
}

int counting_bloom_import_on_disk_alt(CountingBloom* cb, const char* filepath, CountBloomHashFunction hash_function) {
    __reset(cb);  // a failed import leaves a filter that counting_bloom_destroy can take
    cb->filepointer = fopen(filepath, "r+b");
    if (cb->filepointer == NULL) {
        fprintf(stderr, "Can't open file %s!\n", filepath);
        return COUNTING_BLOOM_FAILURE;
    }
    if (__read_from_file(cb, cb->filepointer, 1, filepath) != COUNTING_BLOOM_SUCCESS) {
        fprintf(stderr, "Can't import file %s: not a valid counting bloom filter\n", filepath);
        fclose(cb->filepointer);
        cb->filepointer = NULL;
        return COUNTING_BLOOM_FAILURE;
    }
    // don't close the file pointer here...
    cb->hash_function = (hash_function == NULL) ? __default_hash : hash_function;
    cb->__is_on_disk = 1; // on disk
    return COUNTING_BLOOM_SUCCESS;
}

void counting_bloom_stats(const CountingBloom* cb) {
    const char* is_on_disk = (cb->__is_on_disk == 0 ? "no" : "yes");
    uint64_t largest, largest_index, calculated_elements;
    float fullness;
    __get_additional_stats(cb, &largest, &largest_index, &calculated_elements, &fullness);
    /* additional stats needed:
    distribution of idx (histogram?)
    which index is used the most?
    */
    printf("CountingBloom\n\
    bits: %" PRIu64 "\n\
    estimated elements: %" PRIu64 "\n\
    number hashes: %u\n\
    max false positive rate: %f\n\
    elements added: %" PRIu64 "\n\
    current false positive rate: %f\n\
    is on disk: %s\n\
    index fullness: %f\n\
    max index usage: %" PRIu64 "\n\
    max index id: %" PRIu64 "\n\
    calculated elements: %" PRIu64 "\n", // use this to make sure the numbers still match
    cb->number_bits, cb->estimated_elements, cb->number_hashes,
    cb->false_positive_probability, cb->elements_added,
    counting_bloom_current_false_positive_rate(cb), is_on_disk,
    fullness, largest, largest_index, calculated_elements);
}

uint64_t counting_bloom_count_set_bits(const CountingBloom* cb) {
    uint64_t res = 0;
    for (uint64_t i = 0; i < cb->number_bits; ++i) {
        res += cb->bloom[i] > 0 ? 1 : 0;
    }
    return res;
}

uint64_t counting_bloom_export_size(const CountingBloom* cb) {
    // the counts, then the footer: estimated elements, elements added (uint64_t), false positive rate (float)
    return (uint64_t)((cb->number_bits * sizeof(uint32_t)) + (2 * sizeof(uint64_t)) + sizeof(float));
}


/*******************************************************************************
***		PRIVATE FUNCTIONS
*******************************************************************************/
/*  Size the filter from the estimated elements and false positive rate.
    NOTE: the arithmetic must stay as it is: exported files (also read and
    written by pyprobables) are only compatible if every version computes the
    same number of bits and hashes. Returns COUNTING_BLOOM_FAILURE for 0 hashes
    (a false positive rate above about 0.7, where every check would succeed) or
    a bit count that doesn't fit in 64 bits. */
static int __calculate_optimal_hashes(CountingBloom* cb) {
    // calc optimized values
    double n = (double)cb->estimated_elements;  // was a long: the same value for every estimate up to LONG_MAX
    float p = cb->false_positive_probability;
    double bits = ceil((-n * log(p)) / LOG_TWO_SQUARED);  // AKA pow(log(2), 2);
    if (!(bits >= 1.0 && bits < 18446744073709551616.0)) {  // 2^64; also rejects NaN
        return COUNTING_BLOOM_FAILURE;
    }
    uint64_t m = (uint64_t)bits;
    double hashes = round(log(2.0) * (double)m / n);
    if (!(hashes >= 1.0 && hashes <= 4294967295.0)) {  // at least 1, and fits an unsigned int
        return COUNTING_BLOOM_FAILURE;
    }
    // set paramenters
    cb->number_hashes = (unsigned int)hashes;
    cb->number_bits = m;
    return COUNTING_BLOOM_SUCCESS;
}

/* Clear every field so a filter whose init / import failed can be destroyed */
static void __reset(CountingBloom* cb) {
    memset(cb, 0, sizeof(*cb));
}

/*  FNV-1a (http://www.isthe.com/chongo/tech/comp/fnv/) of the string once
    per hash, hash i starting from the offset basis + 31 * i. The values must
    not change: exported filters (also used by pyprobables) depend on them.
    All the hashes are computed in one pass over the string; independent
    lanes also let the CPU overlap the multiplications. */
#define FNV_OFFSET 14695981039346656037ULL
#define FNV_PRIME  1099511628211ULL
#define HASH_LANES 8
static void __default_hashes(const char* str, unsigned int num_hashes, uint64_t* out) {
    const unsigned char* s = (const unsigned char*)str;
    size_t len = strlen(str);
    unsigned int base;
    for (base = 0; base < num_hashes; base += HASH_LANES) {
        uint64_t h[HASH_LANES];
        unsigned int j, n = (num_hashes - base < HASH_LANES) ? num_hashes - base : HASH_LANES;
        size_t c;
        for (j = 0; j < HASH_LANES; ++j) {
            h[j] = FNV_OFFSET + 31 * (uint64_t)(base + j);
        }
        for (c = 0; c < len; ++c) {
            #pragma GCC unroll 8
            for (j = 0; j < HASH_LANES; ++j) {  // keep the lanes in registers
                h[j] = (h[j] ^ s[c]) * FNV_PRIME;
            }
        }
        for (j = 0; j < n; ++j) {
            out[base + j] = h[j];
        }
    }
}

/* NOTE: The caller will free the results */
static uint64_t* __default_hash(int num_hashes, const char* str) {
    uint64_t* results = (uint64_t*)calloc(num_hashes > 0 ? (size_t)num_hashes : 1, sizeof(uint64_t));
    if (results == NULL) {  // out of memory; the callers return a failure
        return NULL;
    }
    if (num_hashes > 0) {
        __default_hashes(str, (unsigned int)num_hashes, results);
    }
    return results;
}

/*  The filter's hashes of `str`: the default hash goes into `buf` when it fits
    (no allocation); otherwise an allocated array the caller frees (compare the
    result with `buf`). NULL if that allocation fails. */
static uint64_t* __hashes(const CountingBloom* cb, const char* str, uint64_t* buf, unsigned int buf_len) {
    if (cb->hash_function == __default_hash && cb->number_hashes <= buf_len) {
        __default_hashes(str, cb->number_hashes, buf);
        return buf;
    }
    return counting_bloom_calculate_hashes(cb, str, cb->number_hashes);
}

/* NOTE: this assumes that the file handler is open and ready to use;
   returns COUNTING_BLOOM_FAILURE if writing failed */
static int __write_to_file(const CountingBloom* cb, FILE* fp, short on_disk) {
    if (on_disk == 0) {
        fwrite(cb->bloom, sizeof(uint32_t), cb->number_bits, fp);
    } else {
        // an empty filter: write the zero counts in blocks (not one count at a time)
        static const uint32_t zeros[16384] = {0};
        uint64_t left = cb->number_bits;
        while (left > 0 && !ferror(fp)) {
            size_t n = left < 16384 ? (size_t)left : 16384;
            fwrite(zeros, sizeof(uint32_t), n, fp);
            left -= n;
        }
    }
    fwrite(&cb->estimated_elements, sizeof(uint64_t), 1, fp);
    fwrite(&cb->elements_added, sizeof(uint64_t), 1, fp);
    fwrite(&cb->false_positive_probability, sizeof(float), 1, fp);
    return ferror(fp) ? COUNTING_BLOOM_FAILURE : COUNTING_BLOOM_SUCCESS;
}

/*  Read a filter from an open file: the counts, then the footer (estimated
    elements, elements added, false positive rate). The footer must be valid
    and the file exactly the size it describes. Returns COUNTING_BLOOM_FAILURE
    (with nothing allocated or mapped) otherwise.
    NOTE: this assumes that the file handler is open and ready to use */
static int __read_from_file(CountingBloom* cb, FILE* fp, short on_disk, const char* filename) {
    long footer = sizeof(uint64_t) * 2 + sizeof(float);
    if (fseek(fp, 0, SEEK_END) != 0) {
        return COUNTING_BLOOM_FAILURE;
    }
    long size = ftell(fp);
    if (size < footer || fseek(fp, -footer, SEEK_END) != 0) {
        return COUNTING_BLOOM_FAILURE;
    }
    if (fread(&cb->estimated_elements, sizeof(uint64_t), 1, fp) != 1 ||
            fread(&cb->elements_added, sizeof(uint64_t), 1, fp) != 1 ||
            fread(&cb->false_positive_probability, sizeof(float), 1, fp) != 1) {
        return COUNTING_BLOOM_FAILURE;
    }
    float p = cb->false_positive_probability;
    if (cb->estimated_elements == 0 || !(p > 0.0 && p < 1.0) || __calculate_optimal_hashes(cb) != COUNTING_BLOOM_SUCCESS) {
        return COUNTING_BLOOM_FAILURE;
    }
    // calloc and mmap take a size_t (32 bits on some platforms); this also keeps the export size from overflowing
    if (cb->number_bits > (SIZE_MAX - (size_t)footer) / sizeof(uint32_t)) {
        return COUNTING_BLOOM_FAILURE;
    }
    if ((uint64_t)size != counting_bloom_export_size(cb)) {  // truncated, or not this filter
        return COUNTING_BLOOM_FAILURE;
    }
    rewind(fp);
    if(on_disk == 0) {
        cb->bloom = (uint32_t*)calloc(cb->number_bits, sizeof(uint32_t));
        if (cb->bloom == NULL) {
            return COUNTING_BLOOM_FAILURE;
        }
        if (fread(cb->bloom, sizeof(uint32_t), cb->number_bits, fp) != cb->number_bits) {
            free(cb->bloom);
            cb->bloom = NULL;
            return COUNTING_BLOOM_FAILURE;
        }
    } else {
        struct stat buf;
        int fd = open(filename, O_RDWR);
        if (fd < 0) {
            return COUNTING_BLOOM_FAILURE;
        }
        if (fstat(fd, &buf) != 0 || (uint64_t)buf.st_size != (uint64_t)size) {
            close(fd);
            return COUNTING_BLOOM_FAILURE;
        }
        cb->__filesize = (uint64_t)buf.st_size;
        void* map = mmap(NULL, cb->__filesize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);  // the mapping stays valid without the descriptor
        if (map == MAP_FAILED) {
            cb->__filesize = 0;
            return COUNTING_BLOOM_FAILURE;
        }
        cb->bloom = (uint32_t*)map;
    }
    return COUNTING_BLOOM_SUCCESS;
}

static void __get_additional_stats(const CountingBloom* cb, uint64_t* largest, uint64_t* largest_index, uint64_t* els_added, float *fullness) {
    uint64_t i, sum = 0, lar = 0, cnt = 0, lar_idx = 0;
    for (i = 0; i < cb->number_bits; ++i) {
        uint64_t tmp = cb->bloom[i];
        sum += tmp;
        if (tmp > lar) {
            lar = tmp;
            lar_idx = i;
        }
        if (tmp > 0) {
            ++cnt;
        }
    }
    *fullness = (float)((double)cnt / (double)cb->number_bits);
    *els_added = (sum) / cb->number_hashes;
    *largest = lar;
    *largest_index = lar_idx;
}

/*  Store the count in the file's footer (after the counts and the estimated
    elements). The footer is inside the mapping, so this is a memory write, not
    a seek + write system call per add / remove. */
static void __update_elements_added_on_disk(CountingBloom* cb) {
    if (cb->__is_on_disk == 1) {
        unsigned char* footer = (unsigned char*)cb->bloom + cb->number_bits * sizeof(uint32_t) + sizeof(uint64_t);
        memcpy(footer, &cb->elements_added, sizeof(uint64_t));  // may be unaligned
    }
}
