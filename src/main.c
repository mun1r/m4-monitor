/* Entry point for m4-monitor. */
#include "cli.h"
#include "sampler.h"
#include "sampler_internal.h"
#include "snapshot.h"
#include "tui.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool emit_snapshot(Snapshot *snap, const char *inventory, bool json) {
    snap->inventory_json = inventory;
    size_t capacity = 32768 + (inventory ? strlen(inventory) : 0);
    char *out_raw = malloc(capacity);
    if (!out_raw) {
        return false;
    }
    StrBuf out;
    sb_init(&out, out_raw, capacity);
    if (json) snapshot_json(snap, &out);
    else snapshot_text(snap, &out);
    bool ok = true;
    if (out.len >= capacity - 1) {
        fprintf(stderr, "m4-monitor: snapshot output exceeded buffer capacity\n");
        ok = false;
    } else if (fwrite(out.data, 1, out.len, stdout) != out.len || fflush(stdout) != 0) {
        fprintf(stderr, "m4-monitor: failed to write output\n");
        ok = false;
    }
    free(out_raw);
    return ok;
}

int main(int argc, char **argv) {
    SampleMask mode = SAMPLE_ALL;
    GlyphMode glyph_mode = GLYPH_AUTO;
    ThemeMode theme_mode = THEME_AUTO;
    bool stream = false, demand = false;
    bool diag = false;
    bool compact = false;
    bool interval_set = false;
    bool tui_only_set = false;
    bool snapshot = false;
    bool json = false, serial = false;
    int64_t interval_s = 2;

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (strcmp(arg, "--") == 0) {
            if (i + 1 < argc) {
                fprintf(stderr, "m4-monitor: unexpected operand: %s\n", argv[i + 1]);
                return 2;
            }
            break;
        }
        if (strncmp(arg, "--interval=", 11) == 0) {
            const char *raw = arg + 11;
            int64_t parsed = parse_interval_s(raw);
            if (parsed < 0) {
                fprintf(stderr, "m4-monitor: --interval must be an integer 1..10 seconds (got: %s)\n", raw);
                return 2;
            }
            interval_s = parsed;
            interval_set = true;
            continue;
        }
        if (strncmp(arg, "--theme=", 8) == 0) {
            const char *raw = arg + 8;
            if (!parse_theme_mode(raw, &theme_mode)) {
                fprintf(stderr, "m4-monitor: --theme must be 'dark' or 'light' (got: %s)\n", raw);
                return 2;
            }
            tui_only_set = true;
            continue;
        }
        if (!strcmp(arg, "--json-stream")) { stream = true; continue; }
        if (!strcmp(arg, "--on-demand")) { demand = true; continue; }
        switch (arg_action(arg)) {
            case CLI_TUI_FULL:       mode = SAMPLE_ALL; break;
            case CLI_TUI_NO_NET:     mode &= ~SAMPLE_NET; break;
            case CLI_TUI_NO_DISK:    mode &= ~(SAMPLE_DISK | SAMPLE_SMART); break;
            case CLI_TUI_MIN:        mode = SAMPLE_MINIMAL; break;
            case CLI_TUI_NO_THERMAL: mode &= ~SAMPLE_THERMAL; break;
            case CLI_TUI_NO_GPU:     mode &= ~SAMPLE_GPU; break;
            case CLI_TUI_NO_SMART:   mode &= ~SAMPLE_SMART; break;
            case CLI_DIAG:           diag = true; break;
            case CLI_SNAPSHOT:       snapshot = true; break;
            case CLI_SERIAL:         serial = true; break;
            case CLI_JSON:           json = true; break;
            case CLI_HELP:           fputs(help_text(), stdout); return 0;
            case CLI_VERSION:        fputs(version_text(), stdout); return 0;
            case CLI_COMPACT:        compact = true; break;
            case CLI_UNICODE:        glyph_mode = GLYPH_UNICODE; tui_only_set = true; break;
            case CLI_ASCII:          glyph_mode = GLYPH_ASCII; tui_only_set = true; break;
            case CLI_THEME:
                if (i + 1 >= argc) {
                    fprintf(stderr, "m4-monitor: --theme requires 'dark' or 'light'\n");
                    return 2;
                }
                {
                    const char *raw = argv[++i];
                    if (!parse_theme_mode(raw, &theme_mode)) {
                        fprintf(stderr, "m4-monitor: --theme must be 'dark' or 'light' (got: %s)\n", raw);
                        return 2;
                    }
                    tui_only_set = true;
                }
                break;
            case CLI_INTERVAL:
                if (i + 1 >= argc) {
                    fprintf(stderr, "m4-monitor: --interval requires an integer 1..10\n");
                    return 2;
                }
                {
                    const char *raw = argv[++i];
                    int64_t parsed = parse_interval_s(raw);
                    if (parsed < 0) {
                        fprintf(stderr, "m4-monitor: --interval must be an integer 1..10 seconds (got: %s)\n", raw);
                        return 2;
                    }
                    interval_s = parsed;
                    interval_set = true;
                }
                break;
            case CLI_UNKNOWN:
                fprintf(stderr, "m4-monitor: unknown option: %s\n", arg);
                fputs(help_text(), stderr);
                return 2;
        }
    }

    if ((demand && (!stream || interval_set)) || (stream && (snapshot || json || serial))) {
        fprintf(stderr, "Use --json-stream with either --interval or --on-demand, without one-shot flags\n");
        return 2;
    }
    if (stream) json = true;
    if (serial && !snapshot && !json) {
        fprintf(stderr, "m4-monitor: --serial requires --snapshot or --json\n");
        return 2;
    }
    if (snapshot && json) {
        fprintf(stderr, "m4-monitor: --snapshot and --json cannot be combined\n");
        return 2;
    }

    if (!snapshot && !json) return run_tui(mode, diag, interval_s, compact, glyph_mode, theme_mode);

    if (interval_set && !stream) {
        fprintf(stderr, "m4-monitor: --interval requires TUI or --json-stream\n");
        return 2;
    }
    if (compact || diag || tui_only_set) {
        fprintf(stderr, "m4-monitor: --compact, --diag, --unicode, --ascii, and --theme apply only in TUI mode\n");
        return 2;
    }

    char *inventory = NULL;
#ifdef __APPLE__
    double next_inventory = 0;
#endif
    bool first = true, ok = true;
    do {
        if (demand) {
            int request = getchar();
            if (request == EOF) { ok = !ferror(stdin); break; }
            if (request != '\n') { ok = false; break; }
        }
        if (first) {
            (void)sample_live(mode);
            probe_wait_ms(1000);
        } else if (!demand) {
            probe_wait_ms(interval_s * 1000);
        }
        Snapshot snap = sample_live(mode);
#ifdef __APPLE__
        double now = probe_continuous_seconds();
        if (first || now >= next_inventory) {
            free(inventory);
            inventory = apple_inventory(mode, serial);
            next_inventory = now + 30;
        }
#endif
        ok = emit_snapshot(&snap, inventory, json);
        first = false;
    } while (stream && ok);
    free(inventory);
    return ok ? 0 : 1;
}
