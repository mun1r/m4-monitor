/* Snapshot sampling, pure formatters, and text/JSON serialization in C11. */
#include "snapshot.h"
#include "sampler.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static void copy_sampler_text(TextKind kind, char dst[65]) {
    int64_t n = probe_copy_text((int64_t)kind, (uint8_t *)dst, 64);
    if (n <= 0) {
        dst[0] = '\0';
        return;
    }
    if (n > 64) n = 64;
    dst[n] = '\0';
}

static inline int64_t valid_pct_x10(int64_t x10) { return (x10 >= 0 && x10 <= 1000) ? x10 : -1; }
static inline int64_t valid_temp_x10(int64_t x10) { return (x10 >= 100 && x10 <= 1250) ? x10 : -1; }
static inline int64_t valid_watts_mw(int64_t mw) { return (mw >= 0 && mw <= 500000) ? mw : -1; }
static inline int64_t valid_smart_pct(int64_t p) { return (p >= 0 && p <= 100) ? p : -1; }
static inline int64_t valid_nonneg(int64_t v) { return v >= 0 ? v : -1; }

const char *core_kind_tag(uint8_t k) {
    if (k == CORE_P) return "P";
    if (k == CORE_E) return "E";
    return "C";
}

Snapshot snapshot_empty(void) {
    Snapshot s;
    memset(&s, 0, sizeof(s));
    s.vm = (VmCounters){-1, -1, -1};
    s.adapter_rating = -1;
    s.cpus = -1;
    s.uptime = -1;
    s.load_1m_x100 = s.load_5m_x100 = s.load_15m_x100 = -1;
    s.total_memory = -1;
    s.cpu_x10 = s.cpu_p_x10 = s.cpu_e_x10 = -1;
    for (size_t i = 0; i < MAX_CORES; i++) {
        s.core_pcts[i] = -1;
        s.core_kinds[i] = CORE_UNKNOWN;
        s.core_slots[i] = (int64_t)i;
    }
    s.mem_used = s.mem_app = s.mem_wired = s.mem_compressed = s.mem_cache = s.mem_free = -1;
    s.memory_pressure = -1;
    s.swap_used = s.swap_total = -1;
    s.processes = -1;
    s.net_down = s.net_up = s.net_sess_down = s.net_sess_up = -1;
    s.eth_down = s.eth_up = s.eth_sess_down = s.eth_sess_up = -1;
    s.eth_link_bps = -1;
    s.wifi_down = s.wifi_up = s.wifi_sess_down = s.wifi_sess_up = -1;
    s.wifi_link_bps = -1;
    s.disk_read = s.disk_write = s.disk_sess_read = s.disk_sess_write = -1;
    s.root_total = s.root_used = s.root_avail = -1;
    s.temp_p = s.temp_e = s.temp_gpu = s.temp_soc = s.temp_pmu2 = s.temp_ssd = -1;
    s.fan_rpm = s.fan_max = -1;
    s.power_system = s.power_adapter = -1;
    s.thermal_state = s.low_power_mode = -1;
    s.soc_cpu = s.soc_gpu = s.soc_ane = s.soc_dram = s.soc_dcs = s.soc_package = -1;
    s.gpu_x10 = s.gpu_renderer_x10 = s.gpu_tiler_x10 = s.gpu_mem_in_use = -1;
    s.smart_status_ok = s.smart_critical_warning = -1;
    s.smart_percentage_used = s.smart_wear_remaining = -1;
    s.smart_spare = s.smart_spare_threshold = s.smart_media_errors = -1;
    s.smart_written_tb_x100 = s.smart_read_tb_x100 = s.smart_temp_c_x10 = -1;
    s.smart_power_cycles = s.smart_power_on_hours = -1;
    return s;
}

