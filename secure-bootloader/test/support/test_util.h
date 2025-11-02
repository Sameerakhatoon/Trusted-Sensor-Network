/* SPDX-License-Identifier: Apache-2.0 */
#ifndef TSN_TEST_UTIL_H
#define TSN_TEST_UTIL_H

#include <stddef.h>
#include <stdint.h>

/* Path of test/vectors, set by CMake. */
#ifndef TSN_VECTOR_DIR
#define TSN_VECTOR_DIR "test/vectors"
#endif

/* Decode hex into out; returns the number of bytes, or -1 on bad input. */
long tu_unhex(const char *hex, uint8_t *out, size_t cap);
/* Read a whole text file into a malloc'd, NUL-terminated buffer. */
char *tu_read_file(const char *path, size_t *len);
/* Deterministic PRNG for tests. */
uint32_t tu_rand(void);
void tu_srand(uint32_t seed);

#endif /* TSN_TEST_UTIL_H */
