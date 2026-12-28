/* Zero-allocation ANSI TUI renderer and interactive loop in C11.
 * Uses fixed-capacity buffers exclusively: 0 malloc/free calls per frame. */
#include "tui.h"
#include "sampler.h"
#include "term.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Tokyo Night (dark) and high-contrast light palettes */
enum {
    INK_BORDER = 0x6e79a3U,
    INK_TRACK  = 0x646e91U,
    INK_KEY    = 0xd5dcf5U,
    INK_TEXT   = 0xd5dcf5U,
    INK_MUTED  = 0x9aa5ceU,
    INK_LIVE   = 0x9ece6aU,
    INK_CPU    = 0x7aa2f7U,
    INK_ECORE  = 0x7dcfffU,
    INK_MEM    = 0xbb9af7U,
    INK_NET    = 0x9ece6aU,
    INK_NET_UP = 0x73dacaU,
    INK_DISK   = 0x2ac3deU,
    INK_THERM  = 0xff9e64U,
    INK_POWER  = 0xd4a017U,
    INK_GPU    = 0xf48fb1U,
    INK_AMBER  = 0xe0af68U,
    INK_RED    = 0xf7768eU
};

/* Precomputed truecolor escapes for the fixed palettes: line_span runs
 * dozens of times per frame, so no vsnprintf on the hot path. */
