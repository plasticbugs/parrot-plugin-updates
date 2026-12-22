/* JSON for FujiNet's JSON channel mode: see pw_json.h and PROTOCOL.md,
 * "JSON". Written from FujiNet's documentation (the N: device's wiki pages
 * on the JSON channel mode and its query format) and from watching real
 * clients, not from FujiNet's code. */
#include "pw_json.h"
#include <string.h>

#define BAD ((size_t)-1)

static int is_ws(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static size_t ws(const char *s, size_t n, size_t i)
{
    while (i < n && is_ws(s[i]))
        i++;
    return i;
}

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static int hex(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* ------------------------------------------------------------------ */
/* skipping (and so checking) one value */

static size_t skip_string(const char *s, size_t n, size_t i)
{
    i++;                                /* the opening quote */
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"')
            return i + 1;
        if (c < 0x20)
            return BAD;
        if (c != '\\') {
            i++;
            continue;
        }
        if (++i >= n)
            return BAD;
        c = (unsigned char)s[i];
        if (c == 'u') {
            if (i + 4 >= n)
                return BAD;
            for (int k = 1; k <= 4; k++)
                if (hex(s[i + (size_t)k]) < 0)
                    return BAD;
            i += 5;
        } else if (c == '"' || c == '\\' || c == '/' || c == 'b' || c == 'f' || c == 'n' ||
                   c == 'r' || c == 't') {
            i++;
        } else {
            return BAD;
        }
    }
    return BAD;
}

static size_t skip_number(const char *s, size_t n, size_t i)
{
    if (i < n && s[i] == '-')
        i++;
    if (i >= n || !is_digit(s[i]))
        return BAD;
    if (s[i] == '0')
        i++;
    else
        while (i < n && is_digit(s[i]))
            i++;
    if (i < n && s[i] == '.') {
        i++;
        if (i >= n || !is_digit(s[i]))
            return BAD;
        while (i < n && is_digit(s[i]))
            i++;
    }
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        i++;
        if (i < n && (s[i] == '+' || s[i] == '-'))
            i++;
        if (i >= n || !is_digit(s[i]))
            return BAD;
        while (i < n && is_digit(s[i]))
            i++;
    }
    return i;
}

static size_t skip_word(const char *s, size_t n, size_t i, const char *w)
{
    size_t k = strlen(w);
    if (n - i < k || memcmp(s + i, w, k))
        return BAD;
    return i + k;
}

/* a string, number, true, false or null at s[i] */
static size_t skip_scalar(const char *s, size_t n, size_t i)
{
    if (i >= n)
        return BAD;
    switch (s[i]) {
    case '"':
        return skip_string(s, n, i);
    case 't':
        return skip_word(s, n, i, "true");
    case 'f':
        return skip_word(s, n, i, "false");
    case 'n':
        return skip_word(s, n, i, "null");
    default:
        return skip_number(s, n, i);
    }
}

/* any value at s[i], in a document that passed the check */
static size_t skip_value(const char *s, size_t n, size_t i)
{
    if (s[i] != '{' && s[i] != '[')
        return skip_scalar(s, n, i);
    int depth = 0;
    while (i < n) {
        char c = s[i];
        if (c == '"') {
            i = skip_string(s, n, i);
            if (i == BAD)
                return BAD;
            continue;
        }
        if (c == '{' || c == '[')
            depth++;
        else if (c == '}' || c == ']') {
            if (--depth == 0)
                return i + 1;
        }
        i++;
    }
    return BAD;
}

/* a key and its colon at s[i]: where its value starts */
static size_t skip_key(const char *s, size_t n, size_t i)
{
    if (i >= n || s[i] != '"')
        return BAD;
    i = skip_string(s, n, i);
    if (i == BAD)
        return BAD;
    i = ws(s, n, i);
    if (i >= n || s[i] != ':')
        return BAD;
    return ws(s, n, i + 1);
}

