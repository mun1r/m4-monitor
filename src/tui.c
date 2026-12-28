/* Zero-allocation ANSI TUI renderer and interactive loop in C11.
 * Uses fixed-capacity buffers exclusively: 0 malloc/free calls per frame. */
#include "tui.h"
#include "sampler.h"
#include "term.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Neutral canvas + single calm accent + semantic status tokens (WCAG 2.2 AA).
 * Dark targets #1a1b26/#20252f backgrounds; light targets #ffffff. */
enum {
    INK_BORDER = 0,
    INK_TRACK,
    INK_KEY,
    INK_TEXT,
    INK_MUTED,
    INK_ACCENT,
    INK_ACCENT_SOFT,
    INK_OK,
    INK_WARN,
    INK_CRIT,
    INK_COUNT
};

typedef struct {
    const char *dark;
    const char *dark_bold;
    const char *light;
    const char *light_bold;
} InkEntry;

#define INK_ESC(r, g, b)  "\x1b[38;2;" #r ";" #g ";" #b "m"
#define INK_ESCB(r, g, b) "\x1b[1;38;2;" #r ";" #g ";" #b "m"
#define INK_DEF(dr, dg, db, lr, lg, lb) \
    { INK_ESC(dr, dg, db), INK_ESCB(dr, dg, db), INK_ESC(lr, lg, lb), INK_ESCB(lr, lg, lb) }

static const InkEntry g_palette[INK_COUNT] = {
    [INK_BORDER]      = INK_DEF(110, 121, 163,  107, 116, 137),
    [INK_TRACK]       = INK_DEF(100, 110, 145,  123, 132, 152),
    [INK_KEY]         = INK_DEF(213, 220, 245,   26,  31,  46),
    [INK_TEXT]        = INK_DEF(213, 220, 245,   26,  31,  46),
    [INK_MUTED]       = INK_DEF(154, 165, 206,   75,  85, 104),
    [INK_ACCENT]      = INK_DEF(122, 162, 247,   29,  78, 216),
    [INK_ACCENT_SOFT] = INK_DEF(125, 207, 255,    3, 105, 161),
    [INK_OK]          = INK_DEF(158, 206, 106,   21, 128,  61),
    [INK_WARN]        = INK_DEF(224, 175, 104,  180,  83,   9),
    [INK_CRIT]        = INK_DEF(247, 118, 142,  190,  18,  60),
};

static const char *ink_escape(uint32_t id, bool bold, bool light) {
    if (id >= INK_COUNT) return NULL;
    const InkEntry *e = &g_palette[id];
    if (light) return bold ? e->light_bold : e->light;
    return bold ? e->dark_bold : e->dark;
}

static int64_t utf8_cols_n(const char *s, size_t len) {
    int64_t n = 0;
    for (size_t i = 0; i < len; i++) {
        if (((unsigned char)s[i] & 0xC0U) != 0x80U) n++;
    }
    return n;
}

static int64_t utf8_cols(const char *s) {
    int64_t n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if ((*p & 0xC0U) != 0x80U) n++;
    }
    return n;
}

static size_t utf8_take_cols_len(const char *s, size_t len, int64_t max_cols) {
    if (max_cols <= 0) return 0;
    int64_t cols = 0;
    size_t i = 0;
    while (i < len) {
        if (((unsigned char)s[i] & 0xC0U) != 0x80U) {
            if (cols >= max_cols) break;
            cols++;
        }
        i++;
    }
    return i;
}

static int64_t permille_of(int64_t part, int64_t total) {
    if (part < 0 || total <= 0) return -1;
    /* int64 fast path; __int128 only for huge byte counts (software
     * division on arm64). Identical result either way. */
    int64_t p = part <= INT64_MAX / 1000
                    ? part * 1000 / total
                    : (int64_t)((__int128)part * 1000 / total);
    return p > 1000 ? 1000 : p;
}

static uint32_t storage_ink(int64_t permille) {
    if (permille >= 900) return INK_CRIT;
    if (permille >= 750) return INK_WARN;
    return INK_ACCENT;
}

static uint32_t memory_ink(int64_t level) {
    return level == 4 ? INK_CRIT : level == 2 ? INK_WARN : INK_ACCENT;
}

static uint32_t thermal_ink(int64_t state) {
    return state >= 2 ? INK_CRIT : state == 1 ? INK_WARN : INK_TEXT;
}

static const char *pad_left(const char *text, int64_t width, char *buf, size_t cap) {
    int64_t n = utf8_cols(text);
    StrBuf sb;
    sb_init(&sb, buf, cap);
    if (n < width) sb_repeat_c(&sb, ' ', (size_t)(width - n));
    sb_puts(&sb, text);
    return buf;
}

static const char *pad_right(const char *text, int64_t width, char *buf, size_t cap) {
    int64_t n = utf8_cols(text);
    StrBuf sb;
    sb_init(&sb, buf, cap);
    sb_puts(&sb, text);
    if (n < width) sb_repeat_c(&sb, ' ', (size_t)(width - n));
    return buf;
}

static const char *eighth_block(int64_t rem) {
    switch (rem) {
        case 1: return "▏";
        case 2: return "▎";
        case 3: return "▍";
        case 4: return "▌";
        case 5: return "▋";
        case 6: return "▊";
        case 7: return "▉";
        default: return "";
    }
}

const char *bar_filled(int64_t permille, int64_t width, bool ascii, char *buf, size_t cap) {
    int64_t w = width < 1 ? 1 : width;
    StrBuf sb;
    sb_init(&sb, buf, cap);
    if (permille <= 0) return buf;
    if (ascii) {
        int64_t filled = permille > 1000 ? w : (permille * w + 500) / 1000;
        sb_repeat_c(&sb, '#', (size_t)filled);
        return buf;
    }
    int64_t total_units = w * 8;
    int64_t raw = permille >= 1000 ? total_units : (permille * total_units + 500) / 1000;
    int64_t units = raw == 0 ? 1 : raw;
    int64_t full = units / 8;
    int64_t rem = units % 8;
    sb_repeat_s(&sb, "█", (size_t)full);
    if (rem > 0) sb_puts(&sb, eighth_block(rem));
    return buf;
}

const char *bar_empty(int64_t permille, int64_t width, bool ascii, char *buf, size_t cap) {
    int64_t w = width < 1 ? 1 : width;
    int64_t used = 0;
    if (permille > 0) {
        if (ascii) {
            used = permille > 1000 ? w : (permille * w + 500) / 1000;
        } else {
            int64_t total_units = w * 8;
            int64_t raw = permille >= 1000 ? total_units : (permille * total_units + 500) / 1000;
            int64_t units = raw == 0 ? 1 : raw;
            int64_t full = units / 8;
            used = (units % 8 > 0) ? full + 1 : full;
        }
    }
    int64_t rem = w > used ? w - used : 0;
    StrBuf sb;
    sb_init(&sb, buf, cap);
    sb_repeat_s(&sb, ascii ? "-" : "─", (size_t)rem);
    return buf;
}

const char *bar_track(int64_t permille, int64_t width, bool ascii, char *buf, size_t cap) {
    if (permille >= 0) return bar_empty(permille, width, ascii, buf, cap);
    int64_t w = width < 1 ? 1 : width;
    StrBuf sb;
    sb_init(&sb, buf, cap);
    sb_repeat_s(&sb, ascii ? "?" : "┄", (size_t)w);
    return buf;
}

const char *spark_block(const char *history, size_t hist_len, int64_t width, bool ascii, char *buf, size_t cap) {
    int64_t w = width < 1 ? 1 : width;
    int64_t n = (int64_t)hist_len;
    int64_t start = n > w ? n - w : 0;
    StrBuf sb;
    sb_init(&sb, buf, cap);
    for (int64_t i = start; i < n; i++) {
        char c = history[i];
        if (ascii) { sb_putc(&sb, c); continue; }
        switch (c) {
            case '.': sb_putn(&sb, "▁", 3); break;
            case ':': sb_putn(&sb, "▂", 3); break;
            case '-': sb_putn(&sb, "▃", 3); break;
            case '=': sb_putn(&sb, "▄", 3); break;
            case '+': sb_putn(&sb, "▅", 3); break;
            case '*': sb_putn(&sb, "▆", 3); break;
            case '#': sb_putn(&sb, "▇", 3); break;
            case '@': sb_putn(&sb, "█", 3); break;
            default:  sb_putc(&sb, ' '); break;
        }
    }
    return buf;
}

/* ---- Styled line builder with exact column width tracking & optional clamping ---- */
#define LINE_BUF_CAP 1024
#define PANEL_MAX_ROWS 16
#define COL_MAX_ROWS 64

typedef struct {
    char raw[LINE_BUF_CAP];
    size_t len;
    int64_t cols;
    int64_t max_cols;
    /* Active SGR style for coalescing: 0 plain, 1 color, 2 bold, 3 dim.
     * Frame assembly resets at every row end, so a line may end styled. */
    int style_kind;
    uint32_t style_hex;
    bool style_bold;
} Line;

static void line_init(Line *l, int64_t max_cols) {
    l->raw[0] = '\0';
    l->len = 0;
    l->cols = 0;
    l->max_cols = max_cols;
    l->style_kind = 0;
    l->style_hex = 0;
    l->style_bold = false;
}

static void line_append_spaces(Line *l, int64_t count) {
    if (count <= 0) return;
    StrBuf sb = { l->raw, l->len, LINE_BUF_CAP };
    sb_repeat_c(&sb, ' ', (size_t)count);
    l->len = sb.len;
    l->cols += count;
}

static bool line_can_fit(const Line *l, int64_t cols) {
    return l->max_cols <= 0 || l->cols + cols <= l->max_cols;
}

