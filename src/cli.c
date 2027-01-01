/* CLI argument parsing helpers (shared by main.c and monitor_test.c). */
#include "cli.h"
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

const char *version_text(void) {
    return "m4-monitor " M4_MONITOR_VERSION " (C11)\n";
}

const char *help_text(void) {
    return "m4-monitor - Terminal system monitor for Apple Silicon and Linux (C11)\n\n"
           "Usage: m4-monitor [options]\n\n"
           "Without options: open TUI (q/Q/Ctrl-C quit, c compact/full, Space/p pause, +/- interval).\n\n"
           "Options:\n"
           "  --compact, -c           compact dashboard (ideal for split panes)\n"
           "  --snapshot              one-shot plain-text snapshot, then exit\n"
           "  --json                  one-shot JSON snapshot, then exit\n"
           "  --json-stream           continuous newline-delimited JSON\n"
           "  --on-demand             stream one sample per stdin newline until EOF\n"
           "  --serial                include Mac serial in --snapshot or --json (private)\n"
           "  --interval <1..10>      TUI or stream interval in seconds (default 2)\n"
           "  --unicode               force Unicode box-drawing and block glyphs\n"
           "  --ascii                 force ASCII glyphs\n"
           "  --theme <dark|light>    color theme (default: auto via COLORFGBG)\n"
           "  --tui                   full TUI (same as no options)\n"
           "  --diag                  show sampler timing diagnostics footer in TUI\n"
           "  --help, -h              show this help\n"
           "  --version, -V           show version\n\n"
           "Diagnostic flags (composable; isolate samplers):\n"
           "  --tui-no-net            skip network refresh\n"
           "  --tui-no-disk           skip disk and SMART refresh\n"
           "  --tui-min               CPU and memory only\n"
           "  --tui-no-thermal        skip fan, thermal state and power source refresh\n"
           "  --tui-no-smart          skip SMART refresh\n"
           "  --tui-no-gpu            skip GPU refresh\n\n"
           "Environment:\n"
           "  NO_COLOR=1              disable color output\n"
           "  TERM=dumb               refuse TUI (use --snapshot or --json)\n"
           "  SSH_CONNECTION/SSH_TTY  auto-select ASCII glyphs (override with --unicode)\n"
           "  COLORFGBG               auto-detect light theme when background >= 7\n\n"
           "Sensor availability varies by platform. Power source and SMART data are cached.\n";
}

int64_t parse_interval_s(const char *raw) {
    if (!raw) return -1;
    while (*raw && isspace((unsigned char)*raw)) raw++;
    if (*raw == '\0') return -1;
    char *end = NULL;
    errno = 0;
    long v = strtol(raw, &end, 10);
    if (errno != 0 || end == raw) return -1;
    while (*end && isspace((unsigned char)*end)) end++;
    if (*end != '\0') return -1;
    return (v >= 1 && v <= 10) ? (int64_t)v : -1;
}

bool parse_theme_mode(const char *raw, ThemeMode *out) {
    if (!raw || !out) return false;
    if (strcmp(raw, "dark") == 0) { *out = THEME_DARK; return true; }
    if (strcmp(raw, "light") == 0) { *out = THEME_LIGHT; return true; }
    return false;
}

CliAction arg_action(const char *arg) {
    if (!arg) return CLI_UNKNOWN;
    if (strcmp(arg, "--tui") == 0) return CLI_TUI_FULL;
    if (strcmp(arg, "--tui-no-net") == 0) return CLI_TUI_NO_NET;
    if (strcmp(arg, "--tui-no-disk") == 0) return CLI_TUI_NO_DISK;
    if (strcmp(arg, "--tui-min") == 0) return CLI_TUI_MIN;
    if (strcmp(arg, "--tui-no-thermal") == 0) return CLI_TUI_NO_THERMAL;
    if (strcmp(arg, "--tui-no-gpu") == 0) return CLI_TUI_NO_GPU;
    if (strcmp(arg, "--tui-no-smart") == 0) return CLI_TUI_NO_SMART;
    if (strcmp(arg, "--diag") == 0) return CLI_DIAG;
    if (strcmp(arg, "--snapshot") == 0) return CLI_SNAPSHOT;
    if (strcmp(arg, "--serial") == 0) return CLI_SERIAL;
    if (strcmp(arg, "--json") == 0) return CLI_JSON;
    if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) return CLI_HELP;
    if (strcmp(arg, "--version") == 0 || strcmp(arg, "-V") == 0) return CLI_VERSION;
    if (strcmp(arg, "--interval") == 0) return CLI_INTERVAL;
    if (strcmp(arg, "--compact") == 0 || strcmp(arg, "-c") == 0) return CLI_COMPACT;
    if (strcmp(arg, "--unicode") == 0) return CLI_UNICODE;
    if (strcmp(arg, "--ascii") == 0) return CLI_ASCII;
    if (strcmp(arg, "--theme") == 0) return CLI_THEME;
    return CLI_UNKNOWN;
}