int pw_json_check(const char *s, size_t n)
{
    uint8_t object[PW_JSON_DEPTH];      /* 1: an object at that depth, 0: an array */
    int depth = 0;
    size_t i = ws(s, n, 0);
    for (;;) {
        /* a value at i */
        if (i >= n)
            return -1;
        if (s[i] == '{' || s[i] == '[') {
            if (depth >= PW_JSON_DEPTH)
                return -1;
            int obj = s[i] == '{';
            object[depth++] = (uint8_t)obj;
            i = ws(s, n, i + 1);
            if (i < n && s[i] == (obj ? '}' : ']')) {
                depth--;
                i++;
            } else {
                if (obj && (i = skip_key(s, n, i)) == BAD)
                    return -1;
                continue;
            }
        } else if ((i = skip_scalar(s, n, i)) == BAD) {
            return -1;
        }
        /* after a value: a comma, the end of its container, or the end */
        for (;;) {
            i = ws(s, n, i);
            if (depth == 0)
                return i == n ? 0 : -1;
            if (i >= n)
                return -1;
            int obj = object[depth - 1];
            if (s[i] == ',') {
                i = ws(s, n, i + 1);
                if (obj && (i = skip_key(s, n, i)) == BAD)
                    return -1;
                break;
            }
            if (s[i] != (obj ? '}' : ']'))
                return -1;
            depth--;
            i++;
        }
    }
}

/* ------------------------------------------------------------------ */
/* a string's bytes, escapes decoded */

