// reg.c -- see reg.h.
// SPDX-License-Identifier: MIT
#include "reg.h"

#include <stdio.h>
#include <stdlib.h>   // qsort
#include <string.h>
#include <strings.h>

#include "card.h"

// The plugins site's card_folders (registry.config.json), for a registry
// that doesn't carry its own: arcade games in /PLUGINS/ARCADE, consoles and
// computers in /PLUGINS/SYSTEMS, the rest in /PLUGINS (the first of a
// plugin's tags that has a folder)
static const char *const builtin_folders[][2] = {
    {"arcade", "/PLUGINS/ARCADE"}, {"consoles", "/PLUGINS/SYSTEMS"}, {"computers", "/PLUGINS/SYSTEMS"}};
char reg_folders[REG_FOLDERS][REG_FOLDER_LEN];
int reg_nfolders;
#define TAGS_MAX 32
#define TAG_LEN 16
static char tag_names[TAGS_MAX][TAG_LEN];       // the tags seen, for reg_plugin_t.tags
static int ntags;
#define SITE_FOLDERS 12
static struct {
    char tag[TAG_LEN], folder[REG_FOLDER_LEN];
} site_folders[SITE_FOLDERS];                   // registry.json's card_folders
static int nsite;
static bool site_has;                           // it has card_folders (an empty one too)

reg_plugin_t reg_plugins[REG_MAX];
int reg_n;
bool reg_more;
static char pool[POOL_SIZE];
static uint32_t pool_used;
static json_t js;
static int format;
static bool in_item;
static reg_plugin_t cur;

firmware_t reg_fw;
item_t items[ITEMS_MAX];
int nitems;
int fw_state;

const char *reg_str(uint16_t at) { return at < pool_used ? pool + at : ""; }

// a whole number: digits only, under 2^31; else -1
static long number(const char *s) {
    long v = 0;
    if (!*s) return -1;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || v > 214748364) return -1;
        v = v * 10 + (*s - '0');
    }
    return v;
}

static uint16_t pool_add(const char *s, int n) {
    if (!n || pool_used + (uint32_t)n + 1 > POOL_SIZE) return 0;
    const uint16_t at = (uint16_t)pool_used;
    memcpy(pool + pool_used, s, (size_t)n);
    pool[pool_used + (uint32_t)n] = 0;
    pool_used += (uint32_t)n + 1;
    return at;
}

static bool hex32(const char *s, int n, uint8_t out[32]) {
    if (n != 64) return false;
    for (int i = 0; i < 32; i++) {
        int v = 0;
        for (int k = 0; k < 2; k++) {
            const char c = s[2 * i + k];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}

static void copy(char *to, size_t max, const char *s, int n, bool cut, bool *bad) {
    if (cut || (size_t)n >= max) {
        *bad = true;
        return;
    }
    memcpy(to, s, (size_t)n);
    to[n] = 0;
}

// card.js whatsNew(): the first line of the notes that says something, as
// plain text, up to WHATS_NEW characters (the screen's two rows, after "New: ")
#define WHATS_NEW 72
static uint16_t whats_new(const char *notes) {
    char line[120];
    for (const char *p = notes; *p;) {
        const char *end = strchr(p, '\n');
        if (!end) end = p + strlen(p);
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r')) p++;
        const char *e = end;
        while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
        const int n = (int)(e - p);
        if (n && *p != '#' && e[-1] != ':' && !(n >= 7 && !strncasecmp(p, "source:", 7))) {
            // its list mark off, and ** ` [text](url) as plain text
            const char *q = p;
            const char *d = q;
            if (*d == '-' || *d == '*' || *d == '+') d++;
            else {
                while (d < e && *d >= '0' && *d <= '9') d++;
                d = d > q && d < e && *d == '.' ? d + 1 : q;
            }
            if (d > q && d < e && (*d == ' ' || *d == '\t')) {
                while (d < e && (*d == ' ' || *d == '\t')) d++;
                q = d;
            }
            int k = 0;
            while (q < e && k < WHATS_NEW) {
                if (q + 1 < e && q[0] == '*' && q[1] == '*') { q += 2; continue; }
                if (*q == '`') { q++; continue; }
                if (*q == '[') {
                    const char *close = memchr(q, ']', (size_t)(e - q));
                    if (close && close + 1 < e && close[1] == '(') {
                        const char *paren = memchr(close, ')', (size_t)(e - close));
                        if (paren) {
                            for (const char *t = q + 1; t < close && k < (int)sizeof line - 1; t++) line[k++] = *t;
                            q = paren + 1;
                            continue;
                        }
                    }
                }
                line[k++] = *q++;
            }
            if (q < e) {                // cut at a word, as two rows of the screen take it
                while (k > 20 && line[k - 1] != ' ') k--;
                while (k > 0 && line[k - 1] == ' ') k--;
                memcpy(line + k, "...", 3);
                k += 3;
            }
            return pool_add(line, k);
        }
        p = *end ? end + 1 : end;
    }
    return 0;
}

static bool https(const char *s) { return !strncmp(s, "https://", 8) && strlen(s) > 8 && !strchr(s, ' '); }

static bool file_ok(const char *s) {
    const size_t n = strlen(s);
    if (n < 5 || n > 12 || strchr(s, '/') || strchr(s, '\\')) return false;
    char up[16];
    for (size_t i = 0; i <= n; i++) up[i] = (char)(s[i] >= 'a' && s[i] <= 'z' ? s[i] - 32 : s[i]);
    return !strcmp(up + n - 4, ".CVP");
}

// a folder for new plugins: /PLUGINS or under it, letters, digits, space, _ and -
static bool folder_ok(const char *s, int n, bool cut) {
    if (cut || n < 8 || n >= REG_FOLDER_LEN || strncmp(s, "/PLUGINS", 8) || (n > 8 && s[8] != '/') || s[n - 1] == '/') return false;
    for (int i = 1; i < n; i++) {
        const char c = s[i];
        if (c == '/' && s[i - 1] == '/') return false;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '/' || c == ' ' || c == '_' || c == '-'))
            return false;
    }
    return true;
}

