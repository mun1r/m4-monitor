/* Read-only GPU utilization via undocumented IOAccelerator PerformanceStatistics
 * dictionary keys ("Device/Renderer/Tiler Utilization %", expected 0..100). */
#include "sampler.h"
#include "sampler_internal.h"

#ifdef __APPLE__
static io_service_t service;
static double last_search = -1000;

static int64_t percent(CFDictionaryRef stats, CFStringRef key) {
    double v;
    if (!probe_cfnumber_double(CFDictionaryGetValue(stats, key), &v) ||
        !(v >= 0 && v <= 100)) return -1;
    return (int64_t)(v * 10 + 0.5);
}

/* Keep all three readings on one accelerator, even if a counter is missing.
 * Returns the count of readable counters (0..3). */
static int read_usage(io_service_t device, GpuUsage *usage) {
    *usage = (GpuUsage){-1, -1, -1};
    CFTypeRef stats = IORegistryEntryCreateCFProperty(
        device, CFSTR("PerformanceStatistics"), kCFAllocatorDefault, 0);
    if (!stats) return 0;
    if (CFGetTypeID(stats) == CFDictionaryGetTypeID()) {
        usage->total = percent(stats, CFSTR("Device Utilization %"));
        usage->renderer = percent(stats, CFSTR("Renderer Utilization %"));
        usage->tiler = percent(stats, CFSTR("Tiler Utilization %"));
    }
    CFRelease(stats);
    return (usage->total >= 0) + (usage->renderer >= 0) + (usage->tiler >= 0);
}
#endif

void probe_gpu_on_wake(void) {
#ifdef __APPLE__
    if (service) IOObjectRelease(service);
    service = 0;
    last_search = -1000;
#endif
}

GpuUsage probe_gpu(void) {
    GpuUsage usage = {-1, -1, -1};
#ifdef __APPLE__
    if (service) {
        if (read_usage(service, &usage) > 0) return usage;
        IOObjectRelease(service);
        service = 0;
    }
    double now = probe_now_seconds();
    if (now - last_search < 10) return usage;
    last_search = now;
    io_iterator_t iter = 0;
    if (IOServiceGetMatchingServices(PROBE_IO_MAIN_PORT, IOServiceMatching("IOAccelerator"),
                                     &iter) != KERN_SUCCESS) return usage;
    /* Prefer the accelerator with the most readable counters (all 3 stops immediately). */
    io_service_t best_svc = 0, cand = 0;
    GpuUsage best_usage = {-1, -1, -1};
    int best_score = 0;
    while ((cand = IOIteratorNext(iter))) {
        GpuUsage cu;
        int score = read_usage(cand, &cu);
        if (score > best_score) {
            if (best_svc) IOObjectRelease(best_svc);
            best_svc = cand;
            best_usage = cu;
            best_score = score;
            if (best_score == 3) break;
        } else {
            IOObjectRelease(cand);
        }
    }
    IOObjectRelease(iter);
    if (best_svc) {
        service = best_svc;
        usage = best_usage;
    }
#endif
    return usage;
}
