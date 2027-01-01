/* Pure C11 Keep Awake state machine, duration parser, and metric summaries. */
#include "awake.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static AwakeMode normalize_mode(AwakeMode mode) {
    return (mode == AWAKE_MODE_DISPLAY) ? AWAKE_MODE_DISPLAY : AWAKE_MODE_SYSTEM;
}

static bool ascii_ieq(const char *a, size_t alen, const char *b) {
    if (alen != strlen(b)) return false;
    for (size_t i = 0; i < alen; i++) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    }
    return true;
}

static int64_t mul_unit_seconds(const char *unit, size_t len) {
    if (ascii_ieq(unit, len, "d") || ascii_ieq(unit, len, "day") || ascii_ieq(unit, len, "days"))
        return 86400;
    if (ascii_ieq(unit, len, "h") || ascii_ieq(unit, len, "hr") || ascii_ieq(unit, len, "hrs") ||
        ascii_ieq(unit, len, "hour") || ascii_ieq(unit, len, "hours"))
        return 3600;
    if (ascii_ieq(unit, len, "m") || ascii_ieq(unit, len, "min") || ascii_ieq(unit, len, "mins") ||
        ascii_ieq(unit, len, "minute") || ascii_ieq(unit, len, "minutes"))
        return 60;
    if (ascii_ieq(unit, len, "s") || ascii_ieq(unit, len, "sec") || ascii_ieq(unit, len, "secs") ||
        ascii_ieq(unit, len, "second") || ascii_ieq(unit, len, "seconds"))
        return 1;
    return -1;
}

static bool parse_nonneg_decimal(const char *s, size_t len, double *out) {
    if (len == 0 || len >= 64) return false;
    bool seen_digit = false, seen_dot = false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (isdigit(c)) seen_digit = true;
        else if (c == '.' && !seen_dot) seen_dot = true;
        else return false;
    }
    if (!seen_digit) return false;
    char tmp[64];
    memcpy(tmp, s, len);
    tmp[len] = '\0';
    char *end = NULL;
    errno = 0;
    double v = strtod(tmp, &end);
    if (errno == ERANGE || end != tmp + len || !isfinite(v) || v < 0.0) return false;
    *out = v;
    return true;
}

static bool parse_nonneg_int(const char *s, size_t len, int64_t *out) {
    if (len == 0 || len >= 32) return false;
    for (size_t i = 0; i < len; i++) {
        if (!isdigit((unsigned char)s[i])) return false;
    }
    char tmp[32];
    memcpy(tmp, s, len);
    tmp[len] = '\0';
    char *end = NULL;
    errno = 0;
    long long v = strtoll(tmp, &end, 10);
    if (errno != 0 || end != tmp + len || v < 0) return false;
    *out = (int64_t)v;
    return true;
}

void awake_init(AwakeState *st, AwakeMode initial_mode) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->mode = normalize_mode(initial_mode);
}

void awake_start(AwakeState *st, AwakeMode mode, int64_t duration_s, int64_t now_ms) {
    if (!st) return;
    st->active = true;
    st->mode = normalize_mode(mode);
    if (duration_s < 0) duration_s = 0;
    if (duration_s > AWAKE_MAX_DURATION_S) duration_s = AWAKE_MAX_DURATION_S;
    st->duration_s = duration_s;
    if (duration_s > 0) {
        int64_t delta_ms = duration_s * 1000LL;
        st->expires_ms = (now_ms > INT64_MAX - delta_ms) ? INT64_MAX : (now_ms + delta_ms);
    } else {
        st->expires_ms = 0;
    }
}

void awake_stop(AwakeState *st) {
    if (!st) return;
    AwakeMode saved_mode = normalize_mode(st->mode);
    memset(st, 0, sizeof(*st));
    st->mode = saved_mode;
}

void awake_set_mode(AwakeState *st, AwakeMode mode) {
    if (!st) return;
    st->mode = normalize_mode(mode);
}

int64_t awake_remaining_s(const AwakeState *st, int64_t now_ms) {
    if (!st || !st->active || st->expires_ms <= 0) return -1;
    int64_t rem_ms = st->expires_ms - now_ms;
    if (rem_ms <= 0) return 0;
    if (rem_ms > INT64_MAX - 999LL) return INT64_MAX / 1000LL;
    return (rem_ms + 999LL) / 1000LL;
}

bool awake_tick(AwakeState *st, int64_t now_ms) {
    if (!st || !st->active || st->expires_ms <= 0) return false;
    if (now_ms >= st->expires_ms) {
        awake_stop(st);
        return true;
    }
    return false;
}

