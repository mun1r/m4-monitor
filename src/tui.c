/* Zero-allocation ANSI TUI renderer and interactive loop in C11.
 * Uses fixed-capacity buffers exclusively: 0 malloc/free calls per frame. */
#include "tui.h"
#include "sampler.h"
#include "term.h"
#include <errno.h>
#include <unistd.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Neutral canvas + sensor accents + semantic status tokens (WCAG 2.2 AA).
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
    MINT, LILAC, AMBER, SKY, CORAL,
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

#define INK_256(d, l) \
    { "\x1b[38;5;" #d "m", "\x1b[1;38;5;" #d "m", "\x1b[38;5;" #l "m", "\x1b[1;38;5;" #l "m" }

#define INK_16(d, l) \
    { "\x1b[" #d "m", "\x1b[1;" #d "m", "\x1b[" #l "m", "\x1b[1;" #l "m" }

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
    [MINT] = INK_DEF(107,229,188,0,113,79),
    [LILAC] = INK_DEF(189,154,255,117,70,187),
    [AMBER] = INK_DEF(249,197,124,151,84,0),
    [SKY] = INK_DEF(128,191,255,25,95,158),
    [CORAL] = INK_DEF(255,153,131,185,45,22),
};

static const InkEntry g_palette_256[INK_COUNT] = {
    [INK_BORDER]      = INK_256(103, 102),
    [INK_TRACK]       = INK_256(60,  102),
    [INK_KEY]         = INK_256(189, 234),
    [INK_TEXT]        = INK_256(189, 234),
    [INK_MUTED]       = INK_256(146, 240),
    [INK_ACCENT]      = INK_256(111,  26),
    [INK_ACCENT_SOFT] = INK_256(117,  31),
    [INK_OK]          = INK_256(150,  28),
    [INK_WARN]        = INK_256(179, 130),
    [INK_CRIT]        = INK_256(210, 161),
    [MINT] = INK_256(79,29),
    [LILAC] = INK_256(141,97),
    [AMBER] = INK_256(222,130),
    [SKY] = INK_256(111,25),
    [CORAL] = INK_256(210,124),
};

static const InkEntry g_palette_16[INK_COUNT] = {
    [INK_BORDER]      = INK_16(90, 90),
    [INK_TRACK]       = INK_16(90, 90),
    [INK_KEY]         = INK_16(97, 30),
    [INK_TEXT]        = INK_16(37, 30),
    [INK_MUTED]       = INK_16(90, 90),
    [INK_ACCENT]      = INK_16(94, 34),
    [INK_ACCENT_SOFT] = INK_16(96, 36),
    [INK_OK]          = INK_16(92, 32),
    [INK_WARN]        = INK_16(93, 33),
    [INK_CRIT]        = INK_16(91, 31),
    [MINT] = INK_16(92,32),
    [LILAC] = INK_16(95,35),
    [AMBER] = INK_16(93,33),
    [SKY] = INK_16(94,34),
    [CORAL] = INK_16(91,31),
};

static const char *ink_escape(uint32_t id, bool bold, bool light, ColorDepth depth) {
    if (id >= INK_COUNT) return NULL;
    const InkEntry *pal = depth == COLOR_256 ? g_palette_256
                        : (depth == COLOR_16 ? g_palette_16 : g_palette);
    const InkEntry *e = &pal[id];
    if (light) return bold ? e->light_bold : e->light;
    return bold ? e->dark_bold : e->dark;
}

ColorDepth detect_color_depth(const char *colorterm, const char *term_program, const char *term) {
    if (colorterm && (strstr(colorterm, "truecolor") || strstr(colorterm, "24bit")))
        return COLOR_TRUECOLOR;
    if (term && strstr(term, "direct"))
        return COLOR_TRUECOLOR;
    if (term_program) {
        static const char *const tc_terms[] = {
            "Apple_Terminal", "iTerm.app", "WezTerm", "ghostty", "kitty",
            "Alacritty", "vscode", "Hyper", "Tabby", "WarpTerminal"
        };
        for (size_t i = 0; i < sizeof(tc_terms) / sizeof(tc_terms[0]); i++) {
            if (strcmp(term_program, tc_terms[i]) == 0) return COLOR_TRUECOLOR;
        }
    }
    if (term && strstr(term, "256color")) return COLOR_256;
    return COLOR_16;
}

static uint32_t utf8_decode_cp(const char *s, size_t len, size_t *step) {
    unsigned char c0 = (unsigned char)s[0];
    if (c0 < 0x80U) { *step = 1; return c0; }
    if ((c0 & 0xE0U) == 0xC0U && len >= 2 &&
        ((unsigned char)s[1] & 0xC0U) == 0x80U) {
        *step = 2;
        return ((uint32_t)(c0 & 0x1FU) << 6) | (uint32_t)((unsigned char)s[1] & 0x3FU);
    }
    if ((c0 & 0xF0U) == 0xE0U && len >= 3 &&
        ((unsigned char)s[1] & 0xC0U) == 0x80U &&
        ((unsigned char)s[2] & 0xC0U) == 0x80U) {
        *step = 3;
        return ((uint32_t)(c0 & 0x0FU) << 12) |
               ((uint32_t)((unsigned char)s[1] & 0x3FU) << 6) |
               (uint32_t)((unsigned char)s[2] & 0x3FU);
    }
    if ((c0 & 0xF8U) == 0xF0U && len >= 4 &&
        ((unsigned char)s[1] & 0xC0U) == 0x80U &&
        ((unsigned char)s[2] & 0xC0U) == 0x80U &&
        ((unsigned char)s[3] & 0xC0U) == 0x80U) {
        *step = 4;
        return ((uint32_t)(c0 & 0x07U) << 18) |
               ((uint32_t)((unsigned char)s[1] & 0x3FU) << 12) |
               ((uint32_t)((unsigned char)s[2] & 0x3FU) << 6) |
               (uint32_t)((unsigned char)s[3] & 0x3FU);
    }
    *step = 1;
    return c0;
}

static int64_t cp_display_width(uint32_t cp) {
    if (cp < 0x20U || (cp >= 0x7FU && cp < 0xA0U)) return 0;
    if ((cp >= 0x0300U && cp <= 0x036FU) ||
        (cp >= 0x1AB0U && cp <= 0x1AFFU) ||
        (cp >= 0x1DC0U && cp <= 0x1DFFU) ||
        (cp >= 0x200BU && cp <= 0x200FU) ||
        (cp >= 0x20D0U && cp <= 0x20FFU) ||
        (cp >= 0xFE00U && cp <= 0xFE0FU) ||
        (cp >= 0xFE20U && cp <= 0xFE2FU) ||
        cp == 0xFEFFU)
        return 0;
    if ((cp >= 0x1100U && cp <= 0x115FU) ||
        (cp >= 0x2E80U && cp <= 0x303EU) ||
        (cp >= 0x3040U && cp <= 0xA4CFU) ||
        (cp >= 0xAC00U && cp <= 0xD7A3U) ||
        (cp >= 0xF900U && cp <= 0xFAFFU) ||
        (cp >= 0xFE10U && cp <= 0xFE19U) ||
        (cp >= 0xFE30U && cp <= 0xFE6FU) ||
        (cp >= 0xFF01U && cp <= 0xFF60U) ||
        (cp >= 0xFFE0U && cp <= 0xFFE6U) ||
        (cp >= 0x1F300U && cp <= 0x1FAFFU) ||
        (cp >= 0x20000U && cp <= 0x3FFFDU))
        return 2;
    return 1;
}

static int64_t utf8_cols_n(const char *s, size_t len) {
    int64_t n = 0;
    size_t i = 0;
    while (i < len) {
        size_t step = 0;
        uint32_t cp = utf8_decode_cp(s + i, len - i, &step);
        n += cp_display_width(cp);
        i += step;
    }
    return n;
}

static int64_t utf8_cols(const char *s) {
    return s ? utf8_cols_n(s, strlen(s)) : 0;
}

static size_t utf8_take_cols_len(const char *s, size_t len, int64_t max_cols) {
    if (max_cols <= 0) return 0;
    int64_t cols = 0;
    size_t i = 0;
    while (i < len) {
        size_t step = 0;
        uint32_t cp = utf8_decode_cp(s + i, len - i, &step);
        int64_t w = cp_display_width(cp);
        if (w > 0 && cols + w > max_cols) break;
        cols += w;
        i += step;
    }
    return i;
}

static int64_t permille_of(int64_t part, int64_t total) {
    if (part < 0 || total <= 0) return -1;
    if (part >= total) return 1000;
    if (part <= INT64_MAX / 1000) return part * 1000 / total;
    int64_t p = (int64_t)(((double)part * 1000.0) / (double)total);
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

static int64_t bar_units(int64_t permille, int64_t w, bool ascii) {
    if (permille <= 0) return 0;
    if (ascii) return permille >= 1000 ? w : (permille * w + 500) / 1000;
    int64_t total = w * 8;
    int64_t raw = permille >= 1000 ? total : (permille * total + 500) / 1000;
    return raw == 0 ? 1 : raw;
}

const char *bar_filled(int64_t permille, int64_t width, bool ascii, char *buf, size_t cap) {
    int64_t w = width < 1 ? 1 : width;
    StrBuf sb;
    sb_init(&sb, buf, cap);
    int64_t units = bar_units(permille, w, ascii);
    if (units <= 0) return buf;
    if (ascii) {
        sb_repeat_c(&sb, '#', (size_t)units);
        return buf;
    }
    sb_repeat_s(&sb, "█", (size_t)(units / 8));
    if (units % 8 > 0) sb_puts(&sb, eighth_block(units % 8));
    return buf;
}

const char *bar_empty(int64_t permille, int64_t width, bool ascii, char *buf, size_t cap) {
    int64_t w = width < 1 ? 1 : width;
    int64_t units = bar_units(permille, w, ascii);
    int64_t used = ascii ? units : (units + 7) / 8;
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
#define LINE_BUF_CAP 640
#define LINE_POOL_CAP 96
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

static void line_span(Line *l, bool color, bool light, ColorDepth depth, uint32_t hex, bool bold, bool dim, const char *text) {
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
            const char *esc = ink_escape(hex, bold, light, depth);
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

static inline void line_dim(Line *l, const TuiState *s, const char *t) { line_span(l, s->color, s->light_theme, s->color_depth, INK_MUTED, false, !s->light_theme, t); }
static inline void line_val(Line *l, const TuiState *s, const char *t) { line_span(l, s->color, s->light_theme, s->color_depth, INK_TEXT, false, false, t); }
static inline void line_pri(Line *l, const TuiState *s, const char *t) { line_span(l, s->color, s->light_theme, s->color_depth, INK_TEXT, true, false, t); }
static inline void line_trk(Line *l, const TuiState *s, const char *t) { line_span(l, s->color, s->light_theme, s->color_depth, INK_TRACK, false, !s->light_theme, t); }
static inline void line_acc(Line *l, const TuiState *s, uint32_t hex, bool bold, const char *t) { line_span(l, s->color, s->light_theme, s->color_depth, hex, bold, false, t); }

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

static const char *separator(const TuiState *s) {
    return s->ascii ? " | " : " · ";
}

static void append_detail(Line *line, const TuiState *s, const char *label, const char *value) {
    char prefix[32];
    snprintf(prefix, sizeof(prefix), "%s%s", separator(s), label);
    line_append_kv(line, s, prefix, value, false, 0, false);
}

static void line_bar(Line *l, const TuiState *s, int64_t permille, uint32_t hex, int64_t bar_w) {
    char buf[256];
    if (bar_w < 1) return;
    if (s->ascii || permille < 0) {
        if (permille >= 0) line_acc(l, s, hex, false, bar_filled(permille, bar_w, true, buf, sizeof(buf)));
        line_trk(l, s, bar_track(permille, bar_w, s->ascii, buf, sizeof(buf)));
        return;
    }
    int64_t filled = bar_units(permille, bar_w, true);
    StrBuf bar;
    sb_init(&bar, buf, sizeof(buf));
    if (filled) {
        sb_repeat_s(&bar, "━", (size_t)filled);
        line_acc(l, s, hex, false, buf);
    }
    sb_init(&bar, buf, sizeof(buf));
    sb_repeat_s(&bar, "─", (size_t)(bar_w - filled));
    line_trk(l, s, buf);
}

static Line g_line_pool[LINE_POOL_CAP];
static size_t g_line_pool_used = 0;

static void line_pool_reset(void) { g_line_pool_used = 0; }

static Line *line_pool_alloc(int64_t max_cols) {
    if (g_line_pool_used >= LINE_POOL_CAP) return NULL;
    Line *l = &g_line_pool[g_line_pool_used++];
    line_init(l, max_cols);
    return l;
}

typedef struct {
    Line *heading;
    const char *title;
    char note[64];
    uint32_t title_hex;
    Line *rows[PANEL_MAX_ROWS];
    size_t count;
} Panel;

static void panel_init(Panel *p, const char *title, const char *note, uint32_t hex) {
    p->heading = NULL;
    p->title = title ? title : "";
    if (note && note[0]) snprintf(p->note, sizeof(p->note), "%s", note);
    else p->note[0] = '\0';
    p->title_hex = hex;
    p->count = 0;
}

static Line *panel_add_line(Panel *p, int64_t max_cols) {
    if (p->count >= PANEL_MAX_ROWS) return NULL;
    Line *l = line_pool_alloc(max_cols);
    if (!l) return NULL;
    p->rows[p->count++] = l;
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

static const char *core_pct_short(int64_t x10, char *buf, size_t cap) {
    if (x10 < 0) { snprintf(buf, cap, "  --"); return buf; }
    int64_t pct = (x10 + 5) / 10;
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%" PRId64 "%%", pct);
    return pad_left(tmp, 4, buf, cap);
}

static uint32_t core_hex(uint8_t k) { return k == PROBE_CORE_E ? INK_ACCENT_SOFT : INK_ACCENT; }

static int64_t unified_bar_w(int64_t inner_w) {
    /* 8-col label + bar + 1-col gap + 19-col right-aligned value = 28 fixed cols. */
    int64_t bw = inner_w > 28 ? inner_w - 28 : 6;
    return bw > 40 ? 40 : bw;
}

static void add_aligned_bar(Panel *p, const TuiState *s, const char *label,
                            int64_t permille, uint32_t ink, const char *value,
                            int64_t inner_w) {
    panel_add_bar_line(p, s, label, permille, ink, value, unified_bar_w(inner_w), inner_w);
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

static bool living_layout(const TuiState *s) {
    return s->view_w >= 100 && s->view_h >= 30;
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
    if (living_layout(s)) mid = width - right_w;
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
    /* Align ordinary labels to 8 columns. Reserve more for long spans. */
    char win[24], label[48], raw[32];
    int64_t label_col = 8, spark_w;
    for (;;) {
        spark_w = inner_w - label_col;
        if (spark_w < 4) return;
        if (spark_w > 60) spark_w = 60;
        size_t first = h->len > (size_t)spark_w ? h->len - (size_t)spark_w : 0;
        int64_t span = h->len ? h->time_ms[h->len - 1] - h->time_ms[first] : 0;
        format_window_label((span + 500) / 1000, win, sizeof(win));
        snprintf(raw, sizeof(raw), "%s%s", win, tag);
        int64_t need = utf8_cols(raw) + 1;
        if (need <= label_col) break;
        label_col = need;
    }
    pad_right(raw, label_col, label, sizeof(label));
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

// Keep the original units until rendering. Invalid readings create gaps.
void tui_record_sample(TuiState *s, int64_t timestamp) {
    const Snapshot *v = &s->snap;
    const int64_t sample[] = {v->cpu_x10, v->gpu.total, v->mem_used, v->net_down,
                              v->disk_read, v->fan.rpm, v->net_up, v->disk_write};
    if (s->samples == 60) {
        memmove(s->values, s->values + 1, 59 * sizeof(s->values[0]));
        memmove(s->times, s->times + 1, 59 * sizeof(s->times[0]));
        s->samples--;
    }
    memcpy(s->values[s->samples], sample, sizeof(sample));
    s->times[s->samples++] = timestamp;
}

static const char *measurement(int channel, int64_t value, char *buf, size_t size) {
    if (value < 0) return "--";
    if (channel < 2) return format_percent_x10(value, buf, size);
    if (channel == 2) return format_bytes(value, buf, size);
    if (channel == 5) {
        snprintf(buf, size, "%" PRId64 " RPM", value);
        return buf;
    }
    return format_rate(value, buf, size);
}

static int64_t statistics(const TuiState *s, int channel, char *out, size_t size) {
    int64_t peak = -1;
    int count = 0;
    for (size_t i = 0; i < s->samples; i++) {
        int64_t value = s->values[i][channel];
        if (value < 0) continue;
        if (value > peak) peak = value;
        count++;
    }
    /* Sum quotients separately so even 60 INT64_MAX readings fit.
     * The combined remainder is less than count squared. */
    int64_t avg = -1;
    if (count) {
        avg = 0;
        int64_t remainder = 0;
        for (size_t i = 0; i < s->samples; i++) {
            int64_t value = s->values[i][channel];
            if (value < 0) continue;
            avg += value / count;
            remainder += value % count;
        }
        avg += (remainder + count / 2) / count;
    }
    char a[40], b[40];
    snprintf(out, size, "Avg %s   Peak %s", measurement(channel, avg, a, sizeof(a)),
             measurement(channel, peak, b, sizeof(b)));
    return peak;
}

/* Each cell packs two four-dot columns. Do not interpolate missing samples. */
static void chart(Panel *p, const TuiState *s, int channel, int64_t width, int rows) {
    if (!s->samples || width < 8) return;
    char stats[96];
    int64_t peak = statistics(s, channel, stats, sizeof(stats));
    int64_t ceiling = peak > 0 ? peak : 1;
    if (channel < 2 && peak >= 0) {
        ceiling = peak <= 100 ? 100 : peak <= 250 ? 250 : peak <= 500 ? 500 : 1000;
    }
    int dots = s->ascii ? 1 : 4;
    int cols = width > 66 ? 66 : (int)width;
    int pixels = cols * (s->ascii ? 1 : 2);
    // Connect actual readings, breaking the stroke across missing samples.
    int y[132];
    for (int x = 0; x < pixels; x++) y[x] = -1;
    int last_x = -1, last_y = -1;
    for (int i = 0; rows && i < (int)s->samples; i++) {
        int x = s->samples == 1 ? pixels - 1 : i * (pixels - 1) / ((int)s->samples - 1);
        int64_t value = s->values[i][channel];
        if (value < 0) { last_x = -1; continue; }
        int point = (int)((permille_of(value, ceiling) * (rows*dots - 1) + 500) / 1000);
        if (last_x >= 0) {
            int dx = x - last_x;
            for (int k = 1; k < dx; k++)
                y[last_x+k] = (last_y * (dx-k) + point * k + dx/2) / dx;
        }
        y[x] = point;
        last_x = x;
        last_y = point;
    }
    static const unsigned masks[2][4] = {{64,4,2,1}, {128,32,16,8}};
    for (int row = rows - 1; row >= 0; row--) {
        Line *line = panel_add_line(p, width);
        if (!line) return;
        char raw[201];
        int n = 0;
        for (int x = 0; x < cols; x++) {
            unsigned pattern = 0;
            for (int half = 0; half < (s->ascii ? 1 : 2); half++) {
                int px = s->ascii ? x : 2*x + half;
                if (y[px] < 0) continue;
                if (s->ascii) {
                    if (y[px] == row) pattern = '*';
                    continue;
                }
                int prev = px && y[px-1] >= 0 ? y[px-1] : y[px];
                int lo = prev < y[px] ? prev + 1 : y[px];
                int hi = prev > y[px] ? prev - 1 : y[px];
                for (int bit = 0; bit < 4; bit++)
                    if (row*4 + bit >= lo && row*4 + bit <= hi) pattern |= masks[half][bit];
            }
            if (s->ascii || !pattern) raw[n++] = pattern ? (char)pattern : ' ';
            else {
                raw[n++] = (char)0xe2;
                raw[n++] = (char)(0xa0 | (pattern >> 6));
                raw[n++] = (char)(0x80 | (pattern & 63));
            }
        }
        while (n && raw[n-1] == ' ') n--;
        raw[n] = '\0';
        if (peak < 0) {
            if (row == (rows - 1) / 2) {
                const char *msg = s->samples == 1 ? "Waiting for data" : "No readings";
                int64_t inset = (cols - utf8_cols(msg)) / 2;
                if (inset > 0) line_append_spaces(line, inset);
                line_dim(line, s, msg);
            }
        } else line_acc(line, s, p->title_hex, false, raw);
    }
    Line *line = panel_add_line(p, width);
    if (line) {
        char *second = strstr(stats, "   Peak ");
        if (second && width >= 42) {
            *second = 0;
            line_val(line, s, stats);
            int64_t gap = width / 3 - line->cols;
            line_append_spaces(line, gap > 1 ? gap : 2);
            line_val(line, s, second + 3);
        } else line_val(line, s, stats);
        if (rows && channel == 3 && peak > 0) {
            // Peak also defines the upper bound of the download graph.
            const char *range = s->ascii ? "0 to peak" : "0 → peak";
            int64_t gap = 2 * width / 3 - line->cols;
            if (gap > 0 && line_can_fit(line, gap + utf8_cols(range) + 7)) {
                line_append_spaces(line, gap);
                line_dim(line, s, range);
            }
        }
        if (rows && channel < 2 && peak >= 0) {
            char scale[32];
            snprintf(scale, sizeof(scale), "0-%" PRId64 "%%", ceiling / 10);
            int64_t gap = 2 * width / 3 - line->cols;
            if (gap > 0 && line_can_fit(line, gap + utf8_cols(scale) + 7)) {
                line_append_spaces(line, gap);
                line_dim(line, s, scale);
            }
        }
        char span[32];
        format_window_label((s->times[s->samples-1] - s->times[0] + 500)/1000, span, sizeof(span));
        int64_t pad = width - line->cols - utf8_cols(span);
        if (pad > 0 && s->samples > 1) {
            line_append_spaces(line, pad);
            line_dim(line, s, span);
        }
    }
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

static void append_core_bar(Line *l, const TuiState *s, size_t idx, int64_t cw, const char *lead) {
    uint32_t hex = core_hex(s->snap.core_kinds[idx]);
    char tag[32], ps[32], sp[32];
    const char *pad = s->snap.core_slots[idx] < 10 ? "  " : " ";
    snprintf(tag, sizeof(tag), "%s%s%" PRId64 "%s", lead, core_kind_tag(s->snap.core_kinds[idx]),
             s->snap.core_slots[idx], pad);
    if (lead[0] && !line_can_fit(l, utf8_cols(tag) + cw + 5)) return;
    line_acc(l, s, hex, true, tag);
    line_bar(l, s, s->snap.core_pcts[idx], hex, cw);
    snprintf(sp, sizeof(sp), " %s", core_pct_short(s->snap.core_pcts[idx], ps, sizeof(ps)));
    line_acc(l, s, hex, false, sp);
}

static void build_cpu(Panel *p, const TuiState *s, bool detailed, bool tall, int64_t inner_w) {
    panel_init(p, "CPU", "", MINT);
    if (s->snap.processes >= 0)
        snprintf(p->note, sizeof(p->note), "%" PRId64 " procs", s->snap.processes);
    if (detailed) chart(p, s, 0, inner_w, tall ? 4 : 2);
    bool clusters = s->snap.p_cores > 0 || s->snap.e_cores > 0;
    char vbuf[32];
    if (detailed && clusters) {
        add_aligned_bar(p, s, "Usage   ", s->snap.cpu_x10, MINT,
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
        if (tall && n > 10) {
            size_t half = (n + 1) / 2;
            int64_t mw = inner_w > 24 ? (inner_w - 20) / 2 : 4;
            int64_t cw = mw < 3 ? 3 : (mw > 12 ? 12 : mw);
            for (size_t r = 0; r < half; r++) {
                Line *l = panel_add_line(p, inner_w);
                if (!l) break;
                append_core_bar(l, s, r, cw, "");
                if (r + half < n) append_core_bar(l, s, r + half, cw, "  ");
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
    if (detailed && !s->samples) panel_add_aligned_spark(p, s, &s->history, INK_ACCENT, inner_w, "");
}

static void build_gpu(Panel *p, const TuiState *s, bool detailed, int64_t width) {
    const GpuUsage *gpu = &s->snap.gpu;
    panel_init(p, "GPU", "", LILAC);
    bool detail = gpu->renderer >= 0 || gpu->tiler >= 0;
    if (detail) snprintf(p->note, sizeof(p->note), "Device");
    char vbuf[32];
    if (detailed && detail) {
        add_aligned_bar(p, s, "Usage   ", gpu->total, LILAC,
                        format_percent_x10(gpu->total, vbuf, sizeof(vbuf)), width);
        add_aligned_bar(p, s, "Render  ", gpu->renderer, LILAC,
                        format_percent_x10(gpu->renderer, vbuf, sizeof(vbuf)), width);
        add_aligned_bar(p, s, "Tiler   ", gpu->tiler, LILAC,
                        format_percent_x10(gpu->tiler, vbuf, sizeof(vbuf)), width);
    } else {
        add_compact_usage(p, s, width, gpu->total,
                          detail ? "R" : NULL, gpu->renderer, "T", gpu->tiler);
    }
    if (detailed && s->samples) chart(p, s, 1, width, 0);
    else if (detailed) panel_add_aligned_spark(p, s, &s->gpu_history, INK_ACCENT, width, "");
}

static void build_memory(Panel *p, const TuiState *s, bool detailed, int64_t inner_w) {
    panel_init(p, "MEMORY", "", AMBER);
    if (s->snap.memory_pressure >= 0)
        snprintf(p->note, sizeof(p->note), "pressure %s", format_memory_pressure(s->snap.memory_pressure));
    int64_t pm = permille_of(s->snap.mem_used, s->snap.total_memory);
    char b1[32], b2[32], val[96];
    format_capacity_val(s->snap.mem_used, s->snap.total_memory, pm, val, sizeof(val));
    add_aligned_bar(p, s, "Used    ", pm, s->snap.memory_pressure > 1 ? memory_ink(s->snap.memory_pressure) : AMBER, val, inner_w);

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
    panel_init(p, "NETWORK", "", SKY);
    const char *dn = s->ascii ? "v" : "↓";
    const char *up_s = s->ascii ? "^" : "↑";
    char b1[32], b2[32], k1[24], k2[24];
    if (s->snap.eth_link_bps > 0 || s->snap.wifi_link_bps > 0)
        snprintf(p->note, sizeof(p->note), "Eth %.20s%sWi-Fi %.20s",
                 format_link_speed(s->snap.eth_link_bps, b1, sizeof(b1)), separator(s),
                 format_link_speed(s->snap.wifi_link_bps, b2, sizeof(b2)));

    if (detailed) chart(p, s, 3, inner_w, s->view_h >= 36 ? 4 : 2);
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
    if (detailed && !s->samples) panel_add_aligned_spark(p, s, &s->net_history, INK_ACCENT, inner_w, s->ascii ? "v" : "↓");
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
    panel_init(p, "DISK", "incl. purgeable", SKY);
#else
    panel_init(p, "DISK", "", SKY);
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
        append_detail(l4, s, "Life ", b1);
        append_detail(l4, s, "Errors ", b2);
        if (s->snap.smart_model[0]) {
            snprintf(tmp, sizeof(tmp), "%s%s", separator(s), s->snap.smart_model);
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
            append_detail(l5, s, "Spare ", tmp);
        }
        Line *l6 = panel_add_line(p, inner_w);
        if (l6) {
            line_append_kv(l6, s, "Total   W ", format_tb_x100(s->snap.smart_written_tb_x100, b1, sizeof(b1)), false, 0, false);
            append_detail(l6, s, "R ", format_tb_x100(s->snap.smart_read_tb_x100, b1, sizeof(b1)));
            append_detail(l6, s, "Temp ", format_temp_x10(s->snap.smart_temp_c_x10, s->ascii, b1, sizeof(b1)));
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
    panel_init(p, "SYSTEM", "", CORAL);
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
    add_aligned_bar(p, s, "Fan     ", fan_pm, CORAL,
                    format_fan_val(v->fan, fbuf, sizeof(fbuf)), width);
}

/* Columns borrow panel lines for one frame. NULL represents a blank row. */
static Panel g_panels[8];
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

static void full_bar(Panel *p, const TuiState *s, int64_t w, int64_t pm) {
    Line *l = panel_add_line(p, w);
    if (l) line_bar(l, s, pm, p->title_hex, w);
}

static void living_panels(const TuiState *s, int64_t w) {
    const Snapshot *v = &s->snap;
    char a[48], b[48], c[48], d[48];
    Panel *p = g_panels;
    panel_init(p, "CPU", format_percent_x10(v->cpu_x10,a,sizeof(a)), MINT);
    // Reserve header, footer, two rules and the variable number of core rows.
    int body = (int)(s->view_h > 40 ? 40 : s->view_h) - 4 - s->diag;
    int core_rows = v->core_count > 20 ? 9 : 2 * ((int)v->core_count + 4) / 5;
    int extra = body - 18 - core_rows;
    int gpu_rows = extra > 0 ? (extra + 1) / 2 : 0;
    if (gpu_rows > 5) gpu_rows = 5;
    int cpu_rows = 4 + extra - gpu_rows;
    if (cpu_rows > 14 - core_rows) cpu_rows = 14 - core_rows;
    chart(p, s, 0, w, cpu_rows);
    panel_add_pair(p,s,w,"E ",format_percent_x10(v->cpu_e_x10,a,sizeof(a)),MINT,
                         "P ",format_percent_x10(v->cpu_p_x10,b,sizeof(b)),SKY);
    int64_t gutter = w >= 50 ? 3 : 2;
    for (size_t i = 0; i < v->core_count && i < 20; i += 5) {
        Line *tags = panel_add_line(p,w), *bars = panel_add_line(p,w);
        if (!tags || !bars) break;
        for (size_t j = i; j < i+5 && j < v->core_count; j++) {
            uint32_t ink = v->core_kinds[j] == PROBE_CORE_E ? MINT : SKY;
            snprintf(a,sizeof(a),"%s%" PRId64,core_kind_tag(v->core_kinds[j]), v->core_slots[j]);
            line_acc(tags,s,ink,true,a);
            int64_t end = (int64_t)(j-i+1) * (w + gutter) / 5 - gutter;
            line_append_spaces(tags, end - tags->cols - 4);
            line_val(tags,s,core_pct_short(v->core_pcts[j],b,sizeof(b)));
            line_bar(bars, s, v->core_pcts[j], ink, end - bars->cols);
            if (j+1 < i+5 && j+1 < v->core_count) {
                line_append_spaces(tags, gutter);
                line_append_spaces(bars, gutter);
            }
        }
    }
    if (v->core_count > 20) {
        Line *more = panel_add_line(p,w);
        if (more) line_dim(more,s,"1  All cores");
    }
    p++;
    panel_init(p,"GPU",format_percent_x10(v->gpu.total,a,sizeof(a)),LILAC);
    if (!gpu_rows || !s->samples) full_bar(p,s,w,v->gpu.total);
    panel_add_pair(p,s,w,"Renderer ",format_percent_x10(v->gpu.renderer,a,sizeof(a)),INK_TEXT,
                         "Tiler ",format_percent_x10(v->gpu.tiler,b,sizeof(b)),INK_TEXT);
    chart(p, s, 1, w, gpu_rows ? gpu_rows + 1 : 0);
    p++;
    panel_init(p,"MEMORY","",v->memory_pressure > 1 ? memory_ink(v->memory_pressure) : AMBER);
    snprintf(p->note,sizeof(p->note),"%.28s / %.28s",format_bytes(v->mem_used,a,sizeof(a)),format_bytes(v->total_memory,b,sizeof(b)));
    full_bar(p,s,w,permille_of(v->mem_used,v->total_memory));
    panel_add_pair(p,s,w,"App ",format_bytes(v->mem_app,a,sizeof(a)),INK_TEXT,"Wired ",format_bytes(v->mem_wired,b,sizeof(b)),INK_TEXT);
    panel_add_pair(p,s,w,"Comp ",format_bytes(v->mem_compressed,a,sizeof(a)),INK_TEXT,"Cache ",format_bytes(v->mem_cache,b,sizeof(b)),INK_TEXT);
    snprintf(c,sizeof(c),"%.21s / %.21s",format_bytes(v->swap_used,a,sizeof(a)),format_bytes(v->swap_total,b,sizeof(b)));
    panel_add_pair(p,s,w,"Swap ",c,INK_TEXT,"",format_memory_pressure(v->memory_pressure),memory_ink(v->memory_pressure));
    p++;
    panel_init(p,"SYSTEM",format_thermal_state(v->thermal_state),v->thermal_state > 1 ? thermal_ink(v->thermal_state) : CORAL);
    snprintf(a,sizeof(a),"%.30s  LPM %s",v->power_source[0] ? v->power_source : "--",format_low_power_mode(v->low_power_mode));
    if (v->adapter_rating > 0) snprintf(b,sizeof(b),"%" PRId64 " W",v->adapter_rating);
    else strcpy(b,"--");
    panel_add_pair(p,s,w,"",a,INK_TEXT,"Rated ",b,INK_TEXT);
    p++;
    panel_init(p,"FAN",measurement(5,v->fan.rpm,a,sizeof(a)),CORAL);
    full_bar(p,s,w,permille_of(v->fan.rpm,v->fan.max));
    int network_rows = body - 18;
    if (body >= 26 && v->fan.max > 0) {
        panel_add_pair(p,s,w,"Max ",measurement(5,v->fan.max,a,sizeof(a)),INK_TEXT,
                       "Speed ",format_percent_x10(permille_of(v->fan.rpm,v->fan.max),b,sizeof(b)),INK_TEXT);
        network_rows--;
    }
    p++;
    panel_init(p,"DISK","",SKY);
    snprintf(p->note,sizeof(p->note),"%.28s / %.28s",format_bytes(v->root_used,a,sizeof(a)),format_bytes(v->root_total,b,sizeof(b)));
    full_bar(p,s,w,permille_of(v->root_used,v->root_total));
    panel_add_pair(p,s,w,"R ",format_rate(v->disk_read,a,sizeof(a)),INK_TEXT,"W ",format_rate(v->disk_write,b,sizeof(b)),INK_TEXT);
    if (body >= 25) {
        panel_add_pair(p,s,w,"Session R ",format_bytes(v->disk_sess_read,a,sizeof(a)),INK_TEXT,
                       "W ",format_bytes(v->disk_sess_write,b,sizeof(b)),INK_TEXT);
        network_rows--;
    }
    p++;
    panel_init(p,"SMART",format_smart_status(v->smart_status_ok),v->smart_status_ok == 0 ? INK_CRIT : MINT);
    snprintf(c,sizeof(c),"%.20s  Life %.18s",format_temp_x10(v->smart_temp_c_x10,s->ascii,a,sizeof(a)),
        format_whole_percent(v->smart_wear_remaining,b,sizeof(b)));
    panel_add_pair(p,s,w,"",c,INK_TEXT,"Errors ",format_count(v->smart_media_errors,d,sizeof(d)),INK_TEXT);
    p++;
    panel_init(p,"NETWORK",format_rate(v->net_down,a,sizeof(a)),SKY);
    chart(p, s, 3, w, network_rows > 11 ? 11 : network_rows);
    panel_add_pair(p,s,w,"Upload","",INK_TEXT,"",format_rate(v->net_up,a,sizeof(a)),INK_TEXT);
    panel_add_pair(p,s,w,s->ascii ? "Session v " : "Session ↓ ",format_bytes(v->net_sess_down,a,sizeof(a)),INK_TEXT,
                   s->ascii ? "^ " : "↑ ",format_bytes(v->net_sess_up,b,sizeof(b)),INK_TEXT);
    if (v->radio.rssi) snprintf(b,sizeof(b),"%d dBm",v->radio.rssi);
    else format_link_speed(v->wifi_link_bps,b,sizeof(b));
    snprintf(c,sizeof(c),"%.20s ",v->eth_name[0] ? v->eth_name : "Ethernet");
    snprintf(d,sizeof(d),"%.20s ",v->wifi_name[0] ? v->wifi_name : "Wi-Fi");
    panel_add_pair(p,s,w,c,format_link_speed(v->eth_link_bps,a,sizeof(a)),INK_TEXT,d,b,INK_TEXT);
}

static void add_panel(Column *col, Panel *panel, const TuiState *s, int64_t width,
                      bool gap, uint32_t note_ink) {
    Line *h = line_pool_alloc(width);
    if (!h) return;
    panel->heading = h;
    static const char *icons[] = {" ", " ", " ", " ", " ", " "};
    static const char *living_icons[] = {" ", " ", " ", " ", "󰈐 ", " ", " ", " "};
    if (s->nerd && !s->ascii) line_acc(h, s, panel->title_hex, false,
        (living_layout(s) ? living_icons : icons)[panel - g_panels]);
    line_acc(h, s, panel->title_hex, true, panel->title);
    if (living_layout(s)) {
        static const char *const keys[] = {" [1]", " [2]", " [3]", " [6]", " [7]", " [5]", " [8]", " [4]"};
        line_dim(h, s, keys[panel - g_panels]);
    } else line_acc(h, s, panel->title_hex, false, s->ascii ? " >" : " ›");
    int64_t remaining = width - h->cols;
    bool note = panel->note[0] && utf8_cols(panel->note) + 2 <= remaining;
    if (note) remaining -= utf8_cols(panel->note) + 1;
    if (note && remaining > 0) line_append_spaces(h, remaining);
    if (note) {
        line_append_spaces(h, 1);
        if (note_ink != INK_MUTED) line_acc(h, s, note_ink, true, panel->note);
        else line_dim(h, s, panel->note);
    }
    if (gap && col->count && col->count < COL_MAX_ROWS) {
        Line *rule = living_layout(s) ? line_pool_alloc(width) : NULL;
        if (rule) {
            char buf[256];
            StrBuf dash;
            sb_init(&dash, buf, sizeof(buf));
            sb_repeat_s(&dash, s->ascii ? "-" : "─", (size_t)width);
            line_trk(rule, s, buf);
        }
        col->rows[col->count++] = rule;
    }
    if (col->count < COL_MAX_ROWS) col->rows[col->count++] = h;
    for (size_t i = 0; i < panel->count && col->count < COL_MAX_ROWS; i++)
        col->rows[col->count++] = panel->rows[i];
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
            append_detail(line, s, "Comp ", format_count(v->vm.compressions, buf, sizeof(buf)));
            append_detail(line, s, "Decomp ", format_count(v->vm.decompressions, buf, sizeof(buf)));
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
                if (wifi->rssi) append_detail(line, s, "Noise ", buf);
                else line_append_kv(line, s, "Noise ", buf, false, 0, false);
            }
            if (wifi->channel)
                append_detail(line, s, "ch ", format_count(wifi->channel, buf, sizeof(buf)));
            if (wifi->phy[0]) append_detail(line, s, "", wifi->phy);
        }
    }
}

/* Status-first exception badges: silent when healthy, explicit text when abnormal. */
static void append_header_alerts(Line *hdr, const TuiState *s) {
    const Snapshot *v = &s->snap;
    struct Alert { const char *full, *brief; uint32_t ink; };
    const struct Alert alerts[] = {
        {v->smart_status_ok == 0 ? " [SMART WARNING]" : NULL, " [SMART!]", INK_CRIT},
        {v->memory_pressure == 4 ? " [MEM CRITICAL]" : NULL, " [MEM!]", INK_CRIT},
        {v->thermal_state == 3 ? " [THERMAL CRITICAL]" : NULL, " [TH:CRIT]", INK_CRIT},
        {v->thermal_state == 2 ? " [THERMAL SERIOUS]" : NULL, " [TH:SER]", INK_CRIT},
        {s->paused ? " [PAUSED]" : NULL, " [PAUSED]", INK_WARN},
        {v->memory_pressure == 2 ? " [MEM WARNING]" : NULL, " [MEM:W]", INK_WARN},
        {v->thermal_state == 1 ? " [THERMAL FAIR]" : NULL, " [TH:FAIR]", INK_WARN},
    };
    size_t count = sizeof(alerts) / sizeof(alerts[0]);
    int64_t total = 0;
    for (size_t i = 0; i < count; i++)
        if (alerts[i].full) total += utf8_cols(alerts[i].full);
    bool brief = !line_can_fit(hdr, total);
    for (size_t i = 0; i < count; i++) {
        if (!alerts[i].full) continue;
        const char *text = brief ? alerts[i].brief : alerts[i].full;
        if (line_can_fit(hdr, utf8_cols(text)))
            line_acc(hdr, s, alerts[i].ink, true, text);
    }
}

static void build_header_line(Line *hdr, const TuiState *s, int64_t content_w, const char *meta) {
    const char *sep = separator(s);
    const char *dot = s->ascii ? "*" : "●";
    uint32_t dot_hex = s->paused ? INK_WARN : INK_OK;
    char dstr[16];
    snprintf(dstr, sizeof(dstr), "%s ", dot);
    line_init(hdr, content_w);
    line_acc(hdr, s, dot_hex, true, dstr);
    line_acc(hdr, s, INK_TEXT, true, "M4 Monitor");
    append_header_alerts(hdr, s);
    if (!s->paused && content_w >= 90)
        line_acc(hdr, s, MINT, true, s->samples == 1 ? "  INIT" : "  LIVE");
    const char *prefixes[] = {"   ", sep, s->ascii ? " | macOS " : " · macOS "};
    const char *identity[] = {s->snap.chip, s->snap.model, s->snap.os};
    for (size_t i = 0; i < 3; i++) {
        if (!identity[i][0]) continue;
        const char *prefix = prefixes[i];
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
    const char *sep = separator(s);
    line_init(ftr, content_w);
    char interval[32];
    snprintf(interval, sizeof(interval), " %" PRId64 "s", s->interval_s);
    bool small = content_w < 62;
    const char *toggle = !strcmp(mode_hint, "full") ? " Full" :
        strstr(mode_hint, "clipped") ? " Compact (clipped)" : " Compact";
    struct { const char *key; const char *label; } items[] = {
        {"P", s->paused ? " Resume" : " Pause"}, {"C", toggle},
        {s->ascii ? "+/-" : "±", interval}, {"S", " Snapshot"}, {"?", " Help"}
    };
    const char *quit = small ? "Q" : "Q Quit";
    for (size_t i = 0; i < sizeof(items)/sizeof(items[0]); i++) {
        const char *label = small && i != 2 ? "" : items[i].label;
        int64_t need = (i ? utf8_cols(sep) : 0) + utf8_cols(items[i].key) + utf8_cols(label);
        if (!line_can_fit(ftr, need + utf8_cols(quit) + 1)) break;
        if (i) line_dim(ftr, s, sep);
        line_acc(ftr, s, INK_KEY, true, items[i].key);
        line_dim(ftr, s, label);
    }
    int64_t space = content_w - ftr->cols - utf8_cols(quit);
    if (space > 0) line_append_spaces(ftr, space);
    line_acc(ftr, s, INK_KEY, true, "Q");
    if (!small) line_dim(ftr, s, " Quit");
}

static void compact_capacity(Line *line, const TuiState *s, int64_t usage, uint32_t ink,
                             int64_t bar_width, int64_t used, int64_t total) {
    char a[32], b[32], value[80];
    bool need_space = false;
    if (bar_width > 0) { line_bar(line, s, usage, ink, bar_width); need_space = true; }
    if (line->max_cols >= 92) {
        pad_left(format_percent_x10(usage, a, sizeof(a)), 6, b, sizeof(b));
        line_pri(line, s, b);
        line_append_spaces(line, 1);
        need_space = true;
    }
    snprintf(value, sizeof(value), "%s%s / %s", need_space ? " " : "",
             format_bytes(used, a, sizeof(a)), format_bytes(total, b, sizeof(b)));
    line_pri(line, s, value);
}

static void emit_diag_line(StrBuf *frame, const TuiState *s, int64_t side_pad,
                           int64_t content_w, bool compact) {
    const ProbeDiag *d = &s->diag_info;
    sb_puts(frame, "\r\n");
    sb_repeat_c(frame, ' ', (size_t)side_pad);
    Line dl;
    line_init(&dl, content_w);
    char seg[64];
    snprintf(seg, sizeof(seg), "diag mask 0x%x%s:", (unsigned)s->mode, compact ? " (compact)" : "");
    line_dim(&dl, s, seg);
    const char *segs[7];
    char bufs[7][48];
    size_t n = 0;
    snprintf(bufs[n], sizeof(bufs[n]), " net %" PRId64 "ms", d->net_ms); segs[n] = bufs[n]; n++;
    snprintf(bufs[n], sizeof(bufs[n]), " disk %" PRId64 "ms", d->disk_ms); segs[n] = bufs[n]; n++;
    snprintf(bufs[n], sizeof(bufs[n]), " smart %" PRId64 "ms", d->smart_ms); segs[n] = bufs[n]; n++;
    if (!compact) {
        snprintf(bufs[n], sizeof(bufs[n]), " classify x%" PRId64, d->classify_count); segs[n] = bufs[n]; n++;
        snprintf(bufs[n], sizeof(bufs[n]), " ip x%" PRId64, d->ip_count); segs[n] = bufs[n]; n++;
    }
    snprintf(bufs[n], sizeof(bufs[n]), " wake %" PRId64, d->wake_count); segs[n] = bufs[n]; n++;
    snprintf(bufs[n], sizeof(bufs[n]), " tick %" PRIu64, s->ticks); segs[n] = bufs[n]; n++;
    for (size_t i = 0; i < n; i++) {
        if (!line_can_fit(&dl, utf8_cols(segs[i]))) break;
        line_dim(&dl, s, segs[i]);
    }
    sb_putn(frame, dl.raw, dl.len);
    sb_puts(frame, "\x1b[0m\x1b[K");
}

static void render_compact_frame(const TuiState *s, int64_t width, int64_t height, StrBuf *frame) {
    line_pool_reset();
    bool rules = width >= 56 && height >= 12 + (s->diag ? 1 : 0);
    int64_t side_pad = width > 102 ? (width - 100) / 2 : (width > 40 ? 1 : 0);
    int64_t content_w = width - side_pad * 2;
    if (content_w < 1) content_w = 1;
    bool show_keys = content_w >= 76;
    int64_t inner_w = content_w - (show_keys ? 4 : 0);
    int64_t bar_w = 4;
    if (inner_w >= 92) bar_w = 16;
    else if (inner_w >= 68) bar_w = 10;
    else if (inner_w >= 54) bar_w = 8;

    const char *sep = separator(s);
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
        if (inner_w >= 26) line_bar(r_cpu, s, s->snap.cpu_x10, MINT, bar_w);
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
        compact_capacity(r_mem, s, mem_pm, s->snap.memory_pressure > 1 ? memory_ink(s->snap.memory_pressure) : AMBER, inner_w >= 34 ? bar_w : 0,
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
        if (s->snap.power_source[0])
            line_append_kv(sys_l, s, sep, s->snap.power_source, false, 0, false);
        if (s->snap.adapter_rating > 0) {
            snprintf(tmp, sizeof(tmp), "Rated %" PRId64 " W", s->snap.adapter_rating);
            line_append_kv(sys_l, s, sep, tmp, false, 0, false);
        }
    }
    /* 7. Fan */
    Line *fan_l = panel_add_line(card, inner_w);
    if (fan_l) {
        int64_t fan_pm = permille_of(s->snap.fan.rpm, s->snap.fan.max);
        line_pri(fan_l, s, "Fan     ");
        if (inner_w >= 34) {
            line_bar(fan_l, s, fan_pm, CORAL, bar_w);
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
    for (size_t r = 0; r < card->count && (int64_t)r < budget; r++) {
        if (show_keys && r < 8) {
            static const uint32_t inks[] = {MINT, LILAC, AMBER, SKY, SKY, CORAL, CORAL, MINT};
            char key[] = "[1]";
            key[1] += (char)r;
            Line prefix;
            line_init(&prefix, 3);
            line_acc(&prefix, s, inks[r], true, key);
            emit_row(frame, side_pad, &prefix, card->rows[r], 4);
        } else emit_row(frame, side_pad, card->rows[r], NULL, 0);
    }
    if (rules) emit_row(frame, side_pad, &rule, NULL, 0);

    Line ftr;
    build_footer_line(&ftr, s, content_w, "full");
    sb_repeat_c(frame, ' ', (size_t)side_pad);
    sb_putn(frame, ftr.raw, ftr.len);
    sb_puts(frame, "\x1b[0m\x1b[K");

    if (s->diag) emit_diag_line(frame, s, side_pad, content_w, true);
    sb_puts(frame, "\x1b[J\x1b[?2026l");
}

bool auto_compact_needed(int64_t width, int64_t height, bool diag) {
    if (height < 24 || width < 56) return true;
    if (width < 100 && height < 30 + (diag ? 1 : 0)) return true;
    return false;
}

enum { SNAP_VIEW = 9, HELP_VIEW, PREF_VIEW };
static const char *const views[] = {"", "CPU", "GPU", "Memory", "Network", "Disk",
    "System", "Fan", "SMART", "Snapshot", "Shortcuts", "Terminal preferences"};

static bool in_view(int view, const char *key) {
    static const char *const prefixes[][12] = {
        {NULL}, {"cpu_", "logical_"}, {"gpu_"}, {"memory_", "vm:", "swap_"},
        {"network:", "ethernet:", "wifi", "inventory:"}, {"disk:", "root_", "inventory:"},
        {"model:", "chip:", "macos_", "inventory:", "power_", "adapter_", "processes:", "load_",
         "thermal_", "low_", "uptime_"}, {"fan:", "thermal_"}, {"smart"}
    };
    if (view >= SNAP_VIEW) return true;
    for (int i = 0; prefixes[view][i]; i++) {
        const char *p = prefixes[view][i];
        if (!strncmp(key, p, strlen(p))) return true;
    }
    return false;
}

static void view_content(const TuiState *s, StrBuf *out) {
    if (s->panel == HELP_VIEW) {
        sb_puts(out, "1 CPU    2 GPU    3 Memory    4 Network\n5 Disk   6 System 7 Fan       8 SMART\n"
            "S   Snapshot and export\n,   Terminal preferences\nP / Space   Pause or resume\n"
            "C   Compact or full\n- / +   Refresh interval\nD   Diagnostics\nT   Theme\n"
            "U   ASCII or Unicode\nN   Nerd Font icons\nQ   Quit\n");
    } else if (s->panel == PREF_VIEW) {
        sb_printf(out, "T   Theme         %s\nU   Glyphs        %s\nN   Nerd Font     %s\n"
            "D   Diagnostics   %s\n+/- Interval      %" PRId64 "s\n",
            !s->color ? "Mono" : s->light_theme ? "Light" : "Dark", s->ascii ? "ASCII" : "Unicode",
            s->nerd && !s->ascii ? "On" : "Off", s->diag ? "On" : "Off", s->interval_s);
        sb_puts(out, "\nStartup options\n--tui-min   CPU and memory only\n"
            "--tui-no-net   --tui-no-gpu   --tui-no-thermal\n--tui-no-disk  --tui-no-smart\n");
    } else {
        if (s->panel == SNAP_VIEW) {
            sb_puts(out, "F   Save text    G   Save JSON    P   Freeze / resume\n"
                "Stream via CLI   m4-monitor --json-stream [--on-demand]\n");
            if (s->notice[0]) sb_printf(out, "%s\n", s->notice);
        }
        Snapshot live = s->snap;
        live.inventory_json = NULL;
        snapshot_text(&live, out);
        if (s->snap.inventory_json) sb_printf(out, "inventory: %s\n", s->snap.inventory_json);
        char a[40], b[40], c[40];
        sb_printf(out, "smart_cycles: %s\nsmart_hours: %s\nsmart_critical_warning: %s\n",
            format_count(s->snap.smart_power_cycles, a, sizeof(a)),
            format_count(s->snap.smart_power_on_hours, b, sizeof(b)),
            format_count(s->snap.smart_critical_warning, c, sizeof(c)));
    }
}

static void render_detail(TuiState *s, int64_t width, int64_t height, StrBuf *frame) {
    static char raw[32768];
    StrBuf out;
    sb_init(&out, raw, sizeof(raw));
    view_content(s, &out);
    int w = width > 156 ? 156 : width > 1 ? (int)width - 1 : 1;
    int limit = height > 66 ? 64 : height > 2 ? (int)height - 2 : 0;
    char *rows[512];
    int lengths[512];
    int count = 0;
    char *next = raw;
    while (*next && count < 512) {
        char *start = next;
        while (*next && *next != '\n') {
            if (*next < 32 || (unsigned char)*next > 126) *next = '?';
            next++;
        }
        if (*next) *next++ = 0;
        if (!in_view(s->panel, start)) continue;
        char *sep = strchr(start, ':');
        if (sep) for (char *p = start; p < sep; p++) if (*p == '_') *p = ' ';
        do {
            rows[count] = start;
            lengths[count++] = w;
            if ((int)strlen(start) <= w) break;
            int cut = w;
            while (cut && start[cut] != ' ') cut--;
            if (cut) lengths[count-1] = cut;
            start += cut ? cut + 1 : w;
        } while (*start && count < 512);
    }
    static const int channels[] = {-1,0,1,2,3,4,-1,5,-1,-1,-1,-1};
    int ch = channels[s->panel];
    char stats[2][112];
    if (ch >= 0 && s->samples) {
        for (int i = 0; i <= (ch == 3 || ch == 4) && count < 512; i++) {
            const char *label = ch == 3 ? (i ? "Up " : "Down ") : ch == 4 ? (i ? "Write " : "Read ") : "";
            strcpy(stats[i], label);
            statistics(s, ch + 3*i, stats[i] + strlen(label), 96);
            lengths[count] = w;
            rows[count++] = stats[i];
        }
    }
    if (s->offset > count - limit) s->offset = count > limit ? count - limit : 0;
    sb_puts(frame, "\x1b[?2026h\x1b[H");
    Line l;
    line_init(&l, w);
    static const uint32_t accents[] = {MINT, MINT, LILAC, AMBER, SKY, SKY, CORAL, CORAL, MINT};
    uint32_t accent = s->panel < SNAP_VIEW ? accents[s->panel] : MINT;
    line_acc(&l, s, accent, true, views[s->panel]);
    if (s->paused) line_dim(&l, s, "  Paused");
    if (count > limit && limit > 0) {
        char pos[32];
        snprintf(pos, sizeof(pos), "%d-%d / %d", s->offset + 1, s->offset + limit, count);
        int64_t pad = w - l.cols - utf8_cols(pos);
        if (pad > 1) {
            line_append_spaces(&l, pad);
            line_dim(&l, s, pos);
        }
    }
    if (height > 1) emit_row(frame, 0, &l, NULL, 0);
    for (int i = s->offset; i < count && i < s->offset + limit; i++) {
        line_init(&l, w);
        char part[157];
        snprintf(part, sizeof(part), "%.*s", lengths[i], rows[i]);
        char *sep = strchr(part, ':');
        if (sep && sep[1] == ' ') {
            *sep = 0;
            if (part[0] >= 'a' && part[0] <= 'z') part[0] -= 'a' - 'A';
            line_dim(&l, s, part);
            int64_t indent = 23 - l.cols;
            if (indent > 0 && line_can_fit(&l, indent + utf8_cols(sep + 1)))
                line_append_spaces(&l, indent);
            line_val(&l, s, sep + 1);
        } else line_val(&l, s, part);
        emit_row(frame, 0, &l, NULL, 0);
    }
    line_init(&l, w);
    line_dim(&l, s, count > limit ? "Esc back   j/k scroll   ? help" : "Esc back   ? help");
    sb_putn(frame, l.raw, l.len);
    sb_puts(frame, "\x1b[0m\x1b[K\x1b[J\x1b[?2026l");
}

static void save_snapshot(TuiState *s, bool json) {
    char path[] = "m4-snapshot-XXXXXX";
    size_t capacity = 32768 + (s->snap.inventory_json ? strlen(s->snap.inventory_json) : 0);
    char *buf = malloc(capacity);
    if (!buf) {
        strcpy(s->notice, "Save failed");
        return;
    }
    StrBuf out;
    sb_init(&out, buf, capacity);
    if (json) snapshot_json(&s->snap, &out);
    else snapshot_text(&s->snap, &out);
    int fd = out.len < capacity-1 ? mkstemp(path) : -1;
    bool ok = false;
    if (fd >= 0) {
        FILE *file = fdopen(fd, "w");
        if (file) {
            ok = fwrite(buf, 1, out.len, file) == out.len;
            if (fclose(file)) ok = false;
        } else close(fd);
        if (!ok) unlink(path);
    }
    free(buf);
    snprintf(s->notice, sizeof(s->notice), "%s%s", ok ? "Saved ./" : "Save failed", ok ? path : "");
    s->offset = 0;
}

void render_frame(TuiState *s, int64_t width, int64_t height, StrBuf *frame) {
    s->view_w = width;
    s->view_h = height;
    if (s->panel) { render_detail(s, width, height, frame); return; }
    if (s->compact || (!s->force_full && auto_compact_needed(width, height, s->diag))) {
        render_compact_frame(s, width, height, frame);
        return;
    }
    line_pool_reset();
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

    const char *sep = separator(s);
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

    bool living = living_layout(s);
    if (living) living_panels(s,inner_w);
    else {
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
    }
    uint32_t pressure_ink = s->snap.memory_pressure > 1
                          ? memory_ink(s->snap.memory_pressure) : INK_MUTED;
    Column left = {0}, right = {0};
    for (int i = 0; i < (living ? 8 : 6); i++)
        add_panel(wide && i >= 3 ? &right : &left, &g_panels[i], s, inner_w, wide || detailed,
                  living ? g_panels[i].title_hex : i == 2 ? pressure_ink : INK_MUTED);

    size_t rows = left.count > right.count ? left.count : right.count;
    int64_t spare = body_budget - (int64_t)rows;
    if (wide && spare >= 2) {
        Line top;
        line_init(&top, content_w);
        if (living) append_rule(&top, s, content_w);
        emit_row(frame, side_pad, &top, NULL, 0);
    }
    for (size_t r = 0; r < rows && (int64_t)r < body_budget; r++)
        emit_row(frame, side_pad, left.rows[r], right.rows[r], inner_w + gutter);
    if (living && spare > 2) {
        for (int64_t i = 2; i < spare && i < 10; i++) emit_row(frame, 0, NULL, NULL, 0);
    }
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

    if (s->diag) emit_diag_line(frame, s, side_pad, content_w, false);
    sb_puts(frame, "\x1b[J\x1b[?2026l");
}

static void refresh_tui_state(TuiState *s) {
    s->snap = sample_live(s->mode);
    if (s->diag) s->diag_info = probe_diag();
    int64_t now = probe_now_ms();
    tui_record_sample(s, now);
    history_push(&s->history, spark_char(s->snap.cpu_x10), now);
    history_push(&s->gpu_history, spark_char(s->snap.gpu.total), now);
    history_push(&s->net_history, spark_rate_char(s->snap.net_down), now);
}

KeyAction handle_key_byte(TuiState *s, int64_t key) {
    if (key == 'q' || key == 'Q' || key == 3) return KEY_QUIT;
    if (key >= 'A' && key <= 'Z') key += 'a' - 'A';
    int view = key >= '1' && key <= '8' ? (int)key - '0' :
        key == 's' ? SNAP_VIEW : key == '?' ? HELP_VIEW : key == ',' ? PREF_VIEW : 0;
    if (view || (s->panel && (key == 27 || key == 127 || key == 13))) {
        s->panel = view == s->panel ? 0 : view;
        s->offset = 0;
        s->notice[0] = 0;
        return KEY_REDRAW;
    }
    if (s->panel && (key == 'j' || key == 'k')) {
        if (key == 'j' && s->offset < 512) s->offset++;
        if (key == 'k' && s->offset) s->offset--;
        return KEY_REDRAW;
    }
    if (s->panel == SNAP_VIEW && (key == 'f' || key == 'g')) {
        save_snapshot(s, key == 'g');
        return KEY_REDRAW;
    }
    if (key == 'd') { s->diag = !s->diag; return KEY_REDRAW; }
    if (key == 'u') { s->ascii = !s->ascii; return KEY_REDRAW; }
    if (key == 'n') { s->nerd = !s->nerd; return KEY_REDRAW; }
    if (key == 't' && !getenv("NO_COLOR")) {
        if (!s->color) { s->color = true; s->light_theme = false; }
        else if (s->light_theme) s->color = false;
        else s->light_theme = true;
        return KEY_REDRAW;
    }
    if (key == 'c') {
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

bool parse_colorfgbg_light(const char *v) {
    if (!v || v[0] == '\0') return false;
    const char *semi = strrchr(v, ';');
    const char *bg = semi ? semi + 1 : v;
    if (bg[0] < '0' || bg[0] > '9') return false;
    char *end = NULL;
    errno = 0;
    long idx = strtol(bg, &end, 10);
    if (errno != 0 || end == bg || *end != '\0') return false;
    return idx >= 7 && idx <= 15;
}

static bool detect_light_theme(ThemeMode mode) {
    if (mode == THEME_LIGHT) return true;
    if (mode == THEME_DARK) return false;
    return parse_colorfgbg_light(getenv("COLORFGBG"));
}

int run_tui(SampleMask mode, bool diag, int64_t interval_s, bool compact,
            GlyphMode glyph_mode, ThemeMode theme_mode) {
    const char *term = getenv("TERM");
    if (!term || term[0] == '\0' || strcmp(term, "dumb") == 0) {
        fprintf(stderr, "m4-monitor: TUI requires an ANSI-capable terminal (TERM=%s; use --snapshot or --json)\n",
                (term && term[0]) ? term : "unset");
        return 1;
    }
    if (!term_is_tty()) {
        fprintf(stderr, "m4-monitor: TUI requires an interactive terminal (use --snapshot or --json)\n");
        return 1;
    }
    if (!term_enter_raw()) {
        fprintf(stderr, "m4-monitor: failed to enter raw terminal mode\n");
        return 1;
    }

    bool no_color = env_present("NO_COLOR");
    bool remote = env_present("SSH_CONNECTION") || env_present("SSH_TTY");

    TuiState state;
    memset(&state, 0, sizeof(state));
    state.mode = mode;
    state.interval_s = (interval_s >= 1 && interval_s <= 10) ? interval_s : 2;
    state.compact = compact;
    state.diag = diag;
    if (glyph_mode == GLYPH_UNICODE) state.ascii = false;
    else if (glyph_mode == GLYPH_ASCII) state.ascii = true;
    else state.ascii = remote;
    state.nerd = env_present("M4_NERD_FONT");
    state.color = !no_color;
    state.color_depth = detect_color_depth(getenv("COLORTERM"), getenv("TERM_PROGRAM"), term);
    state.light_theme = detect_light_theme(theme_mode);

    refresh_tui_state(&state);
    char *inventory = NULL;
    state.last_refresh_ms = probe_now_ms();

    static char frame_bufs[2][16384];
    static char diff_raw[16384];
    int cur_idx = 0;
    size_t prev_len = 0;
    bool dirty = true;
    int64_t next_early_ms = 0;
    while (!term_interrupted()) {
        if (term_check_suspend() || term_resized()) {
            dirty = true;
            prev_len = 0; /* shape/screen change: full redraw once */
        }

        if (dirty) {
            int64_t cols = 80, rows = 24;
            term_get_size(&cols, &rows);
            StrBuf frame;
            sb_init(&frame, frame_bufs[cur_idx], sizeof(frame_bufs[cur_idx]));
            render_frame(&state, cols, rows, &frame);
            size_t diff_len = frame_diff(frame_bufs[1 - cur_idx], prev_len,
                                         frame.data, frame.len,
                                         diff_raw, sizeof(diff_raw));
            if (diff_len > 0) term_write_all(diff_raw, (int64_t)diff_len);
            else term_write_all(frame.data, (int64_t)frame.len);
            cur_idx = 1 - cur_idx;
            prev_len = frame.len;
            dirty = false;
        }

        int64_t now = probe_now_ms();
        /* Sleep until the refresh deadline (forever when paused): keys and
         * SIGWINCH/SIGTERM interrupt poll (handlers have no SA_RESTART),
         * so no periodic wakeups are needed. */
        int64_t next_at = 0;
        int64_t wait_ms = -1;
        if (!state.paused) {
            next_at = state.last_refresh_ms + state.interval_s * 1000;
            if (next_early_ms > 0 && next_early_ms < next_at) next_at = next_early_ms;
            int64_t rem = next_at - now;
            wait_ms = rem > 0 ? rem : 0;
        }

        int64_t key = term_poll_key(wait_ms);
        if (key == -2) break;
        if (key < 0 && !state.paused && !term_interrupted()) {
            int64_t after = wait_ms > 0 ? probe_now_ms() : now;
            if (after < 0 || after >= next_at) {
                state.last_refresh_ms = after >= 0 ? after : now;
                next_early_ms = 0;
                refresh_tui_state(&state);
                state.snap.inventory_json = inventory;
                state.ticks++;
                dirty = true;
            }
        }
        if (key >= 0) {
            bool was_paused = state.paused;
            int64_t saved_refresh_ms = state.last_refresh_ms;
#ifdef __APPLE__
            int previous_panel = state.panel;
#endif
            KeyAction act = handle_key_byte(&state, key);
#ifdef __APPLE__
            if (previous_panel != state.panel) {
                bool needs_inventory = (state.panel >= 4 && state.panel <= 6) || state.panel == SNAP_VIEW;
                if (!needs_inventory) {
                    free(inventory);
                    inventory = NULL;
                } else if (!inventory) {
                    inventory = apple_inventory(state.mode, false);
                }
                state.snap.inventory_json = inventory;
            }
#endif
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

    free(inventory);
    term_leave_raw();
    return 0;
}
