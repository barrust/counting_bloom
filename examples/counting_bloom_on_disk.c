
#include <ctype.h>
#include <stdlib.h>         /* calloc, malloc */
#include <stdio.h>          /* printf */
#include <string.h>         /* strlen */
#include <openssl/evp.h>

#include "../src/counting_bloom.h"

#define verbose 0


/*
	Example of generating a custom hashing function; in this case, we want each
	string to be added as uppercase.
*/
uint64_t* sha256_hash(int num_hashes, const char *str) {
	// uppercase the string
	char* tmp_str = (char*)calloc(strlen(str) + 1, sizeof(char));
	for (unsigned int i = 0; i < strlen(str); i++) {
		tmp_str[i] = toupper(str[i]);
	}
	uint64_t *results = (uint64_t*)calloc(num_hashes, sizeof(uint64_t));
	unsigned char digest[32]; // SHA256_DIGEST_LENGTH is 32
	for (int i = 0; i < num_hashes; i++) {
		EVP_MD_CTX *mdctx = EVP_MD_CTX_new();
		if (mdctx == NULL) {
			free(tmp_str);
			free(results);
			return NULL;
		}
		if (EVP_DigestInit_ex(mdctx, EVP_sha256(), NULL) != 1) {
			EVP_MD_CTX_free(mdctx);
			free(tmp_str);
			free(results);
			return NULL;
		}
		if (i == 0) {
			EVP_DigestUpdate(mdctx, tmp_str, strlen(tmp_str));
		} else {
			EVP_DigestUpdate(mdctx, digest, 32);
		}
		unsigned int md_len = 0;
		EVP_DigestFinal_ex(mdctx, digest, &md_len);
		EVP_MD_CTX_free(mdctx);
		// the first 8 bytes, read little-endian so the hash is the same on every platform
		for (int b = 7; b >= 0; --b) {
			results[i] = (results[i] << 8) | digest[b];
		}
	}
	free(tmp_str);
	return results;
}

int main(void) {
	printf("Testing Counting Bloom version %s\n", counting_bloom_get_version());

	CountingBloom cb;
	printf("Build the counting bloom on disk!\n");
	counting_bloom_init_on_disk_alt(&cb, 10, 0.01, "./dist/test.cbm", &sha256_hash);
	counting_bloom_add_string(&cb, "test");
	counting_bloom_add_string(&cb, "out");
	counting_bloom_add_string(&cb, "the");
	counting_bloom_add_string(&cb, "counting");
	counting_bloom_add_string(&cb, "bloom");
	counting_bloom_add_string(&cb, "filter");

	// we can add it multiple times!
	counting_bloom_add_string(&cb, "test");
	counting_bloom_add_string(&cb, "Test"); // in this version, this is the same as all the others!
	counting_bloom_add_string(&cb, "test");
	if (counting_bloom_check_string(&cb, "test") == COUNTING_BLOOM_SUCCESS) {
		printf("'test' was found in the counting bloom with false positive rate of %f!\n", counting_bloom_current_false_positive_rate(&cb));
		printf("'test' is in the counting bloom a maximum of %d times!\n", counting_bloom_get_max_insertions(&cb, "test"));
	} else {
		printf("'test' was not found in the counting bloom!\n");
	}
	printf("Export the Counting Bloom!\n");
	counting_bloom_stats(&cb);
	counting_bloom_destroy(&cb);
	printf("Exported and destroyed the original counting bloom!\n\n");

	printf("Re-import the bloom filter on disk!\n");
	CountingBloom cb1;
	counting_bloom_import_on_disk_alt(&cb1, "./dist/test.cbm", &sha256_hash);
	// add another string!
	counting_bloom_add_string(&cb1, "outside");

	if (counting_bloom_check_string(&cb1, "test") == COUNTING_BLOOM_SUCCESS) {
		printf("'test' was found in the counting bloom with false positive rate of %f!\n", counting_bloom_current_false_positive_rate(&cb1));
		printf("'test' is in the counting bloom a maximum of %d times!\n", counting_bloom_get_max_insertions(&cb1, "test"));
	} else {
		printf("'test' was not found in the counting bloom!\n");
	}
	if (counting_bloom_check_string(&cb1, "blah") == COUNTING_BLOOM_SUCCESS) {
		printf("'blah' was found in the counting bloom with false positive rate of %f!\n", counting_bloom_current_false_positive_rate(&cb1));
		printf("'blah' is in the counting bloom a maximum of %d times!\n", counting_bloom_get_max_insertions(&cb1, "test"));
	} else {
		printf("'blah' was not found in the counting bloom!\n");
	}
	counting_bloom_stats(&cb1);
	counting_bloom_destroy(&cb1);
}
