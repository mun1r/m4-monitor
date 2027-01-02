/* Comprehensive pure C11 unit tests for formatters, CLI, JSON, and TUI layout.
 * Compiled and executed under -Wall -Wextra -Werror -fsanitize=address,undefined. */
#include "cli.h"
#include "sampler_internal.h"
#include "snapshot.h"
#include "term.h"
#include "tui.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static bool contains(const char *hay, const char *needle) {
    return hay && needle && strstr(hay, needle) != NULL;
}

static void test_formatters(void) {
    char b[64];
    assert(strcmp(format_bytes(-1, b, sizeof(b)), "--") == 0);
    assert(strcmp(format_bytes(542, b, sizeof(b)), "542 B") == 0);
    assert(strcmp(format_bytes(1536, b, sizeof(b)), "1.5 KiB") == 0);
    assert(strcmp(format_bytes(1048575, b, sizeof(b)), "1.0 MiB") == 0);
    assert(strcmp(format_bytes(1073741823, b, sizeof(b)), "1.0 GiB") == 0);
    assert(strcmp(format_bytes(1099511627776LL, b, sizeof(b)), "1.0 TiB") == 0);
    assert(strcmp(format_rate(542, b, sizeof(b)), "542 B/s") == 0);
    assert(strcmp(format_rate(1536, b, sizeof(b)), "1.5 KiB/s") == 0);
    assert(strcmp(format_rate(10240, b, sizeof(b)), "10.0 KiB/s") == 0);
    assert(strcmp(format_rate(1048575, b, sizeof(b)), "1.0 MiB/s") == 0);
    assert(strcmp(format_percent_x10(-1, b, sizeof(b)), "--") == 0);
    assert(strcmp(format_percent_x10(123, b, sizeof(b)), "12.3%") == 0);
    assert(strcmp(format_temp_x10(487, false, b, sizeof(b)), "48.7 °C") == 0);
    assert(strcmp(format_temp_x10(487, true, b, sizeof(b)), "48.7 C") == 0);
    assert(strcmp(format_tb_x100(512, b, sizeof(b)), "5.12 TB") == 0);
    assert(strcmp(uptime_str(90061, b, sizeof(b)), "1d 1h 1m") == 0);
    assert(strcmp(format_loadavg(186, 168, 166, b, sizeof(b)), "1.86 1.68 1.66") == 0);
    assert(strcmp(format_link_speed(-1, b, sizeof(b)), "--") == 0);
    assert(strcmp(format_link_speed(1000000000LL, b, sizeof(b)), "1 Gbps") == 0);
    assert(strcmp(format_link_speed(2500000000LL, b, sizeof(b)), "2.5 Gbps") == 0);
    assert(strcmp(format_link_speed(866000000LL, b, sizeof(b)), "866 Mbps") == 0);
    assert(strcmp(format_link_speed(100000000LL, b, sizeof(b)), "100 Mbps") == 0);
}

static void test_bars_and_sparklines(void) {
    char b[128];
    assert(strcmp(bar_filled(125, 4, false, b, sizeof(b)), "▌") == 0);
    assert(strcmp(bar_empty(125, 4, false, b, sizeof(b)), "───") == 0);
    assert(strcmp(bar_filled(10, 10, false, b, sizeof(b)), "▏") == 0);
    assert(strcmp(bar_empty(10, 10, false, b, sizeof(b)), "─────────") == 0);
    assert(strcmp(bar_track(-1, 4, false, b, sizeof(b)), "┄┄┄┄") == 0);
    assert(strcmp(bar_track(0, 4, false, b, sizeof(b)), "────") == 0);
    assert(strcmp(bar_track(-1, 4, true, b, sizeof(b)), "????") == 0);
    const char *hist = " .:-=+*#@";
    assert(strcmp(spark_block(hist, strlen(hist), 60, false, b, sizeof(b)), " ▁▂▃▄▅▆▇█") == 0);
    assert(strcmp(spark_block(hist, strlen(hist), 4, false, b, sizeof(b)), "▅▆▇█") == 0);
}

static void test_cli_and_keys(void) {
    assert(parse_interval_s("1") == 1);
    assert(parse_interval_s("10") == 10);
    assert(parse_interval_s("0") == -1);
    assert(parse_interval_s("11") == -1);
    assert(parse_interval_s("abc") == -1);

    TuiState s;
    memset(&s, 0, sizeof(s));
    s.interval_s = 2;
    assert(handle_key_byte(&s, 'q') == KEY_QUIT);
    assert(handle_key_byte(&s, 3) == KEY_QUIT);
    assert(handle_key_byte(&s, ' ') == KEY_REDRAW);
    assert(s.paused == true);
    assert(handle_key_byte(&s, 'p') == KEY_REDRAW);
    assert(s.paused == false);
    assert(arg_action("--compact") == CLI_COMPACT);
    assert(arg_action("-c") == CLI_COMPACT);
    assert(arg_action("--tui-no-net") == CLI_TUI_NO_NET);
    assert(arg_action("--unicode") == CLI_UNICODE);
    assert(arg_action("--ascii") == CLI_ASCII);
    assert(arg_action("--theme") == CLI_THEME);
    assert(arg_action("--unknown-flag") == CLI_UNKNOWN);
    ThemeMode tm = THEME_AUTO;
    assert(parse_theme_mode("dark", &tm) && tm == THEME_DARK);
    assert(parse_theme_mode("light", &tm) && tm == THEME_LIGHT);
    assert(!parse_theme_mode("solarized", &tm));
    assert(handle_key_byte(&s, 'c') == KEY_REDRAW);
    assert(s.compact == true);
    assert(handle_key_byte(&s, 'C') == KEY_REDRAW);
    assert(s.compact == false);
    assert(handle_key_byte(&s, '-') == KEY_REDRAW);
    assert(s.interval_s == 1);
    assert(handle_key_byte(&s, '-') == KEY_NOOP);
    assert(handle_key_byte(&s, '+') == KEY_REDRAW);
    assert(s.interval_s == 2);
}

