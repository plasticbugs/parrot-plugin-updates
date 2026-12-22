/* FujiNet's JSON channel mode on a unit (PROTOCOL.md, "JSON"): CHANNEL
 * MODE ($FC) 1, then PARSE ('P') takes in the whole reply and checks it,
 * QUERY ('Q') picks a value out of it, and STATUS and READ give that
 * value, ending in the line ending. Written from FujiNet's documentation
 * (the wiki's N: device pages, the JSON query format, the programmers'
 * guides) and from watching real clients, not from FujiNet's code. */
#include "pw.h"
#include "pw_int.h"
#include "pw_plat.h"
#include "pw_fuji.h"
#include "pw_fuji_int.h"
#include "pw_json.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

enum { JS_IDLE, JS_PARSING, JS_PARSED, JS_FAILED };

struct fn_json {
    uint8_t state;              /* JS_* */
    uint8_t err;                /* JS_FAILED: why (213 not JSON, 255 too big, an HTTP code) */
    uint8_t eol;                /* the line ending after each value */
    uint8_t flags;              /* the query flags ($FB 0, or QUERY's aux2): 16 = plain ASCII */
    char *doc;                  /* the reply, as the server sent it */
    uint32_t doc_len, doc_cap;
    /* the last query's value: where it is in doc, and how READ gives it
     * (written out afresh for each READ, so it takes no memory) */
    uint32_t res_at, res_span;
    uint32_t res_len, res_off;  /* its length written out, and how much is read */
    uint8_t res_eol, res_opts;
};

static uint8_t s_eol = FN_JSON_EOL;     /* FUJI RESET's line ending, for new JSON units */
static uint32_t s_used;                 /* bytes of documents the units hold */

void fn_json_set_eol(uint8_t eol)
{
    s_eol = eol;
}

static void json_log(const fn_unit_t *u, const char *fmt, long a, long b)
{
    char what[120];
    snprintf(what, sizeof what, fmt, a, b);
    fn_log(u, what);
}

static void drop_doc(fn_json_t *j)
{
    s_used -= j->doc_cap;
    free(j->doc);
    j->doc = NULL;
    j->doc_len = j->doc_cap = 0;
}

static void drop_res(fn_json_t *j)
{
    j->res_at = j->res_span = j->res_len = j->res_off = 0;
}

void fn_json_free(fn_unit_t *u)
{
    fn_json_t *j = u->json;
    if (!j)
        return;
    drop_doc(j);
    drop_res(j);
    free(j);
    u->json = NULL;
}

int fn_json_mode(fn_unit_t *u, int mode)
{
    if (mode == 0) {
        fn_json_free(u);
        return FN_OK;
    }
    if (mode != 1 || !pw_has(PW_FEAT_JSON)) {
        json_log(u, "channel mode %ld isn't in the adapter", mode, 0);
        return FN_NOT_IMPL;
    }
    if (u->proto == FN_P_NONE)
        return u->err;
    if (u->proto == FN_P_UDP) {
        fn_log(u, "json: not on a UDP unit");
        return FN_NOT_IMPL;
    }
    if (u->json)
        return FN_OK;
    u->json = calloc(1, sizeof *u->json);
    if (!u->json)
        return FN_NO_MEMORY;
    u->json->eol = s_eol;
    return FN_OK;
}

int fn_json_on(const fn_unit_t *u)
{
    return u->json && u->json->state != JS_IDLE;
}

int fn_json_parse_start(fn_unit_t *u, uint32_t now)
{
    fn_json_t *j = u->json;
    if (!j)
        return FN_INVALID_CMD;          /* no JSON channel mode: nothing to parse with */
    drop_res(j);
    /* PARSE again with nothing new come in keeps the document */
    if (j->state == JS_PARSED && !u->rx_len && !(u->proto == FN_P_HTTP && fn_http_more(u)))
        return FN_OK;
    drop_doc(j);
    j->state = JS_PARSING;
    j->err = 0;
    if (u->proto == FN_P_HTTP)
        fn_http_fire(u, now);
    return FN_OK;
}

static void parse_failed(fn_unit_t *u, uint8_t err, const char *why)
{
    fn_json_t *j = u->json;
    json_log(u, why, (long)j->doc_len, (long)err);
    drop_doc(j);
    j->state = JS_FAILED;
    j->err = err;
}

/* the reply into the document, as far as it has come */
static int take(fn_unit_t *u)
{
    fn_json_t *j = u->json;
    while (u->rx_len) {
        if (j->doc_len == j->doc_cap) {
            uint32_t cap = j->doc_cap ? j->doc_cap * 2 : 2048;
            if (cap > FN_JSON_MAX)
                cap = FN_JSON_MAX;
            if (cap == j->doc_cap || s_used - j->doc_cap + cap > FN_JSON_TOTAL)
                return -1;
            char *d = realloc(j->doc, cap);
            if (!d)
                return -1;
            s_used = s_used - j->doc_cap + cap;
            j->doc = d;
            j->doc_cap = cap;
        }
        j->doc_len += (uint32_t)fn_rx_get(u, (uint8_t *)j->doc + j->doc_len, j->doc_cap - j->doc_len);
    }
    return 0;
}

