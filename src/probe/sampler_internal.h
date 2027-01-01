/* Internal helpers and cross-domain hooks shared by src/probe/sampler_*.c.
 * Public API is declared in src/probe/sampler.h. */
#ifndef M4_MONITOR_SAMPLER_INTERNAL_H
#define M4_MONITOR_SAMPLER_INTERNAL_H

#include <stddef.h>
#include <stdint.h>
#include "sampler.h"

#ifndef __APPLE__
int probe_linux_whole_disk(const char *name);
#endif

double probe_now_seconds(void);
double probe_continuous_seconds(void);
int64_t probe_clamp_i64(uint64_t v);
int probe_sleep_gap_detected(double prev_awake, double cur_awake,
                             double prev_cont, double cur_cont);
void probe_copy_ascii(char *dst, size_t cap, const char *src);

/* Per-domain wake hooks invoked by probe_check_wake(). */
void probe_gpu_on_wake(void);
void probe_fan_on_wake(void);
void probe_cpu_on_wake(void);
void probe_net_invalidate(void);
void probe_net_on_wake(void);
void probe_disk_on_wake(void);

/* Internal domain snapshot/diag accessors. */
void probe_net_snapshot(ProbeNet *out);
void probe_net_diag(int64_t *net_ms, int64_t *classify_count, int64_t *ip_count);
void probe_disk_diag(int64_t *disk_ms, int64_t *smart_ms);

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>

#ifdef kIOMainPortDefault
#define PROBE_IO_MAIN_PORT kIOMainPortDefault
#else
#define PROBE_IO_MAIN_PORT MACH_PORT_NULL
#endif

static inline int probe_cfnumber_i64(CFTypeRef ref, int64_t *out) {
    if (!ref || CFGetTypeID(ref) != CFNumberGetTypeID()) return 0;
    return CFNumberGetValue((CFNumberRef)ref, kCFNumberSInt64Type, out);
}

static inline int probe_cfnumber_double(CFTypeRef ref, double *out) {
    if (!ref || CFGetTypeID(ref) != CFNumberGetTypeID()) return 0;
    double v = 0.0;
    if (!CFNumberGetValue((CFNumberRef)ref, kCFNumberDoubleType, &v)) return 0;
    *out = v;
    return 1;
}
#endif

#endif /* M4_MONITOR_SAMPLER_INTERNAL_H */