static void test_snapshot_json_escapes_and_nulls(void) {
    Snapshot s = snapshot_empty();
    s.cpus = 10;
    s.uptime = 60;
    s.total_memory = 17179869184LL;
    s.load_1m_x100 = 176;
    s.load_5m_x100 = 160;
    s.load_15m_x100 = 146;
    snprintf(s.smart_model, sizeof(s.smart_model), "APPLE \"SSD\"\\M4");

    char buf[8192];
    StrBuf sb;
    sb_init(&sb, buf, sizeof(buf));
    snapshot_json(&s, &sb);
    assert(contains(sb.data, "\"logical_cpus\":10"));
    assert(contains(sb.data, "\"load_average\":[1.76,1.60,1.46]"));
    assert(contains(sb.data, "\"cpu_percent\":null"));
    assert(contains(sb.data, "\"model\":\"APPLE \\\"SSD\\\"\\\\M4\""));
}

static void test_core_kind_contract(void) {
    assert(PROBE_CORE_UNKNOWN != PROBE_CORE_E);
    assert(PROBE_CORE_UNKNOWN != PROBE_CORE_P);
    assert(PROBE_CORE_E != PROBE_CORE_P);
    assert(strcmp(core_kind_tag(PROBE_CORE_E), "E") == 0);
    assert(strcmp(core_kind_tag(PROBE_CORE_P), "P") == 0);
    assert(strcmp(core_kind_tag(PROBE_CORE_UNKNOWN), "C") == 0);

    Snapshot s = snapshot_empty();
    s.core_count = 2;
    s.core_slots[0] = 0; s.core_kinds[0] = PROBE_CORE_E; s.core_pcts[0] = 123;
    s.core_slots[1] = 6; s.core_kinds[1] = PROBE_CORE_P; s.core_pcts[1] = 456;
    char buf[8192];
    StrBuf sb;
    sb_init(&sb, buf, sizeof(buf));
    snapshot_json(&s, &sb);
    assert(contains(sb.data, "{\"id\":0,\"kind\":\"E\",\"percent\":12.3}"));
    assert(contains(sb.data, "{\"id\":6,\"kind\":\"P\",\"percent\":45.6}"));
}

static int64_t max_line_cols(const char *frame) {
    int64_t best = 0, cols = 0;
    bool esc = false;
    for (const unsigned char *p = (const unsigned char *)frame; *p; p++) {
        unsigned char c = *p;
        if (esc) {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) esc = false;
            continue;
        }
        if (c == '\x1b') { esc = true; continue; }
        if (c == '\n') { if (cols > best) best = cols; cols = 0; continue; }
        if (c == '\r') continue;
        if ((c & 0xC0U) != 0x80U) cols++;
    }
    if (cols > best) best = cols;
    return best;
}

static int64_t count_lines(const char *frame) {
    int64_t nl = 0;
    for (const char *p = frame; *p; p++) if (*p == '\n') nl++;
    return nl + 1;
}

static void strip_ansi(const char *in, char *out, size_t cap) {
    size_t j = 0;
    bool esc = false;
    for (size_t i = 0; in[i] && j + 1 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if (esc) {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) esc = false;
            continue;
        }
        if (c == '\x1b') { esc = true; continue; }
        if (c == '\r') continue;
        out[j++] = (char)c;
    }
    out[j] = '\0';
}

static void test_render_frame_smoke(void) {
    TuiState s;
    memset(&s, 0, sizeof(s));
    s.snap = snapshot_empty();
    s.snap.cpus = 10;
    s.snap.uptime = 90061;
    s.snap.load_1m_x100 = 186;
    s.snap.load_5m_x100 = 168;
    s.snap.load_15m_x100 = 166;
    s.snap.cpu_x10 = 115;
    s.snap.p_cores = 4;
    s.snap.e_cores = 6;
    s.snap.cpu_p_x10 = 4;
    s.snap.cpu_e_x10 = 190;
    s.interval_s = 2;
    s.color = true;
    s.ascii = false;

    static char fbuf[32768];
    StrBuf sb;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 120, 29, &sb);
    assert(contains(sb.data, "M4 Monitor"));
    assert(contains(sb.data, "load 1.86 1.68 1.66"));
    assert(contains(sb.data, "Total "));
    assert(contains(sb.data, "Read    "));
    assert(contains(sb.data, "Storage "));
    assert(contains(sb.data, "Life "));
    assert(contains(sb.data, "Wear "));
    assert(!contains(sb.data, "used --"));
    assert(contains(sb.data, "GPU"));
    assert(contains(sb.data, "SYSTEM"));
    assert(contains(sb.data, "Thermal "));
    assert(contains(sb.data, "Compact"));
    assert(contains(sb.data, " 2s"));
    assert(count_lines(sb.data) <= 30);

    s.diag = true;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 120, 31, &sb);
    assert(count_lines(sb.data) <= 31);
    s.diag = false;

    s.compact = true;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 80, 14, &sb);
    assert(contains(sb.data, "M4 Monitor"));
    assert(contains(sb.data, "CPU     "));
    assert(contains(sb.data, "Memory  "));
    assert(contains(sb.data, "Network "));
    assert(contains(sb.data, "Disk    "));
    assert(contains(sb.data, "System  "));
    assert(contains(sb.data, "Fan     "));
    assert(!contains(sb.data, "╭"));
    assert(contains(sb.data, "────"));
    assert(contains(sb.data, "SMART   "));
    assert(contains(sb.data, "· Life "));
    assert(contains(sb.data, "written"));
    assert(!contains(sb.data, "wear "));
    assert(!contains(sb.data, "°C"));
    assert(contains(sb.data, "Full"));

    s.snap.smart_status_ok = 0;
    s.ascii = true;
    s.color = false;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 80, 9, &sb);
    assert(contains(sb.data, "[SMART WARNING]"));
    assert(count_lines(sb.data) <= 9);
    assert(!contains(sb.data, "─"));
}