static int tag_of(const char *s, int n, bool cut) {
    if (cut || n <= 0 || n >= TAG_LEN) return -1;
    for (int i = 0; i < ntags; i++)
        if ((int)strlen(tag_names[i]) == n && !memcmp(tag_names[i], s, (size_t)n)) return i;
    if (ntags == TAGS_MAX) return -1;
    memcpy(tag_names[ntags], s, (size_t)n);
    tag_names[ntags][n] = 0;
    return ntags++;
}

static void reg_value(void *ctx, int kind, const char *path, const char *s, int n, bool cut) {
    (void)ctx;
    static bool bad;
    if (!strcmp(path, "format") && kind == JSON_NUMBER) { format = (int)number(s); return; }
    if (!strcmp(path, "card_folders") && kind == JSON_OBJECT) { site_has = true; return; }
    if (!strncmp(path, "card_folders.", 13) && kind == JSON_STRING) {
        const char *tag = path + 13;
        if (nsite < SITE_FOLDERS && strlen(tag) < TAG_LEN && !strchr(tag, '.') && folder_ok(s, n, cut)) {
            snprintf(site_folders[nsite].tag, TAG_LEN, "%s", tag);
            snprintf(site_folders[nsite].folder, REG_FOLDER_LEN, "%.*s", n, s);
            nsite++;
        }
        return;
    }
    if (!strcmp(path, "plugins[]")) {
        if (kind == JSON_OBJECT) {
            memset(&cur, 0, sizeof cur);
            in_item = true;
            bad = false;
        } else if (kind == JSON_OBJECT_END && in_item) {
            in_item = false;
            cur.ok = !bad && cur.id[0] && cur.name[0] && cur.version[0] && file_ok(cur.file) && cur.url && cur.size;
            if (reg_n < REG_MAX) reg_plugins[reg_n++] = cur;
            else reg_more = true;
        }
        return;
    }
    if (!in_item || strncmp(path, "plugins[].", 10)) return;
    const char *f = path + 10;
    if (kind == JSON_STRING) {
        if (!strcmp(f, "id")) copy(cur.id, sizeof cur.id, s, n, cut, &bad);
        else if (!strcmp(f, "name")) copy(cur.name, sizeof cur.name, s, n, cut, &bad);
        else if (!strcmp(f, "version")) copy(cur.version, sizeof cur.version, s, n, cut, &bad);
        else if (!strcmp(f, "download.name")) copy(cur.file, sizeof cur.file, s, n, cut, &bad);
        else if (!strcmp(f, "download.url")) {
            if (cut || !https(s) || n > 900 || !(cur.url = pool_add(s, n))) bad = true;
        } else if (!strcmp(f, "download.from")) {
            if (!cut && https(s) && n <= 900) cur.from = pool_add(s, n);
        } else if (!strcmp(f, "download.sha256")) {
            if (!hex32(s, n, cur.sha256)) bad = true;
        } else if (!strcmp(f, "image.sha256")) {
            cur.has_image = hex32(s, n, cur.image_sha256);
        } else if (!strcmp(f, "notes")) {
            cur.news = whats_new(s);
        } else if (!strcmp(f, "tags[]") && cur.ntags < sizeof cur.tags) {
            const int t = tag_of(s, n, cut);
            if (t >= 0) cur.tags[cur.ntags++] = (uint8_t)t;
        }
    } else if (kind == JSON_NUMBER && !strcmp(f, "download.size")) {
        const long v = number(s);
        if (v <= 0 || v > 64L * 1024 * 1024) bad = true;
        cur.size = (uint32_t)v;
    }
}