Snapshot sample_live(SampleMask mask, bool force_thermal) {
    probe_check_wake();
    probe_loadavg_refresh();
    int64_t cpu_x10 = probe_cpu_percent_x10();

    Snapshot s = snapshot_empty();
    int64_t n_cores = probe_copy_cpu_cores(
        s.core_pcts, MAX_CORES, s.core_kinds, MAX_CORES, s.core_slots, MAX_CORES);
    if (n_cores > 0) {
        s.core_count = n_cores > MAX_CORES ? MAX_CORES : (size_t)n_cores;
    }

    probe_memory_refresh();
    s.vm = probe_vm_counters();
#ifdef __APPLE__
    apple_system(&s, mask);
#endif
    if ((mask & SAMPLE_NET) && probe_network_refresh())
        s.radio = probe_wifi_radio();
    if (mask & SAMPLE_DISK) probe_disk_refresh();
    if (mask & SAMPLE_THERMAL) {
        if (force_thermal) probe_thermal_refresh_force();
        else probe_thermal_refresh();
    }
    if (mask & SAMPLE_GPU) probe_gpu_refresh();
    if (mask & SAMPLE_SMART) probe_smart_refresh();

    s.cpus = probe_logical_cpus();
    s.uptime = probe_uptime_seconds();
    s.load_1m_x100 = probe_load_1m_x100();
    s.load_5m_x100 = probe_load_5m_x100();
    s.load_15m_x100 = probe_load_15m_x100();
    s.total_memory = probe_total_memory_bytes();
    s.cpu_x10 = valid_pct_x10(cpu_x10);
    s.p_cores = probe_cpu_p_count();
    s.e_cores = probe_cpu_e_count();
    s.cpu_p_x10 = valid_pct_x10(probe_cpu_p_avg_x10());
    s.cpu_e_x10 = valid_pct_x10(probe_cpu_e_avg_x10());
    s.mem_used = probe_memory_used_bytes();
    s.mem_app = probe_memory_app_bytes();
    s.mem_wired = probe_memory_wired_bytes();
    s.mem_compressed = probe_memory_compressed_bytes();
    s.mem_cache = probe_memory_cache_bytes();
    s.mem_free = probe_memory_free_bytes();
    {
        int64_t mp = probe_memory_pressure_level();
        s.memory_pressure = (mp == 1 || mp == 2 || mp == 4) ? mp : -1;
    }
    s.swap_used = valid_nonneg(probe_swap_used_bytes());
    s.swap_total = valid_nonneg(probe_swap_total_bytes());
    if (s.swap_total >= 0 && s.swap_used > s.swap_total)
        s.swap_used = s.swap_total = -1; /* inconsistent pair: honest -- */
    s.processes = valid_nonneg(probe_process_count());
    s.net_down = valid_nonneg(probe_net_down_bps());
    s.net_up = valid_nonneg(probe_net_up_bps());
    s.net_sess_down = valid_nonneg(probe_net_session_down_bytes());
    s.net_sess_up = valid_nonneg(probe_net_session_up_bytes());
    copy_sampler_text(TEXT_ETH_NAME, s.eth_name);
    copy_sampler_text(TEXT_ETH_IP, s.eth_ip);
    s.eth_down = valid_nonneg(probe_eth_down_bps());
    s.eth_up = valid_nonneg(probe_eth_up_bps());
    s.eth_sess_down = valid_nonneg(probe_eth_session_down_bytes());
    s.eth_sess_up = valid_nonneg(probe_eth_session_up_bytes());
    s.eth_link_bps = valid_nonneg(probe_eth_link_speed_bps());
    copy_sampler_text(TEXT_WIFI_NAME, s.wifi_name);
    copy_sampler_text(TEXT_WIFI_IP, s.wifi_ip);
    s.wifi_down = valid_nonneg(probe_wifi_down_bps());
    s.wifi_up = valid_nonneg(probe_wifi_up_bps());
    s.wifi_sess_down = valid_nonneg(probe_wifi_session_down_bytes());
    s.wifi_sess_up = valid_nonneg(probe_wifi_session_up_bytes());
    s.wifi_link_bps = valid_nonneg(probe_wifi_link_speed_bps());
    s.disk_read = valid_nonneg(probe_disk_read_bps());
    s.disk_write = valid_nonneg(probe_disk_write_bps());
    s.disk_sess_read = valid_nonneg(probe_disk_session_read_bytes());
    s.disk_sess_write = valid_nonneg(probe_disk_session_write_bytes());
    s.root_total = probe_root_total_bytes();
    s.root_used = probe_root_used_bytes();
    s.root_avail = probe_root_available_bytes();
    s.temp_p = valid_temp_x10(probe_temp_p_x10());
    s.temp_e = valid_temp_x10(probe_temp_e_x10());
    s.temp_gpu = valid_temp_x10(probe_temp_gpu_x10());
    s.temp_soc = valid_temp_x10(probe_temp_soc_x10());
    s.temp_pmu2 = valid_temp_x10(probe_temp_pmu2_x10());
    s.temp_ssd = valid_temp_x10(probe_temp_ssd_x10());
    s.fan_rpm = probe_fan_rpm();
    s.fan_max = probe_fan_max_rpm();
    s.power_system = valid_watts_mw(probe_power_system_mw());
    s.power_adapter = valid_watts_mw(probe_power_adapter_mw());
    if (mask & SAMPLE_THERMAL) {
        int64_t ts = probe_thermal_state();
        s.thermal_state = (ts >= 0 && ts <= 3) ? ts : -1;
        int64_t lpm = probe_low_power_mode();
        s.low_power_mode = (lpm == 0 || lpm == 1) ? lpm : -1;
    }
    s.soc_cpu = valid_watts_mw(probe_soc_cpu_mw());
    s.soc_gpu = valid_watts_mw(probe_soc_gpu_mw());
    s.soc_ane = valid_watts_mw(probe_soc_ane_mw());
    s.soc_dram = valid_watts_mw(probe_soc_dram_mw());
    s.soc_dcs = valid_watts_mw(probe_soc_dcs_mw());
    s.soc_package = valid_watts_mw(probe_soc_package_mw());
    s.gpu_x10 = valid_pct_x10(probe_gpu_percent_x10());
    s.gpu_renderer_x10 = valid_pct_x10(probe_gpu_renderer_x10());
    s.gpu_tiler_x10 = valid_pct_x10(probe_gpu_tiler_x10());
    s.gpu_mem_in_use = probe_gpu_mem_in_use_bytes();
    copy_sampler_text(TEXT_SMART_MODEL, s.smart_model);
    s.smart_status_ok = probe_smart_status_ok();
    s.smart_critical_warning = probe_smart_critical_warning();
    /* NVMe Percentage Used is an unsigned byte and may exceed 100. */
    s.smart_percentage_used = valid_nonneg(probe_smart_percentage_used());
    s.smart_wear_remaining = valid_smart_pct(probe_smart_wear_remaining());
    s.smart_spare = valid_smart_pct(probe_smart_spare());
    s.smart_spare_threshold = valid_smart_pct(probe_smart_spare_threshold());
    s.smart_media_errors = probe_smart_media_errors();
    s.smart_written_tb_x100 = probe_smart_written_tb_x100();
    s.smart_read_tb_x100 = probe_smart_read_tb_x100();
    s.smart_temp_c_x10 = probe_smart_temp_c_x10();
    s.smart_power_cycles = probe_smart_power_cycles();
    s.smart_power_on_hours = probe_smart_power_on_hours();
    return s;
}