const char *awake_mode_label(AwakeMode mode) {
    return (mode == AWAKE_MODE_DISPLAY) ? "Display & System" : "System Only";
}

const char *awake_format_countdown(int64_t remaining_s, char *buf, size_t cap) {
    if (!buf || cap == 0) return "";
    if (remaining_s < 0) {
        buf[0] = '\0';
        return buf;
    }
    if (remaining_s < 3600) {
        snprintf(buf, cap, "%02" PRId64 ":%02" PRId64, remaining_s / 60, remaining_s % 60);
    } else if (remaining_s < 86400) {
        snprintf(buf, cap, "%" PRId64 ":%02" PRId64 ":%02" PRId64,
                 remaining_s / 3600, (remaining_s % 3600) / 60, remaining_s % 60);
    } else {
        snprintf(buf, cap, "%" PRId64 "d %" PRId64 "h %" PRId64 "m",
                 remaining_s / 86400, (remaining_s % 86400) / 3600, (remaining_s % 3600) / 60);
    }
    return buf;
}

int64_t awake_parse_duration_s(const char *raw) {
    if (!raw) return -1;
    const char *p = raw;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == '\0' || *p == '-' || *p == '+') return -1;

    size_t len = strlen(p);
    while (len > 0 && isspace((unsigned char)p[len - 1])) len--;
    if (len == 0) return -1;

    /* H:MM */
    const char *colon = memchr(p, ':', len);
    if (colon) {
        size_t h_len = (size_t)(colon - p);
        size_t m_len = len - h_len - 1;
        int64_t hours = 0, mins = 0;
        if (m_len == 0 || memchr(colon + 1, ':', m_len) != NULL ||
            !parse_nonneg_int(p, h_len, &hours) ||
            !parse_nonneg_int(colon + 1, m_len, &mins) ||
            mins >= 60 || hours > AWAKE_MAX_DURATION_S / 3600)
            return -1;
        int64_t total = hours * 3600 + mins * 60;
        return (total > 0 && total <= AWAKE_MAX_DURATION_S) ? total : -1;
    }

    /* Bare number is minutes. */
    double bare_min = 0.0;
    if (parse_nonneg_decimal(p, len, &bare_min)) {
        double total_d = bare_min * 60.0;
        if (!isfinite(total_d) || total_d > (double)AWAKE_MAX_DURATION_S + 0.5) return -1;
        int64_t total = (int64_t)llround(total_d);
        return (total > 0 && total <= AWAKE_MAX_DURATION_S) ? total : -1;
    }

    /* Single or compound unit terms (e.g. "1h 30m", "2.5h", "1d 2h", "90s"). */
    const char *end = p + len;
    double total_s = 0.0;
    bool parsed_any = false;
    while (p < end) {
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p >= end) break;
        const char *num_start = p;
        while (p < end && (isdigit((unsigned char)*p) || *p == '.')) p++;
        double val = 0.0;
        if (!parse_nonneg_decimal(num_start, (size_t)(p - num_start), &val)) return -1;

        while (p < end && isspace((unsigned char)*p)) p++;
        const char *unit_start = p;
        while (p < end && isalpha((unsigned char)*p)) p++;
        int64_t mult = mul_unit_seconds(unit_start, (size_t)(p - unit_start));
        if (mult <= 0) return -1;

        double term_s = val * (double)mult;
        if (!isfinite(term_s) || term_s > (double)AWAKE_MAX_DURATION_S + 0.5) return -1;
        total_s += term_s;
        if (!isfinite(total_s) || total_s > (double)AWAKE_MAX_DURATION_S + 0.5) return -1;
        parsed_any = true;
    }

    if (!parsed_any) return -1;
    int64_t total = (int64_t)llround(total_s);
    return (total > 0 && total <= AWAKE_MAX_DURATION_S) ? total : -1;
}

void awake_format_status_line(const AwakeState *st, int64_t now_ms, char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    if (!st || !st->active) {
        snprintf(buf, cap, "Keep Awake: Off");
        return;
    }
    const char *label = awake_mode_label(st->mode);
    int64_t rem = awake_remaining_s(st, now_ms);
    if (rem < 0) {
        snprintf(buf, cap, "Active \xc2\xb7 %s \xc2\xb7 Indefinite", label);
    } else {
        char cd[32];
        awake_format_countdown(rem, cd, sizeof(cd));
        snprintf(buf, cap, "Active \xc2\xb7 %s \xc2\xb7 %s left", label, cd);
    }
}

