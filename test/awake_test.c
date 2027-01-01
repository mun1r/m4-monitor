/* Pure C11 unit tests for Keep Awake state machine, duration parser, and summaries.
 * Compiled and executed under -std=c11 -Wpedantic -Wall -Wextra -Werror -fsanitize=address,undefined. */
#include "awake.h"
#include "snapshot.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_awake_lifecycle(void) {
    AwakeState st;
    awake_init(&st, AWAKE_MODE_DISPLAY);
    assert(!st.active && st.mode == AWAKE_MODE_DISPLAY && st.duration_s == 0 && st.expires_ms == 0);

    awake_init(&st, (AwakeMode)99);
    assert(st.mode == AWAKE_MODE_SYSTEM);

    awake_start(&st, AWAKE_MODE_SYSTEM, 0, 1000);
    assert(st.active && st.mode == AWAKE_MODE_SYSTEM && st.duration_s == 0 && st.expires_ms == 0);
    assert(awake_remaining_s(&st, 5000) == -1);

    /* Switch mode while active without resetting timer. */
    awake_start(&st, AWAKE_MODE_SYSTEM, 1800, 10000);
    assert(st.expires_ms == 1810000);
    awake_set_mode(&st, AWAKE_MODE_DISPLAY);
    assert(st.active && st.mode == AWAKE_MODE_DISPLAY && st.duration_s == 1800 && st.expires_ms == 1810000);

    /* Stop preserves selected mode. */
    awake_stop(&st);
    assert(!st.active && st.mode == AWAKE_MODE_DISPLAY && st.duration_s == 0 && st.expires_ms == 0);
}

static void test_awake_countdown_and_expiry(void) {
    AwakeState st;
    awake_init(&st, AWAKE_MODE_SYSTEM);

    awake_start(&st, AWAKE_MODE_SYSTEM, -30, 5000);
    assert(st.duration_s == 0 && st.expires_ms == 0);

    awake_start(&st, AWAKE_MODE_SYSTEM, AWAKE_MAX_DURATION_S + 500, 5000);
    assert(st.duration_s == AWAKE_MAX_DURATION_S);
    assert(st.expires_ms == 5000 + AWAKE_MAX_DURATION_S * 1000LL);

    awake_start(&st, AWAKE_MODE_SYSTEM, 60, 1000);
    assert(awake_remaining_s(&st, 1000) == 60);
    assert(awake_remaining_s(&st, 1001) == 60);
    assert(awake_remaining_s(&st, 2000) == 59);
    assert(awake_remaining_s(&st, 60999) == 1);
    assert(awake_remaining_s(&st, 61000) == 0);
    assert(awake_remaining_s(&st, 62000) == 0);

    assert(!awake_tick(&st, 60999) && st.active);
    assert(awake_tick(&st, 61000) && !st.active);
    assert(!awake_tick(&st, 70000));
}

static void test_awake_parse_duration(void) {
    assert(awake_parse_duration_s("45") == 2700);
    assert(awake_parse_duration_s("  90 ") == 5400);
    assert(awake_parse_duration_s("1.5") == 90);
    assert(awake_parse_duration_s("1:30") == 5400);
    assert(awake_parse_duration_s("0:05") == 300);
    assert(awake_parse_duration_s("2:00") == 7200);
    assert(awake_parse_duration_s("10:15") == 36900);
    assert(awake_parse_duration_s("168:00") == AWAKE_MAX_DURATION_S);
    assert(awake_parse_duration_s("15m") == 900);
    assert(awake_parse_duration_s("1h 30m") == 5400);
    assert(awake_parse_duration_s("1h30m") == 5400);
    assert(awake_parse_duration_s("2.5h") == 9000);
    assert(awake_parse_duration_s(".5h") == 1800);
    assert(awake_parse_duration_s("1d 2h") == 93600);
    assert(awake_parse_duration_s("90s") == 90);
    assert(awake_parse_duration_s("2 HOURS 15 MINUTES 30 SECS") == 8130);
    assert(awake_parse_duration_s("1 day") == 86400);
    assert(awake_parse_duration_s("7d") == AWAKE_MAX_DURATION_S);

    assert(awake_parse_duration_s(NULL) == -1);
    assert(awake_parse_duration_s("") == -1);
    assert(awake_parse_duration_s("   ") == -1);
    assert(awake_parse_duration_s("0") == -1);
    assert(awake_parse_duration_s("0m") == -1);
    assert(awake_parse_duration_s("0:00") == -1);
    assert(awake_parse_duration_s("0.001s") == -1);
    assert(awake_parse_duration_s(".") == -1);
    assert(awake_parse_duration_s("0x10") == -1);
    assert(awake_parse_duration_s("inf") == -1);
    assert(awake_parse_duration_s("nan") == -1);
    assert(awake_parse_duration_s("1e3") == -1);
    assert(awake_parse_duration_s("-5m") == -1);
    assert(awake_parse_duration_s("+5m") == -1);
    assert(awake_parse_duration_s("1:60") == -1);
    assert(awake_parse_duration_s("1:2:3") == -1);
    assert(awake_parse_duration_s("168:01") == -1);
    assert(awake_parse_duration_s("1.5.2h") == -1);
    assert(awake_parse_duration_s("abc") == -1);
    assert(awake_parse_duration_s("10w") == -1);
    assert(awake_parse_duration_s("1h 20") == -1);
    assert(awake_parse_duration_s("8d") == -1);
    assert(awake_parse_duration_s("999999999h") == -1);
}