static const char *ink_escape(uint32_t hex, bool bold, bool light) {
    if (light) {
        switch (hex) {
            case INK_BORDER: return bold ? "\x1b[1;38;2;107;116;137m" : "\x1b[38;2;107;116;137m";
            case INK_TRACK:  return bold ? "\x1b[1;38;2;123;132;152m" : "\x1b[38;2;123;132;152m";
            case INK_KEY:    return bold ? "\x1b[1;38;2;26;31;46m"    : "\x1b[38;2;26;31;46m";
            case INK_MUTED:  return bold ? "\x1b[1;38;2;75;85;104m"   : "\x1b[38;2;75;85;104m";
            case INK_LIVE:   return bold ? "\x1b[1;38;2;21;128;61m"   : "\x1b[38;2;21;128;61m";
            case INK_CPU:    return bold ? "\x1b[1;38;2;29;78;216m"   : "\x1b[38;2;29;78;216m";
            case INK_ECORE:  return bold ? "\x1b[1;38;2;3;105;161m"   : "\x1b[38;2;3;105;161m";
            case INK_MEM:    return bold ? "\x1b[1;38;2;109;40;217m"  : "\x1b[38;2;109;40;217m";
            case INK_NET_UP: return bold ? "\x1b[1;38;2;15;118;110m"  : "\x1b[38;2;15;118;110m";
            case INK_DISK:   return bold ? "\x1b[1;38;2;14;116;144m"  : "\x1b[38;2;14;116;144m";
            case INK_THERM:  return bold ? "\x1b[1;38;2;194;65;12m"   : "\x1b[38;2;194;65;12m";
            case INK_POWER:  return bold ? "\x1b[1;38;2;146;64;14m"   : "\x1b[38;2;146;64;14m";
            case INK_GPU:    return bold ? "\x1b[1;38;2;190;24;93m"   : "\x1b[38;2;190;24;93m";
            case INK_AMBER:  return bold ? "\x1b[1;38;2;180;83;9m"    : "\x1b[38;2;180;83;9m";
            case INK_RED:    return bold ? "\x1b[1;38;2;190;18;60m"   : "\x1b[38;2;190;18;60m";
            default: return NULL;
        }
    }
    switch (hex) {
        case INK_BORDER: return bold ? "\x1b[1;38;2;110;121;163m" : "\x1b[38;2;110;121;163m";
        case INK_TRACK:  return bold ? "\x1b[1;38;2;100;110;145m" : "\x1b[38;2;100;110;145m";
        case INK_KEY:    return bold ? "\x1b[1;38;2;213;220;245m" : "\x1b[38;2;213;220;245m";
        case INK_MUTED:  return bold ? "\x1b[1;38;2;154;165;206m" : "\x1b[38;2;154;165;206m";
        case INK_LIVE:   return bold ? "\x1b[1;38;2;158;206;106m" : "\x1b[38;2;158;206;106m";
        case INK_CPU:    return bold ? "\x1b[1;38;2;122;162;247m" : "\x1b[38;2;122;162;247m";
        case INK_ECORE:  return bold ? "\x1b[1;38;2;125;207;255m" : "\x1b[38;2;125;207;255m";
        case INK_MEM:    return bold ? "\x1b[1;38;2;187;154;247m" : "\x1b[38;2;187;154;247m";
        case INK_NET_UP: return bold ? "\x1b[1;38;2;115;218;202m" : "\x1b[38;2;115;218;202m";
        case INK_DISK:   return bold ? "\x1b[1;38;2;42;195;222m"  : "\x1b[38;2;42;195;222m";
        case INK_THERM:  return bold ? "\x1b[1;38;2;255;158;100m" : "\x1b[38;2;255;158;100m";
        case INK_POWER:  return bold ? "\x1b[1;38;2;212;160;23m"  : "\x1b[38;2;212;160;23m";
        case INK_GPU:    return bold ? "\x1b[1;38;2;244;143;177m" : "\x1b[38;2;244;143;177m";
        case INK_AMBER:  return bold ? "\x1b[1;38;2;224;175;104m" : "\x1b[38;2;224;175;104m";
        case INK_RED:    return bold ? "\x1b[1;38;2;247;118;142m" : "\x1b[38;2;247;118;142m";
        default: return NULL;
    }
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

static uint32_t storage_hex(int64_t permille) {
    if (permille >= 900) return INK_RED;
    if (permille >= 750) return INK_AMBER;
    return INK_DISK;
}

static uint32_t temp_hex(int64_t x10) {
    if (x10 >= 850) return INK_RED;
    if (x10 >= 700) return INK_AMBER;
    return INK_THERM;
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
            else {
                unsigned r = (hex >> 16) & 0xFFU;
                unsigned g = (hex >> 8) & 0xFFU;
                unsigned b = hex & 0xFFU;
                if (bold) sb_printf(&sb, "\x1b[1;38;2;%u;%u;%um", r, g, b);
                else      sb_printf(&sb, "\x1b[38;2;%u;%u;%um", r, g, b);
            }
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
    if (total_s <= 0) total_s = 1;
    if (total_s < 60) snprintf(buf, cap, "%" PRId64 "s", total_s);
    else if (total_s % 60 == 0) snprintf(buf, cap, "%" PRId64 "m", total_s / 60);
    else snprintf(buf, cap, "%" PRId64 "m%" PRId64 "s", total_s / 60, total_s % 60);
}

static void panel_add_spark_line(Panel *p, const TuiState *s, const History *h,
                                 uint32_t hex, int64_t inner_w, int64_t sample_s, const char *tag) {
    char win[24], label[48];
    int64_t tag_w = utf8_cols(tag);
    int64_t est_avail = inner_w - 6 - tag_w - 2;
    int64_t spark_w = est_avail > 4 ? est_avail : 4;
    if (spark_w > 60) spark_w = 60;
    format_window_label(spark_w * sample_s, win, sizeof(win));
    snprintf(label, sizeof(label), "%s%s ", win, tag);
    int64_t avail = inner_w - utf8_cols(label) - 1;
    if (avail < 4) avail = 4;
    if (avail > 60) avail = 60;
    if (avail != spark_w) {
        spark_w = avail;
        format_window_label(spark_w * sample_s, win, sizeof(win));
        snprintf(label, sizeof(label), "%s%s ", win, tag);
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

static uint32_t core_hex(uint8_t k) { return k == CORE_E ? INK_ECORE : INK_CPU; }

/* ---- Full-mode panel builders ---- */
static void add_usage(Panel *p, const TuiState *s, int64_t width, bool expanded,
                      int64_t usage, const char *first, int64_t a, const char *second, int64_t b) {
    char total[32], left[32], right[32];
    format_percent_x10(usage, total, sizeof(total));
    format_percent_x10(a, left, sizeof(left));
    format_percent_x10(b, right, sizeof(right));
    if (!expanded && first) {
        char summary[128];
        snprintf(summary, sizeof(summary), "%s  %c:%s  %c:%s", total, *first, left, *second, right);
        panel_add_bar_line(p, s, "", usage, p->title_hex, summary, width - 28, width);
        return;
    }
    panel_add_bar_line(p, s, "Usage   ", usage, p->title_hex, total, width - 25, width);
    if (!first) return;
    Line *line = panel_add_line(p, width);
    if (!line) return;
    line_append_kv(line, s, first, left, false, 0, false);
    line_append_spaces(line, width - line->cols - utf8_cols(second) - utf8_cols(right));
    line_append_kv(line, s, second, right, false, 0, false);
}

static void build_cpu(Panel *p, const TuiState *s, bool detailed, bool tall, bool expanded, int64_t inner_w) {
    panel_init(p, "CPU", "", INK_CPU);
    if (s->snap.processes >= 0)
        snprintf(p->note, sizeof(p->note), "%" PRId64 " processes", s->snap.processes);
    bool clusters = s->snap.p_cores > 0 || s->snap.e_cores > 0;
    add_usage(p, s, inner_w, expanded, s->snap.cpu_x10,
              clusters ? "Performance " : NULL, s->snap.cpu_p_x10, "Efficiency ", s->snap.cpu_e_x10);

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
    if (detailed) panel_add_spark_line(p, s, &s->history, INK_CPU, inner_w, s->interval_s, "");
}

static void build_gpu(Panel *p, const TuiState *s, bool detailed, bool expanded, int64_t inner_w) {
    char note[48] = "";
    if (s->snap.gpu_mem_in_use >= 0) {
        char mb[32];
        snprintf(note, sizeof(note), "mem %s", format_bytes(s->snap.gpu_mem_in_use, mb, sizeof(mb)));
    }
    panel_init(p, "GPU", note, INK_GPU);
    bool has_rt = s->snap.gpu_renderer_x10 >= 0 || s->snap.gpu_tiler_x10 >= 0;
    add_usage(p, s, inner_w, expanded, s->snap.gpu_x10,
              has_rt ? "Renderer " : NULL, s->snap.gpu_renderer_x10, "Tiler ", s->snap.gpu_tiler_x10);
    if (detailed) panel_add_spark_line(p, s, &s->gpu_history, INK_GPU, inner_w, s->interval_s, "");
}

static void build_memory(Panel *p, const TuiState *s, bool detailed, int64_t inner_w) {
    panel_init(p, "Memory", "", INK_MEM);
    if (s->snap.memory_pressure >= 0)
        snprintf(p->note, sizeof(p->note), "pressure %s", format_memory_pressure(s->snap.memory_pressure));
    int64_t pm = permille_of(s->snap.mem_used, s->snap.total_memory);
    char b1[32], b2[32], val[80];
    snprintf(val, sizeof(val), "%s / %s",
        format_bytes(s->snap.mem_used, b1, sizeof(b1)),
        format_bytes(s->snap.total_memory, b2, sizeof(b2)));
    panel_add_bar_line(p, s, inner_w >= 40 ? "Used    " : "", pm, INK_MEM, val, inner_w - 30, inner_w);

    Line *l1 = panel_add_line(p, inner_w);
    if (l1) {
        line_append_kv(l1, s, "app ", format_bytes(s->snap.mem_app, b1, sizeof(b1)), false, 0, false);
        line_append_kv(l1, s, "  wired ", format_bytes(s->snap.mem_wired, b1, sizeof(b1)), false, 0, false);
        const char *clab = inner_w < 48 ? "  comp " : "  compressed ";
        if (!line_append_kv(l1, s, clab, format_bytes(s->snap.mem_compressed, b1, sizeof(b1)), false, 0, false))
            line_append_kv(l1, s, "  comp ", format_bytes(s->snap.mem_compressed, b1, sizeof(b1)), false, 0, false);
    }
    if (detailed) {
        Line *l2 = panel_add_line(p, inner_w);
        if (l2) {
            line_append_kv(l2, s, "cache ", format_bytes(s->snap.mem_cache, b1, sizeof(b1)), false, 0, false);
            line_append_kv(l2, s, "  free ", format_bytes(s->snap.mem_free, b1, sizeof(b1)), false, 0, false);
            if (s->snap.swap_used >= 0) {
                format_bytes(s->snap.swap_used, b1, sizeof(b1));
                format_bytes(s->snap.swap_total, b2, sizeof(b2));
                snprintf(val, sizeof(val), "%s / %s", b1, b2);
                if (s->snap.swap_total < 0 || !line_append_kv(l2, s, "  swap ", val, false, 0, false))
                    line_append_kv(l2, s, "  swap ", b1, false, 0, false);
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
        line_dim(l, s, pad_right(label, 6, p1, sizeof(p1)));
        line_dim(l, s, "--");
        return;
    }
    const char *ipt = (ip && ip[0]) ? ip : "--";
    format_rate(down, dr, sizeof(dr));
    format_rate(up, ur, sizeof(ur));
    /* Tier 1: aligned full columns when everything fits */
    if (inner_w >= 56) {
        char dpad[32], upad[32];
        pad_left(dr, 10, dpad, sizeof(dpad));
        pad_left(ur, 10, upad, sizeof(upad));
        pad_right(name, 4, p2, sizeof(p2));
        pad_right(ipt, 15, p3, sizeof(p3));
        int64_t need = 6 + utf8_cols(p2) + 1 + utf8_cols(p3) + 3 +
                       utf8_cols(dpad) + 4 + utf8_cols(upad);
        if (need <= inner_w) {
            line_dim(l, s, pad_right(label, 6, p1, sizeof(p1)));
            snprintf(tmp, sizeof(tmp), "%s %s", p2, p3);
            line_val(l, s, tmp);
            snprintf(dsep, sizeof(dsep), " %s ", dn); line_dim(l, s, dsep);
            line_val(l, s, dpad);
            snprintf(usep, sizeof(usep), "  %s ", up_s); line_dim(l, s, usep);
            line_val(l, s, upad);
            return;
        }
    }
    int64_t lab_w = utf8_cols(label) + 1;
    int64_t name_w = utf8_cols(name);
    int64_t ip_w = utf8_cols(ipt);
    int64_t dr_w = utf8_cols(dr);
    int64_t ur_w = utf8_cols(ur);
    /* Tier 2: compact with IP and both rates */
    if (lab_w + name_w + 1 + ip_w + 2 + dr_w + 2 + ur_w <= inner_w) {
        snprintf(tmp, sizeof(tmp), "%s ", label); line_dim(l, s, tmp);
        snprintf(tmp, sizeof(tmp), "%s %s", name, ipt); line_val(l, s, tmp);
        snprintf(dsep, sizeof(dsep), " %s", dn); line_dim(l, s, dsep); line_val(l, s, dr);
        snprintf(usep, sizeof(usep), " %s", up_s); line_dim(l, s, usep); line_val(l, s, ur);
        return;
    }
    /* Tier 3: omit IP so both rates stay intact with no dangling arrow */
    if (lab_w + name_w + 2 + dr_w + 2 + ur_w <= inner_w) {
        snprintf(tmp, sizeof(tmp), "%s ", label); line_dim(l, s, tmp);
        line_val(l, s, name);
        snprintf(dsep, sizeof(dsep), " %s", dn); line_dim(l, s, dsep); line_val(l, s, dr);
        snprintf(usep, sizeof(usep), " %s", up_s); line_dim(l, s, usep); line_val(l, s, ur);
        return;
    }
    /* Tier 4: ultra-narrow atomic arrow+rate pairs */
    snprintf(tmp, sizeof(tmp), "%s ", label); line_dim(l, s, tmp);
    line_val(l, s, name);
    snprintf(dsep, sizeof(dsep), " %s", dn);
    snprintf(usep, sizeof(usep), " %s", up_s);
    if (line_append_kv(l, s, dsep, dr, false, 0, false))
        line_append_kv(l, s, usep, ur, false, 0, false);
}

static void build_network(Panel *p, const TuiState *s, bool detailed, int64_t inner_w) {
    panel_init(p, "Network", "", INK_NET);
    const char *dn = s->ascii ? "v" : "↓";
    const char *up_s = s->ascii ? "^" : "↑";
    char b1[32], b2[32], tmp[32];
    if (s->snap.eth_link_bps > 0 || s->snap.wifi_link_bps > 0)
        snprintf(p->note, sizeof(p->note), "Eth %.20s  Wi-Fi %.20s",
                 format_link_speed(s->snap.eth_link_bps, b1, sizeof(b1)),
                 format_link_speed(s->snap.wifi_link_bps, b2, sizeof(b2)));

    Line *l1 = panel_add_line(p, inner_w);
    if (l1) {
        line_dim(l1, s, "Total ");
        pad_left(format_rate(s->snap.net_down, b1, sizeof(b1)), 11, b2, sizeof(b2));
        snprintf(tmp, sizeof(tmp), "%s ", dn);
        if (line_can_fit(l1, utf8_cols(tmp) + utf8_cols(b2))) {
            line_acc(l1, s, INK_NET, false, tmp);
            line_pri(l1, s, b2);
            pad_left(format_rate(s->snap.net_up, b1, sizeof(b1)), 11, b2, sizeof(b2));
            snprintf(tmp, sizeof(tmp), "  %s ", up_s);
            if (line_can_fit(l1, utf8_cols(tmp) + utf8_cols(b2))) {
                line_acc(l1, s, INK_NET_UP, false, tmp);
                line_pri(l1, s, b2);
            } else {
                snprintf(tmp, sizeof(tmp), " %s ", up_s);
                if (line_can_fit(l1, utf8_cols(tmp) + utf8_cols(b1))) {
                    line_acc(l1, s, INK_NET_UP, false, tmp);
                    line_pri(l1, s, b1);
                }
            }
        } else {
            format_rate(s->snap.net_down, b1, sizeof(b1));
            if (line_can_fit(l1, utf8_cols(tmp) + utf8_cols(b1))) {
                line_acc(l1, s, INK_NET, false, tmp);
                line_pri(l1, s, b1);
            }
            format_rate(s->snap.net_up, b1, sizeof(b1));
            snprintf(tmp, sizeof(tmp), " %s ", up_s);
            if (line_can_fit(l1, utf8_cols(tmp) + utf8_cols(b1))) {
                line_acc(l1, s, INK_NET_UP, false, tmp);
                line_pri(l1, s, b1);
            }
        }
    }
    Line *l2 = panel_add_line(p, inner_w);
    if (l2) {
        snprintf(tmp, sizeof(tmp), "session %s ", dn);
        line_append_kv(l2, s, tmp, format_bytes(s->snap.net_sess_down, b1, sizeof(b1)), false, 0, false);
        snprintf(tmp, sizeof(tmp), "  %s ", up_s);
        line_append_kv(l2, s, tmp, format_bytes(s->snap.net_sess_up, b1, sizeof(b1)), false, 0, false);
    }
    if (detailed) panel_add_spark_line(p, s, &s->net_history, INK_NET, inner_w, s->interval_s, s->ascii ? " v" : " ↓");
    add_iface_line(p, s, "Eth", s->snap.eth_name, s->snap.eth_ip, s->snap.eth_down, s->snap.eth_up, inner_w);
    add_iface_line(p, s, "Wi-Fi", s->snap.wifi_name, s->snap.wifi_ip, s->snap.wifi_down, s->snap.wifi_up, inner_w);
}

static void append_smart_status(Line *line, const TuiState *s) {
    int64_t status = s->snap.smart_status_ok;
    bool warning = status == 0;
    line_acc(line, s, warning ? INK_RED : INK_TEXT, warning, format_smart_status(status));
}

static void build_disk(Panel *p, const TuiState *s, bool detailed, int64_t inner_w) {
    panel_init(p, "Disk", "used incl. purgeable", INK_DISK);
    char b1[32], b2[32], tmp[128];

    /* 1. I/O throughput */
    Line *l1 = panel_add_line(p, inner_w);
    if (l1) {
        pad_left(format_rate(s->snap.disk_read, b1, sizeof(b1)), 11, b2, sizeof(b2));
        if (line_can_fit(l1, 10 + utf8_cols(b2))) {
            line_dim(l1, s, "I/O  read ");
            line_pri(l1, s, b2);
            pad_left(format_rate(s->snap.disk_write, b1, sizeof(b1)), 11, b2, sizeof(b2));
            if (!line_append_kv(l1, s, "  write ", b2, true, INK_TEXT, true))
                line_append_kv(l1, s, "  write ", b1, true, INK_TEXT, true);
        } else {
            line_dim(l1, s, "I/O ");
            line_append_kv(l1, s, "R ", b1, true, INK_TEXT, true);
            format_rate(s->snap.disk_write, b1, sizeof(b1));
            line_append_kv(l1, s, " W ", b1, true, INK_TEXT, true);
        }
    }
    /* 2. Storage capacity */
    int64_t rpm = permille_of(s->snap.root_used, s->snap.root_total);
    snprintf(tmp, sizeof(tmp), "%s / %s",
        format_bytes(s->snap.root_used, b1, sizeof(b1)),
        format_bytes(s->snap.root_total, b2, sizeof(b2)));
    panel_add_bar_line(p, s, "Storage ", rpm, storage_hex(rpm), tmp, inner_w > 30 ? inner_w - 30 : 8, inner_w);

    Line *l3 = panel_add_line(p, inner_w);
    if (l3) {
        line_append_kv(l3, s, "avail ", format_bytes(s->snap.root_avail, b1, sizeof(b1)), false, 0, false);
        snprintf(tmp, sizeof(tmp), "%s / %s",
            format_bytes(s->snap.disk_sess_read, b1, sizeof(b1)),
            format_bytes(s->snap.disk_sess_write, b2, sizeof(b2)));
        line_append_kv(l3, s, "  session ", tmp, false, 0, false);
    }
    /* 3. Health (SMART, Life, errors) */
    Line *l4 = panel_add_line(p, inner_w);
    if (l4) {
        format_whole_percent(s->snap.smart_wear_remaining, b1, sizeof(b1));
        format_count(s->snap.smart_media_errors, b2, sizeof(b2));
        line_dim(l4, s, "SMART ");
        append_smart_status(l4, s);
        line_append_kv(l4, s, "  Life ", b1, false, 0, false);
        line_append_kv(l4, s, "  errors ", b2, false, 0, false);
        if (s->snap.smart_model[0]) {
            snprintf(tmp, sizeof(tmp), "  %s", s->snap.smart_model);
            if (line_can_fit(l4, utf8_cols(tmp))) line_dim(l4, s, tmp);
        }
    }
    if (detailed) {
        Line *l5 = panel_add_line(p, inner_w);
        if (l5) {
            format_whole_percent(s->snap.smart_percentage_used, b1, sizeof(b1));
            line_append_kv(l5, s, "wear ", b1, false, 0, false);
            format_whole_percent(s->snap.smart_spare, b1, sizeof(b1));
            format_whole_percent(s->snap.smart_spare_threshold, b2, sizeof(b2));
            snprintf(tmp, sizeof(tmp), "%s (thr %s)", b1, b2);
            line_append_kv(l5, s, "  spare ", tmp, false, 0, false);
        }
        /* 4. Lifetime statistics */
        Line *l6 = panel_add_line(p, inner_w);
        if (l6) {
            line_append_kv(l6, s, "written ", format_tb_x100(s->snap.smart_written_tb_x100, b1, sizeof(b1)), false, 0, false);
            line_append_kv(l6, s, "  read ", format_tb_x100(s->snap.smart_read_tb_x100, b1, sizeof(b1)), false, 0, false);
            line_append_kv(l6, s, "  temp ", format_temp_x10(s->snap.smart_temp_c_x10, s->ascii, b1, sizeof(b1)), false, 0, false);
        }
    }
}

static void build_thermal(Panel *p, const TuiState *s, bool detailed, int64_t inner_w) {
    panel_init(p, "Thermal*", s->ascii ? "scale 0-100 C" : "scale 0–100 °C", INK_THERM);
    if (s->snap.thermal_state >= 0)
        snprintf(p->note, sizeof(p->note), "%s  scale 0-100 C", format_thermal_state(s->snap.thermal_state));
    int64_t bw = inner_w > 25 ? inner_w - 25 : 8;
    char b1[32], b2[32], fan[48];
    panel_add_bar_line(p, s, "P-Core  ", s->snap.temp_p, temp_hex(s->snap.temp_p),
        pad_left(format_temp_x10(s->snap.temp_p, s->ascii, b1, sizeof(b1)), 7, b2, sizeof(b2)), bw, inner_w);
    panel_add_bar_line(p, s, "E-Core  ", s->snap.temp_e, temp_hex(s->snap.temp_e),
        pad_left(format_temp_x10(s->snap.temp_e, s->ascii, b1, sizeof(b1)), 7, b2, sizeof(b2)), bw, inner_w);
    panel_add_bar_line(p, s, "GPU     ", s->snap.temp_gpu, temp_hex(s->snap.temp_gpu),
        pad_left(format_temp_x10(s->snap.temp_gpu, s->ascii, b1, sizeof(b1)), 7, b2, sizeof(b2)), bw, inner_w);
    panel_add_bar_line(p, s, "SoC Die ", s->snap.temp_soc, temp_hex(s->snap.temp_soc),
        pad_left(format_temp_x10(s->snap.temp_soc, s->ascii, b1, sizeof(b1)), 7, b2, sizeof(b2)), bw, inner_w);
    if (detailed) {
        Line *l = panel_add_line(p, inner_w);
        if (l) {
            line_append_kv(l, s, "PMU2 ", format_temp_x10(s->snap.temp_pmu2, s->ascii, b1, sizeof(b1)), false, 0, false);
            line_append_kv(l, s, "  SSD ", format_temp_x10(s->snap.temp_ssd, s->ascii, b1, sizeof(b1)), false, 0, false);
        }
    }
    if (s->snap.fan_rpm < 0) snprintf(fan, sizeof(fan), "--");
    else if (s->snap.fan_max > 0) snprintf(fan, sizeof(fan), "%" PRId64 " / %" PRId64 " RPM", s->snap.fan_rpm, s->snap.fan_max);
    else snprintf(fan, sizeof(fan), "%" PRId64 " RPM", s->snap.fan_rpm);
    panel_add_bar_line(p, s, "Fan     ", permille_of(s->snap.fan_rpm, s->snap.fan_max), INK_THERM, fan, bw, inner_w);
}

static void build_power(Panel *p, const TuiState *s, bool detailed, int64_t inner_w) {
    panel_init(p, "Power", "bars: share of SoC*", INK_POWER);
    if (s->snap.low_power_mode >= 0 && inner_w >= 48)
        snprintf(p->note, sizeof(p->note), "bars: share of SoC*  low power %s",
                 format_low_power_mode(s->snap.low_power_mode));
    char b1[32];
    Line *l1 = panel_add_line(p, inner_w);
    if (l1) {
        line_append_kv(l1, s, "System ", format_watts_mw(s->snap.power_system, b1, sizeof(b1)), true, INK_TEXT, true);
        line_append_kv(l1, s, "  Adapter ", format_watts_mw(s->snap.power_adapter, b1, sizeof(b1)), true, INK_TEXT, true);
        line_append_kv(l1, s, "  SoC* ", format_watts_mw(s->snap.soc_package, b1, sizeof(b1)), true, INK_TEXT, true);
    }
    if (detailed) {
        int64_t pwr_cadence = s->interval_s > THERMAL_MIN_SECONDS ? s->interval_s : THERMAL_MIN_SECONDS;
        panel_add_spark_line(p, s, &s->power_history, INK_POWER, inner_w, pwr_cadence, "");
    }
    int64_t bw = inner_w > 24 ? inner_w - 24 : 8;
    panel_add_bar_line(p, s, "CPU    ", permille_of(s->snap.soc_cpu, s->snap.soc_package), INK_POWER, format_watts_mw(s->snap.soc_cpu, b1, sizeof(b1)), bw, inner_w);
    panel_add_bar_line(p, s, "GPU    ", permille_of(s->snap.soc_gpu, s->snap.soc_package), INK_POWER, format_watts_mw(s->snap.soc_gpu, b1, sizeof(b1)), bw, inner_w);
    if (detailed) {
        panel_add_bar_line(p, s, "ANE    ", permille_of(s->snap.soc_ane, s->snap.soc_package), INK_POWER, format_watts_mw(s->snap.soc_ane, b1, sizeof(b1)), bw, inner_w);
        panel_add_bar_line(p, s, "DRAM   ", permille_of(s->snap.soc_dram, s->snap.soc_package), INK_POWER, format_watts_mw(s->snap.soc_dram, b1, sizeof(b1)), bw, inner_w);
        if (s->snap.soc_dcs >= 0)
            panel_add_bar_line(p, s, "DCS    ", permille_of(s->snap.soc_dcs, s->snap.soc_package), INK_POWER, format_watts_mw(s->snap.soc_dcs, b1, sizeof(b1)), bw, inner_w);
    }
}

/* Columns borrow panel lines for one frame. NULL represents a blank row. */
static Panel g_panels[7];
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

static void add_panel(Column *col, Panel *panel, const TuiState *s, int64_t width, bool gap) {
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
        line_dim(h, s, panel->note);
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

static void append_compact_temp(Line *l, const TuiState *s, const char *prefix, int64_t x10) {
    char tb[24], full[32];
    compact_temp(x10, s->ascii, tb, sizeof(tb));
    const char *mark = x10 >= 850 ? "!" : (x10 >= 700 ? "*" : "");
    snprintf(full, sizeof(full), "%s%s", tb, mark);
    if (!line_can_fit(l, utf8_cols(prefix) + utf8_cols(full))) return;
    line_dim(l, s, prefix);
    bool hot = x10 >= 700;
    line_acc(l, s, hot ? temp_hex(x10) : INK_TEXT, hot, full);
}

/* Only use spare rows. Existing readings keep priority on small terminals. */
static void add_details(Panel *memory, Panel *network, Panel *power,
                        const TuiState *s, int64_t width, int64_t left_room, int64_t right_room) {
    const Snapshot *v = &s->snap;
    char buf[32];
    if (left_room > 0 && v->vm.pageouts >= 0) {
        Line *line = panel_add_line(memory, width);
        if (line) {
            line_append_kv(line, s, "pageouts ", format_count(v->vm.pageouts, buf, sizeof(buf)), false, 0, false);
            line_append_kv(line, s, "  comp ", format_count(v->vm.compressions, buf, sizeof(buf)), false, 0, false);
            line_append_kv(line, s, "  decomp ", format_count(v->vm.decompressions, buf, sizeof(buf)), false, 0, false);
            left_room--;
        }
    }
    const WifiRadio *wifi = &v->radio;
    if (left_room > 0 && (wifi->rssi || wifi->noise || wifi->channel || wifi->phy[0])) {
        Line *line = panel_add_line(network, width);
        if (line) {
            line_dim(line, s, "Wi-Fi");
            if (wifi->rssi) {
                snprintf(buf, sizeof(buf), "%d dBm", wifi->rssi);
                line_append_kv(line, s, " RSSI ", buf, false, 0, false);
            }
            if (wifi->noise) {
                snprintf(buf, sizeof(buf), "%d dBm", wifi->noise);
                line_append_kv(line, s, " noise ", buf, false, 0, false);
            }
            if (wifi->channel)
                line_append_kv(line, s, " ch ", format_count(wifi->channel, buf, sizeof(buf)), false, 0, false);
            if (wifi->phy[0]) line_append_kv(line, s, " ", wifi->phy, false, 0, false);
        }
    }
    if (right_room > 0 && (v->power_source[0] || v->adapter_rating > 0)) {
        Line *line = panel_add_line(power, width);
        if (line) {
            if (v->power_source[0]) line_append_kv(line, s, "Source ", v->power_source, false, 0, false);
            if (v->adapter_rating > 0) {
                snprintf(buf, sizeof(buf), "%" PRId64 " W", v->adapter_rating);
                line_append_kv(line, s, line->cols ? "  Rated " : "Rated ", buf, false, 0, false);
            }
        }
    }
}

static void build_header_line(Line *hdr, const TuiState *s, int64_t content_w, const char *meta) {
    const char *sep = s->ascii ? " | " : " · ";
    const char *dot = s->ascii ? "*" : "●";
    uint32_t dot_hex = s->paused ? INK_AMBER : INK_LIVE;
    char dstr[16];
    snprintf(dstr, sizeof(dstr), "%s ", dot);
    line_init(hdr, content_w);
    line_acc(hdr, s, dot_hex, true, dstr);
    line_acc(hdr, s, INK_CPU, true, "M4 Monitor");
    if (s->snap.smart_status_ok == 0)
        line_acc(hdr, s, INK_RED, true, " [SMART WARNING]");
    if (s->paused) line_acc(hdr, s, INK_AMBER, true, " [PAUSED]");
    const char *identity[] = {s->snap.chip, s->snap.model, s->snap.os};
    for (size_t i = 0; i < 3; i++) {
        if (!identity[i][0]) continue;
        const char *prefix = i == 2 ? "  macOS " : "  ";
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
    char fright[64], tmp[32];
    if (s->paused) snprintf(fright, sizeof(fright), "paused");
    else snprintf(fright, sizeof(fright), "refresh %" PRId64 "s%stherm/power >=%ds", s->interval_s, sep, THERMAL_MIN_SECONDS);

    line_init(ftr, content_w);
    snprintf(tmp, sizeof(tmp), " quit%s", sep); line_acc(ftr, s, INK_KEY, true, "q"); line_dim(ftr, s, tmp);
    snprintf(tmp, sizeof(tmp), " %s%s", mode_hint, sep); line_acc(ftr, s, INK_KEY, true, "c"); line_dim(ftr, s, tmp);
    snprintf(tmp, sizeof(tmp), " %s%s", phint, sep); line_acc(ftr, s, INK_KEY, true, "space"); line_dim(ftr, s, tmp);
    line_acc(ftr, s, INK_KEY, true, "+/-"); line_dim(ftr, s, " interval");

    int64_t fgap = content_w - ftr->cols - utf8_cols(fright);
    if (fgap <= 1 && !s->paused) {
        snprintf(fright, sizeof(fright), "refresh %" PRId64 "s", s->interval_s);
        fgap = content_w - ftr->cols - utf8_cols(fright);
    }
    const char *legend = "  * unverified";
    if (fgap > utf8_cols(legend) + 1 && (s->mode & SAMPLE_THERMAL)) {
        line_dim(ftr, s, legend);
        fgap -= utf8_cols(legend);
    }
    if (fgap > 1) {
        line_append_spaces(ftr, fgap);
        line_dim(ftr, s, fright);
    }
}

static void compact_capacity(Line *line, const TuiState *s, int64_t usage, uint32_t ink,
                             int64_t bar_width, int64_t used, int64_t total) {
    char a[32], b[32], value[80];
    if (bar_width > 0) line_bar(line, s, usage, ink, bar_width);
    if (line->max_cols >= 96) {
        pad_left(format_percent_x10(usage, a, sizeof(a)), 6, b, sizeof(b));
        line_pri(line, s, b);
        line_append_spaces(line, 1);
    }
    snprintf(value, sizeof(value), " %s / %s",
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
    char load[48], up[32], meta[128], b1[32], b2[32], tmp[128], lbl[48];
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
        line_acc(r_cpu, s, INK_CPU, true, "CPU     ");
        if (inner_w >= 26) line_bar(r_cpu, s, s->snap.cpu_x10, INK_CPU, bar_w);
        snprintf(tmp, sizeof(tmp), " %s", pad_left(format_percent_x10(s->snap.cpu_x10, b1, sizeof(b1)), 5, b2, sizeof(b2)));
        line_pri(r_cpu, s, tmp);
        if (inner_w >= 96) line_append_spaces(r_cpu, 2);
        if (s->snap.p_cores > 0 || s->snap.e_cores > 0) {
            pad_left(format_percent_x10(s->snap.cpu_p_x10, b1, sizeof(b1)), 5, b2, sizeof(b2));
            line_append_kv(r_cpu, s, "  P:", b2, false, 0, false);
            pad_left(format_percent_x10(s->snap.cpu_e_x10, b1, sizeof(b1)), 5, b2, sizeof(b2));
            line_append_kv(r_cpu, s, " E:", b2, false, 0, false);
        } else {
            snprintf(tmp, sizeof(tmp), "  (%" PRId64 " CPUs)", s->snap.cpus);
            if (line_can_fit(r_cpu, utf8_cols(tmp))) line_dim(r_cpu, s, tmp);
        }
    }
    /* 2. GPU */
    Line *r_gpu = panel_add_line(card, inner_w);
    if (r_gpu) {
        line_acc(r_gpu, s, INK_GPU, true, "GPU     ");
        if (inner_w >= 26) line_bar(r_gpu, s, s->snap.gpu_x10, INK_GPU, bar_w);
        snprintf(tmp, sizeof(tmp), " %s", pad_left(format_percent_x10(s->snap.gpu_x10, b1, sizeof(b1)), 5, b2, sizeof(b2)));
        line_pri(r_gpu, s, tmp);
        if (inner_w >= 96) line_append_spaces(r_gpu, 2);
        if (s->snap.gpu_renderer_x10 >= 0 || s->snap.gpu_tiler_x10 >= 0) {
            pad_left(format_percent_x10(s->snap.gpu_renderer_x10, b1, sizeof(b1)), 5, b2, sizeof(b2));
            line_append_kv(r_gpu, s, "  R:", b2, false, 0, false);
            pad_left(format_percent_x10(s->snap.gpu_tiler_x10, b1, sizeof(b1)), 5, b2, sizeof(b2));
            line_append_kv(r_gpu, s, " T:", b2, false, 0, false);
        }
        if (s->snap.gpu_mem_in_use >= 0 && inner_w >= 58) {
            snprintf(lbl, sizeof(lbl), "%smem ", sep);
            line_append_kv(r_gpu, s, lbl, format_bytes(s->snap.gpu_mem_in_use, b1, sizeof(b1)), false, 0, false);
        }
    }
    /* 3. Memory */
    Line *r_mem = panel_add_line(card, inner_w);
    if (r_mem) {
        int64_t mem_pm = permille_of(s->snap.mem_used, s->snap.total_memory);
        line_acc(r_mem, s, INK_MEM, true, "Memory  ");
        compact_capacity(r_mem, s, mem_pm, INK_MEM, inner_w >= 34 ? bar_w : 0,
                         s->snap.mem_used, s->snap.total_memory);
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
        line_acc(r_net, s, INK_NET, true, "Network ");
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
                snprintf(tmp, sizeof(tmp), "%s ", dn); line_acc(r_net, s, INK_NET, false, tmp);
                line_pri(r_net, s, ed);
                snprintf(tmp, sizeof(tmp), " %s ", up_s); line_acc(r_net, s, INK_NET_UP, false, tmp);
                line_pri(r_net, s, eu);
                snprintf(tmp, sizeof(tmp), "%sWi-Fi ", sep); line_dim(r_net, s, tmp);
                snprintf(tmp, sizeof(tmp), "%s ", dn); line_acc(r_net, s, INK_NET, false, tmp);
                line_pri(r_net, s, wd);
                snprintf(tmp, sizeof(tmp), " %s ", up_s); line_acc(r_net, s, INK_NET_UP, false, tmp);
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
                snprintf(tmp, sizeof(tmp), "%s ", dn); line_acc(r_net, s, INK_NET, false, tmp);
                line_pri(r_net, s, td);
                snprintf(tmp, sizeof(tmp), "  %s ", up_s); line_acc(r_net, s, INK_NET_UP, false, tmp);
                line_pri(r_net, s, tu);
            } else {
                snprintf(lbl, sizeof(lbl), "%s ", dn);
                if (line_can_fit(r_net, utf8_cols(lbl) + utf8_cols(td))) {
                    line_acc(r_net, s, INK_NET, false, lbl);
                    line_pri(r_net, s, td);
                }
                snprintf(lbl, sizeof(lbl), " %s ", up_s);
                if (line_can_fit(r_net, utf8_cols(lbl) + utf8_cols(tu))) {
                    line_acc(r_net, s, INK_NET_UP, false, lbl);
                    line_pri(r_net, s, tu);
                }
            }
        }
    }
    /* 5. Disk */
    Line *r_dsk = panel_add_line(card, inner_w);
    if (r_dsk) {
        int64_t rpm = permille_of(s->snap.root_used, s->snap.root_total);
        line_acc(r_dsk, s, INK_DISK, true, "Disk    ");
        compact_capacity(r_dsk, s, rpm, storage_hex(rpm), inner_w >= 38 ? bar_w : 0,
                         s->snap.root_used, s->snap.root_total);
        char dr[32], dw[32], full_io[96], short_io[96];
        format_rate(s->snap.disk_read, dr, sizeof(dr));
        format_rate(s->snap.disk_write, dw, sizeof(dw));
        snprintf(full_io, sizeof(full_io), "%sread %s write %s", sep, dr, dw);
        snprintf(short_io, sizeof(short_io), "%sR %s W %s", sep, dr, dw);
        if (line_can_fit(r_dsk, utf8_cols(full_io))) {
            snprintf(lbl, sizeof(lbl), "%sread ", sep);
            line_dim(r_dsk, s, lbl); line_val(r_dsk, s, dr);
            line_dim(r_dsk, s, " write "); line_val(r_dsk, s, dw);
        } else if (line_can_fit(r_dsk, utf8_cols(short_io))) {
            snprintf(lbl, sizeof(lbl), "%sR ", sep);
            line_dim(r_dsk, s, lbl); line_val(r_dsk, s, dr);
            line_dim(r_dsk, s, " W "); line_val(r_dsk, s, dw);
        } else {
            snprintf(lbl, sizeof(lbl), "%sread ", sep);
            line_append_kv(r_dsk, s, lbl, dr, false, 0, false);
        }
    }
    /* 6. Thermal + Fan */
    Line *r_thm = panel_add_line(card, inner_w);
    if (r_thm) {
        line_acc(r_thm, s, INK_THERM, true, "Thermal*");
        append_compact_temp(r_thm, s, " P ", s->snap.temp_p);
        snprintf(tmp, sizeof(tmp), "%sE ", sep); append_compact_temp(r_thm, s, tmp, s->snap.temp_e);
        snprintf(tmp, sizeof(tmp), "%sGPU ", sep); append_compact_temp(r_thm, s, tmp, s->snap.temp_gpu);
        snprintf(tmp, sizeof(tmp), "%sSoC ", sep); append_compact_temp(r_thm, s, tmp, s->snap.temp_soc);
        if (s->snap.fan_rpm < 0) snprintf(b1, sizeof(b1), "--");
        else snprintf(b1, sizeof(b1), "%" PRId64 " RPM", s->snap.fan_rpm);
        snprintf(lbl, sizeof(lbl), "%sFan ", sep);
        line_append_kv(r_thm, s, lbl, b1, false, 0, false);
        if (s->snap.thermal_state >= 0)
            line_append_kv(r_thm, s, sep, format_thermal_state(s->snap.thermal_state), false, 0, false);
    }
    /* 7. Power */
    Line *r_pwr = panel_add_line(card, inner_w);
    if (r_pwr) {
        line_acc(r_pwr, s, INK_POWER, true, "Power   ");
        line_append_kv(r_pwr, s, "System ", format_watts_mw(s->snap.power_system, b1, sizeof(b1)), true, INK_TEXT, true);
        snprintf(lbl, sizeof(lbl), "%sSoC* ", sep);
        line_append_kv(r_pwr, s, lbl, format_watts_mw(s->snap.soc_package, b1, sizeof(b1)), true, INK_TEXT, true);
        if (s->snap.soc_package >= 0) {
            char cp[24], gp[24], detail[72];
            format_watts_mw(s->snap.soc_cpu, cp, sizeof(cp));
            format_watts_mw(s->snap.soc_gpu, gp, sizeof(gp));
            snprintf(detail, sizeof(detail), " (CPU %s GPU %s)", cp, gp);
            if (line_can_fit(r_pwr, utf8_cols(detail))) {
                line_dim(r_pwr, s, " (CPU "); line_val(r_pwr, s, cp);
                line_dim(r_pwr, s, " GPU "); line_val(r_pwr, s, gp);
                line_dim(r_pwr, s, ")");
            }
        }
    }
    /* 8. SMART */
    Line *r_smt = panel_add_line(card, inner_w);
    if (r_smt) {
        format_whole_percent(s->snap.smart_wear_remaining, b1, sizeof(b1));
        line_acc(r_smt, s, INK_DISK, true, "SMART   ");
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
            "diag mask 0x%x (compact): net %" PRId64 "ms disk %" PRId64 "ms therm %" PRId64 "ms gpu %" PRId64 "ms smart %" PRId64 "ms wake %" PRId64 " tick %" PRIu64,
            (unsigned)s->mode, s->net_ms, s->disk_ms, s->therm_ms, s->gpu_ms, s->smart_ms, s->wake_count, s->ticks);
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

    bool expanded = wide && detailed && s->snap.core_count <= 10;
    build_cpu(&g_panels[0], s, detailed, tall, expanded, inner_w);
    build_gpu(&g_panels[1], s, detailed, expanded, inner_w);
    build_memory(&g_panels[2], s, detailed, inner_w);
    build_network(&g_panels[3], s, detailed, inner_w);
    build_disk(&g_panels[4], s, detailed, inner_w);
    build_thermal(&g_panels[5], s, detailed, inner_w);
    build_power(&g_panels[6], s, detailed, inner_w);

    if (wide && detailed) {
        /* Each column has one heading per panel and a gap between panels. */
        int64_t left_room = body_budget - 7, right_room = body_budget - 5;
        for (int i = 0; i < 4; i++) left_room -= (int64_t)g_panels[i].count;
        for (int i = 4; i < 7; i++) right_room -= (int64_t)g_panels[i].count;
        add_details(&g_panels[2], &g_panels[3], &g_panels[6], s, inner_w, left_room, right_room);
    }
    Column left = {0}, right = {0};
    for (int i = 0; i < 7; i++)
        add_panel(wide && i >= 4 ? &right : &left, &g_panels[i], s, inner_w, wide || detailed);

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
    build_footer_line(&ftr, s, content_w, "compact");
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
            "diag mask 0x%x: net %" PRId64 "ms disk %" PRId64 "ms therm %" PRId64 "ms gpu %" PRId64 "ms smart %" PRId64 "ms classify x%" PRId64 " ip x%" PRId64 " wake %" PRId64 " tick %" PRIu64,
            (unsigned)s->mode, s->net_ms, s->disk_ms, s->therm_ms, s->gpu_ms, s->smart_ms,
            s->classify_count, s->ip_count, s->wake_count, s->ticks);
        line_dim(&dl, s, dbuf);
        sb_putn(frame, dl.raw, dl.len);
        sb_puts(frame, "\x1b[0m\x1b[K");
    }
    sb_puts(frame, "\x1b[J\x1b[?2026l");
}

static void refresh_tui_state(TuiState *s) {
    s->snap = sample_live(s->mode, false);
    if (s->diag) {
        s->gpu_ms = probe_diag_gpu_ms();
        s->smart_ms = probe_diag_smart_ms();
        s->therm_ms = probe_diag_therm_ms();
        s->net_ms = probe_diag_net_ms();
        s->disk_ms = probe_diag_disk_ms();
        s->classify_count = probe_diag_classify_count();
        s->ip_count = probe_diag_ip_count();
        s->wake_count = probe_diag_wake_count();
    }
    history_push(&s->history, spark_char(s->snap.cpu_x10));
    history_push(&s->gpu_history, spark_char(s->snap.gpu_x10));
    history_push(&s->net_history, spark_rate_char(s->snap.net_down));
    int64_t therm_seq = probe_diag_therm_seq();
    if (therm_seq != s->last_therm_seq) {
        s->last_therm_seq = therm_seq;
        history_push(&s->power_history, spark_power_char(s->snap.power_system));
    }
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
            if (rem <= 0) {
                state.last_refresh_ms = now;
                next_early_ms = 0;
                refresh_tui_state(&state);
                state.ticks++;
                dirty = true;
                continue;
            }
            wait_ms = rem;
        }

        int64_t key = term_poll_key(wait_ms);
        if (key == -2) break;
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