static void line_span(Line *l, bool color, bool light, uint32_t hex, bool bold, bool dim, const char *text) {
    if (!text || text[0] == '\0') return;
    size_t slen = strlen(text);
    int64_t span_cols = utf8_cols_n(text, slen);
    if (l->max_cols > 0) {
        int64_t rem = l->max_cols - l->cols;
        if (rem <= 0) return;
        if (span_cols > rem) {
            /* Never cut a number in half: drop a digit-bearing span whole when narrow. */
            bool has_digit = false;
            for (size_t i = 0; i < slen; i++) {
                if (text[i] >= '0' && text[i] <= '9') { has_digit = true; break; }
            }
            if (has_digit && l->cols > 0) return;
            slen = utf8_take_cols_len(text, slen, rem);
            span_cols = utf8_cols_n(text, slen);
        }
        if (slen == 0) return;
    }
    StrBuf sb = { l->raw, l->len, LINE_BUF_CAP };
    /* Style coalescing: emit SGR only on change. A reset is needed only
     * when bold/dim/color must turn off, since setting a new fg color
     * overrides the old one but does not clear bold or dim. */
    if (color) {
        if (l->style_kind != 1 || l->style_hex != hex ||
            l->style_bold != bold) {
            if (l->style_kind == 3 || (l->style_bold && !bold))
                sb_puts(&sb, "\x1b[0m");
            const char *esc = ink_escape(hex, bold, light);
            if (esc) sb_puts(&sb, esc);
            l->style_kind = 1;
            l->style_hex = hex;
            l->style_bold = bold;
        }
    } else if (bold) {
        if (l->style_kind != 2) {
            if (l->style_kind != 0) sb_puts(&sb, "\x1b[0m");
            sb_puts(&sb, "\x1b[1m");
            l->style_kind = 2;
            l->style_bold = true;
        }
    } else if (dim && !light) {
        if (l->style_kind != 3) {
            if (l->style_kind != 0) sb_puts(&sb, "\x1b[0m");
            sb_puts(&sb, "\x1b[2m");
            l->style_kind = 3;
            l->style_bold = false;
        }
    } else if (l->style_kind != 0) {
        sb_puts(&sb, "\x1b[0m");
        l->style_kind = 0;
        l->style_bold = false;
    }
    sb_putn(&sb, text, slen);
    l->len = sb.len;
    l->cols += span_cols;
}

static inline void line_dim(Line *l, const TuiState *s, const char *t) { line_span(l, s->color, s->light_theme, INK_MUTED, false, !s->light_theme, t); }
static inline void line_val(Line *l, const TuiState *s, const char *t) { line_span(l, s->color, s->light_theme, INK_TEXT, false, false, t); }
static inline void line_pri(Line *l, const TuiState *s, const char *t) { line_span(l, s->color, s->light_theme, INK_TEXT, true, false, t); }
static inline void line_trk(Line *l, const TuiState *s, const char *t) { line_span(l, s->color, s->light_theme, INK_TRACK, false, !s->light_theme, t); }
static inline void line_acc(Line *l, const TuiState *s, uint32_t hex, bool bold, const char *t) { line_span(l, s->color, s->light_theme, hex, bold, false, t); }

/* Atomically append label + value only if both fit on the line. */
static bool line_append_kv(Line *l, const TuiState *s, const char *label,
                           const char *val, bool use_acc, uint32_t hex, bool bold) {
    int64_t need = utf8_cols(label) + utf8_cols(val);
    if (!line_can_fit(l, need)) return false;
    line_dim(l, s, label);
    if (use_acc) line_acc(l, s, hex, bold, val);
    else line_val(l, s, val);
    return true;
}

static void line_bar(Line *l, const TuiState *s, int64_t permille, uint32_t hex, int64_t bar_w) {
    char buf[256];
    if (permille >= 0) line_acc(l, s, hex, false, bar_filled(permille, bar_w, s->ascii, buf, sizeof(buf)));
    line_trk(l, s, bar_track(permille, bar_w, s->ascii, buf, sizeof(buf)));
}

typedef struct {
    Line heading;
    const char *title;
    char note[64];
    uint32_t title_hex;
    Line rows[PANEL_MAX_ROWS];
    size_t count;
} Panel;

static void panel_init(Panel *p, const char *title, const char *note, uint32_t hex) {
    p->title = title ? title : "";
    if (note && note[0]) snprintf(p->note, sizeof(p->note), "%s", note);
    else p->note[0] = '\0';
    p->title_hex = hex;
    p->count = 0;
}

static Line *panel_add_line(Panel *p, int64_t max_cols) {
    if (p->count >= PANEL_MAX_ROWS) return NULL;
    Line *l = &p->rows[p->count++];
    line_init(l, max_cols);
    return l;
}

static void panel_add_bar_line(Panel *p, const TuiState *s, const char *label,
                               int64_t permille, uint32_t hex, const char *value,
                               int64_t bar_w, int64_t inner_w) {
    Line *l = panel_add_line(p, inner_w);
    if (!l) return;
    int64_t label_w = (label && label[0]) ? utf8_cols(label) : 0;
    int64_t val_w = utf8_cols(value);
    if (inner_w > 0) {
        int64_t room = inner_w - label_w - 1 - val_w;
        if (bar_w > room) bar_w = room;
    }
    if (label && label[0]) line_dim(l, s, label);
    if (bar_w >= 3) {
        line_bar(l, s, permille, hex, bar_w);
        line_append_spaces(l, inner_w - l->cols - val_w);
    }
    line_pri(l, s, value);
}

static void format_window_label(int64_t total_s, char *buf, size_t cap) {
    if (total_s <= 0) { snprintf(buf, cap, "--"); return; }
    if (total_s < 60) snprintf(buf, cap, "%" PRId64 "s", total_s);
    else if (total_s % 60 == 0) snprintf(buf, cap, "%" PRId64 "m", total_s / 60);
    else snprintf(buf, cap, "%" PRId64 "m%" PRId64 "s", total_s / 60, total_s % 60);
}

static void panel_add_spark_line(Panel *p, const TuiState *s, const History *h,
                                 uint32_t hex, int64_t inner_w, const char *tag) {
    char win[24], label[48];
    int64_t tag_w = utf8_cols(tag);
    int64_t max_w = inner_w - tag_w - 2;
    if (max_w > 60) max_w = 60;
    if (max_w < 4) return;
    /* Fit the label to the elapsed time of the visible samples. */
    int64_t spark_w = 4;
    for (int64_t cand = max_w; cand >= 4; cand--) {
        size_t first = h->len > (size_t)cand ? h->len - (size_t)cand : 0;
        int64_t span = h->len ? h->time_ms[h->len - 1] - h->time_ms[first] : 0;
        format_window_label((span + 500) / 1000, win, sizeof(win));
        snprintf(label, sizeof(label), "%s%s ", win, tag);
        if (utf8_cols(label) + cand + 1 <= inner_w) {
            spark_w = cand;
            break;
        }
    }
    char spark[256];
    spark_block(h->buf, h->len, spark_w, s->ascii, spark, sizeof(spark));
    int64_t have = (int64_t)h->len;
    int64_t missing = have < spark_w ? spark_w - have : 0;
    char base_buf[256];
    StrBuf bsb;
    sb_init(&bsb, base_buf, sizeof(base_buf));
    sb_repeat_s(&bsb, s->ascii ? "." : "·", (size_t)missing);

    Line *l = panel_add_line(p, inner_w);
    if (!l) return;
    line_dim(l, s, label);
    if (missing > 0) line_trk(l, s, base_buf);
    line_acc(l, s, hex, false, spark);
}

static const char *core_pct_short(int64_t x10, char *buf, size_t cap) {
    if (x10 < 0) { snprintf(buf, cap, "  --"); return buf; }
    int64_t pct = (x10 + 5) / 10;
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%" PRId64 "%%", pct);
    return pad_left(tmp, 4, buf, cap);
}

static uint32_t core_hex(uint8_t k) { return k == CORE_E ? INK_ACCENT_SOFT : INK_ACCENT; }

static int64_t unified_bar_w(int64_t inner_w) {
    /* 8-col label + bar + 1-col gap + 19-col right-aligned value = 28 fixed cols. */
    int64_t bw = inner_w > 28 ? inner_w - 28 : 6;
    return bw > 40 ? 40 : bw;
}

static void add_aligned_bar(Panel *p, const TuiState *s, const char *label,
                            int64_t permille, uint32_t ink, const char *value,
                            int64_t inner_w) {
    int64_t bw = unified_bar_w(inner_w);
    char padded[64];
    int64_t val_col = inner_w - 8 - bw - 1;
    if (inner_w >= 38 && val_col >= utf8_cols(value) && val_col < (int64_t)sizeof(padded)) {
        pad_left(value, val_col, padded, sizeof(padded));
        value = padded;
    }
    panel_add_bar_line(p, s, label, permille, ink, value, bw, inner_w);
}

static const char *format_capacity_val(int64_t used, int64_t total, int64_t pm, char *buf, size_t cap) {
    char u[32], t[32];
    format_bytes(used, u, sizeof(u));
    format_bytes(total, t, sizeof(t));
    if (pm < 0) {
        snprintf(buf, cap, "%s / %s", u, t);
        return buf;
    }
    int pct = (int)((pm + 5) / 10);
    const char *us = strchr(u, ' ');
    const char *ts = strchr(t, ' ');
    if (us && ts && strcmp(us, ts) == 0) {
        snprintf(buf, cap, "%.*s/%.*s%s %2d%%",
                 (int)(us - u), u, (int)(ts - t), t, ts, pct);
        return buf;
    }
    snprintf(buf, cap, "%s/%s %d%%", u, t, pct);
    return buf;
}

static void panel_add_pair(Panel *p, const TuiState *s, int64_t width,
                           const char *k1, const char *v1, uint32_t ink1,
                           const char *k2, const char *v2, uint32_t ink2) {
    Line *l = panel_add_line(p, width);
    if (!l) return;
    line_append_kv(l, s, k1, v1, ink1 != INK_TEXT, ink1, ink1 != INK_TEXT);
    if (!k2 || !v2) return;
    int64_t right_w = utf8_cols(k2) + utf8_cols(v2);
    int64_t mid = width / 2 + 1;
    if (mid < l->cols + 2) mid = l->cols + 2;
    if (mid + right_w <= width) {
        line_append_spaces(l, mid - l->cols);
        line_append_kv(l, s, k2, v2, ink2 != INK_TEXT, ink2, ink2 != INK_TEXT);
    } else if (line_can_fit(l, 2 + right_w)) {
        line_append_spaces(l, width - l->cols - right_w);
        line_append_kv(l, s, k2, v2, ink2 != INK_TEXT, ink2, ink2 != INK_TEXT);
    }
}