void fn_json_poll(fn_unit_t *u)
{
    fn_json_t *j = u->json;
    if (!j || j->state != JS_PARSING)
        return;
    if (take(u)) {
        parse_failed(u, FN_NO_MEMORY, "json: the reply is over its room (%ld bytes so far, status %ld)");
        return;
    }
    if (u->proto == FN_P_HTTP) {
        if (fn_http_more(u))
            return;
        int r = fn_http_result(u);
        if (r != FN_OK) {
            parse_failed(u, (uint8_t)r, "json: no reply to parse (%ld bytes, status %ld)");
            return;
        }
    } else if (u->proto == FN_P_TCP) {
        if (u->net_state < 2)
            return;                     /* the reply ends when the server closes */
        if (u->net_state == 3) {
            parse_failed(u, u->err, "json: the connection broke (%ld bytes, status %ld)");
            return;
        }
    } else {
        parse_failed(u, u->err, "json: the unit isn't open (%ld bytes, status %ld)");
        return;
    }
    if (u->rx_len)
        return;
    if (pw_json_check(j->doc, j->doc_len)) {
        parse_failed(u, FN_JSON_BAD, "json: %ld bytes that aren't JSON (status %ld)");
        return;
    }
    if (j->doc_cap > j->doc_len + 64) {
        /* the room past the document back */
        char *d = realloc(j->doc, j->doc_len ? j->doc_len : 1);
        if (d) {
            s_used = s_used - j->doc_cap + (j->doc_len ? j->doc_len : 1);
            j->doc = d;
            j->doc_cap = j->doc_len ? j->doc_len : 1;
        }
    }
    j->state = JS_PARSED;
    json_log(u, "json: parsed %ld bytes", (long)j->doc_len, 0);
}

int fn_json_parse_result(const fn_unit_t *u)
{
    const fn_json_t *j = u->json;
    if (!j)
        return FN_INVALID_CMD;
    if (j->state == JS_PARSING)
        return -1;
    return j->state == JS_PARSED ? FN_OK : j->err;
}

void fn_json_parse_timeout(fn_unit_t *u)
{
    if (u->json && u->json->state == JS_PARSING)
        parse_failed(u, FN_TIMEOUT, "json: the reply didn't end in time (%ld bytes, status %ld)");
}

/* the query flags FujiNet takes: bits 0-2 (its character remapping,
 * which isn't done here) and bit 4 (plain ASCII); anything else is NAKed */
static int flags_ok(int v)
{
    return v >= 0 && v <= 255 && !(v & ~0x17);
}

int fn_json_query(fn_unit_t *u, const uint8_t *p, size_t n, int flags)
{
    fn_json_t *j = u->json;
    if (!j || j->state == JS_IDLE)
        return FN_INVALID_CMD;          /* no JSON mode, or nothing parsed */
    if (flags >= 0) {
        if (!flags_ok(flags)) {
            json_log(u, "json: query flags %ld aren't allowed", flags, 0);
            return FN_INVALID_CMD;
        }
        j->flags = (uint8_t)flags;
    }
    if (j->state != JS_PARSED)
        return j->state == JS_FAILED ? j->err : FN_INVALID_CMD;
    drop_res(j);
    /* the query: "N:", "Nn:" or nothing, then the path, which ends at a 0,
     * an end of line or the payload's end */
    size_t end = 0, s = 0;
    while (end < n && p[end] && p[end] != 0x9B && p[end] != '\r' && p[end] != '\n')
        end++;
    if (end >= 2 && (p[0] == 'N' || p[0] == 'n')) {
        if (p[1] == ':')
            s = 2;
        else if (end >= 3 && p[1] >= '1' && p[1] <= '8' && p[2] == ':')
            s = 3;
    }
    const char *q = (const char *)p + s;
    size_t qn = end - s;
    size_t at, len;
    if (!pw_json_find(j->doc, j->doc_len, q, qn, &at, &len)) {
        char what[120];
        snprintf(what, sizeof what, "json: query %.*s: not there", (int)(qn > 80 ? 80 : qn), q);
        fn_log(u, what);
        return FN_OK;                   /* an empty value */
    }
    unsigned opts = j->flags & 0x10 ? PW_JSON_ASCII : 0;
    size_t k = pw_json_render(j->doc + at, len, j->eol, opts, NULL, 0);
    char what[120];
    snprintf(what, sizeof what, k ? "json: query %.*s: %u bytes" : "json: query %.*s: empty",
             (int)(qn > 80 ? 80 : qn), q, (unsigned)k);
    fn_log(u, what);
    j->res_at = (uint32_t)at;
    j->res_span = (uint32_t)len;
    j->res_len = (uint32_t)k;
    j->res_off = 0;
    j->res_eol = j->eol;
    j->res_opts = (uint8_t)opts;
    return FN_OK;
}

int fn_json_param(fn_unit_t *u, int what, int value)
{
    fn_json_t *j = u->json;
    if (!j)
        return FN_INVALID_CMD;
    if (what == 0) {
        if (!flags_ok(value)) {
            json_log(u, "json: query flags %ld aren't allowed", value, 0);
            return FN_INVALID_CMD;
        }
        j->flags = (uint8_t)value;
    } else if (what == 1)
        j->eol = (uint8_t)value;
    else
        return FN_INVALID_CMD;
    return FN_OK;
}

void fn_json_status(const fn_unit_t *u, uint16_t *waiting, uint8_t *connected, uint8_t *err)
{
    const fn_json_t *j = u->json;
    uint32_t left = j->res_len - j->res_off;
    *waiting = (uint16_t)(left > 65534 ? 65534 : left);
    *connected = left > 0 || j->state == JS_PARSING;
    *err = left || j->state == JS_PARSING ? FN_OK : j->state == JS_FAILED ? j->err : FN_EOF;
}

size_t fn_json_read(fn_unit_t *u, uint8_t *out, size_t n)
{
    fn_json_t *j = u->json;
    uint32_t left = j->res_len - j->res_off;
    if (n > left)
        n = left;
    if (!n)
        return 0;
    n = pw_json_render_part(j->doc + j->res_at, j->res_span, j->res_eol, j->res_opts, j->res_off, out, n);
    j->res_off += (uint32_t)n;
    return n;
}
