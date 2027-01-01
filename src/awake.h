/* Pure C11 Keep Awake state machine, duration parser, and metric summaries. */
#ifndef M4_MONITOR_AWAKE_H
#define M4_MONITOR_AWAKE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cli.h"
#include "snapshot.h"

#define AWAKE_MAX_DURATION_S (7LL * 24LL * 60LL * 60LL)

typedef enum {
    AWAKE_MODE_SYSTEM = 0,
    AWAKE_MODE_DISPLAY = 1
} AwakeMode;

typedef struct {
    bool active;
    AwakeMode mode;
    int64_t duration_s;
    int64_t expires_ms;
} AwakeState;

typedef struct {
    char cpu_line[128];
    char mem_line[128];
    char thermal_line[128];
    char power_line[128];
    char bar_compact[64];
} AwakeMetricsSummary;

void awake_init(AwakeState *st, AwakeMode initial_mode);
void awake_start(AwakeState *st, AwakeMode mode, int64_t duration_s, int64_t now_ms);
void awake_stop(AwakeState *st);
void awake_set_mode(AwakeState *st, AwakeMode mode);
int64_t awake_remaining_s(const AwakeState *st, int64_t now_ms);
bool awake_tick(AwakeState *st, int64_t now_ms);

const char *awake_mode_label(AwakeMode mode);
const char *awake_format_countdown(int64_t remaining_s, char *buf, size_t cap);
int64_t awake_parse_duration_s(const char *raw);

void awake_format_status_line(const AwakeState *st, int64_t now_ms, char *buf, size_t cap);
void awake_format_menubar_title(const AwakeState *st, int64_t now_ms,
                                bool show_countdown, bool show_metrics,
                                const AwakeMetricsSummary *metrics,
                                char *buf, size_t cap);
void awake_format_metrics(const Snapshot *snap, AwakeMetricsSummary *out);

#endif /* M4_MONITOR_AWAKE_H */