static void test_layout_fit_and_toggle(void) {
    TuiState s;
    memset(&s, 0, sizeof(s));
    s.snap = snapshot_empty();
    s.snap.cpus = 10;
    s.snap.cpu_x10 = 500;
    s.snap.mem_used = 8589934592LL;
    s.snap.total_memory = 17179869184LL;
    s.snap.root_used = 107374182400LL;
    s.snap.root_total = 245107195904LL;
    s.interval_s = 2;
    s.color = false;
    s.ascii = true;

    assert(auto_compact_needed(80, 24, false) == true);
    assert(auto_compact_needed(80, 30, false) == false);
    assert(auto_compact_needed(120, 24, false) == false);

    static char fbuf[32768];
    StrBuf sb;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 80, 24, &sb);
    assert(count_lines(sb.data) <= 24);
    assert(contains(sb.data, "Thermal"));
    assert(!contains(sb.data, "█"));
    assert(contains(sb.data, "?"));

    assert(handle_key_byte(&s, 'c') == KEY_REDRAW);
    assert(s.force_full == true && s.compact == false);
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 80, 24, &sb);
    assert(contains(sb.data, "MEMORY"));
    assert(handle_key_byte(&s, 'c') == KEY_REDRAW);
    assert(s.force_full == false && s.compact == false);
    assert(handle_key_byte(&s, 'c') == KEY_REDRAW);
    assert(s.force_full == true);
    assert(handle_key_byte(&s, 'c') == KEY_REDRAW);
    assert(s.force_full == false && s.compact == false);
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 120, 31, &sb);
    assert(contains(sb.data, "Compact"));

    s.paused = true;
    s.snap.uptime = 12 * 86400 + 10 * 3600 + 30 * 60;
    s.snap.load_1m_x100 = 154;
    s.snap.load_5m_x100 = 159;
    s.snap.load_15m_x100 = 164;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 100, 30, &sb);
    assert(max_line_cols(sb.data) <= 100);
    s.paused = false;

    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 64, 14, &sb);
    assert(max_line_cols(sb.data) <= 64);
    assert(contains(sb.data, " 2s"));

    s.compact = false;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 36, 12, &sb);
    assert(max_line_cols(sb.data) <= 36);
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 48, 14, &sb);
    assert(max_line_cols(sb.data) <= 48);
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 50, 20, &sb);
    assert(max_line_cols(sb.data) <= 50);
}

static void assert_clean_fit(TuiState *s, int64_t w, int64_t h) {
    static char fbuf[32768], plain[32768];
    StrBuf sb;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(s, w, h, &sb);
    assert(count_lines(sb.data) <= h);
    assert(max_line_cols(sb.data) <= w);
    strip_ansi(sb.data, plain, sizeof(plain));
    /* Aligned fields may contain padding. Reject labels with no value. */
    const char *labels[] = {"write ", "Write ", "wired ", "Wired ", "↑ "};
    for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
        const char *pos = plain;
        while ((pos = strstr(pos, labels[i]))) {
            pos += strlen(labels[i]);
            while (*pos == ' ') pos++;
            assert(*pos == '-' || (*pos >= '0' && *pos <= '9'));
        }
    }
}

static void test_high_load_no_dangling_and_fit(void) {
    TuiState s;
    memset(&s, 0, sizeof(s));
    s.snap = snapshot_empty();
    s.snap.cpus = 10;
    s.snap.uptime = 2 * 86400 + 2 * 3600 + 20 * 60;
    s.snap.load_1m_x100 = 167; s.snap.load_5m_x100 = 162; s.snap.load_15m_x100 = 157;
    s.snap.cpu_x10 = 1000; s.snap.p_cores = 4; s.snap.e_cores = 6;
    s.snap.cpu_p_x10 = 1000; s.snap.cpu_e_x10 = 1000;
    s.snap.core_count = 10;
    for (int i = 0; i < 10; i++) {
        s.snap.core_slots[i] = i;
        s.snap.core_kinds[i] = (i < 6) ? PROBE_CORE_E : PROBE_CORE_P;
        s.snap.core_pcts[i] = 1000;
    }
    s.snap.total_memory = 17179869184LL;
    s.snap.mem_used = 11489037516LL; s.snap.mem_app = 6871947673LL;
    s.snap.mem_wired = 1717986918LL; s.snap.mem_compressed = 2791728742LL;
    s.snap.mem_cache = 4080218931LL; s.snap.mem_free = 1288490188LL;
    s.snap.net_down = 123456789LL; s.snap.net_up = 98765432LL;
    s.snap.net_sess_down = 1234567890LL; s.snap.net_sess_up = 987654321LL;
    snprintf(s.snap.eth_name, sizeof(s.snap.eth_name), "en0");
    snprintf(s.snap.eth_ip, sizeof(s.snap.eth_ip), "192.168.45.214");
    s.snap.eth_down = 123456789LL; s.snap.eth_up = 98765432LL;
    snprintf(s.snap.wifi_name, sizeof(s.snap.wifi_name), "en1");
    snprintf(s.snap.wifi_ip, sizeof(s.snap.wifi_ip), "192.168.45.245");
    s.snap.wifi_down = 12345678LL; s.snap.wifi_up = 5120000LL;
    s.snap.disk_read = 512345678LL; s.snap.disk_write = 123456789LL;
    s.snap.disk_sess_read = 163840; s.snap.disk_sess_write = 2202009;
    s.snap.root_total = 245107195904LL; s.snap.root_used = 108125800000LL; s.snap.root_avail = 136981395904LL;
    s.snap.smart_status_ok = 1; s.snap.smart_wear_remaining = 100; s.snap.smart_percentage_used = 0;
    s.snap.smart_spare = 100; s.snap.smart_spare_threshold = 99; s.snap.smart_media_errors = 0;
    s.snap.smart_written_tb_x100 = 528; s.snap.smart_read_tb_x100 = 612; s.snap.smart_temp_c_x10 = 329;
    snprintf(s.snap.smart_model, sizeof(s.snap.smart_model), "APPLE SSD AP0256Z");
    s.interval_s = 2; s.color = true; s.ascii = false;

    assert_clean_fit(&s, 120, 30);
    assert_clean_fit(&s, 120, 36);
    assert_clean_fit(&s, 100, 29);
    assert_clean_fit(&s, 80, 30);
    assert_clean_fit(&s, 80, 48);
    assert_clean_fit(&s, 56, 30);
    s.force_full = true;
    assert_clean_fit(&s, 36, 24);
    assert_clean_fit(&s, 36, 48);
    s.force_full = false;
    s.compact = true;
    assert_clean_fit(&s, 120, 30);
    assert_clean_fit(&s, 72, 14);
    assert_clean_fit(&s, 56, 14);
    assert_clean_fit(&s, 36, 12);
    assert_clean_fit(&s, 30, 12);

    static char fbuf[32768], plain[32768];
    StrBuf sb;
    /* Both layouts must preserve SMART status without relying on color. */
    for (int compact = 0; compact <= 1; compact++) {
        s.compact = compact;
        const char *labels[] = { "--", "WARNING", "OK" };
        for (int status = -1; status <= 1; status++) {
            s.snap.smart_status_ok = status;
            sb_init(&sb, fbuf, sizeof(fbuf));
            render_frame(&s, 120, 29, &sb);
            strip_ansi(sb.data, plain, sizeof(plain));
            char expected[32];
            snprintf(expected, sizeof(expected), "SMART   %s", labels[status + 1]);
            assert(contains(plain, expected));
        }
    }

    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 120, 30, &sb);
    strip_ansi(sb.data, plain, sizeof(plain));
    assert(contains(plain, "Fan     "));
    assert(contains(plain, "comp 2.6 GiB"));

    s.compact = false;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 120, 29, &sb);
    strip_ansi(sb.data, plain, sizeof(plain));
    assert(contains(plain, "Wear 0%"));
    assert(!contains(plain, "used 0%"));

    s.snap.gpu = (GpuUsage){950, 880, 721};
    s.snap.fan = (FanReading){1010, 4900};
    s.snap.processes = 812;
    s.snap.memory_pressure = 2;
    s.snap.swap_used = 1073741824LL;
    s.snap.eth_link_bps = 1000000000LL;
    s.snap.wifi_link_bps = 866000000;
    s.snap.thermal_state = 1;
    s.snap.low_power_mode = 1;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 120, 29, &sb);
    strip_ansi(sb.data, plain, sizeof(plain));
    assert(!contains(plain, "SoC"));
    assert(contains(plain, "Render  ") && contains(plain, "Tiler   "));
    assert(contains(plain, "1010 / 4900 RPM"));
    assert(contains(plain, "812 procs"));
    assert(contains(plain, "pressure Warning"));
    assert(contains(plain, "[MEM WARNING]"));
    assert(contains(plain, "[THERMAL FAIR]"));
    assert(contains(plain, "Swap 1.0 GiB"));
    assert(contains(plain, "Eth 1 Gbps · Wi-Fi 866 Mbps"));
    assert(contains(plain, "Thermal Fair"));
    assert(contains(plain, "Low Power On"));
    assert(contains(plain, "P-Core  "));
    assert(contains(plain, "Wi-Fi"));
    assert_clean_fit(&s, 100, 30);
    assert_clean_fit(&s, 120, 30);

    s.interval_s = 8;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 120, 36, &sb);
    strip_ansi(sb.data, plain, sizeof(plain));
    assert(contains(plain, "± 8s"));
    s.interval_s = 2;

    /* Narrow compact: no mid-word footer chop, no trailing space, atomic P:/E: */
    s.compact = true;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 80, 14, &sb);
    strip_ansi(sb.data, plain, sizeof(plain));
    assert(contains(plain, "R:88.0% T:72.1%"));
    assert(contains(plain, "1010 / 4900 RPM"));
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 40, 12, &sb);
    strip_ansi(sb.data, plain, sizeof(plain));
    assert(!contains(plain, "inte"));
    assert(contains(plain, "P · C · ± 2s"));
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 30, 12, &sb);
    strip_ansi(sb.data, plain, sizeof(plain));
    assert(!contains(plain, "P:") || contains(plain, "E:"));
    assert(!contains(plain, " \n"));
    size_t plen = strlen(plain);
    assert(plen > 0 && plain[plen - 1] != ' ');
    s.compact = false;

    /* Light theme must not emit dark INK_TEXT (#d5dcf5) escape */
    s.light_theme = true;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 120, 30, &sb);
    assert(!contains(sb.data, "\x1b[38;2;213;220;245m"));
    assert(!contains(sb.data, "\x1b[1;38;2;213;220;245m"));
    assert(contains(sb.data, "\x1b[38;2;107;116;137m"));
}