static void panel_add_aligned_spark(Panel *p, const TuiState *s, const History *h,
                                    uint32_t hex, int64_t inner_w, const char *tag) {
    char win[24], label[48], raw_lbl[32];
    int64_t tag_w = utf8_cols(tag);
    int64_t label_col = tag_w > 0 ? 8 : 8;
    int64_t spark_w = inner_w - label_col;
    if (spark_w > 60) spark_w = 60;
    if (spark_w < 4) { panel_add_spark_line(p, s, h, hex, inner_w, tag); return; }
    size_t first = h->len > (size_t)spark_w ? h->len - (size_t)spark_w : 0;
    int64_t span = h->len ? h->time_ms[h->len - 1] - h->time_ms[first] : 0;
    format_window_label((span + 500) / 1000, win, sizeof(win));
    snprintf(raw_lbl, sizeof(raw_lbl), "%s%s", win, tag);
    if (utf8_cols(raw_lbl) >= label_col) {
        panel_add_spark_line(p, s, h, hex, inner_w, tag);
        return;
    }
    pad_right(raw_lbl, label_col, label, sizeof(label));
    char spark[256], base_buf[256];
    spark_block(h->buf, h->len, spark_w, s->ascii, spark, sizeof(spark));
    int64_t missing = (int64_t)h->len < spark_w ? spark_w - (int64_t)h->len : 0;
    StrBuf bsb;
    sb_init(&bsb, base_buf, sizeof(base_buf));
    sb_repeat_s(&bsb, s->ascii ? "." : "·", (size_t)missing);
    Line *l = panel_add_line(p, inner_w);
    if (!l) return;
    line_dim(l, s, label);
    if (missing > 0) line_trk(l, s, base_buf);
    line_acc(l, s, hex, false, spark);
}

/* ---- Full-mode panel builders ---- */
static void add_compact_usage(Panel *p, const TuiState *s, int64_t width,
                              int64_t usage, const char *first, int64_t a,
                              const char *second, int64_t b) {
    char total[32], left[32], right[32], summary[128];
    format_percent_x10(usage, total, sizeof(total));
    if (first) {
        format_percent_x10(a, left, sizeof(left));
        format_percent_x10(b, right, sizeof(right));
        snprintf(summary, sizeof(summary), "%s  %c:%s %c:%s", total, *first, left, *second, right);
        panel_add_bar_line(p, s, "Usage   ", usage, INK_ACCENT, summary, width > 34 ? width - 34 : 6, width);
    } else {
        add_aligned_bar(p, s, "Usage   ", usage, INK_ACCENT, total, width);
    }
}

static void build_cpu(Panel *p, const TuiState *s, bool detailed, bool tall, int64_t inner_w) {
    panel_init(p, "CPU", "", INK_TEXT);
    if (s->snap.processes >= 0)
        snprintf(p->note, sizeof(p->note), "%" PRId64 " procs", s->snap.processes);
    bool clusters = s->snap.p_cores > 0 || s->snap.e_cores > 0;
    char vbuf[32];
    if (detailed && clusters) {
        add_aligned_bar(p, s, "Usage   ", s->snap.cpu_x10, INK_ACCENT,
                        format_percent_x10(s->snap.cpu_x10, vbuf, sizeof(vbuf)), inner_w);
        add_aligned_bar(p, s, "P-Core  ", s->snap.cpu_p_x10, INK_ACCENT,
                        format_percent_x10(s->snap.cpu_p_x10, vbuf, sizeof(vbuf)), inner_w);
        add_aligned_bar(p, s, "E-Core  ", s->snap.cpu_e_x10, INK_ACCENT_SOFT,
                        format_percent_x10(s->snap.cpu_e_x10, vbuf, sizeof(vbuf)), inner_w);
    } else {
        add_compact_usage(p, s, inner_w, s->snap.cpu_x10,
                          clusters ? "P" : NULL, s->snap.cpu_p_x10, "E", s->snap.cpu_e_x10);
    }

    size_t n = s->snap.core_count;
    if (detailed && n > 0) {
        if (tall) {
            size_t half = (n + 1) / 2;
            int64_t mw = inner_w > 24 ? (inner_w - 20) / 2 : 4;
            int64_t cw = mw < 3 ? 3 : (mw > 12 ? 12 : mw);
            for (size_t r = 0; r < half; r++) {
                Line *l = panel_add_line(p, inner_w);
                if (!l) break;
                uint32_t lh = core_hex(s->snap.core_kinds[r]);
                char lt[32], sp[32], ps[32];
                if (s->snap.core_slots[r] < 10)
                    snprintf(lt, sizeof(lt), "%s%" PRId64 "  ", core_kind_tag(s->snap.core_kinds[r]), s->snap.core_slots[r]);
                else
                    snprintf(lt, sizeof(lt), "%s%" PRId64 " ", core_kind_tag(s->snap.core_kinds[r]), s->snap.core_slots[r]);
                line_acc(l, s, lh, true, lt);
                line_bar(l, s, s->snap.core_pcts[r], lh, cw);
                snprintf(sp, sizeof(sp), " %s", core_pct_short(s->snap.core_pcts[r], ps, sizeof(ps)));
                line_acc(l, s, lh, false, sp);
                size_t ri = r + half;
                if (ri < n) {
                    uint32_t rh = core_hex(s->snap.core_kinds[ri]);
                    char rt[32];
                    if (s->snap.core_slots[ri] < 10)
                        snprintf(rt, sizeof(rt), "  %s%" PRId64 "  ", core_kind_tag(s->snap.core_kinds[ri]), s->snap.core_slots[ri]);
                    else
                        snprintf(rt, sizeof(rt), "  %s%" PRId64 " ", core_kind_tag(s->snap.core_kinds[ri]), s->snap.core_slots[ri]);
                    if (line_can_fit(l, utf8_cols(rt) + cw + 5)) {
                        line_acc(l, s, rh, true, rt);
                        line_bar(l, s, s->snap.core_pcts[ri], rh, cw);
                        snprintf(sp, sizeof(sp), " %s", core_pct_short(s->snap.core_pcts[ri], ps, sizeof(ps)));
                        line_acc(l, s, rh, false, sp);
                    }
                }
            }
        } else {
            int64_t per_row = inner_w / 8;
            if (per_row < 1) per_row = 1;
            if (n <= 10 && per_row > (int64_t)((n + 1) / 2)) per_row = (int64_t)((n + 1) / 2);
            if (per_row > (int64_t)n) per_row = (int64_t)n;
            for (size_t a = 0; a < n; a += (size_t)per_row) {
                size_t b = a + (size_t)per_row;
                if (b > n) b = n;
                Line *l = panel_add_line(p, inner_w);
                if (!l) break;
                for (size_t i = a; i < b; i++) {
                    char tag[32], ps[32], cell[96];
                    snprintf(tag, sizeof(tag), "%s%" PRId64, core_kind_tag(s->snap.core_kinds[i]), s->snap.core_slots[i]);
                    core_pct_short(s->snap.core_pcts[i], ps, sizeof(ps));
                    snprintf(cell, sizeof(cell), "%s%s:%s", i > a ? " " : "", tag, ps);
                    if (!line_can_fit(l, utf8_cols(cell))) break;
                    if (i > a) {
                        int64_t gap = (int64_t)(i - a) * (inner_w / per_row) - l->cols;
                        line_append_spaces(l, gap > 1 ? gap : 1);
                    }
                    uint32_t h = core_hex(s->snap.core_kinds[i]);
                    line_acc(l, s, h, true, tag);
                    line_dim(l, s, ":");
                    if (s->snap.core_pcts[i] >= 750) line_acc(l, s, h, true, ps);
                    else line_val(l, s, ps);
                }
            }
        }
    }
    if (detailed) panel_add_aligned_spark(p, s, &s->history, INK_ACCENT, inner_w, "");
}

static void build_gpu(Panel *p, const TuiState *s, bool detailed, int64_t width) {
    const GpuUsage *gpu = &s->snap.gpu;
    panel_init(p, "GPU", "", INK_TEXT);
    bool detail = gpu->renderer >= 0 || gpu->tiler >= 0;
    if (detail) snprintf(p->note, sizeof(p->note), "Device");
    char vbuf[32];
    if (detailed && detail) {
        add_aligned_bar(p, s, "Usage   ", gpu->total, INK_ACCENT,
                        format_percent_x10(gpu->total, vbuf, sizeof(vbuf)), width);
        add_aligned_bar(p, s, "Render  ", gpu->renderer, INK_ACCENT,
                        format_percent_x10(gpu->renderer, vbuf, sizeof(vbuf)), width);
        add_aligned_bar(p, s, "Tiler   ", gpu->tiler, INK_ACCENT_SOFT,
                        format_percent_x10(gpu->tiler, vbuf, sizeof(vbuf)), width);
    } else {
        add_compact_usage(p, s, width, gpu->total,
                          detail ? "R" : NULL, gpu->renderer, "T", gpu->tiler);
    }
    if (detailed) panel_add_aligned_spark(p, s, &s->gpu_history, INK_ACCENT, width, "");
}

static void build_memory(Panel *p, const TuiState *s, bool detailed, int64_t inner_w) {
    panel_init(p, "MEMORY", "", INK_TEXT);
    if (s->snap.memory_pressure >= 0)
        snprintf(p->note, sizeof(p->note), "pressure %s", format_memory_pressure(s->snap.memory_pressure));
    int64_t pm = permille_of(s->snap.mem_used, s->snap.total_memory);
    char b1[32], b2[32], val[96];
    format_capacity_val(s->snap.mem_used, s->snap.total_memory, pm, val, sizeof(val));
    add_aligned_bar(p, s, "Used    ", pm, memory_ink(s->snap.memory_pressure), val, inner_w);

    Line *l1 = panel_add_line(p, inner_w);
    if (l1) {
        line_append_kv(l1, s, "App ", format_bytes(s->snap.mem_app, b1, sizeof(b1)), false, 0, false);
        line_append_kv(l1, s, "  Wired ", format_bytes(s->snap.mem_wired, b1, sizeof(b1)), false, 0, false);
        const char *clab = inner_w < 48 ? "  Comp " : "  Compressed ";
        if (!line_append_kv(l1, s, clab, format_bytes(s->snap.mem_compressed, b1, sizeof(b1)), false, 0, false))
            line_append_kv(l1, s, "  Comp ", format_bytes(s->snap.mem_compressed, b1, sizeof(b1)), false, 0, false);
    }
    if (detailed) {
        Line *l2 = panel_add_line(p, inner_w);
        if (l2) {
            line_append_kv(l2, s, "Cache ", format_bytes(s->snap.mem_cache, b1, sizeof(b1)), false, 0, false);
            line_append_kv(l2, s, "  Free ", format_bytes(s->snap.mem_free, b1, sizeof(b1)), false, 0, false);
            if (s->snap.swap_used >= 0) {
                format_bytes(s->snap.swap_used, b1, sizeof(b1));
                format_bytes(s->snap.swap_total, b2, sizeof(b2));
                snprintf(val, sizeof(val), "%s / %s", b1, b2);
                if (s->snap.swap_total < 0 || !line_append_kv(l2, s, "  Swap ", val, false, 0, false))
                    line_append_kv(l2, s, "  Swap ", b1, false, 0, false);
            }
        }
    }
}

