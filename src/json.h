// json.h -- JSON read as it comes, a byte at a time, for files too big to
// keep (registry.json is over 100 KB): each value is handed to a function
// with its path, and nothing else is kept.
//
// A path is the keys down to the value joined by dots, with [] for an
// array's element: "plugins[].download.url". Strings longer than JSON_STR - 1
// bytes are cut (cut is true); bytes outside ASCII, and \u escapes past
// 127, read as '?'.
// SPDX-License-Identifier: MIT
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define JSON_DEPTH 16
#define JSON_PATH  96
#define JSON_STR   640

enum {
    JSON_OBJECT,                        // an object starts: path is where it is
    JSON_OBJECT_END,
    JSON_ARRAY,
    JSON_ARRAY_END,
    JSON_STRING,                        // s, n bytes (and a 0 after them)
    JSON_NUMBER,                        // s: its text
    JSON_LITERAL,                       // s: true, false or null
};

typedef void (*json_fn)(void *ctx, int kind, const char *path, const char *s, int n, bool cut);

typedef struct {
    json_fn fn;
    void *ctx;
    uint8_t kind[JSON_DEPTH];           // 'o' or 'a', for each open container
    uint8_t at[JSON_DEPTH];             // the path's length at each container's start
    int depth;
    char path[JSON_PATH + 4];
    int plen;
    int state;
    bool key;                           // the string being read is a key
    char s[JSON_STR];
    int n;
    bool cut;
    int esc;                            // 0, 1 after a backslash, 2..5 in \uXXXX
    uint32_t u;
    bool done, bad;
} json_t;

void json_start(json_t *j, json_fn fn, void *ctx);
// More of the text: false once it isn't JSON (j->bad).
bool json_feed(json_t *j, const uint8_t *data, uint32_t n);
// The text has all come: true if it was one whole JSON value.
bool json_end(json_t *j);
