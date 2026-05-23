/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Just enough JSON for the control protocol and the MQTT payloads: reading
 * fields of one flat object, and appending to an output buffer that never
 * overflows. Not a general parser; inputs are bounded (one SEQPACKET
 * message) and anything unexpected is a parse failure, never undefined
 * behaviour (the parser is fuzzed with the other parsers, T-HOST-10).
 */
#ifndef GW_JSON_H
#define GW_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Find "key" at the top level of the object in js and copy its string value
 * (unescaping \" \\ \/ \n \t). Returns the length or -1. */
int json_get_str(const char *js, const char *key, char *out, size_t cap);
/* Integer value of "key", or -1 on absence or a non-integer. */
int json_get_int(const char *js, const char *key, long *out);
/* Array of strings: up to max entries of up to cap bytes each. Returns the
 * count or -1. */
int json_get_str_array(const char *js, const char *key, char (*out)[256], int max);

struct jbuf {
	char *p;
	size_t cap;
	size_t len;
	bool overflow;
};
void jb_init(struct jbuf *b, char *buf, size_t cap);
void jb_raw(struct jbuf *b, const char *s);
void jb_printf(struct jbuf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* A quoted, escaped JSON string. */
void jb_str(struct jbuf *b, const char *s);
/* A number, or null for NaN and infinities (a signal's "not available"
 * value decodes to NaN, and JSON has no NaN). */
void jb_num(struct jbuf *b, double v);

#endif /* GW_JSON_H */