static void add_iface_line(Panel *p, const TuiState *s, const char *label,
                           const char *name, const char *ip, int64_t down, int64_t up, int64_t inner_w) {
    const char *dn = s->ascii ? "v" : "↓";
    const char *up_s = s->ascii ? "^" : "↑";
    Line *l = panel_add_line(p, inner_w);
    if (!l) return;
    char p1[32], p2[32], p3[32], dr[32], ur[32], tmp[128], dsep[16], usep[16];
    if (!name || name[0] == '\0') {
        line_dim(l, s, pad_right(label, 8, p1, sizeof(p1)));
        line_dim(l, s, "--");
        return;
    }
    const char *ipt = (ip && ip[0]) ? ip : "--";
    format_rate(down, dr, sizeof(dr));
    format_rate(up, ur, sizeof(ur));
    if (inner_w >= 54) {
        char dpad[32], upad[32];
        pad_left(dr, 10, dpad, sizeof(dpad));
        pad_left(ur, 10, upad, sizeof(upad));
        pad_right(name, 4, p2, sizeof(p2));
        pad_right(ipt, 15, p3, sizeof(p3));
        int64_t need = 8 + utf8_cols(p2) + 1 + utf8_cols(p3) + 2 +
                       utf8_cols(dpad) + 3 + utf8_cols(upad);
        if (need <= inner_w) {
            line_dim(l, s, pad_right(label, 8, p1, sizeof(p1)));
            snprintf(tmp, sizeof(tmp), "%s %s", p2, p3);
            line_val(l, s, tmp);
            snprintf(dsep, sizeof(dsep), " %s", dn); line_dim(l, s, dsep);
            line_val(l, s, dpad);
            snprintf(usep, sizeof(usep), "  %s", up_s); line_dim(l, s, usep);
            line_val(l, s, upad);
            return;
        }
    }
    int64_t lab_w = 8;
    int64_t name_w = utf8_cols(name);
    int64_t ip_w = utf8_cols(ipt);
    int64_t dr_w = utf8_cols(dr);
    int64_t ur_w = utf8_cols(ur);
    if (lab_w + name_w + 1 + ip_w + 2 + dr_w + 2 + ur_w <= inner_w) {
        line_dim(l, s, pad_right(label, 8, p1, sizeof(p1)));
        snprintf(tmp, sizeof(tmp), "%s %s", name, ipt); line_val(l, s, tmp);
        snprintf(dsep, sizeof(dsep), " %s", dn); line_dim(l, s, dsep); line_val(l, s, dr);
        snprintf(usep, sizeof(usep), " %s", up_s); line_dim(l, s, usep); line_val(l, s, ur);
        return;
    }
    if (lab_w + name_w + 2 + dr_w + 2 + ur_w <= inner_w) {
        line_dim(l, s, pad_right(label, 8, p1, sizeof(p1)));
        line_val(l, s, name);
        snprintf(dsep, sizeof(dsep), " %s", dn); line_dim(l, s, dsep); line_val(l, s, dr);
        snprintf(usep, sizeof(usep), " %s", up_s); line_dim(l, s, usep); line_val(l, s, ur);
        return;
    }
    line_dim(l, s, pad_right(label, 8, p1, sizeof(p1)));
    line_val(l, s, name);
    snprintf(dsep, sizeof(dsep), " %s", dn);
    snprintf(usep, sizeof(usep), " %s", up_s);
    if (line_append_kv(l, s, dsep, dr, false, 0, false))
        line_append_kv(l, s, usep, ur, false, 0, false);
}

static void build_network(Panel *p, const TuiState *s, bool detailed, int64_t inner_w) {
    panel_init(p, "NETWORK", "", INK_TEXT);
    const char *dn = s->ascii ? "v" : "↓";
    const char *up_s = s->ascii ? "^" : "↑";
    char b1[32], b2[32], k1[24], k2[24];
    if (s->snap.eth_link_bps > 0 || s->snap.wifi_link_bps > 0)
        snprintf(p->note, sizeof(p->note), "Eth %.20s · Wi-Fi %.20s",
                 format_link_speed(s->snap.eth_link_bps, b1, sizeof(b1)),
                 format_link_speed(s->snap.wifi_link_bps, b2, sizeof(b2)));

    snprintf(k1, sizeof(k1), "Total %s ", dn);
    snprintf(k2, sizeof(k2), "%s ", up_s);
    panel_add_pair(p, s, inner_w,
                   k1, format_rate(s->snap.net_down, b1, sizeof(b1)), INK_TEXT,
                   k2, format_rate(s->snap.net_up, b2, sizeof(b2)), INK_TEXT);
    Line *l2 = panel_add_line(p, inner_w);
    if (l2) {
        char sv1[48], sv2[48];
        snprintf(sv1, sizeof(sv1), "%s %s", format_bytes(s->snap.net_sess_down, b1, sizeof(b1)), dn);
        snprintf(sv2, sizeof(sv2), "%s %s", format_bytes(s->snap.net_sess_up, b2, sizeof(b2)), up_s);
        line_append_kv(l2, s, "Session ", sv1, false, 0, false);
        int64_t mid = inner_w / 2 + 1;
        if (mid > l2->cols + 2 && mid + utf8_cols(sv2) <= inner_w) {
            line_append_spaces(l2, mid - l2->cols);
            line_val(l2, s, sv2);
        } else if (line_can_fit(l2, 2 + utf8_cols(sv2))) {
            line_dim(l2, s, "  ");
            line_val(l2, s, sv2);
        }
    }
    if (detailed) panel_add_aligned_spark(p, s, &s->net_history, INK_ACCENT, inner_w, s->ascii ? "v" : "↓");
    add_iface_line(p, s, "Eth", s->snap.eth_name, s->snap.eth_ip, s->snap.eth_down, s->snap.eth_up, inner_w);
    add_iface_line(p, s, "Wi-Fi", s->snap.wifi_name, s->snap.wifi_ip, s->snap.wifi_down, s->snap.wifi_up, inner_w);
}

static void append_smart_status(Line *line, const TuiState *s) {
    int64_t status = s->snap.smart_status_ok;
    bool warning = status == 0;
    line_acc(line, s, warning ? INK_CRIT : INK_TEXT, warning, format_smart_status(status));
}

static void build_disk(Panel *p, const TuiState *s, bool detailed, int64_t inner_w) {
#ifdef __APPLE__
    panel_init(p, "DISK", "incl. purgeable", INK_TEXT);
#else
    panel_init(p, "DISK", "", INK_TEXT);
#endif
    char b1[32], b2[32], tmp[128];

    /* 1. I/O throughput + session */
    if (detailed) {
        panel_add_pair(p, s, inner_w,
                       "Read    ", format_rate(s->snap.disk_read, b1, sizeof(b1)), INK_TEXT,
                       "Session ", format_bytes(s->snap.disk_sess_read, b2, sizeof(b2)), INK_TEXT);
        panel_add_pair(p, s, inner_w,
                       "Write   ", format_rate(s->snap.disk_write, b1, sizeof(b1)), INK_TEXT,
                       "Session ", format_bytes(s->snap.disk_sess_write, b2, sizeof(b2)), INK_TEXT);
    } else {
        panel_add_pair(p, s, inner_w,
                       "Read    ", format_rate(s->snap.disk_read, b1, sizeof(b1)), INK_TEXT,
                       "Write ", format_rate(s->snap.disk_write, b2, sizeof(b2)), INK_TEXT);
    }
    /* 2. Storage capacity */
    int64_t rpm = permille_of(s->snap.root_used, s->snap.root_total);
    format_capacity_val(s->snap.root_used, s->snap.root_total, rpm, tmp, sizeof(tmp));
    add_aligned_bar(p, s, "Storage ", rpm, storage_ink(rpm), tmp, inner_w);

    Line *l3 = panel_add_line(p, inner_w);
    if (l3) line_append_kv(l3, s, "Avail   ", format_bytes(s->snap.root_avail, b1, sizeof(b1)), false, 0, false);

    /* 3. Health (SMART, Life, errors) */
    Line *l4 = panel_add_line(p, inner_w);
    if (l4) {
        format_whole_percent(s->snap.smart_wear_remaining, b1, sizeof(b1));
        format_count(s->snap.smart_media_errors, b2, sizeof(b2));
        line_dim(l4, s, "SMART   ");
        append_smart_status(l4, s);
        line_append_kv(l4, s, " · Life ", b1, false, 0, false);
        line_append_kv(l4, s, " · Errors ", b2, false, 0, false);
        if (s->snap.smart_model[0]) {
            snprintf(tmp, sizeof(tmp), " · %s", s->snap.smart_model);
            if (line_can_fit(l4, utf8_cols(tmp))) line_dim(l4, s, tmp);
        }
    }
    if (detailed) {
        Line *l5 = panel_add_line(p, inner_w);
        if (l5) {
            format_whole_percent(s->snap.smart_percentage_used, b1, sizeof(b1));
            line_append_kv(l5, s, "Detail  Wear ", b1, false, 0, false);
            format_whole_percent(s->snap.smart_spare, b1, sizeof(b1));
            format_whole_percent(s->snap.smart_spare_threshold, b2, sizeof(b2));
            snprintf(tmp, sizeof(tmp), "%s (thr %s)", b1, b2);
            line_append_kv(l5, s, " · Spare ", tmp, false, 0, false);
        }
        Line *l6 = panel_add_line(p, inner_w);
        if (l6) {
            line_append_kv(l6, s, "Total   W ", format_tb_x100(s->snap.smart_written_tb_x100, b1, sizeof(b1)), false, 0, false);
            line_append_kv(l6, s, " · R ", format_tb_x100(s->snap.smart_read_tb_x100, b1, sizeof(b1)), false, 0, false);
            line_append_kv(l6, s, " · Temp ", format_temp_x10(s->snap.smart_temp_c_x10, s->ascii, b1, sizeof(b1)), false, 0, false);
        }
    }
}

