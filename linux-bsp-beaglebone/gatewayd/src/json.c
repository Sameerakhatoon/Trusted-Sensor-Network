/* SPDX-License-Identifier: Apache-2.0 */
#include "json.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *skip_ws(const char *p)
{
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
		p++;
	return p;
}

/* Parse a JSON string at p (which points at the opening quote). Copies into
 * out if non-NULL. Returns a pointer after the closing quote, or NULL. */
static const char *parse_string(const char *p, char *out, size_t cap, int *len)
{
	size_t n = 0;

	if (*p != '"')
		return NULL;
	p++;
	while (*p && *p != '"') {
		char c = *p++;

		if (c == '\\') {
			switch (*p++) {
			case '"': c = '"'; break;
			case '\\': c = '\\'; break;
			case '/': c = '/'; break;
			case 'n': c = '\n'; break;
			case 't': c = '\t'; break;
			case 'r': c = '\r'; break;
			default: return NULL; /* \u and the rest: not needed, refused */
			}
		} else if ((unsigned char)c < 0x20) {
			return NULL;
		}
		if (out) {
			if (n + 1 >= cap)
				return NULL;
			out[n] = c;
		}
		n++;
	}
	if (*p != '"')
		return NULL;
	if (out)
		out[n] = '\0';
	if (len)
		*len = (int)n;
	return p + 1;
}

/* Skip one value (string, number, literal, flat array); nested objects are
 * skipped by brace counting outside strings. */
static const char *skip_value(const char *p)
{
	int depth = 0;

	p = skip_ws(p);
	if (*p == '"')
		return parse_string(p, NULL, 0, NULL);
	do {
		if (*p == '"') {
			p = parse_string(p, NULL, 0, NULL);
			if (!p)
				return NULL;
			continue;
		}
		if (*p == '{' || *p == '[')
			depth++;
		else if (*p == '}' || *p == ']')
			depth--;
		else if (*p == '\0')
			return NULL;
		else if (depth == 0 && *p == ',')
			return p;
		if (depth < 0)
			return p;
		p++;
	} while (depth > 0 || (*p != ',' && *p != '}' && *p != '\0'));
	return p;
}

/* Find the value of key in the top-level object; returns a pointer to the
 * first character of the value, or NULL. */
static const char *find_key(const char *js, const char *key)
{
	const char *p = skip_ws(js);
	char name[64];

	if (*p != '{')
		return NULL;
	p = skip_ws(p + 1);
	while (*p == '"') {
		p = parse_string(p, name, sizeof(name), NULL);
		if (!p)
			return NULL;
		p = skip_ws(p);
		if (*p != ':')
			return NULL;
		p = skip_ws(p + 1);
		if (strcmp(name, key) == 0)
			return p;
		p = skip_value(p);
		if (!p)
			return NULL;
		p = skip_ws(p);
		if (*p == ',')
			p = skip_ws(p + 1);
		else
			break;
	}
	return NULL;
}

int json_get_str(const char *js, const char *key, char *out, size_t cap)
{
	const char *v = find_key(js, key);
	int len = -1;

	if (!v || !parse_string(v, out, cap, &len))
		return -1;
	return len;
}

int json_get_int(const char *js, const char *key, long *out)
{
	const char *v = find_key(js, key);
	char *end;
	long x;

	if (!v || !(*v == '-' || isdigit((unsigned char)*v)))
		return -1;
	x = strtol(v, &end, 10);
	end = (char *)skip_ws(end);
	if (*end != ',' && *end != '}')
		return -1;
	*out = x;
	return 0;
}

int json_get_str_array(const char *js, const char *key, char (*out)[256], int max)
{
	const char *p = find_key(js, key);
	int n = 0;

	if (!p || *p != '[')
		return -1;
	p = skip_ws(p + 1);
	if (*p == ']')
		return 0;
	for (;;) {
		if (n >= max)
			return -1;
		p = parse_string(p, out[n], 256, NULL);
		if (!p)
			return -1;
		n++;
		p = skip_ws(p);
		if (*p == ']')
			return n;
		if (*p != ',')
			return -1;
		p = skip_ws(p + 1);
	}
}

void jb_init(struct jbuf *b, char *buf, size_t cap)
{
	b->p = buf;
	b->cap = cap;
	b->len = 0;
	b->overflow = false;
	if (cap)
		buf[0] = '\0';
}

void jb_raw(struct jbuf *b, const char *s)
{
	size_t n = strlen(s);

	if (b->len + n + 1 > b->cap) {
		b->overflow = true;
		return;
	}
	memcpy(b->p + b->len, s, n + 1);
	b->len += n;
}

void jb_printf(struct jbuf *b, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (b->overflow)
		return;
	va_start(ap, fmt);
	n = vsnprintf(b->p + b->len, b->cap - b->len, fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= b->cap - b->len) {
		b->overflow = true;
		b->p[b->len] = '\0';
		return;
	}
	b->len += (size_t)n;
}

void jb_str(struct jbuf *b, const char *s)
{
	jb_raw(b, "\"");
	for (; *s && !b->overflow; s++) {
		char esc[8];

		switch (*s) {
		case '"': jb_raw(b, "\\\""); break;
		case '\\': jb_raw(b, "\\\\"); break;
		case '\n': jb_raw(b, "\\n"); break;
		case '\t': jb_raw(b, "\\t"); break;
		default:
			if ((unsigned char)*s < 0x20) {
				snprintf(esc, sizeof(esc), "\\u%04x", (unsigned char)*s);
				jb_raw(b, esc);
			} else {
				esc[0] = *s;
				esc[1] = '\0';
				jb_raw(b, esc);
			}
		}
	}
	jb_raw(b, "\"");
}

void jb_num(struct jbuf *b, double v)
{
	if (isfinite(v))
		jb_printf(b, "%.6g", v);
	else
		jb_raw(b, "null");
}