static void test_json_nulls_and_version(void) {
    Snapshot s = snapshot_empty();
    char buf[8192];
    StrBuf sb;
    sb_init(&sb, buf, sizeof(buf));
    snapshot_json(&s, &sb);
    assert(contains(sb.data, "\"logical_cpus\":null"));
    assert(contains(sb.data, "\"uptime_seconds\":null"));
    assert(contains(sb.data, "\"memory_total_bytes\":null"));
    assert(contains(sb.data, "\"thermal_state\":null"));
    assert(contains(sb.data, "\"low_power_mode\":null"));
    assert(contains(sb.data, "\"gpu_percent\":null"));
    assert(!contains(sb.data, "power_mw"));
    assert(contains(sb.data, "\"fan_rpm\":null"));
    assert(contains(sb.data, "\"memory_pressure\":null"));
    assert(contains(sb.data, "\"memory_pressure_level\":null"));
    assert(contains(sb.data, "\"processes\":null"));
    assert(contains(sb.data, "\"swap_used_bytes\":null"));
    assert(contains(sb.data, "\"swap_total_bytes\":null"));
    assert(contains(sb.data, "\"link_speed_bps\":null"));
    s.gpu = (GpuUsage){-1, 318, 0};
    s.fan = (FanReading){0, 4900};
    s.thermal_state = 1; s.low_power_mode = 1; s.memory_pressure = 4;
    s.processes = 812; s.swap_used = 1073741824LL; s.swap_total = 2147483648LL;
    snprintf(s.eth_name, sizeof(s.eth_name), "en0");
    snprintf(s.wifi_name, sizeof(s.wifi_name), "en1");
    s.eth_link_bps = 1000000000LL; s.wifi_link_bps = 866000000LL;
    sb_init(&sb, buf, sizeof(buf));
    snapshot_json(&s, &sb);
    assert(contains(sb.data, "\"thermal_state\":\"Fair\""));
    assert(contains(sb.data, "\"gpu_renderer_percent\":31.8"));
    assert(contains(sb.data, "\"gpu_tiler_percent\":0.0"));
    assert(contains(sb.data, "\"fan_rpm\":0,\"fan_max_rpm\":4900"));
    assert(!contains(sb.data, "gpu_memory_in_use_bytes"));
    assert(contains(sb.data, "\"low_power_mode\":true"));
    assert(contains(sb.data, "\"memory_pressure\":\"Critical\""));
    assert(contains(sb.data, "\"memory_pressure_level\":4"));
    assert(contains(sb.data, "\"processes\":812"));
    assert(contains(sb.data, "\"swap_used_bytes\":1073741824"));
    assert(contains(sb.data, "\"swap_total_bytes\":2147483648"));
    assert(contains(sb.data, "\"link_speed_bps\":1000000000"));
    assert(contains(sb.data, "\"link_speed_bps\":866000000"));
    sb_init(&sb, buf, sizeof(buf));
    snapshot_text(&s, &sb);
    assert(contains(sb.data, "thermal_state: Fair"));
    assert(contains(sb.data, "low_power_mode: On"));
    assert(contains(sb.data, "memory_pressure: Critical (4)"));
    assert(contains(sb.data, "processes: 812"));
    assert(contains(sb.data, "swap_used: 1.0 GiB / 2.0 GiB"));
    assert(contains(sb.data, "link_speed 1 Gbps"));
    assert(contains(sb.data, "link_speed 866 Mbps"));
    assert(strcmp(version_text(), "m4-monitor " M4_MONITOR_VERSION " (C11)\n") == 0);
}