static const char *format_fan_val(FanReading fan, char *buf, size_t cap) {
    if (fan.rpm < 0) snprintf(buf, cap, "--");
    else if (fan.max > 0) snprintf(buf, cap, "%" PRId64 " / %" PRId64 " RPM", fan.rpm, fan.max);
    else snprintf(buf, cap, "%" PRId64 " RPM", fan.rpm);
    return buf;
}

static void build_system(Panel *p, const TuiState *s, int64_t width) {
    const Snapshot *v = &s->snap;
    panel_init(p, "SYSTEM", "", INK_TEXT);
    if (v->thermal_state >= 0)
        snprintf(p->note, sizeof(p->note), "%s", format_thermal_state(v->thermal_state));
    char rbuf[32], fbuf[48];
    panel_add_pair(p, s, width,
                   "Thermal ", format_thermal_state(v->thermal_state), thermal_ink(v->thermal_state),
                   "Low Power ", format_low_power_mode(v->low_power_mode), INK_TEXT);
    if (v->adapter_rating > 0) snprintf(rbuf, sizeof(rbuf), "%" PRId64 " W", v->adapter_rating);
    else snprintf(rbuf, sizeof(rbuf), "--");
    panel_add_pair(p, s, width,
                   "Power   ", v->power_source[0] ? v->power_source : "--", INK_TEXT,
                   "Rated ", rbuf, INK_TEXT);
    int64_t fan_pm = permille_of(v->fan.rpm, v->fan.max);
    add_aligned_bar(p, s, "Fan     ", fan_pm, INK_ACCENT,
                    format_fan_val(v->fan, fbuf, sizeof(fbuf)), width);
}

/* Columns borrow panel lines for one frame. NULL represents a blank row. */
static Panel g_panels[6];
typedef struct {
    const Line *rows[COL_MAX_ROWS];
    size_t count;
} Column;

static void append_rule(Line *line, const TuiState *s, int64_t width) {
    if (width <= 0) return;
    char buf[512];
    StrBuf rule;
    sb_init(&rule, buf, sizeof(buf));
    sb_repeat_s(&rule, s->ascii ? "-" : "─", (size_t)width);
    line_acc(line, s, INK_BORDER, false, buf);
}

static void add_panel(Column *col, Panel *panel, const TuiState *s, int64_t width,
                      bool gap, uint32_t note_ink) {
    Line *h = &panel->heading;
    line_init(h, width);
    line_acc(h, s, panel->title_hex, true, panel->title);
    int64_t remaining = width - h->cols;
    bool note = panel->note[0] && utf8_cols(panel->note) + 2 <= remaining;
    if (note) remaining -= utf8_cols(panel->note) + 1;
    if (remaining > 0) {
        line_append_spaces(h, 1);
        append_rule(h, s, remaining - 1);
    }
    if (note) {
        line_append_spaces(h, 1);
        if (note_ink != INK_MUTED) line_acc(h, s, note_ink, true, panel->note);
        else line_dim(h, s, panel->note);
    }
    if (gap && col->count && col->count < COL_MAX_ROWS) col->rows[col->count++] = NULL;
    if (col->count < COL_MAX_ROWS) col->rows[col->count++] = h;
    for (size_t i = 0; i < panel->count && col->count < COL_MAX_ROWS; i++)
        col->rows[col->count++] = &panel->rows[i];
}

static void emit_row(StrBuf *frame, int64_t pad, const Line *left, const Line *right, int64_t offset) {
    sb_repeat_c(frame, ' ', (size_t)pad);
    if (left) sb_putn(frame, left->raw, left->len);
    if (right) {
        sb_puts(frame, "\x1b[0m");
        int64_t gap = offset - (left ? left->cols : 0);
        if (gap > 0) sb_repeat_c(frame, ' ', (size_t)gap);
        sb_putn(frame, right->raw, right->len);
    }
    sb_puts(frame, "\x1b[0m\x1b[K\r\n");
}

/* ---- Shared header, footer, and compact temp helpers ---- */
static const char *compact_temp(int64_t x10, bool ascii, char *buf, size_t cap) {
    if (x10 < 0) { snprintf(buf, cap, "--"); return buf; }
    snprintf(buf, cap, "%" PRId64 ".%" PRId64 "%s", x10 / 10, x10 % 10, ascii ? "C" : "°");
    return buf;
}

/* Only use spare rows. Existing readings keep priority on small terminals. */
static void add_details(Panel *memory, Panel *network,
                        const TuiState *s, int64_t width, int64_t left_room, int64_t right_room) {
    const Snapshot *v = &s->snap;
    char buf[32];
    if (left_room > 0 && v->vm.pageouts >= 0) {
        Line *line = panel_add_line(memory, width);
        if (line) {
            line_append_kv(line, s, "VM      Pageouts ", format_count(v->vm.pageouts, buf, sizeof(buf)), false, 0, false);
            line_append_kv(line, s, " · Comp ", format_count(v->vm.compressions, buf, sizeof(buf)), false, 0, false);
            line_append_kv(line, s, " · Decomp ", format_count(v->vm.decompressions, buf, sizeof(buf)), false, 0, false);
        }
    }
    const WifiRadio *wifi = &v->radio;
    if (right_room > 0 && (wifi->rssi || wifi->noise || wifi->channel || wifi->phy[0])) {
        Line *line = panel_add_line(network, width);
        if (line) {
            line_dim(line, s, "Radio   ");
            if (wifi->rssi) {
                snprintf(buf, sizeof(buf), "%d dBm", wifi->rssi);
                line_val(line, s, buf);
            }
            if (wifi->noise) {
                snprintf(buf, sizeof(buf), "%d dBm", wifi->noise);
                line_append_kv(line, s, wifi->rssi ? " · Noise " : "Noise ", buf, false, 0, false);
            }
            if (wifi->channel)
                line_append_kv(line, s, " · ch ", format_count(wifi->channel, buf, sizeof(buf)), false, 0, false);
            if (wifi->phy[0]) line_append_kv(line, s, " · ", wifi->phy, false, 0, false);
        }
    }
}

/* Status-first exception badges: silent when healthy, explicit text when abnormal. */
static void append_header_alerts(Line *hdr, const TuiState *s) {
    if (s->snap.smart_status_ok == 0)
        line_acc(hdr, s, INK_CRIT, true, " [SMART WARNING]");
    if (s->snap.memory_pressure == 4)
        line_acc(hdr, s, INK_CRIT, true, " [MEM CRITICAL]");
    else if (s->snap.memory_pressure == 2)
        line_acc(hdr, s, INK_WARN, true, " [MEM WARNING]");
    if (s->snap.thermal_state >= 2) {
        char badge[32];
        snprintf(badge, sizeof(badge), " [THERMAL %s]",
                 s->snap.thermal_state == 3 ? "CRITICAL" : "SERIOUS");
        line_acc(hdr, s, INK_CRIT, true, badge);
    } else if (s->snap.thermal_state == 1) {
        line_acc(hdr, s, INK_WARN, true, " [THERMAL FAIR]");
    }
    if (s->paused) line_acc(hdr, s, INK_WARN, true, " [PAUSED]");
}

static void build_header_line(Line *hdr, const TuiState *s, int64_t content_w, const char *meta) {
    const char *sep = s->ascii ? " | " : " · ";
    const char *dot = s->ascii ? "*" : "●";
    uint32_t dot_hex = s->paused ? INK_WARN : INK_OK;
    char dstr[16];
    snprintf(dstr, sizeof(dstr), "%s ", dot);
    line_init(hdr, content_w);
    line_acc(hdr, s, dot_hex, true, dstr);
    line_acc(hdr, s, INK_TEXT, true, "M4 Monitor");
    append_header_alerts(hdr, s);
    const char *identity[] = {s->snap.chip, s->snap.model, s->snap.os};
    for (size_t i = 0; i < 3; i++) {
        if (!identity[i][0]) continue;
        const char *prefix = i == 2 ? " · macOS " : (i == 0 ? "   " : " · ");
        int64_t need = utf8_cols(prefix) + utf8_cols(identity[i]) + utf8_cols(meta) + 2;
        if (line_can_fit(hdr, need)) line_append_kv(hdr, s, prefix, identity[i], false, 0, false);
    }
    int64_t hgap = content_w - hdr->cols - utf8_cols(meta);
    if (hgap > 1) {
        line_append_spaces(hdr, hgap);
        line_dim(hdr, s, meta);
    } else if (content_w - hdr->cols > 4) {
        char sm[192];
        snprintf(sm, sizeof(sm), "%s%s", sep, meta);
        if (line_can_fit(hdr, utf8_cols(sm))) line_dim(hdr, s, sm);
    }
}

static void build_footer_line(Line *ftr, const TuiState *s, int64_t content_w, const char *mode_hint) {
    const char *sep = s->ascii ? " | " : " · ";
    const char *phint = s->paused ? "resume" : "pause";
    char fright[64], cdesc[32], pdesc[32];
    if (s->paused) {
        snprintf(fright, sizeof(fright), "paused");
    } else {
        snprintf(fright, sizeof(fright), "refresh %" PRId64 "s", s->interval_s);
    }

    line_init(ftr, content_w);
    bool compact_keys = content_w < 46;
    int64_t sep_w = utf8_cols(sep);
    snprintf(cdesc, sizeof(cdesc), " %s", mode_hint);
    snprintf(pdesc, sizeof(pdesc), " %s", phint);
    struct { const char *key; const char *desc; } items[4] = {
        { "q",                           compact_keys ? "" : " quit" },
        { "c",                           compact_keys ? "" : cdesc },
        { compact_keys ? "sp" : "space", compact_keys ? "" : pdesc },
        { "+/-",                         compact_keys ? "" : " interval" },
    };
    for (size_t i = 0; i < 4; i++) {
        int64_t need = (i > 0 ? sep_w : 0) + utf8_cols(items[i].key) + utf8_cols(items[i].desc);
        if (!line_can_fit(ftr, need)) break;
        if (i > 0) line_dim(ftr, s, sep);
        line_acc(ftr, s, INK_KEY, true, items[i].key);
        if (items[i].desc[0]) line_dim(ftr, s, items[i].desc);
    }

    int64_t fgap = content_w - ftr->cols - utf8_cols(fright);
    if (fgap > 1) {
        line_append_spaces(ftr, fgap);
        line_dim(ftr, s, fright);
    }
}

