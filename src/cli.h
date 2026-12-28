/* CLI argument parsing and help/version helpers. */
#ifndef M4_MONITOR_CLI_H
#define M4_MONITOR_CLI_H

#include <stdbool.h>
#include <stdint.h>

#define M4_MONITOR_VERSION "1.0.3"

typedef enum {
    CLI_UNKNOWN = 0,
    CLI_TUI_FULL,
    CLI_TUI_NO_NET,
    CLI_TUI_NO_DISK,
    CLI_TUI_MIN,
    CLI_TUI_NO_THERMAL,
    CLI_TUI_NO_GPU,
    CLI_TUI_NO_SMART,
    CLI_DIAG,
    CLI_SNAPSHOT,
    CLI_JSON,
    CLI_SERIAL,
    CLI_HELP,
    CLI_VERSION,
    CLI_INTERVAL,
    CLI_COMPACT,
    CLI_UNICODE,
    CLI_ASCII,
    CLI_THEME
} CliAction;

typedef enum {
    GLYPH_AUTO = 0,
    GLYPH_UNICODE = 1,
    GLYPH_ASCII = 2
} GlyphMode;

typedef enum {
    THEME_AUTO = 0,
    THEME_DARK = 1,
    THEME_LIGHT = 2
} ThemeMode;

const char *version_text(void);
const char *help_text(void);
int64_t parse_interval_s(const char *raw);
bool parse_theme_mode(const char *raw, ThemeMode *out);
CliAction arg_action(const char *arg);

#endif /* M4_MONITOR_CLI_H */
