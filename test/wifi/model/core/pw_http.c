#include "pw_http.h"
#include "pw.h"
#include <string.h>

enum { HS_STATUS, HS_LINE_START, HS_NAME, HS_OWS, HS_VALUE, HS_SKIP, HS_END_CR };
enum { H_NONE, H_LENGTH, H_TE, H_LOCATION };
enum {
    CS_SIZE, CS_EXT, CS_SIZE_LF, CS_DATA, CS_DATA_CR, CS_DATA_LF,
    CS_TRAILER_START, CS_TRAILER_LINE, CS_TRAILER_LF
};

static int lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

void pw_http_init(pw_http_t *h)
{
    memset(h, 0, sizeof *h);
    h->length = -1;
    h->hstate = HS_STATUS;
}

static void reset_response(pw_http_t *h)
{
    uint32_t bytes = h->head_bytes;
    pw_http_init(h);
    h->head_bytes = bytes;
}

static int parse_status(pw_http_t *h)
{
    const char *s = h->line;
    size_t n = h->line_len;
    while (n && (s[n - 1] == '\r' || s[n - 1] == ' '))
        n--;
    if (n < 12 || memcmp(s, "HTTP/", 5) != 0)
        return -1;
    size_t i = 5;
    while (i < n && s[i] != ' ')
        i++;
    while (i < n && s[i] == ' ')
        i++;
    if (i + 3 > n)
        return -1;
    int st = 0;
    for (int k = 0; k < 3; k++) {
        char c = s[i + k];
        if (c < '0' || c > '9')
            return -1;
        st = st * 10 + (c - '0');
    }
    if (i + 3 < n && s[i + 3] != ' ')
        return -1;
    if (st < 100)
        return -1;
    h->status = st;
    return 0;
}

