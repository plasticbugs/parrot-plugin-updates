/* JSON for FujiNet's JSON channel mode (PROTOCOL.md, "JSON"): checks a
 * document, finds the value a query names, and writes that value out the
 * way FujiNet clients read it. The adapter's own code, written from
 * FujiNet's documentation and from watching real clients, not from
 * FujiNet's code. No memory of its own, no recursion, no floating point:
 * the document stays as the server sent it, and each query walks it. */
#ifndef PW_JSON_H
#define PW_JSON_H

#include <stddef.h>
#include <stdint.h>

#define PW_JSON_DEPTH 64        /* the deepest nesting a document may have */

/* 0 if doc (n bytes) is one JSON value (RFC 8259) with only white space
 * around it, -1 if not (or nested deeper than PW_JSON_DEPTH) */
int pw_json_check(const char *doc, size_t n);

/* The value a query names, in a document that passed pw_json_check. The
 * query is a path, q (qn bytes): names and array indexes between slashes
 * ("/players/0/name"); empty parts are skipped, so "" and "/" are the
 * whole document. A name matches a key exactly, or else in any case
 * (ASCII); "~1" in a name is a slash and "~0" a tilde. 1 and the value's
 * place in doc (*at, *len) if found, 0 if not. */
int pw_json_find(const char *doc, size_t n, const char *q, size_t qn, size_t *at, size_t *len);

/* The value at v (len bytes, from pw_json_find) as a client reads it:
 * a string's text (escapes decoded, UTF-8), a number as FujiNet gives it
 * (an integer when it is within 0.000001 of one, else up to 10
 * significant digits), TRUE, FALSE or NULL, followed by eol. An array or
 * object comes flattened: each key and each value in it, at any depth,
 * in the document's order, each followed by eol (an array's elements one
 * after another, an object's keys each before its value). With
 * PW_JSON_ASCII in opts, text outside ASCII comes as plain ASCII (curly
 * quotes straight, dashes as '-', accents dropped, anything else '?').
 * Writes at most cap bytes to out (out may be NULL) and returns the whole
 * length. */
#define PW_JSON_ASCII 1u
size_t pw_json_render(const char *v, size_t len, uint8_t eol, unsigned opts, uint8_t *out, size_t cap);

/* Part of the same: the bytes from skip on, at most cap of them, into
 * out. Returns how many it wrote. So a value can be read out a piece at a
 * time without being kept anywhere. */
size_t pw_json_render_part(const char *v, size_t len, uint8_t eol, unsigned opts, size_t skip, uint8_t *out,
                          size_t cap);

#endif