static void compact_capacity(Line *line, const TuiState *s, int64_t usage, uint32_t ink,
                             int64_t bar_width, int64_t used, int64_t total) {
    char a[32], b[32], value[80];
    bool need_space = false;
    if (bar_width > 0) { line_bar(line, s, usage, ink, bar_width); need_space = true; }
    if (line->max_cols >= 96) {
        pad_left(format_percent_x10(usage, a, sizeof(a)), 6, b, sizeof(b));
        line_pri(line, s, b);
        line_append_spaces(line, 1);
        need_space = true;
    }
    snprintf(value, sizeof(value), "%s%s / %s", need_space ? " " : "",
             format_bytes(used, a, sizeof(a)), format_bytes(total, b, sizeof(b)));
    line_pri(line, s, value);
}

static void render_compact_frame(const TuiState *s, int64_t width, int64_t height, StrBuf *frame) {
    bool rules = width >= 56 && height >= 12 + (s->diag ? 1 : 0);
    int64_t side_pad = width > 98 ? (width - 96) / 2 : (width > 40 ? 1 : 0);
    int64_t content_w = width - side_pad * 2;
    if (content_w < 1) content_w = 1;
    int64_t inner_w = content_w;
    int64_t bar_w = 4;
    if (inner_w >= 96) bar_w = 16;
    else if (inner_w >= 68) bar_w = 10;
    else if (inner_w >= 54) bar_w = 8;

    const char *sep = s->ascii ? " | " : " · ";
    const char *dn = s->ascii ? "v" : "↓";
    const char *up_s = s->ascii ? "^" : "↑";
    char load[48], up[32], meta[128], b1[32], b2[32], b3[32], b4[32], tmp[128], lbl[48];
    format_loadavg(s->snap.load_1m_x100, s->snap.load_5m_x100, s->snap.load_15m_x100, load, sizeof(load));
    uptime_str(s->snap.uptime, up, sizeof(up));

    sb_puts(frame, "\x1b[?2026h\x1b[H");
    int64_t card_rows = (rules ? 10 : 8) + 2 + (s->diag ? 1 : 0);
    int64_t top_pad = (height > card_rows) ? (height - card_rows) / 2 : 0;
    for (int64_t t = 0; t < top_pad; t++) sb_puts(frame, "\x1b[0m\x1b[K\r\n");

    if (s->snap.cpus > 0 && content_w >= 68) snprintf(meta, sizeof(meta), "load %s%sup %s%s%" PRId64 " CPUs", load, sep, up, sep, s->snap.cpus);
    else if (content_w >= 44) snprintf(meta, sizeof(meta), "load %s%sup %s", load, sep, up);
    else snprintf(meta, sizeof(meta), "up %s", up);
    Line hdr;
    build_header_line(&hdr, s, content_w, meta);
    sb_repeat_c(frame, ' ', (size_t)side_pad);
    sb_putn(frame, hdr.raw, hdr.len);
    sb_puts(frame, "\x1b[0m\x1b[K\r\n");

    Panel *card = &g_panels[0];
    panel_init(card, "", "", 0);

    /* 1. CPU */
    Line *r_cpu = panel_add_line(card, inner_w);
    if (r_cpu) {
        line_pri(r_cpu, s, "CPU     ");
        if (inner_w >= 26) line_bar(r_cpu, s, s->snap.cpu_x10, INK_ACCENT, bar_w);
        snprintf(tmp, sizeof(tmp), " %s", pad_left(format_percent_x10(s->snap.cpu_x10, b1, sizeof(b1)), 5, b2, sizeof(b2)));
        line_pri(r_cpu, s, tmp);
        if (s->snap.p_cores > 0 || s->snap.e_cores > 0) {
            pad_left(format_percent_x10(s->snap.cpu_p_x10, b1, sizeof(b1)), 5, b2, sizeof(b2));
            pad_left(format_percent_x10(s->snap.cpu_e_x10, b3, sizeof(b3)), 5, b4, sizeof(b4));
            const char *lead = inner_w >= 96 ? "    P:" : "  P:";
            snprintf(tmp, sizeof(tmp), "%s%s E:%s", lead, b2, b4);
            if (line_can_fit(r_cpu, utf8_cols(tmp))) {
                line_dim(r_cpu, s, lead); line_val(r_cpu, s, b2);
                line_dim(r_cpu, s, " E:"); line_val(r_cpu, s, b4);
            }
        } else {
            snprintf(tmp, sizeof(tmp), "%s(%" PRId64 " CPUs)", inner_w >= 96 ? "    " : "  ", s->snap.cpus);
            if (line_can_fit(r_cpu, utf8_cols(tmp))) line_dim(r_cpu, s, tmp);
        }
    }
    /* 2. GPU */
    Line *gpu = panel_add_line(card, inner_w);
    if (gpu) {
        const GpuUsage *v = &s->snap.gpu;
        line_pri(gpu, s, "GPU     ");
        if (inner_w >= 26) line_bar(gpu, s, v->total, INK_ACCENT, bar_w);
        snprintf(tmp, sizeof(tmp), " %s", pad_left(format_percent_x10(v->total, b1, sizeof(b1)), 5, b2, sizeof(b2)));
        line_pri(gpu, s, tmp);
        if (v->renderer >= 0 || v->tiler >= 0) {
            snprintf(tmp, sizeof(tmp), "%sR:%s T:%s", inner_w >= 96 ? "    " : "  ",
                     format_percent_x10(v->renderer, b1, sizeof(b1)),
                     format_percent_x10(v->tiler, b2, sizeof(b2)));
            if (line_can_fit(gpu, utf8_cols(tmp))) line_val(gpu, s, tmp);
        }
    }
    /* 3. Memory */
    Line *r_mem = panel_add_line(card, inner_w);
    if (r_mem) {
        int64_t mem_pm = permille_of(s->snap.mem_used, s->snap.total_memory);
        line_pri(r_mem, s, "Memory  ");
        compact_capacity(r_mem, s, mem_pm, memory_ink(s->snap.memory_pressure), inner_w >= 34 ? bar_w : 0,
                         s->snap.mem_used, s->snap.total_memory);
        if (s->snap.memory_pressure > 1)
            line_append_kv(r_mem, s, "  ", format_memory_pressure(s->snap.memory_pressure), true,
                           memory_ink(s->snap.memory_pressure), true);
        if (s->snap.mem_app >= 0 || s->snap.mem_wired >= 0) {
            snprintf(lbl, sizeof(lbl), "%sapp ", sep);
            if (line_append_kv(r_mem, s, lbl, format_bytes(s->snap.mem_app, b1, sizeof(b1)), false, 0, false)) {
                if (line_append_kv(r_mem, s, " wired ", format_bytes(s->snap.mem_wired, b1, sizeof(b1)), false, 0, false)) {
                    if (s->snap.mem_compressed >= 0)
                        line_append_kv(r_mem, s, " comp ", format_bytes(s->snap.mem_compressed, b1, sizeof(b1)), false, 0, false);
                }
            }
        }
    }
    /* 4. Network */
    Line *r_net = panel_add_line(card, inner_w);
    if (r_net) {
        line_pri(r_net, s, "Network ");
        bool drew_dual = false;
        if (s->snap.eth_name[0] && s->snap.wifi_name[0]) {
            char ed[32], eu[32], wd[32], wu[32];
            format_rate(s->snap.eth_down, ed, sizeof(ed));
            format_rate(s->snap.eth_up, eu, sizeof(eu));
            format_rate(s->snap.wifi_down, wd, sizeof(wd));
            format_rate(s->snap.wifi_up, wu, sizeof(wu));
            int64_t dual_w = 4 + 2 + utf8_cols(ed) + 3 + utf8_cols(eu) +
                             utf8_cols(sep) + 6 + 2 + utf8_cols(wd) + 3 + utf8_cols(wu);
            if (r_net->cols + dual_w <= inner_w) {
                line_dim(r_net, s, "Eth ");
                snprintf(tmp, sizeof(tmp), "%s ", dn); line_acc(r_net, s, INK_ACCENT, false, tmp);
                line_pri(r_net, s, ed);
                snprintf(tmp, sizeof(tmp), " %s ", up_s); line_acc(r_net, s, INK_ACCENT_SOFT, false, tmp);
                line_pri(r_net, s, eu);
                snprintf(tmp, sizeof(tmp), "%sWi-Fi ", sep); line_dim(r_net, s, tmp);
                snprintf(tmp, sizeof(tmp), "%s ", dn); line_acc(r_net, s, INK_ACCENT, false, tmp);
                line_pri(r_net, s, wd);
                snprintf(tmp, sizeof(tmp), " %s ", up_s); line_acc(r_net, s, INK_ACCENT_SOFT, false, tmp);
                line_pri(r_net, s, wu);
                drew_dual = true;
            }
        }
        if (!drew_dual) {
            char td[32], tu[32];
            format_rate(s->snap.net_down, td, sizeof(td));
            format_rate(s->snap.net_up, tu, sizeof(tu));
            if (r_net->cols + 6 + 2 + utf8_cols(td) + 4 + utf8_cols(tu) <= inner_w) {
                line_dim(r_net, s, "Total ");
                snprintf(tmp, sizeof(tmp), "%s ", dn); line_acc(r_net, s, INK_ACCENT, false, tmp);
                line_pri(r_net, s, td);
                snprintf(tmp, sizeof(tmp), "  %s ", up_s); line_acc(r_net, s, INK_ACCENT_SOFT, false, tmp);
                line_pri(r_net, s, tu);
            } else {
                snprintf(lbl, sizeof(lbl), "%s ", dn);
                if (line_can_fit(r_net, utf8_cols(lbl) + utf8_cols(td))) {
                    line_acc(r_net, s, INK_ACCENT, false, lbl);
                    line_pri(r_net, s, td);
                }
                snprintf(lbl, sizeof(lbl), " %s ", up_s);
                if (line_can_fit(r_net, utf8_cols(lbl) + utf8_cols(tu))) {
                    line_acc(r_net, s, INK_ACCENT_SOFT, false, lbl);
                    line_pri(r_net, s, tu);
                }
            }
        }
    }
    /* 5. Disk */
    Line *r_dsk = panel_add_line(card, inner_w);
    if (r_dsk) {
        int64_t rpm = permille_of(s->snap.root_used, s->snap.root_total);
        line_pri(r_dsk, s, "Disk    ");
        compact_capacity(r_dsk, s, rpm, storage_ink(rpm), inner_w >= 38 ? bar_w : 0,
                         s->snap.root_used, s->snap.root_total);
        char dr[32], dw[32], full_io[96], short_io[96];
        format_rate(s->snap.disk_read, dr, sizeof(dr));
        format_rate(s->snap.disk_write, dw, sizeof(dw));
        snprintf(full_io, sizeof(full_io), "%sR %s W %s", sep, dr, dw);
        snprintf(short_io, sizeof(short_io), "%sR %s", sep, dr);
        if (line_can_fit(r_dsk, utf8_cols(full_io))) {
            snprintf(lbl, sizeof(lbl), "%sR ", sep);
            line_dim(r_dsk, s, lbl); line_val(r_dsk, s, dr);
            line_dim(r_dsk, s, " W "); line_val(r_dsk, s, dw);
        } else if (line_can_fit(r_dsk, utf8_cols(short_io))) {
            snprintf(lbl, sizeof(lbl), "%sR ", sep);
            line_append_kv(r_dsk, s, lbl, dr, false, 0, false);
        }
    }
    /* 6. System (Thermal State, Low Power, Power Source) */
    Line *sys_l = panel_add_line(card, inner_w);
    if (sys_l) {
        uint32_t tink = thermal_ink(s->snap.thermal_state);
        line_pri(sys_l, s, "System  ");
        line_dim(sys_l, s, "Thermal ");
        line_acc(sys_l, s, tink, tink != INK_TEXT, format_thermal_state(s->snap.thermal_state));
        snprintf(lbl, sizeof(lbl), "%slow power ", sep);
        line_append_kv(sys_l, s, lbl, format_low_power_mode(s->snap.low_power_mode), false, 0, false);
        if (s->snap.power_source[0]) {
            if (s->snap.adapter_rating > 0)
                snprintf(tmp, sizeof(tmp), "%s (%" PRId64 " W)", s->snap.power_source, s->snap.adapter_rating);
            else
                snprintf(tmp, sizeof(tmp), "%s", s->snap.power_source);
            line_append_kv(sys_l, s, sep, tmp, false, 0, false);
        }
    }
    /* 7. Fan */
    Line *fan_l = panel_add_line(card, inner_w);
    if (fan_l) {
        int64_t fan_pm = permille_of(s->snap.fan.rpm, s->snap.fan.max);
        line_pri(fan_l, s, "Fan     ");
        if (inner_w >= 34) {
            line_bar(fan_l, s, fan_pm, INK_ACCENT, bar_w);
            line_append_spaces(fan_l, 1);
        }
        line_val(fan_l, s, format_fan_val(s->snap.fan, b1, sizeof(b1)));
    }
    /* 8. SMART */
    Line *r_smt = panel_add_line(card, inner_w);
    if (r_smt) {
        format_whole_percent(s->snap.smart_wear_remaining, b1, sizeof(b1));
        line_pri(r_smt, s, "SMART   ");
        append_smart_status(r_smt, s);
        snprintf(lbl, sizeof(lbl), "%sLife ", sep);
        line_append_kv(r_smt, s, lbl, b1, false, 0, false);
        snprintf(lbl, sizeof(lbl), "%swritten ", sep);
        line_append_kv(r_smt, s, lbl, format_tb_x100(s->snap.smart_written_tb_x100, b1, sizeof(b1)), false, 0, false);
        compact_temp(s->snap.smart_temp_c_x10, s->ascii, b1, sizeof(b1));
        line_append_kv(r_smt, s, sep, b1, false, 0, false);
    }

    int64_t budget = height - top_pad - 2 - (s->diag ? 1 : 0);
    Line rule;
    if (rules) {
        line_init(&rule, content_w);
        append_rule(&rule, s, content_w);
        emit_row(frame, side_pad, &rule, NULL, 0);
        budget -= 2;
    }
    for (size_t r = 0; r < card->count && (int64_t)r < budget; r++)
        emit_row(frame, side_pad, &card->rows[r], NULL, 0);
    if (rules) emit_row(frame, side_pad, &rule, NULL, 0);

    Line ftr;
    build_footer_line(&ftr, s, content_w, "full");
    sb_repeat_c(frame, ' ', (size_t)side_pad);
    sb_putn(frame, ftr.raw, ftr.len);
    sb_puts(frame, "\x1b[0m\x1b[K");

    if (s->diag) {
        sb_puts(frame, "\r\n");
        sb_repeat_c(frame, ' ', (size_t)side_pad);
        Line dl;
        line_init(&dl, content_w);
        char dbuf[256];
        snprintf(dbuf, sizeof(dbuf),
            "diag mask 0x%x (compact): net %" PRId64 "ms disk %" PRId64 "ms smart %" PRId64 "ms wake %" PRId64 " tick %" PRIu64,
            (unsigned)s->mode, s->net_ms, s->disk_ms, s->smart_ms, s->wake_count, s->ticks);
        line_dim(&dl, s, dbuf);
        sb_putn(frame, dl.raw, dl.len);
        sb_puts(frame, "\x1b[0m\x1b[K");
    }
    sb_puts(frame, "\x1b[J\x1b[?2026l");
}

