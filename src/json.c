// json.c -- see json.h.
// SPDX-License-Identifier: MIT
#include "json.h"

#include <string.h>

enum { S_VALUE, S_VALUE_OR_END, S_KEY, S_KEY_OR_END, S_COLON, S_AFTER, S_STRING, S_NUMBER, S_LITERAL, S_DONE };

static bool ws(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// the path grows by s (cut short with a ~, which no path the reader wants has)
static void path_add(json_t *j, const char *s, int n) {
    for (int i = 0; i < n; i++) {
        if (j->plen >= JSON_PATH) {
            j->path[JSON_PATH] = '~';
            j->plen = JSON_PATH + 1;
            break;
        }
        j->path[j->plen++] = s[i];
    }
    j->path[j->plen] = 0;
}

static void path_to(json_t *j, int len) {
    j->plen = len;
    j->path[len] = 0;
}

static void emit(json_t *j, int kind, const char *s, int n, bool cut) {
    if (j->fn) j->fn(j->ctx, kind, j->path, s, n, cut);
}

static bool push(json_t *j, uint8_t kind) {
    if (j->depth >= JSON_DEPTH) return false;
    emit(j, kind == 'o' ? JSON_OBJECT : JSON_ARRAY, "", 0, false);
    j->kind[j->depth] = kind;
    j->at[j->depth] = (uint8_t)j->plen;
    j->depth++;
    if (kind == 'a') path_add(j, "[]", 2);
    j->state = kind == 'o' ? S_KEY_OR_END : S_VALUE_OR_END;
    return true;
}

static bool pop(json_t *j, uint8_t kind) {
    if (!j->depth || j->kind[j->depth - 1] != kind) return false;
    j->depth--;
    path_to(j, j->at[j->depth]);
    emit(j, kind == 'o' ? JSON_OBJECT_END : JSON_ARRAY_END, "", 0, false);
    j->state = j->depth ? S_AFTER : S_DONE;
    return true;
}

// a value has ended: what comes next
static void after_value(json_t *j) { j->state = j->depth ? S_AFTER : S_DONE; }

static void put(json_t *j, int c) {
    if (j->n < JSON_STR - 1) j->s[j->n++] = (char)c;
    else j->cut = true;
}

static bool string_end(json_t *j) {
    j->s[j->n] = 0;
    if (j->key) {
        path_to(j, j->at[j->depth - 1]);
        if (j->plen) path_add(j, ".", 1);
        path_add(j, j->s, j->n);
        j->state = S_COLON;
    } else {
        emit(j, JSON_STRING, j->s, j->n, j->cut);
        after_value(j);
    }
    return true;
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool one(json_t *j, int c);

static bool start_value(json_t *j, int c) {
    if (ws(c)) return true;
    if (c == '{') return push(j, 'o');
    if (c == '[') return push(j, 'a');
    if (c == '"') {
        j->key = false;
        j->n = 0;
        j->cut = false;
        j->esc = 0;
        j->state = S_STRING;
        return true;
    }
    j->n = 0;
    j->cut = false;
    if (c == '-' || (c >= '0' && c <= '9')) {
        put(j, c);
        j->state = S_NUMBER;
        return true;
    }
    if (c == 't' || c == 'f' || c == 'n') {
        put(j, c);
        j->state = S_LITERAL;
        return true;
    }
    return false;
}

static bool one(json_t *j, int c) {
    switch (j->state) {
    case S_VALUE:
        return start_value(j, c);
    case S_VALUE_OR_END:
        if (ws(c)) return true;
        if (c == ']') return pop(j, 'a');
        j->state = S_VALUE;
        return start_value(j, c);
    case S_KEY_OR_END:
    case S_KEY:
        if (ws(c)) return true;
        if (c == '}' && j->state == S_KEY_OR_END) return pop(j, 'o');
        if (c != '"') return false;
        j->key = true;
        j->n = 0;
        j->cut = false;
        j->esc = 0;
        j->state = S_STRING;
        return true;
    case S_COLON:
        if (ws(c)) return true;
        if (c != ':') return false;
        j->state = S_VALUE;
        return true;
    case S_AFTER:
        if (ws(c)) return true;
        if (c == ',') {
            j->state = j->kind[j->depth - 1] == 'o' ? S_KEY : S_VALUE;
            return true;
        }
        if (c == '}') return pop(j, 'o');
        if (c == ']') return pop(j, 'a');
        return false;
    case S_STRING:
        if (j->esc == 1) {
            j->esc = 0;
            switch (c) {
            case '"': case '\\': case '/': put(j, c); return true;
            case 'b': put(j, '\b'); return true;
            case 'f': put(j, '\f'); return true;
            case 'n': put(j, '\n'); return true;
            case 'r': put(j, '\r'); return true;
            case 't': put(j, '\t'); return true;
            case 'u': j->esc = 2; j->u = 0; return true;
            default: return false;
            }
        }
        if (j->esc >= 2) {
            const int v = hexval(c);
            if (v < 0) return false;
            j->u = j->u << 4 | (uint32_t)v;
            if (++j->esc == 6) {
                j->esc = 0;
                put(j, j->u >= 32 && j->u < 127 ? (int)j->u : j->u < 32 ? ' ' : '?');
            }
            return true;
        }
        if (c == '\\') { j->esc = 1; return true; }
        if (c == '"') return string_end(j);
        if (c < 32) return false;
        if (c >= 0x80) {                        // UTF-8: one ? for its first byte, nothing for the rest
            if (c >= 0xC0) put(j, '?');
            return true;
        }
        put(j, c);
        return true;
    case S_NUMBER:
        if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') {
            put(j, c);
            return true;
        }
        j->s[j->n] = 0;
        emit(j, JSON_NUMBER, j->s, j->n, j->cut);
        after_value(j);
        return one(j, c);
    case S_LITERAL:
        if (c >= 'a' && c <= 'z') {
            put(j, c);
            return true;
        }
        j->s[j->n] = 0;
        if (strcmp(j->s, "true") && strcmp(j->s, "false") && strcmp(j->s, "null")) return false;
        emit(j, JSON_LITERAL, j->s, j->n, false);
        after_value(j);
        return one(j, c);
    case S_DONE:
        return ws(c);
    }
    return false;
}

void json_start(json_t *j, json_fn fn, void *ctx) {
    memset(j, 0, sizeof *j);
    j->fn = fn;
    j->ctx = ctx;
    j->state = S_VALUE;
}

bool json_feed(json_t *j, const uint8_t *data, uint32_t n) {
    for (uint32_t i = 0; i < n && !j->bad; i++)
        if (!one(j, data[i])) j->bad = true;
    return !j->bad;
}

bool json_end(json_t *j) {
    if (!j->bad && (j->state == S_NUMBER || j->state == S_LITERAL)) one(j, ' ');      // a number or literal at the very end
    return !j->bad && j->state == S_DONE;
}