static void test_system_metrics(void) {
    TuiState state = {0};
    state.interval_s = 2;
    state.mode = SAMPLE_ALL;
    state.snap = snapshot_empty();
    Snapshot *s = &state.snap;
    static char buf[32768], plain[32768];
    StrBuf out;
    sb_init(&out, buf, sizeof(buf));
    snapshot_json(s, &out);
    assert(contains(buf, "\"vm_pageouts\":null"));
    assert(contains(buf, "\"rssi_dbm\":null"));
    assert(contains(buf, "\"adapter_rating_w\":null"));
    assert(!contains(buf, "serial"));
    assert(arg_action("--serial") == CLI_SERIAL);

    s->vm = (VmCounters){0, 1200, 813};
    s->radio = (WifiRadio){-52, -93, 44, "802.11ax"};
    strcpy(s->chip, "Apple M4");
    strcpy(s->model, "Mac16,10");
    strcpy(s->os, "15.4");
    strcpy(s->power_source, "AC Power");
    s->adapter_rating = 67;
    s->swap_used = 0;
    s->swap_total = 1073741824;
    s->inventory_json = "{\"displays\":[{\"refresh_hz\":null}]}";
    sb_init(&out, buf, sizeof(buf));
    snapshot_json(s, &out);
    assert(contains(buf, "\"inventory\":{\"displays\":["));
    assert(contains(buf, "\"vm_pageouts\":0"));
    assert(contains(buf, "\"vm_compressions\":1200"));
    assert(contains(buf, "\"vm_decompressions\":813"));
    assert(contains(buf, "\"rssi_dbm\":-52"));
    assert(contains(buf, "\"noise_dbm\":-93"));
    assert(contains(buf, "\"channel\":44"));
    assert(contains(buf, "\"phy\":\"802.11ax\""));
    assert(contains(buf, "\"adapter_rating_w\":67"));
    sb_init(&out, buf, sizeof(buf));
    snapshot_text(s, &out);
    assert(contains(buf, "wifi_noise: -93 dBm"));
    assert(contains(buf, "power_source: AC Power"));
    sb_init(&out, buf, sizeof(buf));
    render_frame(&state, 120, 29, &out);
    strip_ansi(buf, plain, sizeof(plain));
    assert(contains(plain, "Apple M4"));
    assert(contains(plain, "-52 dBm"));
    assert(contains(plain, "Pageouts 0"));
    assert(contains(plain, "Swap 0 B / 1.0 GiB"));
    assert(contains(plain, "Rated 67 W"));
    for (int width = 40; width <= 140; width += 10) {
        assert_clean_fit(&state, width, 30);
        assert_clean_fit(&state, width, 14);
    }
}

static void test_alerts_and_ascii(void) {
    TuiState s = {.ascii = true, .paused = true, .interval_s = 2};
    s.snap = snapshot_empty();
    s.snap.memory_pressure = 4;
    s.snap.smart_status_ok = 0;
    s.snap.thermal_state = 3;
    s.snap.adapter_rating = 67;
    s.snap.eth_link_bps = 1000000000;
    s.snap.vm = (VmCounters){0, 1200, 813};
    s.snap.radio = (WifiRadio){-52, -93, 44, "802.11ax"};
    strcpy(s.snap.model, "Mac16,10");
    strcpy(s.snap.os, "15.4");
    strcpy(s.snap.power_source, "AC Power");
    strcpy(s.snap.smart_model, "APPLE SSD");
    static char buf[32768], plain[32768];
    StrBuf out;
    for (int w = 30; w <= 120; w++) {
        sb_init(&out, buf, sizeof(buf));
        render_frame(&s, w, w < 100 ? 14 : 30, &out);
        for (size_t i = 0; i < out.len; i++) assert((unsigned char)buf[i] < 128);
        strip_ansi(buf, plain, sizeof(plain));
        const char *end = strchr(plain, '\n');
        assert(end);
        for (const char *c = plain; c < end; c++) {
            if (*c == '[') assert(memchr(c, ']', (size_t)(end - c)));
        }
        if (w == 56) assert(contains(plain, "[SMART!] [MEM!] [TH:CRIT] [PAUSED]"));
        if (w == 80 || w == 120) {
            assert(contains(plain, "[THERMAL CRITICAL]"));
            assert(contains(plain, "Rated 67 W"));
        }
    }
    s.snap.thermal_state = 0;
    sb_init(&out, buf, sizeof(buf));
    render_frame(&s, 120, 30, &out);
    strip_ansi(buf, plain, sizeof(plain));
    const char *state = strstr(plain, "Nominal");
    assert(state && !strstr(state + 1, "Nominal"));
}