void history_push(History *h, char c) {
    if (h->len < 60) {
        h->buf[h->len++] = c;
    } else {
        memmove(h->buf, h->buf + 1, 59);
        h->buf[59] = c;
    }
    h->buf[h->len] = '\0';
}

/* ---- Pure formatters (zero dynamic allocation, no printf) ---- */
/* All values reaching these helpers are >= 0 (negatives become "--"). */
static StrBuf fmt_sb(char *buf, size_t cap) {
    StrBuf sb;
    sb_init(&sb, buf, cap);
    return sb;
}

static const char *fmt_dash(char *buf, size_t cap) {
    StrBuf sb = fmt_sb(buf, cap);
    sb_puts(&sb, "--");
    return buf;
}

/* "<whole>.<frac> <unit>" from a value already scaled by 10. */
static const char *format_scaled10(uint64_t scaled, const char *unit, char *buf, size_t cap) {
    StrBuf sb = fmt_sb(buf, cap);
    sb_put_u64(&sb, scaled / 10);
    sb_putc(&sb, '.');
    sb_putc(&sb, (char)('0' + (scaled % 10)));
    sb_putc(&sb, ' ');
    sb_puts(&sb, unit);
    return buf;
}

static const char *format_one_dec(double v, const char *unit, char *buf, size_t cap) {
    return format_scaled10((uint64_t)(v * 10.0 + 0.5), unit, buf, cap);
}

const char *format_bytes(int64_t n, char *buf, size_t cap) {
    static const char *const units[] = { "KiB", "MiB", "GiB", "TiB" };
    if (n < 0) return fmt_dash(buf, cap);
    if (n < 1024) {
        StrBuf sb = fmt_sb(buf, cap);
        sb_put_u64(&sb, (uint64_t)n);
        sb_puts(&sb, " B");
        return buf;
    }
    double v = (double)n / 1024.0;
    size_t u = 0;
    while (u + 1 < sizeof(units) / sizeof(units[0])) {
        uint64_t scaled = (uint64_t)(v * 10.0 + 0.5);
        if (scaled < 10240) return format_scaled10(scaled, units[u], buf, cap);
        v /= 1024.0;
        u++;
    }
    return format_one_dec(v, units[u], buf, cap);
}

const char *format_rate(int64_t bps, char *buf, size_t cap) {
    if (bps < 0) return fmt_dash(buf, cap);
    if (bps < 1024) {
        StrBuf sb = fmt_sb(buf, cap);
        sb_put_u64(&sb, (uint64_t)bps);
        sb_puts(&sb, " B/s");
        return buf;
    }
    char tmp[32];
    format_bytes(bps, tmp, sizeof(tmp));
    StrBuf sb = fmt_sb(buf, cap);
    sb_puts(&sb, tmp);
    sb_puts(&sb, "/s");
    return buf;
}

const char *format_percent_x10(int64_t x10, char *buf, size_t cap) {
    if (x10 < 0) return fmt_dash(buf, cap);
    StrBuf sb = fmt_sb(buf, cap);
    sb_put_u64(&sb, (uint64_t)(x10 / 10));
    sb_putc(&sb, '.');
    sb_putc(&sb, (char)('0' + (x10 % 10)));
    sb_putc(&sb, '%');
    return buf;
}

const char *format_x100(int64_t x100, char *buf, size_t cap) {
    if (x100 < 0) return fmt_dash(buf, cap);
    StrBuf sb = fmt_sb(buf, cap);
    sb_put_u64(&sb, (uint64_t)(x100 / 100));
    sb_putc(&sb, '.');
    sb_putc(&sb, (char)('0' + ((x100 / 10) % 10)));
    sb_putc(&sb, (char)('0' + (x100 % 10)));
    return buf;
}

const char *format_loadavg(int64_t l1, int64_t l5, int64_t l15, char *buf, size_t cap) {
    if (l1 < 0 && l5 < 0 && l15 < 0) return fmt_dash(buf, cap);
    char b1[24], b5[24], b15[24];
    StrBuf sb = fmt_sb(buf, cap);
    sb_puts(&sb, format_x100(l1, b1, sizeof(b1)));
    sb_putc(&sb, ' ');
    sb_puts(&sb, format_x100(l5, b5, sizeof(b5)));
    sb_putc(&sb, ' ');
    sb_puts(&sb, format_x100(l15, b15, sizeof(b15)));
    return buf;
}

const char *format_temp_x10(int64_t x10, bool ascii, char *buf, size_t cap) {
    if (x10 < 0) return fmt_dash(buf, cap);
    StrBuf sb = fmt_sb(buf, cap);
    sb_put_u64(&sb, (uint64_t)(x10 / 10));
    sb_putc(&sb, '.');
    sb_putc(&sb, (char)('0' + (x10 % 10)));
    sb_putc(&sb, ' ');
    sb_puts(&sb, ascii ? "C" : "\xc2\xb0" "C");
    return buf;
}

const char *format_watts_mw(int64_t mw, char *buf, size_t cap) {
    if (mw < 0) return fmt_dash(buf, cap);
    int64_t centi = (mw + 5) / 10;
    StrBuf sb = fmt_sb(buf, cap);
    sb_put_u64(&sb, (uint64_t)(centi / 100));
    sb_putc(&sb, '.');
    sb_putc(&sb, (char)('0' + ((centi / 10) % 10)));
    sb_putc(&sb, (char)('0' + (centi % 10)));
    sb_puts(&sb, " W");
    return buf;
}

/* Apple-standard state labels. Thermal: NSProcessInfoThermalState
 * (Nominal=0 Fair=1 Serious=2 Critical=3). Memory pressure: XNU
 * kern.memorystatus_vm_pressure_level dispatch levels
 * (1 Normal, 2 Warning, 4 Critical). Unknown values stay honest --. */