static size_t utf8(uint32_t cp, uint8_t *o)
{
    if (cp < 0x80) {
        o[0] = (uint8_t)cp;
        return 1;
    }
    if (cp < 0x800) {
        o[0] = (uint8_t)(0xC0 | cp >> 6);
        o[1] = (uint8_t)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        o[0] = (uint8_t)(0xE0 | cp >> 12);
        o[1] = (uint8_t)(0x80 | (cp >> 6 & 0x3F));
        o[2] = (uint8_t)(0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (uint8_t)(0xF0 | cp >> 18);
    o[1] = (uint8_t)(0x80 | (cp >> 12 & 0x3F));
    o[2] = (uint8_t)(0x80 | (cp >> 6 & 0x3F));
    o[3] = (uint8_t)(0x80 | (cp & 0x3F));
    return 4;
}

static uint32_t hex4(const char *s)
{
    return (uint32_t)(hex(s[0]) << 12 | hex(s[1]) << 8 | hex(s[2]) << 4 | hex(s[3]));
}

/* The next character of a checked string at s[*i] (past its opening
 * quote) as 1 to 4 bytes in o; 0 at the closing quote. */
static size_t str_next(const char *s, size_t *i, uint8_t *o)
{
    char c = s[*i];
    if (c == '"')
        return 0;
    if (c != '\\') {
        o[0] = (uint8_t)c;
        (*i)++;
        return 1;
    }
    c = s[*i + 1];
    *i += 2;
    switch (c) {
    case 'b': o[0] = 8; return 1;
    case 'f': o[0] = 12; return 1;
    case 'n': o[0] = 10; return 1;
    case 'r': o[0] = 13; return 1;
    case 't': o[0] = 9; return 1;
    case 'u': break;
    default: o[0] = (uint8_t)c; return 1;
    }
    uint32_t cp = hex4(s + *i);
    *i += 4;
    if (cp >= 0xD800 && cp < 0xDC00 && s[*i] == '\\' && s[*i + 1] == 'u') {
        uint32_t lo = hex4(s + *i + 2);
        if (lo >= 0xDC00 && lo < 0xE000) {
            *i += 6;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        }
    }
    if (cp >= 0xD800 && cp < 0xE000)
        cp = 0xFFFD;                    /* half a pair: the replacement character */
    return utf8(cp, o);
}

/* ------------------------------------------------------------------ */
/* finding a value */

static int lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

/* the key at s[k] (its opening quote) is the query's part q (qn bytes,
 * with ~1 for / and ~0 for ~); ci: in any case */
static int key_is(const char *s, size_t k, const char *q, size_t qn, int ci)
{
    size_t i = k + 1, j = 0;
    uint8_t b[4];
    size_t m;
    while ((m = str_next(s, &i, b)) > 0) {
        for (size_t x = 0; x < m; x++) {
            if (j >= qn)
                return 0;
            int c = (unsigned char)q[j++];
            if (c == '~' && j < qn && (q[j] == '0' || q[j] == '1'))
                c = q[j++] == '1' ? '/' : '~';
            if (ci ? lower(c) != lower(b[x]) : c != b[x])
                return 0;
        }
    }
    return j == qn;
}

/* in the object at s[i], the value of the key q: its start, or BAD */
static size_t member(const char *s, size_t n, size_t i, const char *q, size_t qn)
{
    size_t any = BAD;
    i = ws(s, n, i + 1);
    if (s[i] == '}')
        return BAD;
    for (;;) {
        size_t k = i;
        i = skip_key(s, n, i);
        if (key_is(s, k, q, qn, 0))
            return i;
        if (any == BAD && key_is(s, k, q, qn, 1))
            any = i;
        i = ws(s, n, skip_value(s, n, i));
        if (s[i] != ',')
            return any;
        i = ws(s, n, i + 1);
    }
}

/* in the array at s[i], element number q (decimal): its start, or BAD */
static size_t element(const char *s, size_t n, size_t i, const char *q, size_t qn)
{
    size_t want = 0;
    if (!qn || qn > 9)
        return BAD;
    for (size_t j = 0; j < qn; j++) {
        if (!is_digit(q[j]))
            return BAD;
        want = want * 10 + (size_t)(q[j] - '0');
    }
    i = ws(s, n, i + 1);
    if (s[i] == ']')
        return BAD;
    for (size_t at = 0;; at++) {
        if (at == want)
            return i;
        i = ws(s, n, skip_value(s, n, i));
        if (s[i] != ',')
            return BAD;
        i = ws(s, n, i + 1);
    }
}

int pw_json_find(const char *s, size_t n, const char *q, size_t qn, size_t *at, size_t *len)
{
    size_t i = ws(s, n, 0), j = 0;
    if (i >= n)
        return 0;
    for (;;) {
        while (j < qn && q[j] == '/')
            j++;
        if (j >= qn)
            break;
        size_t e = j;
        while (e < qn && q[e] != '/')
            e++;
        if (s[i] == '{')
            i = member(s, n, i, q + j, e - j);
        else if (s[i] == '[')
            i = element(s, n, i, q + j, e - j);
        else
            i = BAD;
        if (i == BAD)
            return 0;
        j = e;
    }
    *at = i;
    *len = skip_value(s, n, i) - i;
    return 1;
}

/* ------------------------------------------------------------------ */
/* writing a value out */

typedef struct {
    uint8_t *out;
    size_t skip, cap, k;                /* out gets bytes skip to skip + cap; k counts them all */
    int ascii;                          /* PW_JSON_ASCII: text folded to plain ASCII */
} sink_t;

static void put(sink_t *o, uint8_t c)
{
    if (o->out && o->k >= o->skip && o->k - o->skip < o->cap)
        o->out[o->k - o->skip] = c;
    o->k++;
}

static void puts_(sink_t *o, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++)
        put(o, (uint8_t)s[i]);
}

/* A number as FujiNet gives it: an integer when it is within 0.000001
 * of one, else rounded to 10 significant digits in C's %g form. Worked
 * on its decimal digits, so no floating point (and no rounding of the
 * digits it keeps). */
static void number(sink_t *o, const char *t, size_t m)
{
    char d[40];                         /* the significant digits */
    size_t nd = 0, i = 0;
    int neg = 0;
    long p = 0;                         /* the value is 0.d times 10 to the p */
    if (t[i] == '-') {
        neg = 1;
        i++;
    }
    for (; i < m && is_digit(t[i]); i++) {
        if (nd == 0 && t[i] == '0')
            continue;
        if (nd < sizeof d)
            d[nd++] = t[i];             /* (digits past the room change nothing shown) */
        p++;
    }
    if (i < m && t[i] == '.')
        for (i++; i < m && is_digit(t[i]); i++) {
            if (nd == 0 && t[i] == '0') {
                p--;
                continue;
            }
            if (nd < sizeof d)
                d[nd++] = t[i];
        }
    if (i < m && (t[i] == 'e' || t[i] == 'E')) {
        int eneg = 0;
        long e = 0;
        i++;
        if (i < m && (t[i] == '+' || t[i] == '-'))
            eneg = t[i++] == '-';
        for (; i < m && is_digit(t[i]); i++)
            if (e < 100000)
                e = e * 10 + (t[i] - '0');
        p += eneg ? -e : e;
    }
    while (nd && d[nd - 1] == '0')
        nd--;
    if (!nd) {
        put(o, '0');
        return;
    }

    /* FujiNet's integer rule: the value less its floor is under 0.000001
     * (a positive number just above an integer, or a negative one just
     * below), and the integer shown is the value cut toward 0, so 3.0000001
     * is 3 and -2.9999999 is -2, while 2.9999999 and -2.0000001 stay as
     * they are. Up to 18 digits, worked in decimal. */
    if (p <= 18) {
        int whole = p >= (long)nd;      /* no fraction at all */
        if (!whole) {
            char f[6];                  /* the fraction's first 6 digits */
            for (int k = 0; k < 6; k++) {
                long at = p + k;
                f[k] = at < 0 ? '0' : at < (long)nd ? d[at] : '0';
            }
            whole = neg ? !memcmp(f, "999999", 6) && (long)nd - p > 6
                        : !memcmp(f, "000000", 6);
        }
        if (whole) {
            if (p <= 0) {
                put(o, '0');
                return;
            }
            if (neg)
                put(o, '-');
            for (long k = 0; k < p; k++)
                put(o, k < (long)nd ? (uint8_t)d[k] : '0');
            return;
        }
    }

    /* 10 significant digits, rounded to the nearest (a tie to the even) */
    if (nd > 10) {
        int carry = d[10] > '5' || (d[10] == '5' && (nd > 11 || (d[9] - '0') % 2));
        nd = 10;
        for (long k = 9; carry && k >= 0; k--) {
            if (d[k] == '9') {
                d[k] = '0';
            } else {
                d[k]++;
                carry = 0;
            }
        }
        if (carry) {
            d[0] = '1';
            nd = 1;
            p++;
        }
        while (nd && d[nd - 1] == '0')
            nd--;
    }
    if (neg)
        put(o, '-');
    long x = p - 1;                     /* the exponent of the first digit */
    if (x < -4 || x >= 10) {
        put(o, (uint8_t)d[0]);
        if (nd > 1) {
            put(o, '.');
            puts_(o, d + 1, nd - 1);
        }
        put(o, 'e');
        put(o, x < 0 ? '-' : '+');
        if (x < 0)
            x = -x;
        char e[12];
        int ne = 0;
        do {
            e[ne++] = (char)('0' + x % 10);
            x /= 10;
        } while (x);
        if (ne < 2)
            e[ne++] = '0';
        while (ne)
            put(o, (uint8_t)e[--ne]);
        return;
    }
    if (p <= 0) {
        puts_(o, "0.", 2);
        for (long k = p; k < 0; k++)
            put(o, '0');
        puts_(o, d, nd);
        return;
    }
    for (long k = 0; k < p; k++)
        put(o, k < (long)nd ? (uint8_t)d[k] : '0');
    if ((long)nd > p) {
        put(o, '.');
        puts_(o, d + p, nd - (size_t)p);
    }
}

/* Latin-1's letters, from U+00C0, without their accents ('?' where
 * fold() gives two letters or there is no plain one) */
static const char s_latin[] =
    "AAAAAA?CEEEEIIII" "DNOOOOOxOUUUUY??" "aaaaaa?ceeeeiiii" "dnooooo/ouuuuy?y";

/* one character outside ASCII as plain ASCII: typographic punctuation
 * as its plain form, an accented letter without its accent, and
 * anything else as '?' */
static void fold(sink_t *o, uint32_t cp)
{
    const char *t = "?";
    if (cp >= 0xC0 && cp <= 0xFF) {
        static const struct { uint8_t at; char two[3]; } pairs[] = {
            { 0xC6, "AE" }, { 0xDE, "TH" }, { 0xDF, "ss" }, { 0xE6, "ae" }, { 0xFE, "th" },
        };
        for (size_t k = 0; k < sizeof pairs / sizeof pairs[0]; k++)
            if (pairs[k].at == cp) {
                puts_(o, pairs[k].two, 2);
                return;
            }
        put(o, (uint8_t)s_latin[cp - 0xC0]);
        return;
    }
    if (cp == 0xA0 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F || cp == 0x205F)
        t = " ";
    else if ((cp >= 0x200B && cp <= 0x200D) || cp == 0x2060 || cp == 0xFEFF)
        t = "";                         /* the invisible ones */
    else if ((cp >= 0x2010 && cp <= 0x2015) || cp == 0x2212 || cp == 0xAD)
        t = "-";
    else if ((cp >= 0x2018 && cp <= 0x201B) || cp == 0x2032 || cp == 0xB4)
        t = "'";
    else if ((cp >= 0x201C && cp <= 0x201F) || cp == 0x2033 || cp == 0xAB || cp == 0xBB)
        t = "\"";
    else if (cp == 0x2026)
        t = "...";
    else if (cp == 0x2022 || cp == 0xB7)
        t = "*";
    else if (cp == 0xA1)
        t = "!";
    else if (cp == 0xBF)
        t = "?";
    puts_(o, t, strlen(t));
}

static void string(sink_t *o, const char *s, size_t i)
{
    uint8_t b[4];
    size_t m;
    uint32_t cp = 0;
    int need = 0;                       /* folding: bytes still to come of a UTF-8 character */
    i++;
    while ((m = str_next(s, &i, b)) > 0)
        for (size_t x = 0; x < m; x++) {
            uint8_t c = b[x];
            if (!o->ascii) {
                put(o, c);
                continue;
            }
            if (need && (c & 0xC0) == 0x80) {
                cp = cp << 6 | (c & 0x3F);
                if (--need == 0)
                    fold(o, cp);
                continue;
            }
            if (need) {
                put(o, '?');            /* a character cut short */
                need = 0;
            }
            if (c < 0x80)
                put(o, c);
            else if (c >= 0xC2 && c < 0xE0)
                cp = c & 0x1F, need = 1;
            else if (c >= 0xE0 && c < 0xF0)
                cp = c & 0x0F, need = 2;
            else if (c >= 0xF0 && c < 0xF5)
                cp = c & 0x07, need = 3;
            else
                put(o, '?');            /* not UTF-8 */
        }
    if (need)
        put(o, '?');
}

static void scalar(sink_t *o, const char *s, size_t i, size_t e)
{
    switch (s[i]) {
    case '"':
        string(o, s, i);
        break;
    case 't':
        puts_(o, "TRUE", 4);
        break;
    case 'f':
        puts_(o, "FALSE", 5);
        break;
    case 'n':
        puts_(o, "NULL", 4);
        break;
    default:
        number(o, s + i, e - i);
        break;
    }
}

size_t pw_json_render_part(const char *s, size_t len, uint8_t eol, unsigned opts, size_t skip, uint8_t *out,
                          size_t cap)
{
    /* every string (keys too), number, true, false and null in the value,
     * in order, each followed by eol: brackets, braces, colons and commas
     * give nothing, so an array or object comes out flattened */
    sink_t o = { out, skip, cap, 0, (opts & PW_JSON_ASCII) != 0 };
    size_t i = 0;
    while (i < len && !(out && o.k >= skip + cap)) {
        char c = s[i];
        if (c == '{' || c == '}' || c == '[' || c == ']' || c == ',' || c == ':' || is_ws(c)) {
            i++;
            continue;
        }
        size_t e = skip_scalar(s, len, i);
        scalar(&o, s, i, e);
        put(&o, eol);
        i = e;
    }
    if (!out)
        return o.k;
    return o.k <= skip ? 0 : o.k - skip < cap ? o.k - skip : cap;
}

size_t pw_json_render(const char *s, size_t len, uint8_t eol, unsigned opts, uint8_t *out, size_t cap)
{
    size_t k = pw_json_render_part(s, len, eol, opts, 0, NULL, 0);
    if (out)
        pw_json_render_part(s, len, eol, opts, 0, out, cap);
    return k;
}
