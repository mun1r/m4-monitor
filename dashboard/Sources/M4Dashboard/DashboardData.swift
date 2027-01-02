import Foundation

struct DashboardData {
    typealias Row = (String, String)
    static let names = ["Memori", "Jaringan", "SSD & SMART", "Daya & kipas",
                        "Aktivitas GPU", "Inventaris sistem", "Pintasan"]
    let s: MonitorSnapshot?

    private func number<T>(_ value: T?, _ suffix: String = "") -> String {
        value.map { "\($0)\(suffix)" } ?? "—"
    }

    private func bytes(_ value: Int64?) -> String { MonitorFormat.bytes(value) }

    private func pair(_ a: Int64?, _ b: Int64?) -> String {
        "\(bytes(a)) / \(bytes(b))"
    }

    private func rates(_ a: Int64?, _ b: Int64?) -> String {
        "\(MonitorFormat.rate(a)) / \(MonitorFormat.rate(b))"
    }

    var power: String {
        switch s?.power_source {
        case "AC Power": return "Daya AC"
        case "Battery Power": return "Baterai"
        case "UPS Power": return "UPS"
        default: return s?.power_source ?? "—"
        }
    }

    var thermal: String {
        switch s?.thermal_state {
        case "Fair": return "Hangat"
        case "Serious": return "Panas"
        case "Critical": return "Kritis"
        default: return s?.thermal_state ?? "—"
        }
    }
    var pressure: String {
        switch s?.memory_pressure {
        case "Warning": return "Waspada"
        case "Critical": return "Kritis"
        default: return s?.memory_pressure ?? "—"
        }
    }
    var smart: String { (s?.smart?.status_ok).map { $0 ? "OK" : "Waspada" } ?? "—" }
    var temperature: String { s?.smart?.temperature_c.map { String(format: "%.1f °C", $0) } ?? "—" }
    var lowPower: String { s?.low_power_mode.map { $0 ? "Aktif" : "Nonaktif" } ?? "—" }
    var memory: String { MonitorFormat.memPair(used: s?.memory_used_bytes, total: s?.memory_total_bytes) }
    var disk: String { MonitorFormat.memPair(used: s?.root_statvfs_used_bytes, total: s?.root_statvfs_total_bytes) }
    var swap: String { MonitorFormat.swap(used: s?.swap_used_bytes, total: s?.swap_total_bytes)
        .replacingOccurrences(of: "Swap: ", with: "") }

    var alerts: [String] {
        var list: [String] = []
        if smart == "Waspada" { list.append("Peringatan SMART") }
        if let level = s?.memory_pressure_level, level >= 2 {
            list.append(level >= 4 ? "Memori kritis" : "Tekanan memori")
        }
        if !["Nominal", "--", "—"].contains(thermal) { list.append("Termal " + thermal) }
        return list
    }

    static let memoryLabels = ["Aplikasi", "Terkunci", "Terkompresi", "Cache"]
    var memorySegments: [Int64?] {
        [s?.memory_app_bytes, s?.memory_wired_bytes, s?.memory_compressed_bytes, s?.memory_cache_bytes]
    }

    var summaries: [[Row]] {
        [
            [("Tekanan", pressure), ("Terpakai", memory), ("Cache", bytes(s?.memory_cache_bytes)), ("Swap", swap)],
            [("↓ Unduh", MonitorFormat.rate(s?.network_down_bps)), ("↑ Unggah", MonitorFormat.rate(s?.network_up_bps)),
             ("Sesi ↓", bytes(s?.network_session_down_bytes)), ("Sesi ↑", bytes(s?.network_session_up_bytes)),
             ("Ethernet", MonitorFormat.linkSpeed(s?.ethernet?.link_speed_bps))],
            [("Disk /", disk), ("SMART", smart), ("Suhu SSD", temperature),
             ("Sisa umur", number(s?.smart?.wear_remaining_percent, "%"))],
            [("Termal", thermal), ("Kipas", number(s?.fan_rpm, " RPM")),
             ("Sumber", power), ("Hemat daya", lowPower)]
        ]
    }

    private var config: [Row] {
        let inv = s?.inventory
        return [("Router IPv4", inv?.ipv4_router ?? "—"),
                ("DNS", inv?.global_dns_servers?.joined(separator: " · ") ?? "—"),
                ("Objek berkas terbuka", number(inv?.open_file_objects))]
    }

    private var volumes: [Row] {
        guard let list = s?.inventory?.other_local_volumes else { return [("Volume lokal", "—")] }
        if list.isEmpty { return [("Volume lokal", "Tidak ada")] }
        return list.map { ($0.mount ?? "—", pair($0.available_bytes, $0.total_bytes)) }
    }