static void test_frame_diff_and_height_fit(void) {
    TuiState s;
    memset(&s, 0, sizeof(s));
    s.snap = snapshot_empty();
    s.snap.cpus = 10;
    s.snap.uptime = 90061;
    s.snap.cpu_x10 = 423;
    s.interval_s = 2;
    s.color = true;

    static char f1[32768], f2[32768], dbuf[32768];
    StrBuf sb;
    /* Full layout must never exceed the terminal height (detailed
     * thresholds included), wide and one-column, diag on and off. */
    for (int diag = 0; diag <= 1; diag++) {
        s.diag = diag != 0;
        for (int64_t h = 24; h <= 40; h++) {
            sb_init(&sb, f1, sizeof(f1));
            render_frame(&s, 120, h, &sb);
            assert(count_lines(sb.data) <= h);
        }
        for (int64_t h = 30; h <= 55; h++) {
            sb_init(&sb, f1, sizeof(f1));
            render_frame(&s, 80, h, &sb);
            assert(count_lines(sb.data) <= h);
        }
    }
    s.diag = false;

    sb_init(&sb, f1, sizeof(f1));
    render_frame(&s, 120, 31, &sb);
    size_t len1 = sb.len;
    /* The two columns must not inherit each other's styling. */
    assert(contains(f1, "\x1b[0m    \x1b["));
    assert(!contains(f1, "│"));
    assert(!contains(f1, "╭"));
    /* Identical frame diffs to just the sync wrapper. */
    size_t dlen = frame_diff(f1, len1, f1, len1, dbuf, sizeof(dbuf));
    assert(dlen > 0 && dlen < 32);
    /* One changed value: diff smaller than full frame, carries new row. */
    s.snap.cpu_x10 = 987;
    sb_init(&sb, f2, sizeof(f2));
    render_frame(&s, 120, 31, &sb);
    dlen = frame_diff(f1, len1, f2, sb.len, dbuf, sizeof(dbuf));
    assert(dlen > 0 && dlen < sb.len);
    dbuf[dlen] = '\0';
    assert(contains(dbuf, "98.7%"));
    /* No previous frame: caller must send full. */
    assert(frame_diff(NULL, 0, f2, sb.len, dbuf, sizeof(dbuf)) == 0);
}

static void test_live_contracts(void) {
#ifndef __APPLE__
    assert(probe_linux_whole_disk("sdaa") && probe_linux_whole_disk("xvda"));
    assert(probe_linux_whole_disk("nvme0n1") && probe_linux_whole_disk("mmcblk0"));
    assert(!probe_linux_whole_disk("xvda1") && !probe_linux_whole_disk("sdaa10"));
    assert(!probe_linux_whole_disk("nvme0n1p1") && !probe_linux_whole_disk("mmcblk0p1"));
    assert(!probe_linux_whole_disk("dm-0") && !probe_linux_whole_disk("loop0"));
#endif
    assert(arg_action("--tui-no-smart") == CLI_TUI_NO_SMART);
    assert(arg_action("--tui-no-gpu") == CLI_TUI_NO_GPU);
    probe_net_invalidate();
    ProbeNet net;
    probe_net_snapshot(&net);
    assert(net.down_bps == -1 && net.up_bps == -1);
    assert(net.wifi_down_bps == -1 && net.eth_up_bps == -1);
    assert(net.eth_link_bps == -1 && net.wifi_link_bps == -1);

    TuiState s = {0};
    s.snap = snapshot_empty();
    s.snap.total_memory = 1000;
    s.snap.mem_used = 950;
    s.snap.cpu_x10 = 990;
    s.snap.memory_pressure = 1;
    s.interval_s = 8;
    s.color = true;
    history_push(&s.history, '.', 1000);
    history_push(&s.history, ':', 4000);
    history_push(&s.history, '@', 12000);
    static char buf[32768];
    StrBuf out;
    sb_init(&out, buf, sizeof(buf));
    render_frame(&s, 120, 29, &out);
    assert(contains(buf, "11s "));
    assert(!contains(buf, "\x1b[38;2;187;154;247m"));
    assert(contains(buf, "\x1b[38;2;122;162;247m"));
    s.compact = true;
    s.snap.memory_pressure = 4;
    sb_init(&out, buf, sizeof(buf));
    render_frame(&s, 80, 14, &out);
    assert(contains(buf, "Critical"));
    assert(contains(buf, "[MEM CRITICAL]"));
    assert(contains(buf, "\x1b[38;2;247;118;142m"));
}

static void test_term_dequeue_and_sample_guards(void) {
    const unsigned char burst1[] = "\x1b[Aq";
    size_t pos = 0;
    assert(term_dequeue_key(burst1, &pos, sizeof(burst1) - 1) == 'q');
    assert(term_dequeue_key(burst1, &pos, sizeof(burst1) - 1) == -1);

    const unsigned char burst2[] = "\x1bOP\x1b[1;5C+";
    pos = 0;
    assert(term_dequeue_key(burst2, &pos, sizeof(burst2) - 1) == '+');
    assert(term_dequeue_key(burst2, &pos, sizeof(burst2) - 1) == -1);

    const unsigned char lone_esc[] = "\x1b";
    pos = 0;
    assert(term_dequeue_key(lone_esc, &pos, sizeof(lone_esc) - 1) == 0x1b);

    Snapshot min_s = sample_live(SAMPLE_MINIMAL);
    assert(min_s.net_down == -1 && min_s.net_up == -1);
    assert(min_s.disk_read == -1 && min_s.disk_write == -1);
    assert(min_s.smart_status_ok == -1);
    assert(min_s.gpu.total == -1 && min_s.fan.rpm == -1);

    /* Worst-case wide/detailed/color/diag frame with 16 cores & alerts fits in 16 KiB. */
    TuiState s = {0};
    s.snap = snapshot_empty();
    s.snap.cpus = 16;
    s.snap.p_cores = 12;
    s.snap.e_cores = 4;
    s.snap.core_count = 16;
    for (size_t i = 0; i < 16; i++) {
        s.snap.core_slots[i] = (int64_t)i;
        s.snap.core_kinds[i] = i < 4 ? PROBE_CORE_E : PROBE_CORE_P;
        s.snap.core_pcts[i] = 875;
    }
    s.snap.cpu_x10 = s.snap.cpu_p_x10 = s.snap.cpu_e_x10 = 875;
    s.snap.total_memory = 64LL * 1024 * 1024 * 1024;
    s.snap.mem_used = 50LL * 1024 * 1024 * 1024;
    s.snap.memory_pressure = 4;
    s.snap.thermal_state = 2;
    s.snap.smart_status_ok = 0;
    s.snap.gpu = (GpuUsage){640, 520, 310};
    s.snap.fan = (FanReading){1800, 4900};
    s.snap.vm = (VmCounters){123, 456, 789};
    s.snap.radio = (WifiRadio){-55, -92, 36, "802.11ax"};
    strcpy(s.snap.chip, "Apple M4 Max");
    strcpy(s.snap.model, "Mac16,10");
    strcpy(s.snap.os, "15.2");
    strcpy(s.snap.eth_name, "en0");
    strcpy(s.snap.eth_ip, "192.168.1.10");
    strcpy(s.snap.wifi_name, "en1");
    strcpy(s.snap.wifi_ip, "192.168.1.11");
    strcpy(s.snap.smart_model, "APPLE SSD AP1024Z");
    s.diag = true;
    s.color = true;
    for (int i = 0; i < 60; i++) {
        history_push(&s.history, '#', i * 1000);
        history_push(&s.gpu_history, '*', i * 1000);
        history_push(&s.net_history, '+', i * 1000);
    }
    static char worst[32768];
    StrBuf sb;
    sb_init(&sb, worst, sizeof(worst));
    render_frame(&s, 160, 42, &sb);
    assert(sb.len > 0 && sb.len < 16384 - 1);
}