bool auto_compact_needed(int64_t width, int64_t height, bool diag) {
    if (height < 24 || width < 56) return true;
    if (width < 100 && height < 30 + (diag ? 1 : 0)) return true;
    return false;
}

void render_frame(TuiState *s, int64_t width, int64_t height, StrBuf *frame) {
    s->view_w = width;
    s->view_h = height;
    if (s->compact || (!s->force_full && auto_compact_needed(width, height, s->diag))) {
        render_compact_frame(s, width, height, frame);
        return;
    }
    bool wide = width >= 100;
    /* Detailed frame needs 29 rows wide / 48 one-column (+1 diag);
     * below that it would scroll, so stay in the shorter layout. */
    bool detailed = wide ? height >= 29 + (s->diag ? 1 : 0)
                         : height >= 48 + (s->diag ? 1 : 0);
    bool tall = wide && height >= 36;

    int64_t side_pad = width > 140 ? (width - 134) / 2 : (wide ? 3 : (width > 40 ? 1 : 0));
    int64_t content_w = width - side_pad * 2;
    if (content_w < 1) content_w = 1;
    const int64_t gutter = 4;
    int64_t inner_w = wide ? (content_w - gutter) / 2 : content_w;

    const char *sep = s->ascii ? " | " : " · ";
    char load[48], up[32], meta[160];
    format_loadavg(s->snap.load_1m_x100, s->snap.load_5m_x100, s->snap.load_15m_x100, load, sizeof(load));
    uptime_str(s->snap.uptime, up, sizeof(up));

    sb_puts(frame, "\x1b[?2026h\x1b[H");
    if (s->snap.cpus > 0 && content_w >= 68) snprintf(meta, sizeof(meta), "load %s%suptime %s%s%" PRId64 " CPUs", load, sep, up, sep, s->snap.cpus);
    else if (s->snap.cpus > 0) snprintf(meta, sizeof(meta), "%s%s%s%s%" PRId64 " CPUs", load, sep, up, sep, s->snap.cpus);
    else snprintf(meta, sizeof(meta), "load %s%sup %s", load, sep, up);

    Line hdr;
    build_header_line(&hdr, s, content_w, meta);
    emit_row(frame, side_pad, &hdr, NULL, 0);
    int64_t body_budget = height - 2 - (s->diag ? 1 : 0);

    build_cpu(&g_panels[0], s, detailed, tall, inner_w);
    build_gpu(&g_panels[1], s, detailed, inner_w);
    build_memory(&g_panels[2], s, detailed, inner_w);
    build_system(&g_panels[3], s, inner_w);
    build_disk(&g_panels[4], s, detailed, inner_w);
    build_network(&g_panels[5], s, detailed, inner_w);

    if (wide && detailed) {
        /* Each column has one heading per panel and a gap between panels. */
        int64_t left_room = body_budget - 5, right_room = body_budget - 5;
        for (int i = 0; i < 3; i++) left_room -= (int64_t)g_panels[i].count;
        for (int i = 3; i < 6; i++) right_room -= (int64_t)g_panels[i].count;
        add_details(&g_panels[2], &g_panels[5], s, inner_w, left_room, right_room);
    }
    uint32_t note_inks[6] = {
        INK_MUTED,
        INK_MUTED,
        s->snap.memory_pressure == 4 ? INK_CRIT : s->snap.memory_pressure == 2 ? INK_WARN : INK_MUTED,
        s->snap.thermal_state >= 2 ? INK_CRIT : s->snap.thermal_state == 1 ? INK_WARN : INK_MUTED,
        INK_MUTED,
        INK_MUTED,
    };
    Column left = {0}, right = {0};
    for (int i = 0; i < 6; i++)
        add_panel(wide && i >= 3 ? &right : &left, &g_panels[i], s, inner_w, wide || detailed, note_inks[i]);

    size_t rows = left.count > right.count ? left.count : right.count;
    int64_t spare = body_budget - (int64_t)rows;
    if (wide && spare >= 2) emit_row(frame, 0, NULL, NULL, 0);
    for (size_t r = 0; r < rows && (int64_t)r < body_budget; r++)
        emit_row(frame, side_pad, left.rows[r], right.rows[r], inner_w + gutter);
    if (wide && spare >= 1) {
        Line rule;
        line_init(&rule, content_w);
        append_rule(&rule, s, content_w);
        emit_row(frame, side_pad, &rule, NULL, 0);
    }

    Line ftr;
    build_footer_line(&ftr, s, content_w, spare < 0 ? "compact (clipped)" : "compact");
    sb_repeat_c(frame, ' ', (size_t)side_pad);
    sb_putn(frame, ftr.raw, ftr.len);
    sb_puts(frame, "\x1b[0m\x1b[K");

    if (s->diag) {
        sb_puts(frame, "\r\n");
        sb_repeat_c(frame, ' ', (size_t)side_pad);
        Line dl;
        line_init(&dl, content_w);
        char dbuf[256];
        snprintf(dbuf, sizeof(dbuf),
            "diag mask 0x%x: net %" PRId64 "ms disk %" PRId64 "ms smart %" PRId64 "ms classify x%" PRId64 " ip x%" PRId64 " wake %" PRId64 " tick %" PRIu64,
            (unsigned)s->mode, s->net_ms, s->disk_ms, s->smart_ms,
            s->classify_count, s->ip_count, s->wake_count, s->ticks);
        line_dim(&dl, s, dbuf);
        sb_putn(frame, dl.raw, dl.len);
        sb_puts(frame, "\x1b[0m\x1b[K");
    }
    sb_puts(frame, "\x1b[J\x1b[?2026l");
}

