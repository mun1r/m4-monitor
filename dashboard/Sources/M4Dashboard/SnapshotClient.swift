import Foundation

struct MonitorSnapshot: Codable, Sendable {
    let logical_cpus: Int?
    let model: String?
    let chip: String?
    let macos_version: String?
    let inventory: Inventory?
    let power_source: String?
    let adapter_rating_w: Int64?
    let vm_pageouts: Int64?
    let vm_compressions: Int64?
    let vm_decompressions: Int64?
    let uptime_seconds: Int64?
    let load_average: [Double?]?
    let processes: Int64?

    let cpu_percent: Double?
    let cpu_p_percent: Double?
    let cpu_e_percent: Double?
    let cpu_cores: [CoreSample]?

    let memory_total_bytes: Int64?
    let memory_used_bytes: Int64?
    let memory_app_bytes: Int64?
    let memory_wired_bytes: Int64?
    let memory_compressed_bytes: Int64?
    let memory_cache_bytes: Int64?
    let memory_free_bytes: Int64?
    let memory_pressure: String?
    let memory_pressure_level: Int?
    let swap_used_bytes: Int64?
    let swap_total_bytes: Int64?

    let network_down_bps: Int64?
    let network_up_bps: Int64?
    let network_session_down_bytes: Int64?
    let network_session_up_bytes: Int64?
    let ethernet: NetInterface?
    let wifi: WifiInterface?

    let disk_read_bps: Int64?
    let disk_write_bps: Int64?
    let disk_session_read_bytes: Int64?
    let disk_session_write_bytes: Int64?
    let root_statvfs_total_bytes: Int64?
    let root_statvfs_used_bytes: Int64?
    let root_statvfs_available_bytes: Int64?

    let gpu_percent: Double?
    let gpu_renderer_percent: Double?
    let gpu_tiler_percent: Double?

    let fan_rpm: Int64?
    let fan_max_rpm: Int64?
    let thermal_state: String?
    let low_power_mode: Bool?
    let smart: SmartInfo?

    struct CoreSample: Codable, Sendable {
        let id: Int?
        let kind: String?
        let percent: Double?
    }

    struct NetInterface: Codable, Sendable {
        let interface: String?
        let ipv4: String?
        let down_bps: Int64?
        let up_bps: Int64?
        let session_down_bytes: Int64?
        let session_up_bytes: Int64?
        let link_speed_bps: Int64?
    }

    struct WifiInterface: Codable, Sendable {
        let interface: String?
        let ipv4: String?
        let down_bps: Int64?
        let up_bps: Int64?
        let session_down_bytes: Int64?
        let session_up_bytes: Int64?
        let link_speed_bps: Int64?
        let rssi_dbm: Int?
        let noise_dbm: Int?
        let channel: Int?
        let phy: String?
    }

    struct SmartInfo: Codable, Sendable {
        let model: String?
        let status_ok: Bool?
        let critical_warning: Int64?
        let percentage_used: Int64?
        let wear_remaining_percent: Int64?
        let available_spare_percent: Int64?
        let available_spare_threshold_percent: Int64?
        let media_errors: Int64?
        let written_tb_x100: Int64?
        let read_tb_x100: Int64?
        let temperature_c: Double?
        let power_cycles: Int64?
        let power_on_hours: Int64?
    }

    struct Inventory: Codable, Sendable {
        let displays: [DisplayInfo]?
        let open_file_objects: Int64?
        let other_local_volumes: [VolumeInfo]?
        let global_dns_servers: [String]?
        let ipv4_router: String?
    }

    struct DisplayInfo: Codable, Sendable {
        let id: UInt32?
        let width_px: Int?
        let height_px: Int?
        let refresh_hz: Double?
    }

    struct VolumeInfo: Codable, Sendable {
        let mount: String?
        let total_bytes: Int64?
        let available_bytes: Int64?
    }
}

enum MonitorFormat {
    static func bytes(_ v: Int64?) -> String {
        guard let v, v >= 0 else { return "--" }
        let d = Double(v)
        let kib = 1024.0
        let mib = kib * 1024.0
        let gib = mib * 1024.0
        let tib = gib * 1024.0
        if d >= tib { return String(format: "%.1f TiB", d / tib) }
        if d >= gib { return String(format: "%.1f GiB", d / gib) }
        if d >= mib { return String(format: "%.1f MiB", d / mib) }
        if d >= kib { return String(format: "%.1f KiB", d / kib) }
        return "\(v) B"
    }

    static func rate(_ bps: Int64?) -> String {
        guard let bps, bps >= 0 else { return "--" }
        return bytes(bps) + "/s"
    }