void reg_start(void) {
    reg_n = 0;
    reg_more = false;
    pool_used = 1;                      // (0: none)
    pool[0] = 0;
    format = 0;
    in_item = false;
    ntags = nsite = 0;
    site_has = false;
    snprintf(reg_folders[0], REG_FOLDER_LEN, "/PLUGINS");
    reg_nfolders = 1;
    json_start(&js, reg_value, NULL);
}

bool reg_feed(const uint8_t *data, uint32_t n) { return json_feed(&js, data, n); }

static const char *folder_for(const char *tag) {
    if (site_has) {
        for (int i = 0; i < nsite; i++)
            if (!strcmp(site_folders[i].tag, tag)) return site_folders[i].folder;
        return NULL;
    }
    for (size_t i = 0; i < sizeof builtin_folders / sizeof builtin_folders[0]; i++)
        if (!strcmp(builtin_folders[i][0], tag)) return builtin_folders[i][1];
    return NULL;
}

static uint8_t folder_index(const char *path) {
    for (int i = 0; i < reg_nfolders; i++)
        if (!strcasecmp(reg_folders[i], path)) return (uint8_t)i;
    if (reg_nfolders == REG_FOLDERS) return 0;
    snprintf(reg_folders[reg_nfolders], REG_FOLDER_LEN, "%s", path);
    return (uint8_t)reg_nfolders++;
}

bool reg_end(void) {
    const bool ok = json_end(&js) && format == 1 && reg_n > 0;
    // each plugin's folder, now that card_folders is in wherever it came
    for (int i = 0; i < reg_n; i++) {
        reg_plugins[i].folder = 0;
        for (int k = 0; k < reg_plugins[i].ntags; k++) {
            const char *f = folder_for(tag_names[reg_plugins[i].tags[k]]);
            if (f) {
                reg_plugins[i].folder = folder_index(f);
                break;
            }
        }
    }
    return ok;
}

// ---- firmware.json ---------------------------------------------------------------------
static void fw_value(void *ctx, int kind, const char *path, const char *s, int n, bool cut) {
    (void)ctx;
    static bool bad;
    if (kind == JSON_OBJECT && !path[0]) bad = false;
    if (kind == JSON_NUMBER && !strcmp(path, "format")) format = (int)number(s);
    else if (kind == JSON_STRING && !strcmp(path, "version")) copy(reg_fw.version, sizeof reg_fw.version, s, n, cut, &bad);
    else if (kind == JSON_NUMBER && !strcmp(path, "size")) {
        const long v = number(s);
        if (v <= 0 || v > 16L * 1024 * 1024) bad = true;
        else reg_fw.size = (uint32_t)v;
    }
    else if (kind == JSON_STRING && !strcmp(path, "sha256")) { if (!hex32(s, n, reg_fw.sha256)) bad = true; }
    else if (kind == JSON_STRING && !strcmp(path, "url")) {
        if (!https(s)) bad = true;
        copy(reg_fw.url, sizeof reg_fw.url, s, n, cut, &bad);
    } else if (kind == JSON_OBJECT_END && !path[0])
        reg_fw.ok = !bad && format == 1 && reg_fw.version[0] && reg_fw.size && reg_fw.url[0];
}

void fw_start(void) {
    memset(&reg_fw, 0, sizeof reg_fw);
    format = 0;
    json_start(&js, fw_value, NULL);
}

bool fw_feed(const uint8_t *data, uint32_t n) { return json_feed(&js, data, n); }

bool fw_end(void) {
    if (!json_end(&js)) reg_fw.ok = false;
    return reg_fw.ok;
}

// ---- the lists ---------------------------------------------------------------------------
static int lower_cmp(const char *a, const char *b) {
    for (;; a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y || !x) return x - y;
    }
}

