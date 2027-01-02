/* Zero-allocation ANSI TUI renderer and event loop declarations. */
#ifndef M4_MONITOR_TUI_H
#define M4_MONITOR_TUI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cli.h"
#include "snapshot.h"
#include "strbuf.h"

typedef enum {
    KEY_NOOP = 0,
    KEY_REDRAW = 1,
    KEY_QUIT = 2
} KeyAction;

typedef enum {
    COLOR_TRUECOLOR = 0,
    COLOR_256 = 1,
    COLOR_16 = 2
} ColorDepth;

typedef struct {
    Snapshot snap;
    History history;
    History gpu_history;
    History net_history;
    int64_t values[60][8], times[60];
    size_t samples;
    int panel, offset;
    bool nerd;
    char notice[100];
    uint64_t ticks;
    SampleMask mode;
    int64_t interval_s;
    bool paused;
    bool compact;
    bool force_full;
    int64_t view_w;
    int64_t view_h;
    bool diag;
    bool ascii;
    bool color;
    ColorDepth color_depth;
    bool light_theme;
    ProbeDiag diag_info;
    int64_t last_refresh_ms;
} TuiState;

const char *bar_filled(int64_t permille, int64_t width, bool ascii, char *buf, size_t cap);
const char *bar_empty(int64_t permille, int64_t width, bool ascii, char *buf, size_t cap);
const char *bar_track(int64_t permille, int64_t width, bool ascii, char *buf, size_t cap);
const char *spark_block(const char *history, size_t hist_len, int64_t width, bool ascii, char *buf, size_t cap);

ColorDepth detect_color_depth(const char *colorterm, const char *term_program, const char *term);
bool parse_colorfgbg_light(const char *v);
bool auto_compact_needed(int64_t width, int64_t height, bool diag);
void tui_record_sample(TuiState *s, int64_t timestamp);
KeyAction handle_key_byte(TuiState *s, int64_t key);
void render_frame(TuiState *s, int64_t width, int64_t height, StrBuf *out);
/* Row-diff between two rendered frames: writes only changed rows with
 * absolute cursor moves into out. Returns bytes written, or 0 when the
 * caller should send the full frame (first frame, shape change, or the
 * diff would not be smaller). Visual result is identical to full redraw. */
size_t frame_diff(const char *prev, size_t prev_len,
                  const char *cur, size_t cur_len, char *out, size_t cap);
int run_tui(SampleMask mode, bool diag, int64_t interval_s, bool compact,
            GlyphMode glyph_mode, ThemeMode theme_mode);

#endif /* M4_MONITOR_TUI_H */