static void refresh_tui_state(TuiState *s) {
    s->snap = sample_live(s->mode);
    if (s->diag) {
        s->smart_ms = probe_diag_smart_ms();
        s->net_ms = probe_diag_net_ms();
        s->disk_ms = probe_diag_disk_ms();
        s->classify_count = probe_diag_classify_count();
        s->ip_count = probe_diag_ip_count();
        s->wake_count = probe_diag_wake_count();
    }
    int64_t now = probe_now_ms();
    history_push(&s->history, spark_char(s->snap.cpu_x10), now);
    history_push(&s->gpu_history, spark_char(s->snap.gpu.total), now);
    history_push(&s->net_history, spark_rate_char(s->snap.net_down), now);
}

KeyAction handle_key_byte(TuiState *s, int64_t key) {
    if (key == 'q' || key == 'Q' || key == 3) return KEY_QUIT;
    if (key == 'c' || key == 'C') {
        bool auto_now = s->view_w > 0 && auto_compact_needed(s->view_w, s->view_h, s->diag);
        bool showing_compact = s->compact || (!s->force_full && auto_now);
        if (showing_compact) {
            s->compact = false;
            s->force_full = auto_now;
        } else {
            s->force_full = false;
            s->compact = !auto_now;
        }
        return KEY_REDRAW;
    }
    if (key == ' ' || key == 'p' || key == 'P') {
        s->paused = !s->paused;
        if (!s->paused) s->last_refresh_ms = 0;
        return KEY_REDRAW;
    }
    if (key == '+' || key == '=') {
        if (s->interval_s < 10) { s->interval_s++; return KEY_REDRAW; }
        return KEY_NOOP;
    }
    if (key == '-' || key == '_') {
        if (s->interval_s > 1) { s->interval_s--; return KEY_REDRAW; }
        return KEY_NOOP;
    }
    return KEY_NOOP;
}


/* ---- Frame row-diff (steady-state output reduction) ---- */
#define DIFF_MAX_ROWS 160
typedef struct { const char *ptr; size_t len; } FrameRow;

static size_t split_frame_rows(const char *data, size_t len, FrameRow *rows) {
    /* Strip the sync/home prefix and clear/sync suffix render_frame adds. */
    static const char prefix[] = "\x1b[?2026h\x1b[H";
    static const char suffix[] = "\x1b[J\x1b[?2026l";
    if (len >= sizeof(prefix) - 1 && memcmp(data, prefix, sizeof(prefix) - 1) == 0) {
        data += sizeof(prefix) - 1;
        len -= sizeof(prefix) - 1;
    }
    if (len >= sizeof(suffix) - 1 &&
        memcmp(data + len - (sizeof(suffix) - 1), suffix, sizeof(suffix) - 1) == 0) {
        len -= sizeof(suffix) - 1;
    }
    size_t count = 0;
    size_t start = 0;
    for (size_t i = 0; i + 1 < len; i++) {
        if (data[i] == '\r' && data[i + 1] == '\n') {
            if (count >= DIFF_MAX_ROWS) return 0;
            rows[count].ptr = data + start;
            rows[count].len = i - start;
            count++;
            start = i + 2;
            i++;
        }
    }
    if (count >= DIFF_MAX_ROWS) return 0;
    rows[count].ptr = data + start;
    rows[count].len = len - start;
    return count + 1;
}

size_t frame_diff(const char *prev, size_t prev_len,
                  const char *cur, size_t cur_len, char *out, size_t cap) {
    if (!prev || prev_len == 0 || !cur || cur_len == 0) return 0;
    FrameRow prow[DIFF_MAX_ROWS], crow[DIFF_MAX_ROWS];
    size_t pn = split_frame_rows(prev, prev_len, prow);
    size_t cn = split_frame_rows(cur, cur_len, crow);
    if (pn == 0 || cn == 0) return 0;
    StrBuf sb;
    sb_init(&sb, out, cap);
    sb_puts(&sb, "\x1b[?2026h");
    for (size_t r = 0; r < cn; r++) {
        if (r < pn && prow[r].len == crow[r].len &&
            memcmp(prow[r].ptr, crow[r].ptr, crow[r].len) == 0) continue;
        sb_puts(&sb, "\x1b[");
        sb_put_u64(&sb, (uint64_t)(r + 1));
        sb_puts(&sb, ";1H");
        sb_putn(&sb, crow[r].ptr, crow[r].len);
        /* Ensure stale cells right of a shorter row are erased. */
        if (crow[r].len < 3 || memcmp(crow[r].ptr + crow[r].len - 3, "\x1b[K", 3) != 0)
            sb_puts(&sb, "\x1b[K");
    }
    if (cn < pn) {
        sb_puts(&sb, "\x1b[");
        sb_put_u64(&sb, (uint64_t)(cn + 1));
        sb_puts(&sb, ";1H\x1b[J");
    }
    sb_puts(&sb, "\x1b[?2026l");
    if (sb.len >= cur_len || sb.len + 1 >= cap) return 0;
    return sb.len;
}

static bool env_present(const char *name) {
    const char *v = getenv(name);
    return v && v[0] != '\0';
}

static bool env_equals(const char *name, const char *expected) {
    const char *v = getenv(name);
    return v && strcmp(v, expected) == 0;
}

static bool detect_light_theme(ThemeMode mode) {
    if (mode == THEME_LIGHT) return true;
    if (mode == THEME_DARK) return false;
    const char *v = getenv("COLORFGBG");
    if (!v || v[0] == '\0') return false;
    const char *semi = strrchr(v, ';');
    const char *bg = semi ? semi + 1 : v;
    if (bg[0] < '0' || bg[0] > '9') return false;
    int idx = atoi(bg);
    return idx >= 7 && idx <= 15;
}

int run_tui(SampleMask mode, bool diag, int64_t interval_s, bool compact,
            GlyphMode glyph_mode, ThemeMode theme_mode) {
    if (!term_is_tty()) {
        fprintf(stderr, "m4-monitor: TUI requires an interactive terminal (use --snapshot or --json)\n");
        return 1;
    }
    if (!term_enter_raw()) {
        fprintf(stderr, "m4-monitor: failed to enter raw terminal mode\n");
        return 1;
    }

    bool dumb = env_equals("TERM", "dumb");
    bool no_color = env_present("NO_COLOR") || dumb;
    bool remote = env_present("SSH_CONNECTION") || env_present("SSH_TTY");

    TuiState state;
    memset(&state, 0, sizeof(state));
    state.mode = mode;
    state.interval_s = (interval_s >= 1 && interval_s <= 10) ? interval_s : 2;
    state.compact = compact;
    state.diag = diag;
    if (glyph_mode == GLYPH_UNICODE) state.ascii = false;
    else if (glyph_mode == GLYPH_ASCII) state.ascii = true;
    else state.ascii = dumb || remote;
    state.color = !no_color;
    state.light_theme = detect_light_theme(theme_mode);

    refresh_tui_state(&state);
    state.last_refresh_ms = probe_now_ms();

    static char frame_raw[32768];
    static char prev_raw[32768];
    static char diff_raw[32768];
    size_t prev_len = 0;
    bool dirty = true;
    int64_t next_early_ms = 0;
    while (!term_interrupted()) {
        if (term_resized()) {
            dirty = true;
            prev_len = 0; /* shape change: full redraw once */
        }

        if (dirty) {
            int64_t cols = 80, rows = 24;
            term_get_size(&cols, &rows);
            StrBuf frame;
            sb_init(&frame, frame_raw, sizeof(frame_raw));
            render_frame(&state, cols, rows, &frame);
            size_t diff_len = frame_diff(prev_raw, prev_len, frame.data, frame.len,
                                         diff_raw, sizeof(diff_raw));
            if (diff_len > 0) term_write_all(diff_raw, (int64_t)diff_len);
            else term_write_all(frame.data, (int64_t)frame.len);
            memcpy(prev_raw, frame.data, frame.len);
            prev_len = frame.len;
            dirty = false;
        }

        int64_t now = probe_now_ms();
        /* Sleep until the refresh deadline (forever when paused): keys and
         * SIGWINCH/SIGTERM interrupt poll (handlers have no SA_RESTART),
         * so no periodic wakeups are needed. */
        int64_t wait_ms = -1;
        if (!state.paused) {
            int64_t next_at = state.last_refresh_ms + state.interval_s * 1000;
            if (next_early_ms > 0 && next_early_ms < next_at) next_at = next_early_ms;
            int64_t rem = next_at - now;
            wait_ms = rem > 0 ? rem : 0;
        }

        int64_t key = term_poll_key(wait_ms);
        if (key == -2) break;
        /* Poll even on overdue ticks so a slow sampler cannot starve input. */
        if (key < 0 && wait_ms == 0) {
            state.last_refresh_ms = now;
            next_early_ms = 0;
            refresh_tui_state(&state);
            state.ticks++;
            dirty = true;
        }
        if (key >= 0) {
            bool was_paused = state.paused;
            int64_t saved_refresh_ms = state.last_refresh_ms;
            KeyAction act = handle_key_byte(&state, key);
            if (act == KEY_QUIT) break;
            if (was_paused && !state.paused) {
                /* Avoid rapid unpause < 500ms hitting the CPU 0.4s baseline guard. */
                int64_t now_u = probe_now_ms();
                if (now_u >= 0 && saved_refresh_ms > 0 && now_u - saved_refresh_ms < 500) {
                    state.last_refresh_ms = saved_refresh_ms;
                    next_early_ms = saved_refresh_ms + 500;
                }
            }
            if (act == KEY_REDRAW) dirty = true;
        }
    }

    term_leave_raw();
    return 0;
}