void awake_format_menubar_title(const AwakeState *st, int64_t now_ms,
                                bool show_countdown, bool show_metrics,
                                const AwakeMetricsSummary *metrics,
                                char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    buf[0] = '\0';

    char cd[32] = "";
    if (st && st->active && st->expires_ms > 0 && show_countdown) {
        int64_t rem = awake_remaining_s(st, now_ms);
        if (rem >= 0) awake_format_countdown(rem, cd, sizeof(cd));
    }
    const char *met = (show_metrics && metrics && metrics->bar_compact[0] != '\0')
        ? metrics->bar_compact
        : "";

    if (cd[0] && met[0]) snprintf(buf, cap, "%s \xc2\xb7 %s", cd, met);
    else if (cd[0]) snprintf(buf, cap, "%s", cd);
    else if (met[0]) snprintf(buf, cap, "%s", met);
}

void awake_format_metrics(const Snapshot *snap, AwakeMetricsSummary *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!snap) {
        snprintf(out->cpu_line, sizeof(out->cpu_line), "CPU: --");
        snprintf(out->mem_line, sizeof(out->mem_line), "Memory: --");
        snprintf(out->thermal_line, sizeof(out->thermal_line), "Thermal: --");
        snprintf(out->bar_compact, sizeof(out->bar_compact), "CPU -- \xc2\xb7 --");
        return;
    }

    char cpu_buf[24], used_buf[32], total_buf[32];
    format_percent_x10(snap->cpu_x10, cpu_buf, sizeof(cpu_buf));
    if (snap->p_cores > 0 && snap->e_cores > 0 && snap->cpu_p_x10 >= 0 && snap->cpu_e_x10 >= 0) {
        char p_buf[24], e_buf[24];
        format_percent_x10(snap->cpu_p_x10, p_buf, sizeof(p_buf));
        format_percent_x10(snap->cpu_e_x10, e_buf, sizeof(e_buf));
        snprintf(out->cpu_line, sizeof(out->cpu_line),
                 "CPU: %s  (P %s \xc2\xb7 E %s)", cpu_buf, p_buf, e_buf);
    } else {
        snprintf(out->cpu_line, sizeof(out->cpu_line), "CPU: %s", cpu_buf);
    }

    if (snap->mem_used >= 0 && snap->total_memory >= 0) {
        format_bytes(snap->mem_used, used_buf, sizeof(used_buf));
        format_bytes(snap->total_memory, total_buf, sizeof(total_buf));
        if (snap->memory_pressure == 1 || snap->memory_pressure == 2 || snap->memory_pressure == 4) {
            snprintf(out->mem_line, sizeof(out->mem_line), "Memory: %s / %s (%s)",
                     used_buf, total_buf, format_memory_pressure(snap->memory_pressure));
        } else {
            snprintf(out->mem_line, sizeof(out->mem_line), "Memory: %s / %s",
                     used_buf, total_buf);
        }
    } else {
        snprintf(out->mem_line, sizeof(out->mem_line), "Memory: --");
    }

    int off = snprintf(out->thermal_line, sizeof(out->thermal_line),
                       "Thermal: %s", format_thermal_state(snap->thermal_state));
    if (off > 0 && (size_t)off < sizeof(out->thermal_line) && snap->fan.rpm >= 0) {
        int n = snprintf(out->thermal_line + off, sizeof(out->thermal_line) - (size_t)off,
                         "  \xc2\xb7  Fan: %" PRId64 " RPM", snap->fan.rpm);
        if (n > 0) off += n;
    }
    if (off > 0 && (size_t)off < sizeof(out->thermal_line) && snap->low_power_mode == 1) {
        snprintf(out->thermal_line + off, sizeof(out->thermal_line) - (size_t)off,
                 "  \xc2\xb7  Low Power");
    }

    if (snap->power_source[0] != '\0') {
        if (snap->adapter_rating > 0) {
            snprintf(out->power_line, sizeof(out->power_line),
                     "Power: %s (%" PRId64 "W)", snap->power_source, snap->adapter_rating);
        } else {
            snprintf(out->power_line, sizeof(out->power_line),
                     "Power: %s", snap->power_source);
        }
    }

    char cpu_whole[16];
    if (snap->cpu_x10 >= 0 && snap->cpu_x10 <= 1000) {
        snprintf(cpu_whole, sizeof(cpu_whole), "%" PRId64 "%%", (snap->cpu_x10 + 5) / 10);
    } else {
        snprintf(cpu_whole, sizeof(cpu_whole), "--");
    }
    if (snap->mem_used >= 0) format_bytes(snap->mem_used, used_buf, sizeof(used_buf));
    else snprintf(used_buf, sizeof(used_buf), "--");
    snprintf(out->bar_compact, sizeof(out->bar_compact), "CPU %s \xc2\xb7 %s", cpu_whole, used_buf);
}