const char *item_name(const item_t *it) {
    if (it->list == L_FIRMWARE) return "Cart firmware";
    if (it->reg >= 0) return reg_plugins[it->reg].name;
    if (it->list == L_BAD) return card_plugins[it->card].file;
    return card_plugins[it->card].h.name;
}

static void path_of(const item_t *it, char *out, int max) {
    if (it->card >= 0) card_path(&card_plugins[it->card], out, max);
    else if (it->reg >= 0) snprintf(out, (size_t)max, "%s/%s", reg_folders[reg_plugins[it->reg].folder] + 1, reg_plugins[it->reg].file);
    else out[0] = 0;
}

static int by_name(const void *x, const void *y) {
    const item_t *a = x, *b = y;
    if (a->list != b->list) return a->list - b->list;
    const int c = lower_cmp(item_name(a), item_name(b));
    if (c) return c;
    char pa[DIR_LEN + FILE_LEN], pb[DIR_LEN + FILE_LEN];
    path_of(a, pa, sizeof pa);
    path_of(b, pb, sizeof pb);
    return strcmp(pa, pb);
}

static item_t *add(uint8_t list, int card, int reg) {
    if (nitems == ITEMS_MAX) return NULL;
    item_t *it = &items[nitems++];
    memset(it, 0, sizeof *it);
    it->list = list;
    it->card = (int16_t)card;
    it->reg = (int16_t)reg;
    it->card2 = -1;
    return it;
}

static int find_reg(const char *id) {
    for (int k = 0; k < reg_n; k++)
        if (reg_plugins[k].ok && !strcmp(reg_plugins[k].id, id)) return k;
    return -1;
}

void reg_compare(void) {
    nitems = 0;
    fw_state = FW_NONE;
    if (reg_fw.ok) {
        const char *have = card_firmware;
        if (!have[0] && vercmp(reg_fw.version, "1.21") < 0) fw_state = FW_UNKNOWN;
        else if (!have[0]) fw_state = FW_OLDER_THAN_121;
        else fw_state = vercmp(have, reg_fw.version) >= 0 ? FW_NEWEST : FW_OLD;
        item_t *it = add(L_FIRMWARE, -1, -1);
        if (it) it->ticked = fw_state == FW_OLD || fw_state == FW_OLDER_THAN_121;
    }
    static bool seen[CARD_MAX];
    memset(seen, 0, sizeof seen);
    for (int i = 0; i < card_n; i++) {
        const card_plugin_t *p = &card_plugins[i];
        if (p->h.code != CVP_OK) {
            add(L_BAD, i, -1);
            continue;
        }
        if (seen[i]) continue;
        int copies = 1, second = -1;
        for (int k = i + 1; k < card_n; k++)
            if (card_plugins[k].h.code == CVP_OK && !strcmp(card_plugins[k].h.id, p->h.id)) {
                seen[k] = true;
                if (second < 0) second = k;
                copies++;
            }
        const int r = find_reg(p->h.id);
        if (copies > 1) {
            item_t *it = add(L_TWICE, i, r);
            if (it) it->card2 = (int16_t)second;
            continue;
        }
        if (r < 0) {
            add(L_UNKNOWN, i, -1);
            continue;
        }
        const int c = vercmp(p->h.version, reg_plugins[r].version);
        item_t *it = add(c < 0 ? L_UPDATE : c > 0 ? L_NEWER : L_CURRENT, i, r);
        if (!it) continue;
        if (c < 0) it->ticked = true;
        if (c == 0) it->released = !reg_plugins[r].has_image || !memcmp(p->h.sha256, reg_plugins[r].image_sha256, 32);
    }
    // the ones to add, in the folder for their kind
    for (int r = 0; r < reg_n; r++) {
        if (!reg_plugins[r].ok) continue;
        bool there = false;
        for (int i = 0; i < card_n && !there; i++)
            there = card_plugins[i].h.code == CVP_OK && !strcmp(card_plugins[i].h.id, reg_plugins[r].id);
        if (there) continue;
        item_t *it = add(L_FRESH, -1, r);
        if (!it) continue;
        char want[DIR_LEN + 16];
        snprintf(want, sizeof want, "%s/%s", reg_folders[reg_plugins[r].folder] + 1, reg_plugins[r].file);
        for (int i = 0; i < card_n; i++) {
            char have[DIR_LEN + FILE_LEN];
            card_path(&card_plugins[i], have, sizeof have);
            if (!lower_cmp(have, want)) it->clash = true;
        }
    }
    qsort(items, (size_t)nitems, sizeof items[0], by_name);
}