static int which_header(const char *name, size_t n)
{
    static const struct { const char *s; int id; } names[] = {
        { "content-length", H_LENGTH },
        { "transfer-encoding", H_TE },
        { "location", H_LOCATION },
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (strlen(names[i].s) == n && memcmp(names[i].s, name, n) == 0)
            return names[i].id;
    return H_NONE;
}

static void apply_value(pw_http_t *h)
{
    if (h->which == H_LOCATION) {
        while (h->location_len && (h->location[h->location_len - 1] == ' ' ||
                                   h->location[h->location_len - 1] == '\t' ||
                                   h->location[h->location_len - 1] == '\r'))
            h->location_len--;
        h->location[h->location_len] = 0;
        h->has_location = 1;
        return;
    }
    size_t n = h->val_len;
    while (n && (h->val[n - 1] == ' ' || h->val[n - 1] == '\t' || h->val[n - 1] == '\r'))
        n--;
    if (h->which == H_LENGTH) {
        int64_t v = 0;
        if (n == 0 || n > 18)
            return;                     /* unusable: treat as no length */
        for (size_t i = 0; i < n; i++) {
            if (h->val[i] < '0' || h->val[i] > '9')
                return;
            v = v * 10 + (h->val[i] - '0');
        }
        h->length = v;
    } else if (h->which == H_TE) {
        static const char ch[] = "chunked";
        h->chunked = 0;
        if (n >= 7) {
            int ok = 1;
            for (size_t i = 0; i < 7; i++)
                if (lower((unsigned char)h->val[n - 7 + i]) != ch[i])
                    ok = 0;
            if (ok && (n == 7 || h->val[n - 8] == ' ' || h->val[n - 8] == ',' || h->val[n - 8] == '\t'))
                h->chunked = 1;
        }
    }
}

static void end_of_head(pw_http_t *h)
{
    if (h->status >= 100 && h->status < 200) {
        if (h->status == 101) {
            h->bad = 1;
            return;
        }
        reset_response(h);          /* 100 Continue and friends: wait for the real one */
        return;
    }
    h->head_done = 1;
    if (h->chunked) {
        h->body_mode = PW_HB_CHUNKED;
        h->cstate = CS_SIZE;
        h->remaining = 0;
        h->chex = 0;
    } else if (h->length >= 0) {
        h->body_mode = PW_HB_LENGTH;
        h->remaining = (uint64_t)h->length;
        if (h->remaining == 0)
            h->body_done = 1;
    } else {
        h->body_mode = PW_HB_CLOSE;
    }
}

size_t pw_http_head(pw_http_t *h, const uint8_t *p, size_t n)
{
    size_t i = 0;
    while (i < n && !h->head_done && !h->bad) {
        uint8_t c = p[i++];
        if (++h->head_bytes > PW_HTTP_HEAD_MAX) {
            h->bad = 1;
            break;
        }
        switch (h->hstate) {
        case HS_STATUS:
            if (c == '\n') {
                if (parse_status(h)) {
                    h->bad = 1;
                    break;
                }
                h->hstate = HS_LINE_START;
            } else if (h->line_len < sizeof h->line - 1) {
                h->line[h->line_len++] = (char)c;
            }
            break;
        case HS_LINE_START:
            if (c == '\r') {
                h->hstate = HS_END_CR;
            } else if (c == '\n') {
                end_of_head(h);
            } else if (c == ' ' || c == '\t') {
                h->hstate = HS_SKIP;    /* an old folded line: ignored */
            } else {
                h->name[0] = (char)lower(c);
                h->name_len = 1;
                h->hstate = HS_NAME;
            }
            break;
        case HS_NAME:
            if (c == ':') {
                h->which = (uint8_t)(h->name_len < sizeof h->name ? which_header(h->name, h->name_len) : H_NONE);
                h->val_len = 0;
                if (h->which == H_LOCATION) {
                    h->location_len = 0;
                    h->location_long = 0;
                }
                h->hstate = h->which == H_NONE ? HS_SKIP : HS_OWS;
            } else if (c == '\n') {
                h->hstate = HS_LINE_START;  /* a line without ':' is ignored */
            } else if (h->name_len < sizeof h->name) {
                h->name[h->name_len++] = (char)lower(c);
            } else {
                h->name_len = sizeof h->name;   /* too long to be one we want */
            }
            break;
        case HS_OWS:
            if (c == ' ' || c == '\t')
                break;
            h->hstate = HS_VALUE;
            /* fall through */
        case HS_VALUE:
            if (c == '\n') {
                apply_value(h);
                h->hstate = HS_LINE_START;
            } else if (h->which == H_LOCATION) {
                if (h->location_len < PW_URL_MAX)
                    h->location[h->location_len++] = (char)c;
                else
                    h->location_long = 1;
            } else if (h->val_len < sizeof h->val) {
                h->val[h->val_len++] = (char)c;
            } else {
                h->which = H_NONE;          /* too long to be valid: ignored */
                h->hstate = HS_SKIP;
            }
            break;
        case HS_SKIP:
            if (c == '\n')
                h->hstate = HS_LINE_START;
            break;
        case HS_END_CR:
            if (c == '\n')
                end_of_head(h);
            else
                h->bad = 1;
            break;
        }
    }
    return i;
}

static int hexval(uint8_t c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c = (uint8_t)lower(c);
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

size_t pw_http_body(pw_http_t *h, const uint8_t *in, size_t n, uint8_t *out, size_t *out_n)
{
    size_t i = 0, o = 0;
    if (!h->head_done || h->body_done || h->bad) {
        *out_n = 0;
        return 0;
    }
    if (h->body_mode == PW_HB_CLOSE) {
        memmove(out, in, n);
        *out_n = n;
        return n;
    }
    if (h->body_mode == PW_HB_LENGTH) {
        size_t k = n;
        if ((uint64_t)k > h->remaining)
            k = (size_t)h->remaining;
        memmove(out, in, k);
        h->remaining -= k;
        if (h->remaining == 0)
            h->body_done = 1;
        *out_n = k;
        return k;
    }
    /* chunked */
    while (i < n && !h->body_done && !h->bad) {
        if (h->cstate == CS_DATA) {
            size_t k = n - i;
            if ((uint64_t)k > h->remaining)
                k = (size_t)h->remaining;
            memmove(out + o, in + i, k);
            o += k;
            i += k;
            h->remaining -= k;
            if (h->remaining == 0)
                h->cstate = CS_DATA_CR;
            continue;
        }
        uint8_t c = in[i++];
        switch (h->cstate) {
        case CS_SIZE: {
            int v = hexval(c);
            if (v >= 0) {
                if (++h->chex > 15) {
                    h->bad = 1;
                    break;
                }
                h->remaining = h->remaining * 16 + (uint64_t)v;
            } else if (h->chex == 0) {
                h->bad = 1;
            } else if (c == ';' || c == ' ' || c == '\t') {
                h->cstate = CS_EXT;
            } else if (c == '\r') {
                h->cstate = CS_SIZE_LF;
            } else if (c == '\n') {
                h->cstate = h->remaining ? CS_DATA : CS_TRAILER_START;
            } else {
                h->bad = 1;
            }
            break;
        }
        case CS_EXT:
            if (c == '\n')
                h->cstate = h->remaining ? CS_DATA : CS_TRAILER_START;
            break;
        case CS_SIZE_LF:
            if (c == '\n')
                h->cstate = h->remaining ? CS_DATA : CS_TRAILER_START;
            else
                h->bad = 1;
            break;
        case CS_DATA_CR:
            if (c == '\r') {
                h->cstate = CS_DATA_LF;
            } else if (c == '\n') {
                h->cstate = CS_SIZE;
                h->chex = 0;
            } else {
                h->bad = 1;
            }
            break;
        case CS_DATA_LF:
            if (c == '\n') {
                h->cstate = CS_SIZE;
                h->chex = 0;
                h->remaining = 0;
            } else {
                h->bad = 1;
            }
            break;
        case CS_TRAILER_START:
            if (c == '\r')
                h->cstate = CS_TRAILER_LF;
            else if (c == '\n')
                h->body_done = 1;
            else
                h->cstate = CS_TRAILER_LINE;
            break;
        case CS_TRAILER_LINE:
            if (c == '\n')
                h->cstate = CS_TRAILER_START;
            break;
        case CS_TRAILER_LF:
            if (c == '\n')
                h->body_done = 1;
            else
                h->bad = 1;
            break;
        }
    }
    *out_n = o;
    return i;
}

int pw_http_eof(pw_http_t *h)
{
    if (!h->head_done || h->bad)
        return 0;
    if (h->body_mode == PW_HB_CLOSE)
        h->body_done = 1;
    return h->body_done;
}

static size_t put(char *out, size_t k, size_t outsz, const char *s)
{
    size_t n = strlen(s);
    if (k == (size_t)-1 || k + n + 1 > outsz)
        return (size_t)-1;
    memcpy(out + k, s, n + 1);
    return k + n;
}

size_t pw_http_request(char *out, size_t outsz, const pw_url_t *u)
{
    char port[8] = "";
    if (u->port != (u->https ? 443 : 80)) {
        char d[6];
        int nd = 0, k = 0;
        unsigned p = u->port;
        do {
            d[nd++] = (char)('0' + p % 10);
            p /= 10;
        } while (p);
        port[k++] = ':';
        while (nd)
            port[k++] = d[--nd];
        port[k] = 0;
    }
    size_t k = 0;
    k = put(out, k, outsz, "GET ");
    k = put(out, k, outsz, u->path);
    k = put(out, k, outsz, " HTTP/1.1\r\nHost: ");
    k = put(out, k, outsz, u->host);
    k = put(out, k, outsz, port);
    k = put(out, k, outsz, "\r\nUser-Agent: " PW_USER_AGENT
                           "\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n");
    return k == (size_t)-1 ? 0 : k;
}

int pw_http_is_redirect(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}
