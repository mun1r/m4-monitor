import Foundation

struct DashboardData {
    typealias Row = (String, String)
    static let names = [localText("Memori", "Memory"), localText("Jaringan", "Network"), "SSD & SMART", localText("Daya & kipas", "Power & fan"),
                        localText("Aktivitas GPU", "GPU activity"), localText("Inventaris sistem", "System inventory"), localText("Pintasan", "Shortcuts")]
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
        case "AC Power": return localText("Daya AC", "AC power")
        case "Battery Power": return localText("Baterai", "Battery")
        case "UPS Power": return "UPS"
        default: return s?.power_source ?? "—"
        }
    }

    var thermal: String {
        switch s?.thermal_state {
        case "Fair": return localText("Hangat", "Fair")
        case "Serious": return localText("Panas", "Serious")
        case "Critical": return localText("Kritis", "Critical")
        default: return s?.thermal_state ?? "—"
        }
    }
    var pressure: String {
        switch s?.memory_pressure {
        case "Warning": return localText("Waspada", "Warning")
        case "Critical": return localText("Kritis", "Critical")
        default: return s?.memory_pressure ?? "—"
        }
    }
    var smart: String { (s?.smart?.status_ok).map { $0 ? "OK" : localText("Waspada", "Warning") } ?? "—" }
    var temperature: String { s?.smart?.temperature_c.map { String(format: "%.1f °C", $0) } ?? "—" }
    var lowPower: String { s?.low_power_mode.map { $0 ? localText("Aktif", "On") : localText("Nonaktif", "Off") } ?? "—" }
    var memory: String { MonitorFormat.memPair(used: s?.memory_used_bytes, total: s?.memory_total_bytes) }
    var disk: String { MonitorFormat.memPair(used: s?.root_statvfs_used_bytes, total: s?.root_statvfs_total_bytes) }
    var swap: String { MonitorFormat.swap(used: s?.swap_used_bytes, total: s?.swap_total_bytes)
        .replacingOccurrences(of: "Swap: ", with: "") }

    var alerts: [String] {
        var list: [String] = []
        if smart == localText("Waspada", "Warning") { list.append(localText("Peringatan SMART", "SMART warning")) }
        if let level = s?.memory_pressure_level, level >= 2 {
            list.append(level >= 4 ? localText("Memori kritis", "Critical memory pressure") : localText("Tekanan memori", "Memory pressure"))
        }
        if !["Nominal", "--", "—"].contains(thermal) { list.append(localText("Termal ", "Thermal ") + thermal) }
        return list
    }

    static let memoryLabels = [localText("Aplikasi", "App"), localText("Terkunci", "Wired"), localText("Terkompresi", "Compressed"), "Cache"]
    var memorySegments: [Int64?] {
        [s?.memory_app_bytes, s?.memory_wired_bytes, s?.memory_compressed_bytes, s?.memory_cache_bytes]
    }

    var fanSpeed: String {
        guard let rpm = s?.fan_rpm, let maximum = s?.fan_max_rpm, maximum > 0 else { return "—" }
        return MonitorFormat.percent(Double(rpm) * 100 / Double(maximum))
    }

    func context(_ metric: Metric) -> [Row] {
        switch metric {
        case .gpu: return Array(rows("4").dropFirst())
        case .memory:
            return zip(Self.memoryLabels, memorySegments).map { ($0.0, bytes($0.1)) }
                + [(localText("Bebas", "Free"), bytes(s?.memory_free_bytes))]
        case .download, .upload:
            return [(localText("↓ Unduh", "↓ Download"), MonitorFormat.rate(s?.network_down_bps)),
                    (localText("↑ Unggah", "↑ Upload"), MonitorFormat.rate(s?.network_up_bps)),
                    ("Ethernet", MonitorFormat.linkSpeed(s?.ethernet?.link_speed_bps)),
                    ("Wi-Fi", MonitorFormat.linkSpeed(s?.wifi?.link_speed_bps))]
        case .fan:
            return [(localText("Kipas", "Fan"), number(s?.fan_rpm, " RPM")), (localText("Maksimum", "Maximum"), number(s?.fan_max_rpm, " RPM")),
                    (localText("Kecepatan", "Speed"), fanSpeed), (localText("Termal", "Thermal"), thermal)]
        case .cpu: return []
        }
    }

    var summaries: [[Row]] {
        [
            [(localText("Tekanan", "Pressure"), pressure), (localText("Terpakai", "Used"), memory), ("Cache", bytes(s?.memory_cache_bytes)), ("Swap", swap)],
            [(localText("↓ Unduh", "↓ Download"), MonitorFormat.rate(s?.network_down_bps)), (localText("↑ Unggah", "↑ Upload"), MonitorFormat.rate(s?.network_up_bps)),
             (localText("Sesi ↓", "Session ↓"), bytes(s?.network_session_down_bytes)), (localText("Sesi ↑", "Session ↑"), bytes(s?.network_session_up_bytes)),
             ("Ethernet", MonitorFormat.linkSpeed(s?.ethernet?.link_speed_bps))],
            [(localText("Terpakai / total", "Used / total"), disk), ("SMART", smart), (localText("Suhu SSD", "SSD temp"), temperature),
             (localText("Sisa umur", "Life left"), number(s?.smart?.wear_remaining_percent, "%"))],
            [(localText("Termal", "Thermal"), thermal), (localText("Kipas", "Fan"), number(s?.fan_rpm, " RPM") + (fanSpeed == "—" ? "" : " · " + fanSpeed)),
             (localText("Sumber", "Source"), power), (localText("Hemat daya", "Low power"), lowPower)]
        ]
    }

    private var config: [Row] {
        let inv = s?.inventory
        return [(localText("Router IPv4", "IPv4 router"), inv?.ipv4_router ?? "—"),
                ("DNS", inv?.global_dns_servers?.joined(separator: " · ") ?? "—"),
                (localText("Objek berkas terbuka", "Open file objects"), number(inv?.open_file_objects))]
    }

    private var volumes: [Row] {
        guard let list = s?.inventory?.other_local_volumes else { return [(localText("Volume lokal", "Local volumes"), "—")] }
        if list.isEmpty { return [(localText("Volume lokal", "Local volumes"), localText("Tidak ada", "None"))] }
        return list.map { ($0.mount ?? "—", pair($0.available_bytes, $0.total_bytes)) }
    }

    func rows(_ panel: String) -> [Row] {
        switch panel {
        case "0":
            return [("", localText("Memori fisik · ", "Physical memory · ") + bytes(s?.memory_total_bytes)), (localText("Tekanan", "Pressure"), pressure),
                    (localText("Aplikasi", "App"), bytes(s?.memory_app_bytes)), (localText("Terkunci", "Wired"), bytes(s?.memory_wired_bytes)),
                    (localText("Terkompresi", "Compressed"), bytes(s?.memory_compressed_bytes)), ("Cache", bytes(s?.memory_cache_bytes)),
                    (localText("Bebas", "Free"), bytes(s?.memory_free_bytes)), ("Swap", swap), ("", localText("Memori virtual", "Virtual memory")),
                    (localText("Halaman keluar", "Pageouts"), number(s?.vm_pageouts)), (localText("Kompresi", "Compressions"), number(s?.vm_compressions)),
                    (localText("Dekompresi", "Decompressions"), number(s?.vm_decompressions))]
        case "1":
            let e = s?.ethernet
            let w = s?.wifi
            return [("", "Ethernet · " + (e?.interface ?? "—")), ("IPv4", e?.ipv4 ?? "—"),
                    (localText("Kecepatan tautan", "Link speed"), MonitorFormat.linkSpeed(e?.link_speed_bps)),
                    (localText("Unduh / unggah", "Download / upload"), rates(e?.down_bps, e?.up_bps)),
                    (localText("Sesi ↓ / ↑", "Session ↓ / ↑"), pair(e?.session_down_bytes, e?.session_up_bytes)),
                    ("", "Wi-Fi · " + (w?.interface ?? "—")), ("IPv4", w?.ipv4 ?? "—"),
                    (localText("Kecepatan tautan", "Link speed"), MonitorFormat.linkSpeed(w?.link_speed_bps)),
                    (localText("Unduh / unggah", "Download / upload"), rates(w?.down_bps, w?.up_bps)),
                    (localText("Sesi ↓ / ↑", "Session ↓ / ↑"), pair(w?.session_down_bytes, w?.session_up_bytes)),
                    (localText("RSSI / Derau", "RSSI / noise"), number(w?.rssi_dbm, " dBm") + " / " + number(w?.noise_dbm, " dBm")),
                    (localText("Kanal / PHY", "Channel / PHY"), number(w?.channel) + " · " + (w?.phy ?? "—")), ("", localText("Konfigurasi", "Configuration"))] + config
        case "2":
            let a = s?.smart
            let io: [Row] = [("", a?.model ?? "NVMe"), (localText("Terpakai / total", "Used / total"), disk),
                             (localText("Tersedia", "Available"), bytes(s?.root_statvfs_available_bytes)),
                             (localText("Baca / tulis", "Read / write"), rates(s?.disk_read_bps, s?.disk_write_bps)),
                             (localText("Sesi baca / tulis", "Session read / write"), pair(s?.disk_session_read_bytes, s?.disk_session_write_bytes)),
                             (localText("Total baca / tulis", "Total read / write"), MonitorFormat.tbX100(a?.read_tb_x100) + " / " + MonitorFormat.tbX100(a?.written_tb_x100))]
            let health: [Row] = [("", "SMART"), ("Status", smart), (localText("Peringatan kritis", "Critical warning"), number(a?.critical_warning)),
                                 (localText("Suhu SSD", "SSD temp"), temperature), (localText("Umur terpakai", "Life used"), number(a?.percentage_used, "%")),
                                 (localText("Sisa umur", "Life left"), number(a?.wear_remaining_percent, "%")),
                                 (localText("Cadangan", "Spare"), number(a?.available_spare_percent, "%")),
                                 (localText("Ambang cadangan", "Spare threshold"), number(a?.available_spare_threshold_percent, "%")),
                                 (localText("Galat media", "Media errors"), number(a?.media_errors)), (localText("Waktu menyala", "Power-on time"), number(a?.power_on_hours, localText(" jam", " h"))),
                                 (localText("Siklus daya", "Power cycles"), number(a?.power_cycles)), ("", localText("Volume lokal · bebas / total", "Local volumes · free / total"))]
            return io + health + volumes
        case "3":
            return [("", localText("Pendinginan", "Cooling")), (localText("Termal", "Thermal"), thermal), (localText("Kipas", "Fan"), number(s?.fan_rpm, " RPM")),
                    (localText("Maksimum", "Maximum"), number(s?.fan_max_rpm, " RPM")), (localText("Kecepatan", "Speed"), fanSpeed),
                    ("", localText("Daya", "Power")), (localText("Sumber", "Source"), power), (localText("Daya adaptor", "Adapter rating"), number(s?.adapter_rating_w, " W")),
                    (localText("Mode hemat daya", "Low power mode"), lowPower)]
        case "4":
            return [("", "IOAccelerator"), (localText("Perangkat", "Device"), MonitorFormat.percent(s?.gpu_percent)),
                    ("Renderer", MonitorFormat.percent(s?.gpu_renderer_percent)), ("Tiler", MonitorFormat.percent(s?.gpu_tiler_percent))]
        case "5":
            var rows: [Row] = [("", localText("Perangkat", "Device")), ("Model", s?.model ?? "—"), ("Chip", s?.chip ?? "—"),
                               (localText("CPU logis", "Logical CPUs"), number(s?.logical_cpus)), (localText("Memori", "Memory"), bytes(s?.memory_total_bytes)),
                               ("macOS", s?.macos_version ?? "—"), (localText("Waktu aktif", "Uptime"), MonitorFormat.uptime(s?.uptime_seconds)),
                               (localText("Proses", "Processes"), number(s?.processes)), (localText("Beban 1 / 5 / 15 mnt", "Load 1 / 5 / 15 min"), MonitorFormat.loadAvg(s?.load_average)),
                               ("", localText("Layar · CoreGraphics", "Displays · CoreGraphics"))]
            for d in s?.inventory?.displays ?? [] {
                let hz = d.refresh_hz.map { String(format: "%.1f Hz", $0) } ?? "—"
                rows.append((localText("ID layar ", "Display ID ") + number(d.id), number(d.width_px) + " × " + number(d.height_px) + " px · " + hz))
            }
            if s?.inventory?.displays?.isEmpty != false { rows.append((localText("Layar", "Displays"), "—")) }
            return rows + [("", localText("Volume lokal · bebas / total", "Local volumes · free / total"))] + volumes + [("", localText("Sistem", "System"))] + config
        default:
            return [("", localText("Navigasi", "Navigation")), (localText("CPU / GPU / Memori", "CPU / GPU / Memory"), "1 / 2 / 3"), (localText("Jaringan / Kipas", "Network / Fan"), "4 / 5"),
                    (localText("Inventaris", "Inventory"), "I"), (localText("Tutup detail", "Close details"), "Esc"), ("", localText("Kontrol", "Controls")), (localText("Jeda / lanjut", "Pause / resume"), localText("P atau Spasi", "P or Space")),
                    (localText("Segarkan", "Refresh"), "R"), (localText("Tema", "Theme"), "T"), ("Inspector", "⌥⌘I")]
        }
    }
}