const char *format_thermal_state(int64_t state) {
    switch (state) {
        case 0: return "Nominal";
        case 1: return "Fair";
        case 2: return "Serious";
        case 3: return "Critical";
        default: return "--";
    }
}
const char *format_low_power_mode(int64_t on) {
    if (on == 1) return "On";
    if (on == 0) return "Off";
    return "--";
}
const char *format_memory_pressure(int64_t level) {
    switch (level) {
        case 1: return "Normal";
        case 2: return "Warning";
        case 4: return "Critical";
        default: return "--";
    }
}

/* Link speed in decimal SI units (Apple standard): 1 Gbps = 1e9 bit/s.
 * Whole Gbps/Mbps print without a fraction (1 Gbps, 866 Mbps); other
 * Gbps values keep one decimal (2.5 Gbps). */
const char *format_link_speed(int64_t bps, char *buf, size_t cap) {
    if (bps <= 0) return fmt_dash(buf, cap);
    StrBuf sb = fmt_sb(buf, cap);
    if (bps >= 1000000000LL) {
        int64_t tenth = (bps + 50000000LL) / 100000000LL;
        sb_put_u64(&sb, (uint64_t)(tenth / 10));
        if (tenth % 10 != 0) {
            sb_putc(&sb, '.');
            sb_putc(&sb, (char)('0' + (tenth % 10)));
        }
        sb_puts(&sb, " Gbps");
    } else if (bps >= 1000000LL) {
        sb_put_u64(&sb, (uint64_t)((bps + 500000LL) / 1000000LL));
        sb_puts(&sb, " Mbps");
    } else if (bps >= 1000LL) {
        sb_put_u64(&sb, (uint64_t)((bps + 500LL) / 1000LL));
        sb_puts(&sb, " Kbps");
    } else {
        sb_put_u64(&sb, (uint64_t)bps);
        sb_puts(&sb, " bps");
    }
    return buf;
}

const char *format_tb_x100(int64_t x100, char *buf, size_t cap) {
    if (x100 < 0) return fmt_dash(buf, cap);
    char tmp[32];
    format_x100(x100, tmp, sizeof(tmp));
    StrBuf sb = fmt_sb(buf, cap);
    sb_puts(&sb, tmp);
    sb_puts(&sb, " TB");
    return buf;
}

const char *uptime_str(int64_t seconds, char *buf, size_t cap) {
    if (seconds < 0) return fmt_dash(buf, cap);
    int64_t d = seconds / 86400;
    int64_t h = (seconds % 86400) / 3600;
    int64_t m = (seconds % 3600) / 60;
    int64_t sec = seconds % 60;
    StrBuf sb = fmt_sb(buf, cap);
    if (d > 0) {
        sb_put_u64(&sb, (uint64_t)d); sb_puts(&sb, "d ");
        sb_put_u64(&sb, (uint64_t)h); sb_puts(&sb, "h ");
        sb_put_u64(&sb, (uint64_t)m); sb_putc(&sb, 'm');
    } else if (h > 0) {
        sb_put_u64(&sb, (uint64_t)h); sb_puts(&sb, "h ");
        sb_put_u64(&sb, (uint64_t)m); sb_putc(&sb, 'm');
    } else if (m > 0) {
        sb_put_u64(&sb, (uint64_t)m); sb_puts(&sb, "m ");
        sb_put_u64(&sb, (uint64_t)sec); sb_putc(&sb, 's');
    } else {
        sb_put_u64(&sb, (uint64_t)sec); sb_putc(&sb, 's');
    }
    return buf;
}

char spark_char(int64_t x10) {
    if (x10 < 0) return ' ';
    if (x10 < 50) return '.';
    if (x10 < 150) return ':';
    if (x10 < 300) return '-';
    if (x10 < 450) return '=';
    if (x10 < 600) return '+';
    if (x10 < 750) return '*';
    if (x10 < 900) return '#';
    return '@';
}

char spark_rate_char(int64_t bps) {
    if (bps < 0) return ' ';
    if (bps < 1024) return '.';
    if (bps < 16384) return ':';
    if (bps < 262144) return '-';
    if (bps < 4194304) return '=';
    if (bps < 67108864) return '+';
    if (bps < 536870912) return '*';
    if (bps < 4294967296LL) return '#';
    return '@';
}

char spark_power_char(int64_t mw) {
    if (mw < 0) return ' ';
    if (mw < 2000) return '.';
    if (mw < 4000) return ':';
    if (mw < 6000) return '-';
    if (mw < 9000) return '=';
    if (mw < 13000) return '+';
    if (mw < 18000) return '*';
    if (mw < 25000) return '#';
    return '@';
}

/* ---- Text & JSON serialization ---- */
static void append_json_str(StrBuf *out, const char *s) {
    if (!s || s[0] == '\0') {
        sb_puts(out, "null");
        return;
    }
    sb_putc(out, '"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        switch (c) {
            case '"':  sb_puts(out, "\\\""); break;
            case '\\': sb_puts(out, "\\\\"); break;
            case '\b': sb_puts(out, "\\b"); break;
            case '\f': sb_puts(out, "\\f"); break;
            case '\n': sb_puts(out, "\\n"); break;
            case '\r': sb_puts(out, "\\r"); break;
            case '\t': sb_puts(out, "\\t"); break;
            default:
                if (c < 0x20) sb_printf(out, "\\u%04x", (unsigned)c);
                else sb_putc(out, (char)c);
                break;
        }
    }
    sb_putc(out, '"');
}