static void test_strbuf_sleep_and_ascii_sanitization(void) {
    char b[32];
    assert(strcmp(format_count(12345, b, 4), "123") == 0);
    assert(strcmp(format_count(12345, b, 2), "1") == 0);
    assert(strcmp(format_count(12345, b, 16), "12345") == 0);

    assert(probe_sleep_gap_detected(10.0, 12.0, 10.0, 17.0) == 0);
    assert(probe_sleep_gap_detected(10.0, 12.0, 10.0, 17.1) == 1);
    assert(probe_sleep_gap_detected(-1.0, 12.0, 10.0, 30.0) == 0);
    assert(probe_sleep_gap_detected(10.0, 12.0, -1.0, 30.0) == 0);

    char clean[8];
    probe_copy_ascii(clean, sizeof(clean), "A\x1b[31m\n\r\t\x7f\xC3\xA9" "B");
    assert(strcmp(clean, "A[31mB") == 0);
    probe_copy_ascii(clean, 4, "ABCDEF");
    assert(strcmp(clean, "ABC") == 0);

    assert(strcmp(format_link_speed(999500000LL, b, sizeof(b)), "1 Gbps") == 0);
    assert(strcmp(format_link_speed(999499999LL, b, sizeof(b)), "999 Mbps") == 0);
    assert(strcmp(format_link_speed(999500LL, b, sizeof(b)), "1 Mbps") == 0);
    assert(strcmp(format_link_speed(999499LL, b, sizeof(b)), "999 kbps") == 0);

    TuiState s = {0};
    s.snap = snapshot_empty();
    s.mode = 0x1f;
    s.compact = true;
    s.diag = true;
    s.ticks = 30;
    s.diag_info = (ProbeDiag){ 8, 0, 6, 1, 3, 0 };
    static char fbuf[16384], plain[16384];
    StrBuf sb;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 58, 13, &sb);
    assert(max_line_cols(sb.data) <= 58);
    strip_ansi(sb.data, plain, sizeof(plain));
    if (contains(plain, "tick")) assert(contains(plain, "tick 30"));
}

static void test_standards_compliance(void) {
    assert(detect_color_depth("truecolor", NULL, "xterm") == COLOR_TRUECOLOR);
    assert(detect_color_depth("24bit", NULL, "xterm") == COLOR_TRUECOLOR);
    assert(detect_color_depth(NULL, "Apple_Terminal", "xterm-256color") == COLOR_TRUECOLOR);
    assert(detect_color_depth(NULL, NULL, "xterm-256color") == COLOR_256);
    assert(detect_color_depth(NULL, NULL, "xterm") == COLOR_16);
    assert(detect_color_depth(NULL, NULL, "linux") == COLOR_16);
    assert(detect_color_depth(NULL, NULL, NULL) == COLOR_16);

    assert(parse_colorfgbg_light("0;15") == true);
    assert(parse_colorfgbg_light("15;0") == false);
    assert(parse_colorfgbg_light("0;99999999999999999999") == false);
    assert(parse_colorfgbg_light("0;7abc") == false);
    assert(parse_colorfgbg_light("") == false);
    assert(parse_colorfgbg_light(NULL) == false);

    const unsigned char osc_bel[] = "\x1b]0;title\x07q";
    size_t pos = 0;
    assert(term_dequeue_key(osc_bel, &pos, sizeof(osc_bel) - 1) == 'q');
    const unsigned char osc_st[] = "\x1b]2;win\x1b\\c";
    pos = 0;
    assert(term_dequeue_key(osc_st, &pos, sizeof(osc_st) - 1) == 'c');

    TuiState s = {0};
    s.snap = snapshot_empty();
    s.interval_s = 2;
    s.color = true;
    s.color_depth = COLOR_256;
    s.snap.total_memory = INT64_MAX;
    s.snap.mem_used = INT64_MAX / 2;
    s.snap.smart_status_ok = 1;
    /* Wide CJK + combining acute accent to exercise display-width clamping. */
    strcpy(s.snap.smart_model, "\xe6\x97\xa5\xe6\x9c\xac" "e\xcc\x81");

    static char fbuf[32768];
    StrBuf sb;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 120, 29, &sb);
    assert(contains(sb.data, "\x1b[38;5;"));
    assert(!contains(sb.data, "\x1b[38;2;"));
    assert(contains(sb.data, "50%"));

    s.color_depth = COLOR_16;
    sb_init(&sb, fbuf, sizeof(fbuf));
    render_frame(&s, 120, 29, &sb);
    assert(!contains(sb.data, "\x1b[38;2;"));
    assert(!contains(sb.data, "\x1b[38;5;"));
    assert(contains(sb.data, "\x1b[94m") || contains(sb.data, "\x1b[1;94m") ||
           contains(sb.data, "\x1b[90m") || contains(sb.data, "\x1b[37m"));
}

