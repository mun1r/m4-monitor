/* Public API for the platform system samplers (src/probe/sampler_*.c). */
#ifndef M4_MONITOR_SAMPLER_H
#define M4_MONITOR_SAMPLER_H

#include <stddef.h>
#include <stdint.h>

#define PROBE_MAX_CORES 64

enum { POWER_SOURCE_MIN_SECONDS = 6, SMART_MIN_SECONDS = 60 };

typedef enum {
    PROBE_CORE_UNKNOWN = 0,
    PROBE_CORE_E = 1,
    PROBE_CORE_P = 2
} ProbeCoreKind;

typedef struct { int64_t total, renderer, tiler; } GpuUsage; /* tenths of a percent */
typedef struct { int64_t rpm, max; } FanReading;

typedef struct {
    int64_t pageouts, compressions, decompressions;
} VmCounters;

typedef struct {
    int rssi, noise, channel; /* Zero denotes unavailable. Negative dBm is valid. */
    char phy[16];
} WifiRadio;

typedef struct {
    int64_t logical_cpus;
    int64_t uptime_s;
    int64_t load_1m_x100, load_5m_x100, load_15m_x100;
    int64_t processes; /* proc_listallpids count, -1 unavailable */
    int64_t total_x10;
    int64_t p_count, e_count;
    int64_t p_avg_x10, e_avg_x10;
    int64_t core_count;
    int64_t core_x10[PROBE_MAX_CORES];
    uint8_t core_kind[PROBE_MAX_CORES];
    int64_t core_slot[PROBE_MAX_CORES];
} ProbeCpu;

typedef struct {
    int64_t total, used, app, wired, compressed, cache, free;
    int64_t pressure_level; /* sysctl 1/2/4, -1 unavailable */
    int64_t swap_used, swap_total; /* vm.swapusage, -1 unavailable */
    VmCounters vm;
} ProbeMemory;

typedef struct {
    int64_t down_bps, up_bps, sess_down, sess_up;
    char eth_name[65], eth_ip[65];
    int64_t eth_down_bps, eth_up_bps, eth_sess_down, eth_sess_up;
    int64_t eth_link_bps; /* IOKit IOLinkSpeed, -1 unavailable */
    char wifi_name[65], wifi_ip[65];
    int64_t wifi_down_bps, wifi_up_bps, wifi_sess_down, wifi_sess_up;
    int64_t wifi_link_bps; /* CoreWLAN transmitRate, -1 unavailable */
    WifiRadio radio;
} ProbeNet;

typedef struct {
    int64_t read_bps, write_bps, sess_read, sess_write;
    int64_t root_total, root_used, root_avail;
} ProbeDisk;

typedef struct {
    char model[65];
    int64_t status_ok, critical_warning;
    int64_t percentage_used, wear_remaining;
    int64_t spare, spare_threshold, media_errors;
    int64_t written_tb_x100, read_tb_x100;
    int64_t temp_c_x10, power_cycles, power_on_hours;
} ProbeSmart;

typedef struct {
    int64_t net_ms, disk_ms, smart_ms;
    int64_t classify_count, ip_count, wake_count;
} ProbeDiag;

int64_t probe_check_wake(void);
int64_t probe_now_ms(void);
int64_t probe_wait_ms(int64_t ms);

void probe_sample_cpu(ProbeCpu *out);
void probe_sample_memory(ProbeMemory *out);
int probe_sample_net(ProbeNet *out);
int probe_sample_disk(ProbeDisk *out);
int probe_sample_smart(ProbeSmart *out);
GpuUsage probe_gpu(void);
FanReading probe_fan(void);
ProbeDiag probe_diag(void);

int64_t probe_thermal_state(void); /* NSProcessInfoThermalState 0..3, -1 unavailable */
int64_t probe_low_power_mode(void); /* 1 on, 0 off, -1 unavailable */

#ifdef __APPLE__
int64_t apple_wifi_read(const char *name, WifiRadio *radio);
#endif

#endif /* M4_MONITOR_SAMPLER_H */
