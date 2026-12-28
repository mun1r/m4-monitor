/* Snapshot data model, live sampler wrapper, pure formatters, and text/JSON output. */
#ifndef M4_MONITOR_SNAPSHOT_H
#define M4_MONITOR_SNAPSHOT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sampler.h"
#include "strbuf.h"

#define MAX_CORES 64
#define CORE_UNKNOWN PROBE_CORE_UNKNOWN
#define CORE_E PROBE_CORE_E
#define CORE_P PROBE_CORE_P
_Static_assert(CORE_E == PROBE_CORE_E && CORE_P == PROBE_CORE_P, "core kind mismatch");

typedef uint32_t SampleMask;
enum {
    SAMPLE_MINIMAL = 0u,
    SAMPLE_NET     = 1u << 0,
    SAMPLE_DISK    = 1u << 1,
    SAMPLE_THERMAL = 1u << 2,
    SAMPLE_GPU     = 1u << 3,
    SAMPLE_SMART   = 1u << 4,
    SAMPLE_ALL     = SAMPLE_NET | SAMPLE_DISK | SAMPLE_THERMAL | SAMPLE_GPU | SAMPLE_SMART
};

typedef ProbeTextKind TextKind;
#define TEXT_ETH_NAME    PROBE_TEXT_ETH_NAME
#define TEXT_ETH_IP      PROBE_TEXT_ETH_IP
#define TEXT_WIFI_NAME   PROBE_TEXT_WIFI_NAME
#define TEXT_WIFI_IP     PROBE_TEXT_WIFI_IP
#define TEXT_SMART_MODEL PROBE_TEXT_SMART_MODEL

typedef struct {
    const char *inventory_json; /* Borrowed JSON from apple_inventory, one-shot only. */
    VmCounters vm;
    WifiRadio radio;
    char model[64], chip[96], os[32], power_source[32];
    int64_t adapter_rating;
    int64_t cpus;
    int64_t uptime;
    int64_t load_1m_x100;
    int64_t load_5m_x100;
    int64_t load_15m_x100;
    int64_t total_memory;
    int64_t cpu_x10;
    int64_t p_cores;
    int64_t e_cores;
    int64_t cpu_p_x10;
    int64_t cpu_e_x10;
    size_t core_count;
    int64_t core_pcts[MAX_CORES];
    uint8_t core_kinds[MAX_CORES];
    int64_t core_slots[MAX_CORES];
    int64_t mem_used;
    int64_t mem_app;
    int64_t mem_wired;
    int64_t mem_compressed;
    int64_t mem_cache;
    int64_t mem_free;
    int64_t memory_pressure; /* kern.memorystatus_vm_pressure_level: 1/2/4, -1 n/a */
    int64_t swap_used; /* vm.swapusage xsu_used, -1 n/a */
    int64_t swap_total; /* vm.swapusage xsu_total, -1 n/a */
    int64_t processes; /* KERN_PROC_ALL count, -1 n/a */
    int64_t net_down;
    int64_t net_up;
    int64_t net_sess_down;
    int64_t net_sess_up;
    char eth_name[65];
    char eth_ip[65];
    int64_t eth_down;
    int64_t eth_up;
    int64_t eth_sess_down;
    int64_t eth_sess_up;
    int64_t eth_link_bps; /* negotiated link speed, -1 n/a */
    char wifi_name[65];
    char wifi_ip[65];
    int64_t wifi_down;
    int64_t wifi_up;
    int64_t wifi_sess_down;
    int64_t wifi_sess_up;
    int64_t wifi_link_bps; /* CoreWLAN transmit rate, -1 n/a */
    int64_t disk_read;
    int64_t disk_write;
    int64_t disk_sess_read;
    int64_t disk_sess_write;
    int64_t root_total;
    int64_t root_used;
    int64_t root_avail;
    int64_t temp_p;
    int64_t temp_e;
    int64_t temp_gpu;
    int64_t temp_soc;
    int64_t temp_pmu2;
    int64_t temp_ssd;
    int64_t fan_rpm;
    int64_t fan_max;
    int64_t power_system;
    int64_t power_adapter;
    int64_t thermal_state; /* NSProcessInfoThermalState 0..3, -1 n/a */
    int64_t low_power_mode; /* 1 on, 0 off, -1 n/a */
    int64_t soc_cpu;
    int64_t soc_gpu;
    int64_t soc_ane;
    int64_t soc_dram;
    int64_t soc_dcs;
    int64_t soc_package;
    int64_t gpu_x10;
    int64_t gpu_renderer_x10;
    int64_t gpu_tiler_x10;
    int64_t gpu_mem_in_use;
    char smart_model[65];
    int64_t smart_status_ok;
    int64_t smart_critical_warning;
    int64_t smart_percentage_used;
    int64_t smart_wear_remaining;
    int64_t smart_spare;
    int64_t smart_spare_threshold;
    int64_t smart_media_errors;
    int64_t smart_written_tb_x100;
    int64_t smart_read_tb_x100;
    int64_t smart_temp_c_x10;
    int64_t smart_power_cycles;
    int64_t smart_power_on_hours;
} Snapshot;

typedef struct {
    char buf[61];
    size_t len;
} History;

void history_push(History *h, char c);

#ifdef __APPLE__
void apple_system(Snapshot *s, SampleMask mask);
/* Returns an owned, JSON-encoded object for one-shot reporting. */
char *apple_inventory(SampleMask mask, bool serial);
#endif

Snapshot snapshot_empty(void);
Snapshot sample_live(SampleMask mask, bool force_thermal);

const char *core_kind_tag(uint8_t k);

const char *format_bytes(int64_t n, char *buf, size_t cap);
const char *format_rate(int64_t bps, char *buf, size_t cap);
const char *format_smart_status(int64_t status);
const char *format_whole_percent(int64_t v, char *buf, size_t cap);
const char *format_count(int64_t v, char *buf, size_t cap);
const char *format_percent_x10(int64_t x10, char *buf, size_t cap);
const char *format_x100(int64_t x100, char *buf, size_t cap);
const char *format_loadavg(int64_t l1, int64_t l5, int64_t l15, char *buf, size_t cap);
const char *format_temp_x10(int64_t x10, bool ascii, char *buf, size_t cap);
const char *format_watts_mw(int64_t mw, char *buf, size_t cap);
const char *format_thermal_state(int64_t state); /* Nominal/Fair/Serious/Critical or -- */
const char *format_low_power_mode(int64_t on); /* On/Off or -- */
const char *format_memory_pressure(int64_t level); /* Normal/Warning/Critical or -- */
const char *format_link_speed(int64_t bps, char *buf, size_t cap); /* decimal Gbps/Mbps or -- */
const char *format_tb_x100(int64_t x100, char *buf, size_t cap);
const char *uptime_str(int64_t seconds, char *buf, size_t cap);

char spark_char(int64_t x10);
char spark_rate_char(int64_t bps);
char spark_power_char(int64_t mw);

void snapshot_text(const Snapshot *s, StrBuf *out);
void snapshot_json(const Snapshot *s, StrBuf *out);

#endif /* M4_MONITOR_SNAPSHOT_H */