static void sb_json_i64(StrBuf *out, int64_t v) {
    if (v < 0) sb_puts(out, "null");
    else sb_put_u64(out, (uint64_t)v);
}

static void sb_json_x10(StrBuf *out, int64_t v) {
    if (v < 0) { sb_puts(out, "null"); return; }
    sb_put_u64(out, (uint64_t)(v / 10));
    sb_putc(out, '.');
    sb_putc(out, (char)('0' + (v % 10)));
}

static void sb_json_x100(StrBuf *out, int64_t v) {
    if (v < 0) { sb_puts(out, "null"); return; }
    sb_put_u64(out, (uint64_t)(v / 100));
    sb_putc(out, '.');
    sb_putc(out, (char)('0' + ((v / 10) % 10)));
    sb_putc(out, (char)('0' + (v % 10)));
}

const char *format_smart_status(int64_t status) {
    if (status < 0) return "--";
    return status == 1 ? "OK" : "WARNING";
}

const char *format_whole_percent(int64_t v, char *buf, size_t cap) {
    if (v < 0) return fmt_dash(buf, cap);
    StrBuf sb = fmt_sb(buf, cap);
    sb_put_u64(&sb, (uint64_t)v);
    sb_putc(&sb, '%');
    return buf;
}

const char *format_count(int64_t v, char *buf, size_t cap) {
    if (v < 0) return fmt_dash(buf, cap);
    StrBuf sb = fmt_sb(buf, cap);
    sb_put_u64(&sb, (uint64_t)v);
    return buf;
}

