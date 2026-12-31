# Counting Bloom Filter

### Version 1.1.1 (unreleased)
* Fix: removing a key that was not added (a false positive) whose hashes repeat an index could take that index below zero, wrapping it around to `UINT32_MAX`; `counting_bloom_remove_string_alt()` now fails without changing the filter
* Fix: `elements_added` no longer wraps around when removing with a count of 0
* Fix: `counting_bloom_current_false_positive_rate()` overflowed an `int` once the number of hashes times the elements added passed `INT_MAX`, returning a wrong (even negative) rate
* Fix: a false positive rate above about 0.7 gave 0 hashes, so every check succeeded; `counting_bloom_init()` and `counting_bloom_init_on_disk()` now fail (check the return value before using the filter)
* Fix: a failed hash allocation is now returned as a failure instead of dereferencing `NULL`; `counting_bloom_calculate_hashes()` returns `NULL` if the memory cannot be allocated
* Fix: `counting_bloom_init()` reported success when the counts could not be allocated, or when the size overflowed 64 bits, leaving no counts array; it now fails
* Fix: importing a truncated, padded or foreign file (such as a plain bloom filter export), or one with an invalid footer, no longer loads silently with missing or garbage counts, or crashes on the first add when imported on disk; `counting_bloom_import()` and `counting_bloom_import_on_disk()` now fail, and no longer exit the program when the file can't be mapped
* Fix: `counting_bloom_destroy()` is now safe to call after a failed init or import
* Fix: `counting_bloom_export()` of an on-disk filter to another path wrote nothing; it now writes the filter, and reports a failed write instead of success
* Fix: `counting_bloom_export_size()` was 8 bytes short; it now matches the exported file
* Fix: `counting_bloom_clear()` never finished on a filter with more than `UINT32_MAX` counts
* Fix: `counting_bloom_get_max_insertions()` returned counts above `INT_MAX` as negative numbers, and a saturated count as -1 (the same as `COUNTING_BLOOM_FAILURE`); they are now returned as `INT_MAX`
* Fix: `COUNTING_BLOOMFILTER_VERSION` (and the major / minor / revision macros) still said 1.0.3; they now say 1.1.0
* Fix: `counting_bloom_import()` opened the file for writing as well as reading, so a read-only file could not be imported (importing on disk still needs write access, since changes are written to the file)
* The header now includes what it uses (`<stdio.h>`) and no longer silences `-Wdeprecated-declarations` on macOS for code that includes it
* Tests: allocation-failure tests (`make test-alloc`) and a header check (`make check-headers`), shared with bloom, set and hashmap
* Builds as C99 (`-std=c99`); `counting_bloom.c` asks for POSIX (`_POSIX_C_SOURCE`) itself, so it compiles with `-std=c99` on Linux too
* Builds with `-Wshadow`, `-Wstrict-prototypes` and (for the library) `-Wconversion`; CI fails on any warning and also builds as C17 and C23
* Performance: the default hash computes all hashes in one pass without allocating (add / check / remove 23-30% faster, longer keys more); hash values are unchanged
* Performance: the one-pass hash keeps its lanes in registers under gcc (add / check / remove 18-32% faster with gcc -O2, longer keys ~47%; clang unchanged)
* Performance: `counting_bloom_init_on_disk()` writes the empty counts in blocks (~40x faster), and on-disk add / remove update the element count through the mapping (~10x faster)
* `make bench` builds and runs the benchmarks in `./benchmarks`

### Version 1.1.0
* ***BACKWARD INCOMPATIBLE CHANGES***
    * **NOTE:** Breaks backwards compatibility with previously exported blooms using the default hash!
    * Update to the FNV_1a hash function
    * Simplified hashing at depth by using a seed value

## Version 1.0.3
* Full test suite
* Ensure bloom size to be `uint32_t` instead of `unsigned int`
* Added `counting_bloom_export_size()`
* Added `counting_bloom_clear()`

## Version 1.0.2
* Added CPP Guards and resolved issues for C++ malloc/calloc
* Ensure appropriate usage of `const char*`
* Makefile improvements

### Version 1.0.1
* Changed default hash algorithm to FNV-1a
  * Removed need for -lcrypto
* Unique HashFunction type when using with related libraries

### Version 1.0.0
* Basic counting bloom filter implementation
* Support for on disk reading and writing of the counting bloom
* Passable hashing function if a different hashing function is required
* Ability to add, check, and remove data from the bloom filter
  * Remove is a probabilistic remove and decrements the 'bits'
* Generation of hash array to pass to multiple bloom filters to reduce time
to hash for each filter