    func rows(_ panel: String) -> [Row] {
        switch panel {
        case "0":
            return [("", "Memori fisik · " + bytes(s?.memory_total_bytes)), ("Tekanan", pressure),
                    ("Aplikasi", bytes(s?.memory_app_bytes)), ("Terkunci", bytes(s?.memory_wired_bytes)),
                    ("Terkompresi", bytes(s?.memory_compressed_bytes)), ("Cache", bytes(s?.memory_cache_bytes)),
                    ("Bebas", bytes(s?.memory_free_bytes)), ("Swap", swap), ("", "Memori virtual"),
                    ("Pageouts", number(s?.vm_pageouts)), ("Kompresi", number(s?.vm_compressions)),
                    ("Dekompresi", number(s?.vm_decompressions))]
        case "1":
            let e = s?.ethernet
            let w = s?.wifi
            return [("", "Ethernet · " + (e?.interface ?? "—")), ("IPv4", e?.ipv4 ?? "—"),
                    ("Kecepatan tautan", MonitorFormat.linkSpeed(e?.link_speed_bps)),
                    ("Unduh / unggah", rates(e?.down_bps, e?.up_bps)),
                    ("Sesi ↓ / ↑", pair(e?.session_down_bytes, e?.session_up_bytes)),
                    ("", "Wi-Fi · " + (w?.interface ?? "—")), ("IPv4", w?.ipv4 ?? "—"),
                    ("Kecepatan tautan", MonitorFormat.linkSpeed(w?.link_speed_bps)),
                    ("Unduh / unggah", rates(w?.down_bps, w?.up_bps)),
                    ("Sesi ↓ / ↑", pair(w?.session_down_bytes, w?.session_up_bytes)),
                    ("RSSI / Noise", number(w?.rssi_dbm, " dBm") + " / " + number(w?.noise_dbm, " dBm")),
                    ("Kanal / PHY", number(w?.channel) + " · " + (w?.phy ?? "—")), ("", "Konfigurasi")] + config
        case "2":
            let a = s?.smart
            let io: [Row] = [("", a?.model ?? "NVMe"), ("Terpakai / total", disk),
                             ("Tersedia", bytes(s?.root_statvfs_available_bytes)),
                             ("Baca / tulis", rates(s?.disk_read_bps, s?.disk_write_bps)),
                             ("Sesi baca / tulis", pair(s?.disk_session_read_bytes, s?.disk_session_write_bytes)),
                             ("Total baca / tulis", MonitorFormat.tbX100(a?.read_tb_x100) + " / " + MonitorFormat.tbX100(a?.written_tb_x100))]
            let health: [Row] = [("", "SMART"), ("Status", smart), ("Peringatan kritis", number(a?.critical_warning)),
                                 ("Suhu SSD", temperature), ("Umur terpakai", number(a?.percentage_used, "%")),
                                 ("Sisa umur", number(a?.wear_remaining_percent, "%")),
                                 ("Cadangan", number(a?.available_spare_percent, "%")),
                                 ("Ambang cadangan", number(a?.available_spare_threshold_percent, "%")),
                                 ("Galat media", number(a?.media_errors)), ("Waktu menyala", number(a?.power_on_hours, " jam")),
                                 ("Siklus daya", number(a?.power_cycles)), ("", "Volume lokal · bebas / total")]
            return io + health + volumes
        case "3":
            let speed = s?.fan_rpm.flatMap { rpm in
                s?.fan_max_rpm.flatMap { $0 > 0 ? Double(rpm) * 100 / Double($0) : nil }
            }
            return [("", "Pendinginan"), ("Termal", thermal), ("Kipas", number(s?.fan_rpm, " RPM")),
                    ("Maksimum", number(s?.fan_max_rpm, " RPM")), ("Kecepatan", MonitorFormat.percent(speed)),
                    ("", "Daya"), ("Sumber", power), ("Rating adaptor", number(s?.adapter_rating_w, " W")),
                    ("Mode hemat daya", lowPower)]
        case "4":
            return [("", "IOAccelerator"), ("Perangkat", MonitorFormat.percent(s?.gpu_percent)),
                    ("Renderer", MonitorFormat.percent(s?.gpu_renderer_percent)), ("Tiler", MonitorFormat.percent(s?.gpu_tiler_percent))]
        case "5":
            var rows: [Row] = [("", "Perangkat"), ("Model", s?.model ?? "—"), ("Chip", s?.chip ?? "—"),
                               ("CPU logis", number(s?.logical_cpus)), ("Memori", bytes(s?.memory_total_bytes)),
                               ("macOS", s?.macos_version ?? "—"), ("Waktu aktif", MonitorFormat.uptime(s?.uptime_seconds)),
                               ("Proses", number(s?.processes)), ("Beban 1 / 5 / 15 mnt", MonitorFormat.loadAvg(s?.load_average)),
                               ("", "Layar · CoreGraphics")]
            for d in s?.inventory?.displays ?? [] {
                let hz = d.refresh_hz.map { String(format: "%.1f Hz", $0) } ?? "—"
                rows.append(("ID layar " + number(d.id), number(d.width_px) + " × " + number(d.height_px) + " px · " + hz))
            }
            if s?.inventory?.displays?.isEmpty != false { rows.append(("Layar", "—")) }
            return rows + [("", "Volume lokal · bebas / total")] + volumes + [("", "Sistem")] + config
        default:
            return [("", "Navigasi"), ("CPU / GPU / Memori", "1 / 2 / 3"), ("Unduh / Kipas", "4 / 5"),
                    ("Inventaris", "I"), ("Tutup detail", "Esc"), ("", "Kontrol"), ("Jeda / lanjut", "P atau Spasi"),
                    ("Segarkan", "R"), ("Tema", "T"), ("Inspector", "⌥⌘I")]
        }
    }
}