void snapshot_text(const Snapshot *s, StrBuf *out) {
    char b1[48], b2[48], b3[48], b4[48], b5[48], b6[48];
    sb_puts(out, "M4 monitor snapshot\n");
    if (s->model[0]) sb_printf(out, "model: %s\n", s->model);
    if (s->chip[0]) sb_printf(out, "chip: %s\n", s->chip);
    if (s->os[0]) sb_printf(out, "macos_version: %s\n", s->os);
    if (s->inventory_json) sb_printf(out, "inventory: %s\n", s->inventory_json);
    if (s->power_source[0]) sb_printf(out, "power_source: %s\n", s->power_source);
    if (s->adapter_rating > 0) sb_printf(out, "adapter_rating: %" PRId64 " W\n", s->adapter_rating);
    if (s->vm.pageouts >= 0)
        sb_printf(out, "vm: pageouts %" PRId64 " compressions %" PRId64 " decompressions %" PRId64 "\n",
                  s->vm.pageouts, s->vm.compressions, s->vm.decompressions);
    if (s->radio.rssi) sb_printf(out, "wifi_rssi: %d dBm\n", s->radio.rssi);
    if (s->radio.noise) sb_printf(out, "wifi_noise: %d dBm\n", s->radio.noise);
    if (s->radio.channel) sb_printf(out, "wifi_channel: %d\n", s->radio.channel);
    if (s->radio.phy[0]) sb_printf(out, "wifi_phy: %s\n", s->radio.phy);
    if (s->cpus >= 0) sb_printf(out, "logical_cpus: %" PRId64 "\n", s->cpus);
    else sb_puts(out, "logical_cpus: --\n");
    if (s->uptime >= 0) sb_printf(out, "uptime_seconds: %" PRId64 "\n", s->uptime);
    else sb_puts(out, "uptime_seconds: --\n");
    sb_printf(out, "load_average: %s\n",
        format_loadavg(s->load_1m_x100, s->load_5m_x100, s->load_15m_x100, b1, sizeof(b1)));
    sb_printf(out, "processes: %s\n", format_count(s->processes, b1, sizeof(b1)));
    sb_printf(out, "cpu_percent: %s\n", format_percent_x10(s->cpu_x10, b1, sizeof(b1)));
    if (s->core_count > 0) {
        if (s->p_cores > 0 || s->e_cores > 0) {
            sb_printf(out, "cpu_clusters: P(%" PRId64 ") %s  E(%" PRId64 ") %s\n",
                s->p_cores, format_percent_x10(s->cpu_p_x10, b1, sizeof(b1)),
                s->e_cores, format_percent_x10(s->cpu_e_x10, b2, sizeof(b2)));
        }
        sb_puts(out, "cpu_cores:");
        for (size_t i = 0; i < s->core_count; i++) {
            sb_printf(out, " %s%" PRId64 " %s",
                core_kind_tag(s->core_kinds[i]), s->core_slots[i],
                format_percent_x10(s->core_pcts[i], b1, sizeof(b1)));
        }
        sb_putc(out, '\n');
    }
    sb_printf(out, "gpu_percent: %s\n", format_percent_x10(s->gpu_x10, b1, sizeof(b1)));
    sb_printf(out, "gpu_detail: renderer %s tiler %s memory %s\n",
        format_percent_x10(s->gpu_renderer_x10, b1, sizeof(b1)),
        format_percent_x10(s->gpu_tiler_x10, b2, sizeof(b2)),
        format_bytes(s->gpu_mem_in_use, b3, sizeof(b3)));
    sb_printf(out, "memory_used: %s / %s\n",
        format_bytes(s->mem_used, b1, sizeof(b1)),
        format_bytes(s->total_memory, b2, sizeof(b2)));
    sb_printf(out, "memory_app: %s\n", format_bytes(s->mem_app, b1, sizeof(b1)));
    sb_printf(out, "memory_wired: %s\n", format_bytes(s->mem_wired, b1, sizeof(b1)));
    sb_printf(out, "memory_compressed: %s\n", format_bytes(s->mem_compressed, b1, sizeof(b1)));
    sb_printf(out, "memory_cache: %s\n", format_bytes(s->mem_cache, b1, sizeof(b1)));
    sb_printf(out, "memory_free: %s\n", format_bytes(s->mem_free, b1, sizeof(b1)));
    if (s->memory_pressure > 0)
        sb_printf(out, "memory_pressure: %s (%" PRId64 ")\n",
            format_memory_pressure(s->memory_pressure), s->memory_pressure);
    else
        sb_puts(out, "memory_pressure: --\n");
    sb_printf(out, "swap_used: %s / %s\n",
        format_bytes(s->swap_used, b1, sizeof(b1)),
        format_bytes(s->swap_total, b2, sizeof(b2)));
    sb_printf(out, "network: down %s up %s session down %s up %s\n",
        format_rate(s->net_down, b1, sizeof(b1)),
        format_rate(s->net_up, b2, sizeof(b2)),
        format_bytes(s->net_sess_down, b3, sizeof(b3)),
        format_bytes(s->net_sess_up, b4, sizeof(b4)));
    if (s->eth_name[0] == '\0') {
        sb_puts(out, "ethernet: --\n");
    } else {
        sb_printf(out, "ethernet: %s %s down %s up %s session down %s up %s link_speed %s\n",
            s->eth_name, s->eth_ip[0] ? s->eth_ip : "--",
            format_rate(s->eth_down, b1, sizeof(b1)),
            format_rate(s->eth_up, b2, sizeof(b2)),
            format_bytes(s->eth_sess_down, b3, sizeof(b3)),
            format_bytes(s->eth_sess_up, b4, sizeof(b4)),
            format_link_speed(s->eth_link_bps, b5, sizeof(b5)));
    }
    if (s->wifi_name[0] == '\0') {
        sb_puts(out, "wifi: --\n");
    } else {
        sb_printf(out, "wifi: %s %s down %s up %s session down %s up %s link_speed %s\n",
            s->wifi_name, s->wifi_ip[0] ? s->wifi_ip : "--",
            format_rate(s->wifi_down, b1, sizeof(b1)),
            format_rate(s->wifi_up, b2, sizeof(b2)),
            format_bytes(s->wifi_sess_down, b3, sizeof(b3)),
            format_bytes(s->wifi_sess_up, b4, sizeof(b4)),
            format_link_speed(s->wifi_link_bps, b5, sizeof(b5)));
    }
    sb_printf(out, "disk: read %s write %s session read %s write %s\n",
        format_rate(s->disk_read, b1, sizeof(b1)),
        format_rate(s->disk_write, b2, sizeof(b2)),
        format_bytes(s->disk_sess_read, b3, sizeof(b3)),
        format_bytes(s->disk_sess_write, b4, sizeof(b4)));
    sb_printf(out, "root_statvfs: used %s / %s available %s\n",
        format_bytes(s->root_used, b1, sizeof(b1)),
        format_bytes(s->root_total, b2, sizeof(b2)),
        format_bytes(s->root_avail, b3, sizeof(b3)));
    sb_printf(out, "temperature: cpu_p %s cpu_e %s gpu %s soc_die %s pmu2_die %s ssd %s\n",
        format_temp_x10(s->temp_p, true, b1, sizeof(b1)),
        format_temp_x10(s->temp_e, true, b2, sizeof(b2)),
        format_temp_x10(s->temp_gpu, true, b3, sizeof(b3)),
        format_temp_x10(s->temp_soc, true, b4, sizeof(b4)),
        format_temp_x10(s->temp_pmu2, true, b5, sizeof(b5)),
        format_temp_x10(s->temp_ssd, true, b6, sizeof(b6)));
    if (s->fan_rpm < 0) sb_puts(out, "fan: --\n");
    else if (s->fan_max > 0) sb_printf(out, "fan: %" PRId64 " / %" PRId64 " RPM\n", s->fan_rpm, s->fan_max);
    else sb_printf(out, "fan: %" PRId64 " RPM\n", s->fan_rpm);
    sb_printf(out, "power: system %s adapter %s\n",
        format_watts_mw(s->power_system, b1, sizeof(b1)),
        format_watts_mw(s->power_adapter, b2, sizeof(b2)));
    sb_printf(out, "thermal_state: %s\n", format_thermal_state(s->thermal_state));
    sb_printf(out, "low_power_mode: %s\n", format_low_power_mode(s->low_power_mode));
    sb_printf(out, "soc_power: package %s cpu %s gpu %s ane %s dram %s dcs %s\n",
        format_watts_mw(s->soc_package, b1, sizeof(b1)),
        format_watts_mw(s->soc_cpu, b2, sizeof(b2)),
        format_watts_mw(s->soc_gpu, b3, sizeof(b3)),
        format_watts_mw(s->soc_ane, b4, sizeof(b4)),
        format_watts_mw(s->soc_dram, b5, sizeof(b5)),
        format_watts_mw(s->soc_dcs, b6, sizeof(b6)));
    char b7[48], b8[48];
    sb_printf(out, "smart: status %s model %s wear_remaining %s percentage_used %s spare %s spare_threshold %s media_errors %s written %s read %s temperature %s\n",
        format_smart_status(s->smart_status_ok), s->smart_model[0] ? s->smart_model : "--",
        format_whole_percent(s->smart_wear_remaining, b1, sizeof(b1)),
        format_whole_percent(s->smart_percentage_used, b2, sizeof(b2)),
        format_whole_percent(s->smart_spare, b3, sizeof(b3)),
        format_whole_percent(s->smart_spare_threshold, b4, sizeof(b4)),
        format_count(s->smart_media_errors, b5, sizeof(b5)),
        format_tb_x100(s->smart_written_tb_x100, b6, sizeof(b6)),
        format_tb_x100(s->smart_read_tb_x100, b7, sizeof(b7)),
        format_temp_x10(s->smart_temp_c_x10, true, b8, sizeof(b8)));
}