static void test_living_views(void) {
    TuiState state = { .interval_s = 2, .color = true };
    state.snap.core_count = 10;
    state.snap.smart_wear_remaining = 97;
    state.snap.fan = (FanReading){1000, 4900};
    state.snap.mem_used = 8;
    state.snap.total_memory = 16;
    state.snap.cpu_x10 = 999;
    tui_record_sample(&state, 0);
    for (int i = 1; i <= 60; i++) {
        state.snap.cpu_x10 = i == 1 ? 0 : i == 60 ? 500 : -1;
        state.snap.net_down = INT64_MAX;
        tui_record_sample(&state, 2000*i);
    }
    assert(state.samples == 60 && state.times[0] == 2000);
    char raw[32768], plain[32768];
    StrBuf out;
    sb_init(&out, raw, sizeof(raw));
    // The Ember launch size must use the same panels as a taller window.
    for (int height = 30; height <= 36; height++) {
        state.nerd = true;
        state.diag = true;
        sb_init(&out, raw, sizeof(raw));
        render_frame(&state, 120, height, &out);
        assert(count_lines(raw) <= height);
        assert(max_line_cols(raw) <= 120);
        assert(contains(raw, "FAN") && contains(raw, "SMART") && contains(raw, "NETWORK"));
        assert(contains(raw, "Swap ") && contains(raw, "Session "));
    }
    state.nerd = state.diag = false;
    sb_init(&out, raw, sizeof(raw));
    render_frame(&state, 120, 36, &out);
    assert(out.len < 16383);
    strip_ansi(raw, plain, sizeof(plain));
    assert(contains(plain, "Life 97%") && !contains(plain, "Wear 97%"));
    assert(contains(plain, "━━━") && !contains(plain, "█"));
    assert(contains(plain, "P Pause") && contains(plain, "S Snapshot") && contains(plain, "Q Quit"));
    assert(contains(plain, "Avg 25.0%") && contains(plain, "Peak 50.0%"));
    assert(contains(plain, "FAN") && contains(plain, "SMART") && contains(plain, "NETWORK"));
    assert(contains(plain, "\xe2\xa0") || contains(plain, "\xe2\xa1"));
    // The trace must not connect the two readings across the missing CPU interval.
    assert(contains(plain, "⡀                    "));
    for (int cores = 10; cores <= 20 && cores <= MAX_CORES; cores += 5) {
        state.snap.core_count = (size_t)cores;
        for (int i = 0; i < cores; i++) {
            state.snap.core_slots[i] = i;
            state.snap.core_pcts[i] = 1000;
        }
        for (int h = 30; h <= 40; h++) {
            sb_init(&out, raw, sizeof(raw));
            render_frame(&state, 100, h, &out);
            assert(out.len < 16383 && max_line_cols(raw) <= 100 && count_lines(raw) <= h);
            assert(contains(raw, "Swap ") && !contains(raw, "clipped"));
        }
    }
    assert(handle_key_byte(&state, 'u') == KEY_REDRAW && state.ascii);
    for (int key = '1'; key <= '8'; key++) {
        assert(handle_key_byte(&state, key) == KEY_REDRAW);
        sb_init(&out, raw, sizeof(raw));
        render_frame(&state, 48, 10, &out);
        assert(contains(raw, "Esc back"));
        assert(handle_key_byte(&state, 'j') == KEY_REDRAW);
        assert(handle_key_byte(&state, 27) == KEY_REDRAW && !state.panel && !state.offset);
    }
    assert(handle_key_byte(&state, 'g') == KEY_NOOP);
    assert(handle_key_byte(&state, 's') == KEY_REDRAW);
    sb_init(&out, raw, sizeof(raw));
    render_frame(&state, 100, 30, &out);
    assert(contains(raw, "Save JSON"));
    assert(handle_key_byte(&state, '?') == KEY_REDRAW);
    assert(handle_key_byte(&state, ',') == KEY_REDRAW);
    assert(handle_key_byte(&state, 'd') == KEY_REDRAW && state.diag);
    assert(state.samples == 60);
}

static void test_sensor_navigation(void) {
    TuiState state = {.interval_s = 2};
    state.snap = snapshot_empty();
    char raw[32768], plain[32768];
    StrBuf out;
    for (int i = 0; i < 2; i++) {
        tui_record_sample(&state, i * 2000);
        sb_init(&out, raw, sizeof(raw));
        render_frame(&state, 120, 30, &out);
        strip_ansi(raw, plain, sizeof(plain));
        assert(contains(plain, "CPU [1]") && contains(plain, "NETWORK [4]"));
        assert(contains(plain, "FAN [7]") && contains(plain, "SMART [8]"));
        assert(contains(plain, i ? "No readings" : "Waiting for data"));
    }
    state.ascii = true;
    state.compact = true;
    state.snap.total_memory = 16;
    state.snap.mem_used = 8;
    state.snap.root_total = 4;
    state.snap.root_used = 1;
    sb_init(&out, raw, sizeof(raw));
    render_frame(&state, 120, 30, &out);
    strip_ansi(raw, plain, sizeof(plain));
    assert(contains(plain, "50.0%") && contains(plain, "25.0%"));
    state.compact = false;
    sb_init(&out, raw, sizeof(raw));
    render_frame(&state, 80, 24, &out);
    strip_ansi(raw, plain, sizeof(plain));
    assert(contains(plain, "[1] CPU") && contains(plain, "[8] SMART"));
    assert(max_line_cols(raw) <= 80);
    assert(handle_key_byte(&state, 'p') == KEY_REDRAW);
    assert(handle_key_byte(&state, '6') == KEY_REDRAW);
    strcpy(state.snap.model, "Mac Alpha Beta Gamma");
    sb_init(&out, raw, sizeof(raw));
    render_frame(&state, 20, 8, &out);
    strip_ansi(raw, plain, sizeof(plain));
    assert(contains(plain, "Paused") && contains(plain, "Beta Gamma"));
    assert(!contains(plain, "Alpha Bet"));
    assert(handle_key_byte(&state, 27) == KEY_REDRAW);
    assert(state.paused && !state.panel);
}

int main(void) {
    test_sensor_navigation();
    test_living_views();
    test_live_contracts();
    test_formatters();
    test_bars_and_sparklines();
    test_cli_and_keys();
    test_snapshot_json_escapes_and_nulls();
    test_core_kind_contract();
    test_render_frame_smoke();
    test_layout_fit_and_toggle();
    test_high_load_no_dangling_and_fit();
    test_json_nulls_and_version();
    test_system_metrics();
    test_alerts_and_ascii();
    test_frame_diff_and_height_fit();
    test_term_dequeue_and_sample_guards();
    test_strbuf_sleep_and_ascii_sanitization();
    test_standards_compliance();
    printf("monitor_test: 18 passed, 0 failed\n");
    return 0;
}
