// cvpadtab.c -- see cvpadtab.h.
//
// A pad's start runs as sw2pro.c's does (the table's Switch 2 Pro entry does
// exactly what sw2pro.c does: padtest/test/padtab_test.c checks it): one op
// at a time from the pads' task, a reply matched by its bytes, the start
// begun again from its first op when a reply doesn't come in the entry's
// limit, given up on after the entry's number of starts; started, a pad that
// sends no report for the quiet limit is started again.
#include "cvpadtab.h"

#include <stdio.h>
#include <string.h>

static const uint8_t *table;
static bool chosen;
static void (*log_fn)(const char *line);

void cvpt_set_log(void (*fn)(const char *line)) { log_fn = fn; }

static void say(const cvpt_t *p, const char *what, int n) {
    if (!log_fn) return;
    char line[48];
    if (n >= 0) snprintf(line, sizeof line, "%.16s %s %d", cvpt_name(p->e), what, n);
    else snprintf(line, sizeof line, "%.16s %s", cvpt_name(p->e), what);
    log_fn(line);
}

// CRC-32 (IEEE), bit by bit: the table once, when it's chosen
static uint32_t __attribute__((noinline)) crc32(const uint8_t *b, uint32_t n) {
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *b++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

uint32_t cvpt_check(const uint8_t *t) {
    if (!t || t[0] != 'P' || t[1] != 'A' || t[2] != 'D' || t[3] != 'T' || t[4] != CVPT_FORMAT || t[5] < CVPT_HDR)
        return 0;
    const uint32_t len = cvpt_u32(t + 8);
    if (len < t[5] || len > CVPT_MAX_LEN) return 0;
    return crc32(t + 16, len - 16) == cvpt_u32(t + 12) ? len : 0;
}

void cvpt_use(const uint8_t *t) {
    table = cvpt_check(t) ? t : NULL;
    chosen = true;
}

void cvpt_forget(void) {
    table = NULL;
    chosen = false;
}

const uint8_t *cvpt_table(void) { return table; }
bool cvpt_chosen(void) { return chosen; }

// ---- an entry, checked before it's used ---------------------------------------------------
static const uint8_t *in_of(const uint8_t *e) { return e + CVPT_E_NAME + e[CVPT_E_NAME_LEN]; }
static const uint8_t *start_of(const uint8_t *e) { return in_of(e) + e[CVPT_E_IN_LEN]; }
static uint16_t start_len(const uint8_t *e) { return cvpt_u16(e + CVPT_E_START_LEN); }

// one op (a its n bytes) of the start (start) or of the input part; prev the op before
static bool op_ok(const uint8_t *e, bool start, uint8_t op, const uint8_t *a, uint8_t n, uint8_t prev) {
    if (start) {
        switch (op) {
        case CVPT_OP_SEND: {
            if (n < 3 || a[0] > CVPT_EP_CTRL) return false;
            const int light = a[1] == 0xFF ? -1 : a[1], len = n - 2 - (light < 0 ? 0 : 8);
            if (len < 1 || len > CVPT_SEND_MAX || light >= len) return false;
            if (a[0] == CVPT_EP_VOUT) return len <= CVPT_VOUT_MAX && cvpt_cmd_itf(e) != 0xFF;
            return a[0] != CVPT_EP_CTRL || len >= 8;
        }
        case CVPT_OP_WAIT:
            return n >= 2 && !(n & 1) && a[0] <= CVPT_SRC_CTRL && (a[0] != CVPT_SRC_VIN || cvpt_cmd_itf(e) != 0xFF);
        case CVPT_OP_DELAY: return n == 2;
        case CVPT_OP_CAL:   // after its WAIT (or another CAL of it)
            return n >= 12 && !(n & 1) && a[0] <= 1 && a[1] == CVPT_LAYOUT_NSW12 &&
                   (prev == CVPT_OP_WAIT || prev == CVPT_OP_CAL);
        }
    } else {
        switch (op) {
        case CVPT_OP_REPORT: return n == 2 && prev == 0;    // (first)
        case CVPT_OP_BUTTONS:
            if (n != 9) return false;
            for (int b = 1; b < 9; b++) {
                const uint8_t c = a[b] & ~CVPT_B_LOW;
                if (a[b] != CVPT_B_NONE && c >= GP_BUTTONS && (c < CVPT_B_EXTRA || c > CVPT_B_EXTRA + 7)) return false;
            }
            return true;
        case CVPT_OP_HAT: return n == 3 && a[1] < 8;
        case CVPT_OP_STICK: return n == 8 && (a[2] >> 4) < 8;
        }
    }
    return op & CVPT_OP_OPTIONAL;   // one it doesn't know: passed over if it may be, else the entry is skipped
}

static bool part_ok(const uint8_t *e, bool start, const uint8_t *p, uint32_t len) {
    uint8_t prev = 0;
    for (const uint8_t *end = p + len; p < end; p += 2 + p[1]) {
        if (end - p < 2 || p[1] > end - p - 2 || !op_ok(e, start, p[0], p + 2, p[1], prev)) return false;
        prev = p[0];
    }
    return true;
}

static bool entry_ok(const uint8_t *e) {
    const uint32_t len = cvpt_u16(e), nl = e[CVPT_E_NAME_LEN], il = e[CVPT_E_IN_LEN];
    return e[CVPT_E_NEED] <= CVPT_VERSION && nl >= 1 && nl <= CVPT_NAME_MAX && il <= CVPT_IN_MAX &&
           CVPT_E_NAME + nl + il + start_len(e) <= len && !e[CVPT_E_NAME + nl - 1] &&
           part_ok(e, false, in_of(e), il) && part_ok(e, true, start_of(e), start_len(e));
}

const uint8_t *cvpt_find(uint16_t vid, uint16_t pid, uint16_t bcd, uint8_t itf, bool cmd) {
    const uint8_t *t = table;
    if (!t) return NULL;
    const uint8_t *e = t + t[5], *end = t + cvpt_u32(t + 8);
    for (unsigned k = cvpt_u16(t + 6); k--; e += cvpt_u16(e)) {
        if (end - e < CVPT_E_NAME || cvpt_u16(e) < CVPT_E_NAME || cvpt_u16(e) > end - e) break;
        if (cvpt_u16(e + CVPT_E_VID) != vid || cvpt_u16(e + CVPT_E_PID) != pid || bcd < cvpt_u16(e + CVPT_E_BCD_LO) ||
            bcd > cvpt_u16(e + CVPT_E_BCD_HI))
            continue;
        if (cmd ? e[CVPT_E_CMD_ITF] != itf : e[CVPT_E_IN_ITF] != 0xFF && e[CVPT_E_IN_ITF] != itf) continue;
        if (entry_ok(e)) return e;
    }
    return NULL;
}

// ---- a pad ---------------------------------------------------------------------------------
static const uint8_t *cur(const cvpt_t *p) { return start_of(p->e) + p->pc; }

static void ready(cvpt_t *p, uint32_t now_us) {
    p->state = CVPT_RUN;
    p->run_us = p->ready_us = now_us;
    say(p, "READY", -1);
}

void cvpt_init(cvpt_t *p, const uint8_t *e, uint8_t player, uint32_t now_us) {
    memset(p, 0, sizeof *p);
    p->e = e;
    p->player = player;
    p->starts = 1;
    p->lost = 0xFF;
    p->in_len = e[CVPT_E_IN_LEN];
    memcpy(p->in, in_of(e), p->in_len);
    for (const uint8_t *op = p->in; op < p->in + p->in_len; op += 2 + op[1])
        if (op[0] == CVPT_OP_STICK) {
            cvpt_axis_t *x = &p->axis[op[2] & 3];
            x->centre = op[2] & CVPT_S_SIGNED ? (int16_t)cvpt_u16(op + 5) : cvpt_u16(op + 5);
            x->below = x->above = cvpt_u16(op + 7);
        }
    const uint8_t *s = start_of(e);
    for (const uint8_t *op = s; op < s + start_len(e); op += 2 + op[1])
        if (op[0] == CVPT_OP_CAL && op[5] & CVPT_CAL_REQUIRED) p->cal_want |= (uint8_t)(1u << (op[2] & 1));
    p->init_us = p->step_us = p->run_us = now_us;
    if (!start_len(e)) ready(p, now_us);
}

// a start again from the first op, or the pad given up on
static void again(cvpt_t *p, uint32_t now_us) {
    p->ready_us = 0;
    const uint8_t most = p->e[CVPT_E_STARTS] ? p->e[CVPT_E_STARTS] : 255;
    if (p->starts >= most) {
        p->state = CVPT_GAVE_UP;
        say(p, "GAVE UP", -1);
        return;
    }
    p->starts++;
    p->restarts++;
    p->state = CVPT_STARTING;
    p->pc = 0;
    p->step = 0;
    p->init_us = p->step_us = now_us;
    if (!start_len(p->e)) ready(p, now_us);
}

static void failed(cvpt_t *p, uint32_t now_us, const char *what) {
    p->timeouts++;
    p->lost = p->step;
    say(p, what, p->step);
    again(p, now_us);
}

// the op after this one (a SEND's: the step is done unless a WAIT follows)
static void next(cvpt_t *p, uint32_t now_us) {
    const bool send = cur(p)[0] == CVPT_OP_SEND;
    p->pc += 2 + cur(p)[1];
    p->step_us = now_us;
    if (p->pc >= start_len(p->e)) {
        if (send) p->step++;
        ready(p, now_us);
    } else if (send && cur(p)[0] != CVPT_OP_WAIT) {
        p->step++;
    }
}

void cvpt_task(cvpt_t *p, uint32_t now_us, cvpt_send_fn send, void *ctx) {
    // (times compared signed: a clock read before a report was stamped is no time passed)
    if (p->state == CVPT_GAVE_UP) return;
    if (p->state == CVPT_RUN) {
        const uint32_t quiet = cvpt_u16(p->e + CVPT_E_QUIET_MS) * 1000u;
        if (quiet && (int32_t)(now_us - p->run_us) > (int32_t)quiet) {
            say(p, "NO REPORTS", -1);
            again(p, now_us);
        }
        return;
    }
    const uint8_t *op = cur(p), *a = op + 2;
    const int32_t waited = (int32_t)(now_us - p->step_us), limit = (int32_t)(cvpt_u16(p->e + CVPT_E_REPLY_MS) * 1000u);
    switch (op[0]) {
    case CVPT_OP_SEND: {
        uint8_t b[CVPT_SEND_MAX];
        const bool light = a[1] != 0xFF;
        const uint8_t n = (uint8_t)(op[1] - 2 - (light ? 8 : 0));
        memcpy(b, a + 2 + (light ? 8 : 0), n);
        if (light) b[a[1]] = p->player ? a[2 + (p->player <= 8 ? p->player - 1 : 0)] : 0;   // (past 8: 1's, as swpro_lights)
        if (send(ctx, a[0], b, n)) {
            p->sent++;
            next(p, now_us);
        } else if (waited >= limit) {
            failed(p, now_us, "CAN'T SEND");
        }
        return;
    }
    case CVPT_OP_WAIT:
        if (waited >= limit) failed(p, now_us, "NO REPLY");
        return;
    case CVPT_OP_DELAY:
        if (waited >= (int32_t)(cvpt_u16(a) * 1000u)) next(p, now_us);
        return;
    default:                        // an op this reader passes over
        next(p, now_us);
    }
}

int cvpt_waits(const cvpt_t *p) { return p->state == CVPT_STARTING && cur(p)[0] == CVPT_OP_WAIT ? cur(p)[2] : -1; }

// r has each (offset, byte) pair of the n bytes at a
static bool has(const uint8_t *a, int n, const uint8_t *r, uint16_t len) {
    for (; n >= 2; n -= 2, a += 2)
        if (a[0] >= len || r[a[0]] != a[1]) return false;
    return true;
}

// a CAL: the stick's centre and spans from the reply, if it has them
static void cal(cvpt_t *p, const uint8_t *op, const uint8_t *r, uint16_t len) {
    const uint8_t *a = op + 2, stick = a[0] & 1, at = a[2], bit = (uint8_t)(1u << stick);
    int v[6];
    bool ok = len >= at + 9 && has(a + 12, op[1] - 12, r, len);
    if (ok) {
        const uint8_t *d = r + at;
        for (int i = 0; i < 3; i++) {
            v[2 * i] = d[3 * i] | (d[3 * i + 1] & 0x0F) << 8;
            v[2 * i + 1] = d[3 * i + 1] >> 4 | d[3 * i + 2] << 4;
        }
        for (int i = 0; i < 2 && ok; i++)     // unprogrammed (FF ..) or nonsense: not taken
            ok = v[i] >= cvpt_u16(a + 4) && v[i] <= cvpt_u16(a + 6) && v[2 + i] >= cvpt_u16(a + 8) &&
                 v[2 + i] <= cvpt_u16(a + 10) && v[4 + i] >= cvpt_u16(a + 8) && v[4 + i] <= cvpt_u16(a + 10);
    }
    if (ok) {
        for (int i = 0; i < 2; i++) {
            cvpt_axis_t *x = &p->axis[2 * stick + i];
            x->centre = v[i];
            x->above = (uint16_t)v[2 + i];
            x->below = (uint16_t)v[4 + i];
        }
        p->calibrated |= bit;
    } else if (a[3] & CVPT_CAL_REQUIRED) {
        p->calibrated &= (uint8_t)~bit;
        say(p, stick ? "NO RIGHT CALIBRATION" : "NO LEFT CALIBRATION", -1);
    }
}

void cvpt_reply(cvpt_t *p, uint8_t src, const uint8_t *r, uint16_t len, uint32_t now_us) {
    const uint8_t *op = cur(p);
    if (p->state != CVPT_STARTING || op[0] != CVPT_OP_WAIT || op[2] != src || len < op[3] ||
        !has(op + 4, op[1] - 2, r, len)) {
        if (len) p->stray++;        // another op's (one that came late), or nothing waited for
        return;
    }
    p->replies++;
    p->pc += 2 + op[1];
    for (const uint16_t end = start_len(p->e); p->pc < end && cur(p)[0] == CVPT_OP_CAL; p->pc += 2 + cur(p)[1])
        cal(p, cur(p), r, len);
    p->step++;
    p->step_us = now_us;
    if (p->pc >= start_len(p->e)) ready(p, now_us);
}

bool cvpt_report(cvpt_t *p, const uint8_t *r, uint16_t len, uint32_t now_us) {
    static const uint8_t hat[8] = {GP_UP, GP_UP | GP_RIGHT, GP_RIGHT, GP_DOWN | GP_RIGHT,
                                   GP_DOWN, GP_DOWN | GP_LEFT, GP_LEFT, GP_UP | GP_LEFT};
    const uint8_t *op = p->in, *end = p->in + p->in_len;
    if (!len) return false;
    if (op < end && op[0] == CVPT_OP_REPORT) {
        if ((op[2] != 0xFF && r[0] != op[2]) || len < op[3]) return false;
        op += 4;
    }
    gamepad_t *g = &p->pad;
    uint32_t k = 0;
    uint8_t x = 0;
    for (; op < end; op += 2 + op[1]) {
        const uint8_t *a = op + 2;
        switch (op[0]) {
        case CVPT_OP_BUTTONS:
            if (a[0] >= len) break;
            for (int b = 0; b < 8; b++) {
                const uint8_t c = a[1 + b];
                if (c == CVPT_B_NONE || (r[a[0]] >> b & 1) == (c >> 7)) continue;
                if ((c & 0x7F) < CVPT_B_EXTRA) k |= 1u << (c & 0x7F);
                else x |= (uint8_t)(1u << ((c & 0x7F) - CVPT_B_EXTRA));
            }
            break;
        case CVPT_OP_HAT:
            if (a[0] < len) {
                const unsigned v = ((r[a[0]] >> a[1] & 15) - a[2]) & 15;
                if (v < 8) k |= hat[v];
            }
            break;
        case CVPT_OP_STICK: {
            const int ax = a[0] & 3, shift = a[2] >> 4, bits = (a[2] & 15) + 1, nb = (shift + bits + 7) / 8;
            if (a[1] + nb > len) break;
            uint32_t w = 0;
            for (int i = 0; i < nb; i++) w |= (uint32_t)r[a[1] + i] << (8 * (a[0] & CVPT_S_BE ? nb - 1 - i : i));
            int32_t v = (int32_t)(w >> shift & ((1u << bits) - 1));
            g->raw[ax] = (uint16_t)v;
            if (a[0] & CVPT_S_SIGNED && v >> (bits - 1)) v -= 1 << bits;
            const cvpt_axis_t *c = &p->axis[ax];
            const int32_t d = v - c->centre;
            int32_t span = d >= 0 ? c->above : c->below;
            if (span < 64) span = 64;
            int32_t o = d * GP_STICK_MAX / span;
            if (a[0] & CVPT_S_INVERT) o = -o;
            if (o > GP_STICK_MAX) o = GP_STICK_MAX;
            if (o < -GP_STICK_MAX - 1) o = -GP_STICK_MAX - 1;
            if (o < a[7] * 8 && o > -a[7] * 8) o = 0;
            *(ax == 0 ? &g->lx : ax == 1 ? &g->ly : ax == 2 ? &g->rx : &g->ry) = (int16_t)o;
            break;
        }
        }
    }
    g->buttons = k;
    p->extra = x;
    p->reports++;
    if (p->state == CVPT_RUN) {
        p->run_us = now_us;
        p->starts = 0;              // it works: a later start has its tries again
    }
    return true;
}