void snapshot_json(const Snapshot *s, StrBuf *out) {
    sb_puts(out, "{\"logical_cpus\":"); sb_json_i64(out, s->cpus);
    sb_puts(out, ",\"model\":"); append_json_str(out, s->model);
    sb_puts(out, ",\"chip\":"); append_json_str(out, s->chip);
    sb_puts(out, ",\"macos_version\":"); append_json_str(out, s->os);
    sb_puts(out, ",\"inventory\":"); sb_puts(out, s->inventory_json ? s->inventory_json : "null");
    sb_puts(out, ",\"power_source\":"); append_json_str(out, s->power_source);
    sb_puts(out, ",\"adapter_rating_w\":"); sb_json_i64(out, s->adapter_rating);
    sb_puts(out, ",\"vm_pageouts\":"); sb_json_i64(out, s->vm.pageouts);
    sb_puts(out, ",\"vm_compressions\":"); sb_json_i64(out, s->vm.compressions);
    sb_puts(out, ",\"vm_decompressions\":"); sb_json_i64(out, s->vm.decompressions);
    sb_puts(out, ",\"uptime_seconds\":"); sb_json_i64(out, s->uptime);
    sb_puts(out, ",\"load_average\":[");
    sb_json_x100(out, s->load_1m_x100); sb_putc(out, ',');
    sb_json_x100(out, s->load_5m_x100); sb_putc(out, ',');
    sb_json_x100(out, s->load_15m_x100);
    sb_puts(out, "],\"processes\":"); sb_json_i64(out, s->processes);
    sb_puts(out, ",\"cpu_percent\":"); sb_json_x10(out, s->cpu_x10);
    sb_puts(out, ",\"cpu_p_percent\":"); sb_json_x10(out, s->cpu_p_x10);
    sb_puts(out, ",\"cpu_e_percent\":"); sb_json_x10(out, s->cpu_e_x10);
    sb_puts(out, ",\"cpu_cores\":[");
    for (size_t i = 0; i < s->core_count; i++) {
        if (i > 0) sb_putc(out, ',');
        const char *ks = s->core_kinds[i] == CORE_P ? "\"P\""
                       : (s->core_kinds[i] == CORE_E ? "\"E\"" : "null");
        sb_printf(out, "{\"id\":%" PRId64 ",\"kind\":%s,\"percent\":", s->core_slots[i], ks);
        sb_json_x10(out, s->core_pcts[i]);
        sb_putc(out, '}');
    }
    sb_puts(out, "],\"gpu_percent\":"); sb_json_x10(out, s->gpu_x10);
    sb_puts(out, ",\"gpu_renderer_percent\":"); sb_json_x10(out, s->gpu_renderer_x10);
    sb_puts(out, ",\"gpu_tiler_percent\":"); sb_json_x10(out, s->gpu_tiler_x10);
    sb_puts(out, ",\"gpu_memory_in_use_bytes\":"); sb_json_i64(out, s->gpu_mem_in_use);
    sb_puts(out, ",\"memory_total_bytes\":"); sb_json_i64(out, s->total_memory);
    sb_puts(out, ",\"memory_used_bytes\":"); sb_json_i64(out, s->mem_used);
    sb_puts(out, ",\"memory_app_bytes\":"); sb_json_i64(out, s->mem_app);
    sb_puts(out, ",\"memory_wired_bytes\":"); sb_json_i64(out, s->mem_wired);
    sb_puts(out, ",\"memory_compressed_bytes\":"); sb_json_i64(out, s->mem_compressed);
    sb_puts(out, ",\"memory_cache_bytes\":"); sb_json_i64(out, s->mem_cache);
    sb_puts(out, ",\"memory_free_bytes\":"); sb_json_i64(out, s->mem_free);
    sb_puts(out, ",\"memory_pressure\":");
    if (s->memory_pressure > 0) sb_printf(out, "\"%s\"", format_memory_pressure(s->memory_pressure));
    else sb_puts(out, "null");
    sb_puts(out, ",\"memory_pressure_level\":"); sb_json_i64(out, s->memory_pressure);
    sb_puts(out, ",\"swap_used_bytes\":"); sb_json_i64(out, s->swap_used);
    sb_puts(out, ",\"swap_total_bytes\":"); sb_json_i64(out, s->swap_total);
    sb_puts(out, ",\"network_down_bps\":"); sb_json_i64(out, s->net_down);
    sb_puts(out, ",\"network_up_bps\":"); sb_json_i64(out, s->net_up);
    sb_puts(out, ",\"network_session_down_bytes\":"); sb_json_i64(out, s->net_sess_down);
    sb_puts(out, ",\"network_session_up_bytes\":"); sb_json_i64(out, s->net_sess_up);
    sb_puts(out, ",\"ethernet\":{\"interface\":"); append_json_str(out, s->eth_name);
    sb_puts(out, ",\"ipv4\":"); append_json_str(out, s->eth_ip);
    sb_puts(out, ",\"down_bps\":"); sb_json_i64(out, s->eth_down);
    sb_puts(out, ",\"up_bps\":"); sb_json_i64(out, s->eth_up);
    sb_puts(out, ",\"session_down_bytes\":"); sb_json_i64(out, s->eth_sess_down);
    sb_puts(out, ",\"session_up_bytes\":"); sb_json_i64(out, s->eth_sess_up);
    sb_puts(out, ",\"link_speed_bps\":"); sb_json_i64(out, s->eth_link_bps);
    sb_puts(out, "},\"wifi\":{\"interface\":"); append_json_str(out, s->wifi_name);
    sb_puts(out, ",\"ipv4\":"); append_json_str(out, s->wifi_ip);
    sb_puts(out, ",\"down_bps\":"); sb_json_i64(out, s->wifi_down);
    sb_puts(out, ",\"up_bps\":"); sb_json_i64(out, s->wifi_up);
    sb_puts(out, ",\"session_down_bytes\":"); sb_json_i64(out, s->wifi_sess_down);
    sb_puts(out, ",\"session_up_bytes\":"); sb_json_i64(out, s->wifi_sess_up);
    sb_puts(out, ",\"link_speed_bps\":"); sb_json_i64(out, s->wifi_link_bps);
    sb_puts(out, ",\"rssi_dbm\":");
    if (s->radio.rssi) sb_printf(out, "%d", s->radio.rssi); else sb_puts(out, "null");
    sb_puts(out, ",\"noise_dbm\":");
    if (s->radio.noise) sb_printf(out, "%d", s->radio.noise); else sb_puts(out, "null");
    sb_puts(out, ",\"channel\":"); sb_json_i64(out, s->radio.channel ? s->radio.channel : -1);
    sb_puts(out, ",\"phy\":"); append_json_str(out, s->radio.phy);
    sb_puts(out, "},\"disk_read_bps\":"); sb_json_i64(out, s->disk_read);
    sb_puts(out, ",\"disk_write_bps\":"); sb_json_i64(out, s->disk_write);
    sb_puts(out, ",\"disk_session_read_bytes\":"); sb_json_i64(out, s->disk_sess_read);
    sb_puts(out, ",\"disk_session_write_bytes\":"); sb_json_i64(out, s->disk_sess_write);
    sb_puts(out, ",\"root_statvfs_total_bytes\":"); sb_json_i64(out, s->root_total);
    sb_puts(out, ",\"root_statvfs_used_bytes\":"); sb_json_i64(out, s->root_used);
    sb_puts(out, ",\"root_statvfs_available_bytes\":"); sb_json_i64(out, s->root_avail);
    sb_puts(out, ",\"temperature_c\":{\"cpu_p\":"); sb_json_x10(out, s->temp_p);
    sb_puts(out, ",\"cpu_e\":"); sb_json_x10(out, s->temp_e);
    sb_puts(out, ",\"gpu\":"); sb_json_x10(out, s->temp_gpu);
    sb_puts(out, ",\"soc_die\":"); sb_json_x10(out, s->temp_soc);
    sb_puts(out, ",\"pmu2_die\":"); sb_json_x10(out, s->temp_pmu2);
    sb_puts(out, ",\"ssd\":"); sb_json_x10(out, s->temp_ssd);
    sb_puts(out, "},\"fan_rpm\":"); sb_json_i64(out, s->fan_rpm);
    sb_puts(out, ",\"fan_max_rpm\":"); sb_json_i64(out, s->fan_max);
    sb_puts(out, ",\"power_mw\":{\"system\":"); sb_json_i64(out, s->power_system);
    sb_puts(out, ",\"adapter\":"); sb_json_i64(out, s->power_adapter);
    sb_puts(out, "},\"thermal_state\":");
    if (s->thermal_state >= 0) sb_printf(out, "\"%s\"", format_thermal_state(s->thermal_state));
    else sb_puts(out, "null");
    sb_puts(out, ",\"low_power_mode\":");
    sb_puts(out, s->low_power_mode < 0 ? "null" : (s->low_power_mode == 1 ? "true" : "false"));
    sb_puts(out, ",\"soc_power_mw\":{\"package\":"); sb_json_i64(out, s->soc_package);
    sb_puts(out, ",\"cpu\":"); sb_json_i64(out, s->soc_cpu);
    sb_puts(out, ",\"gpu\":"); sb_json_i64(out, s->soc_gpu);
    sb_puts(out, ",\"ane\":"); sb_json_i64(out, s->soc_ane);
    sb_puts(out, ",\"dram\":"); sb_json_i64(out, s->soc_dram);
    sb_puts(out, ",\"dcs\":"); sb_json_i64(out, s->soc_dcs);
    sb_puts(out, "},\"smart\":{\"model\":"); append_json_str(out, s->smart_model);
    const char *ok_s = s->smart_status_ok < 0 ? "null" : (s->smart_status_ok == 1 ? "true" : "false");
    sb_printf(out, ",\"status_ok\":%s,\"critical_warning\":", ok_s);
    sb_json_i64(out, s->smart_critical_warning);
    sb_puts(out, ",\"percentage_used\":"); sb_json_i64(out, s->smart_percentage_used);
    sb_puts(out, ",\"wear_remaining_percent\":"); sb_json_i64(out, s->smart_wear_remaining);
    sb_puts(out, ",\"available_spare_percent\":"); sb_json_i64(out, s->smart_spare);
    sb_puts(out, ",\"available_spare_threshold_percent\":"); sb_json_i64(out, s->smart_spare_threshold);
    sb_puts(out, ",\"media_errors\":"); sb_json_i64(out, s->smart_media_errors);
    sb_puts(out, ",\"written_tb_x100\":"); sb_json_i64(out, s->smart_written_tb_x100);
    sb_puts(out, ",\"read_tb_x100\":"); sb_json_i64(out, s->smart_read_tb_x100);
    sb_puts(out, ",\"temperature_c\":"); sb_json_x10(out, s->smart_temp_c_x10);
    sb_puts(out, ",\"power_cycles\":"); sb_json_i64(out, s->smart_power_cycles);
    sb_puts(out, ",\"power_on_hours\":"); sb_json_i64(out, s->smart_power_on_hours);
    sb_puts(out, "}}\n");
}