    static func linkSpeed(_ bps: Int64?) -> String {
        guard let bps, bps > 0 else { return "--" }
        let d = Double(bps)
        if d >= 1e9 {
            let g = d / 1e9
            return abs(g - g.rounded()) < 0.05 ? String(format: "%.0f Gbps", g) : String(format: "%.1f Gbps", g)
        }
        if d >= 1e6 {
            return String(format: "%.0f Mbps", d / 1e6)
        }
        return String(format: "%.0f kbps", d / 1e3)
    }

    static func percent(_ v: Double?) -> String {
        guard let v, v.isFinite, v >= 0 else { return "--" }
        return String(format: "%.1f%%", min(100, v))
    }

    static func count(_ v: Int64?) -> String {
        guard let v, v >= 0 else { return "--" }
        let d = Double(v)
        if d >= 1e6 { return String(format: "%.1fM", d / 1e6) }
        if d >= 1e3 { return String(format: "%.1fK", d / 1e3) }
        return "\(v)"
    }

    static func uptime(_ sec: Int64?) -> String {
        guard let sec, sec >= 0 else { return "--" }
        let d = sec / 86400
        let h = (sec % 86400) / 3600
        let m = (sec % 3600) / 60
        if d > 0 { return "\(d)d \(h)h \(m)m" }
        if h > 0 { return "\(h)h \(m)m" }
        return "\(m)m"
    }

    static func loadAvg(_ vals: [Double?]?) -> String {
        guard let vals, vals.count >= 3,
              let a = vals[0], let b = vals[1], let c = vals[2] else { return "--" }
        return String(format: "%.2f %.2f %.2f", a, b, c)
    }

    static func tbX100(_ v: Int64?) -> String {
        guard let v, v >= 0 else { return "--" }
        return String(format: "%.2f TB", Double(v) / 100.0)
    }

    static func memPair(used: Int64?, total: Int64?) -> String {
        guard let used, used >= 0, let total, total > 0 else { return "--" }
        let gib: Int64 = 1024 * 1024 * 1024
        if total >= gib && total % gib == 0 {
            return String(format: "%.1f / %lld GiB", Double(used) / Double(gib), total / gib)
        }
        return "\(bytes(used)) / \(bytes(total))"
    }
}

/// Polls `m4-monitor --json` off the main thread and keeps 60-sample rolling history rings.
final class SnapshotPoller: @unchecked Sendable {
    private let queue = DispatchQueue(label: "io.github.mun1r.m4-dashboard.poller", qos: .utility)
    private var inFlight = false
    private let maxSamples = 60

    static func resolveBinaryPath() -> String? {
        let fm = FileManager.default
        let home = fm.homeDirectoryForCurrentUser.path
        let cwd = fm.currentDirectoryPath
        let candidates = [
            ProcessInfo.processInfo.environment["M4_MONITOR_BIN"],
            "\(home)/.local/bin/m4-monitor",
            "\(cwd)/../build/m4-monitor",
            "\(cwd)/build/m4-monitor",
            "/opt/homebrew/bin/m4-monitor",
            "/usr/local/bin/m4-monitor"
        ].compactMap { $0 }

        for path in candidates where fm.isExecutableFile(atPath: path) {
            return path
        }
        return nil
    }

    func fetch(completion: @escaping @Sendable (Result<MonitorSnapshot, Error>) -> Void) {
        queue.async { [weak self] in
            guard let self, !self.inFlight else { return }
            self.inFlight = true
            defer { self.inFlight = false }

            guard let bin = Self.resolveBinaryPath() else {
                completion(.failure(NSError(
                    domain: "M4Dashboard",
                    code: 1,
                    userInfo: [NSLocalizedDescriptionKey: "m4-monitor binary not found. Run ./install.sh first."]
                )))
                return
            }

            let proc = Process()
            let pipe = Pipe()
            let errPipe = Pipe()
            proc.executableURL = URL(fileURLWithPath: bin)
            proc.arguments = ["--json"]
            proc.standardOutput = pipe
            proc.standardError = errPipe

            do {
                try proc.run()
                let data = pipe.fileHandleForReading.readDataToEndOfFile()
                let errData = errPipe.fileHandleForReading.readDataToEndOfFile()
                proc.waitUntilExit()
                guard proc.terminationStatus == 0 else {
                    let msg = String(data: errData, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines)
                    completion(.failure(NSError(
                        domain: "M4Dashboard",
                        code: Int(proc.terminationStatus),
                        userInfo: [NSLocalizedDescriptionKey: (msg?.isEmpty == false ? msg! : "m4-monitor exited with code \(proc.terminationStatus)")]
                    )))
                    return
                }
                let decoded = try JSONDecoder().decode(MonitorSnapshot.self, from: data)
                completion(.success(decoded))
            } catch {
                completion(.failure(error))
            }
        }
    }

    func append(_ value: Float, to ring: inout [Float]) {
        ring.append(value)
        if ring.count > maxSamples {
            ring.removeFirst(ring.count - maxSamples)
        }
    }
}