static void test_awake_formatters(void) {
    char buf[160];

    assert(strcmp(awake_mode_label(AWAKE_MODE_SYSTEM), "System Only") == 0);
    assert(strcmp(awake_mode_label(AWAKE_MODE_DISPLAY), "Display & System") == 0);
    assert(strcmp(awake_format_countdown(-1, buf, sizeof(buf)), "") == 0);
    assert(strcmp(awake_format_countdown(0, buf, sizeof(buf)), "00:00") == 0);
    assert(strcmp(awake_format_countdown(125, buf, sizeof(buf)), "02:05") == 0);
    assert(strcmp(awake_format_countdown(3599, buf, sizeof(buf)), "59:59") == 0);
    assert(strcmp(awake_format_countdown(3600, buf, sizeof(buf)), "1:00:00") == 0);
    assert(strcmp(awake_format_countdown(86399, buf, sizeof(buf)), "23:59:59") == 0);
    assert(strcmp(awake_format_countdown(86400, buf, sizeof(buf)), "1d 0h 0m") == 0);
    assert(strcmp(awake_format_countdown(90061, buf, sizeof(buf)), "1d 1h 1m") == 0);

    AwakeState st;
    awake_init(&st, AWAKE_MODE_SYSTEM);
    awake_format_status_line(&st, 0, buf, sizeof(buf));
    assert(strcmp(buf, "Keep Awake: Off") == 0);

    awake_start(&st, AWAKE_MODE_DISPLAY, 0, 1000);
    awake_format_status_line(&st, 5000, buf, sizeof(buf));
    assert(strcmp(buf, "Active \xc2\xb7 Display & System \xc2\xb7 Indefinite") == 0);

    awake_start(&st, AWAKE_MODE_SYSTEM, 900, 1000);
    awake_format_status_line(&st, 1000, buf, sizeof(buf));
    assert(strcmp(buf, "Active \xc2\xb7 System Only \xc2\xb7 15:00 left") == 0);

    AwakeMetricsSummary met;
    memset(&met, 0, sizeof(met));
    snprintf(met.bar_compact, sizeof(met.bar_compact), "CPU 14%% \xc2\xb7 9.4 GiB");

    awake_format_menubar_title(&st, 1000, false, false, &met, buf, sizeof(buf));
    assert(strcmp(buf, "") == 0);
    awake_format_menubar_title(&st, 1000, true, false, &met, buf, sizeof(buf));
    assert(strcmp(buf, "15:00") == 0);
    awake_format_menubar_title(&st, 1000, false, true, &met, buf, sizeof(buf));
    assert(strcmp(buf, "CPU 14% \xc2\xb7 9.4 GiB") == 0);
    awake_format_menubar_title(&st, 1000, true, true, &met, buf, sizeof(buf));
    assert(strcmp(buf, "15:00 \xc2\xb7 CPU 14% \xc2\xb7 9.4 GiB") == 0);

    awake_stop(&st);
    awake_format_menubar_title(&st, 1000, true, true, &met, buf, sizeof(buf));
    assert(strcmp(buf, "CPU 14% \xc2\xb7 9.4 GiB") == 0);
}

static void test_awake_metrics_summary(void) {
    AwakeMetricsSummary out;
    awake_format_metrics(NULL, &out);
    assert(strcmp(out.cpu_line, "CPU: --") == 0);
    assert(strcmp(out.mem_line, "Memory: --") == 0);
    assert(strcmp(out.thermal_line, "Thermal: --") == 0);
    assert(strcmp(out.power_line, "") == 0);
    assert(strcmp(out.bar_compact, "CPU -- \xc2\xb7 --") == 0);

    Snapshot empty = snapshot_empty();
    awake_format_metrics(&empty, &out);
    assert(strcmp(out.cpu_line, "CPU: --") == 0);
    assert(strcmp(out.mem_line, "Memory: --") == 0);
    assert(strcmp(out.thermal_line, "Thermal: --") == 0);
    assert(strcmp(out.power_line, "") == 0);
    assert(strcmp(out.bar_compact, "CPU -- \xc2\xb7 --") == 0);

    Snapshot full = snapshot_empty();
    full.cpu_x10 = 144;
    full.p_cores = 4;
    full.e_cores = 6;
    full.cpu_p_x10 = 225;
    full.cpu_e_x10 = 81;
    full.mem_used = 10093173145LL;
    full.total_memory = 17179869184LL;
    full.memory_pressure = 1;
    full.thermal_state = 0;
    full.fan.rpm = 1200;
    full.low_power_mode = 1;
    snprintf(full.power_source, sizeof(full.power_source), "AC Power");
    full.adapter_rating = 65;

    awake_format_metrics(&full, &out);
    assert(strcmp(out.cpu_line, "CPU: 14.4%  (P 22.5% \xc2\xb7 E 8.1%)") == 0);
    assert(strcmp(out.mem_line, "Memory: 9.4 GiB / 16.0 GiB (Normal)") == 0);
    assert(strcmp(out.thermal_line, "Thermal: Nominal  \xc2\xb7  Fan: 1200 RPM  \xc2\xb7  Low Power") == 0);
    assert(strcmp(out.power_line, "Power: AC Power (65W)") == 0);
    assert(strcmp(out.bar_compact, "CPU 14% \xc2\xb7 9.4 GiB") == 0);
}

int main(void) {
    int passed = 0;
    test_awake_lifecycle(); passed++;
    test_awake_countdown_and_expiry(); passed++;
    test_awake_parse_duration(); passed++;
    test_awake_formatters(); passed++;
    test_awake_metrics_summary(); passed++;
    printf("awake_test: %d passed, 0 failed\n", passed);
    return 0;
}
