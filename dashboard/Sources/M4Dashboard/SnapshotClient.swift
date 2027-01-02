import Darwin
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
    var network_session_down_bytes: Int64?
    var network_session_up_bytes: Int64?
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
    static func swap(used: Int64?, total: Int64?) -> String {
        guard let total, total >= 0 else { return "Swap: —" }
        if total == 0 { return localText("Swap: Belum dialokasikan", "Swap: Not allocated") }
        return "Swap: \(bytes(used)) / \(bytes(total))"
    }

    static func bytes(_ v: Int64?) -> String {
        guard let v, v >= 0 else { return "—" }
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
        guard let bps, bps >= 0 else { return "—" }
        return Metric.download.format(Double(bps) / 1_000_000)
    }

    static func linkSpeed(_ bps: Int64?) -> String {
        guard let bps, bps > 0 else { return "—" }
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
        guard let v, v.isFinite, v >= 0 else { return "—" }
        return String(format: "%.1f%%", min(100, v))
    }

    static func count(_ v: Int64?) -> String {
        guard let v, v >= 0 else { return "—" }
        let d = Double(v)
        if d >= 1e6 { return String(format: "%.1fM", d / 1e6) }
        if d >= 1e3 { return String(format: "%.1fK", d / 1e3) }
        return "\(v)"
    }

    static func uptime(_ sec: Int64?) -> String {
        guard let sec, sec >= 0 else { return "—" }
        let d = sec / 86400
        let h = (sec % 86400) / 3600
        let m = (sec % 3600) / 60
        if useIndonesian {
            if d > 0 { return "\(d) hr \(h) j \(m) mnt" }
            if h > 0 { return "\(h) j \(m) mnt" }
            return "\(m) mnt"
        }
        if d > 0 { return "\(d)d \(h)h \(m)m" }
        if h > 0 { return "\(h)h \(m)m" }
        return "\(m)m"
    }

    static func loadAvg(_ vals: [Double?]?) -> String {
        guard let vals, vals.count >= 3,
              let a = vals[0], let b = vals[1], let c = vals[2] else { return "—" }
        return String(format: "%.2f %.2f %.2f", a, b, c)
    }

    static func tbX100(_ v: Int64?) -> String {
        guard let v, v >= 0 else { return "—" }
        return String(format: "%.2f TB", Double(v) / 100.0)
    }

    static func memPair(used: Int64?, total: Int64?) -> String {
        guard let used, used >= 0, let total, total > 0 else { return "—" }
        let gib: Int64 = 1024 * 1024 * 1024
        if total >= gib && total % gib == 0 {
            return String(format: "%.1f / %lld GiB", Double(used) / Double(gib), total / gib)
        }
        return "\(bytes(used)) / \(bytes(total))"
    }
}

/// Own one CLI session. A paused dashboard leaves its counters and caches intact.
@MainActor
final class SnapshotPoller {
    private var process: Process?
    private var requestID: UUID?
    private var input: FileHandle?
    private var output: FileHandle?
    private var pending: (@MainActor (Result<MonitorSnapshot, Error>) -> Void)?
    private var timeout: Task<Void, Never>?
    private let reader = DispatchQueue(label: "io.github.mun1r.m4-dashboard.reader", qos: .utility)
    // Preserve completed bytes across a child restart, without estimating
    // traffic during an outage. Each child reports cumulative values.
    private struct SessionBytes {
        var base: Int64 = 0
        var last: Int64 = 0

        mutating func record(_ bytes: Int64?) -> Int64? {
            guard let bytes, bytes >= 0 else { return nil }
            last = base + min(bytes, Int64.max - base)
            return last
        }
    }
    private var down = SessionBytes()
    private var up = SessionBytes()
    private let binary: String?
    private let deadline: Duration

    init(binary: String? = nil, deadline: Duration = .seconds(8)) {
        self.binary = binary
        self.deadline = deadline
    }

    static func resolveBinaryPath() -> String? {
        let fm = FileManager.default
        if Bundle.main.bundleIdentifier == "io.github.mun1r.nadi" {
            let helper = Bundle.main.bundleURL.appendingPathComponent("Contents/Helpers/m4-monitor").path
            return fm.isExecutableFile(atPath: helper) ? helper : nil
        }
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

    private func failure(_ message: String) -> NSError {
        NSError(domain: "M4Dashboard", code: 1, userInfo: [NSLocalizedDescriptionKey: message])
    }

    private func launch() throws {
        guard let bin = binary ?? Self.resolveBinaryPath() else {
            throw failure(localText("Pasang m4-monitor atau atur M4_MONITOR_BIN", "Install m4-monitor or set M4_MONITOR_BIN"))
        }
        let child = Process()
        let requests = Pipe(), responses = Pipe()
        child.executableURL = URL(fileURLWithPath: bin)
        child.arguments = ["--json-stream", "--on-demand"]
        child.standardInput = requests
        child.standardOutput = responses
        child.standardError = FileHandle.standardError
        // Keep a closed child pipe from terminating the UI.
        guard fcntl(requests.fileHandleForWriting.fileDescriptor, F_SETNOSIGPIPE, 1) != -1 else {
            throw failure(localText("Gagal menyiapkan saluran data", "Cannot configure sampler pipe"))
        }
        try child.run()
        down.base = down.last
        up.base = up.last
        process = child
        input = requests.fileHandleForWriting
        output = responses.fileHandleForReading
    }

    // Only one response can be outstanding, so there is no read-ahead into
    // the next frame. Decode away from the render thread.
    nonisolated private static func readFrame(_ output: FileHandle) throws -> MonitorSnapshot {
        var data = Data()
        while data.last != 10 {
            var chunk = [UInt8](repeating: 0, count: 16384)
            let count = chunk.withUnsafeMutableBytes { bytes in
                Darwin.read(output.fileDescriptor, bytes.baseAddress, bytes.count)
            }
            if count < 0 && errno == EINTR { continue }
            guard count > 0 else {
                throw NSError(domain: "M4Dashboard", code: 2, userInfo: [
                    NSLocalizedDescriptionKey: localText("Pengambilan data berhenti. Perbarui m4-monitor dan coba lagi.", "Sampler exited. Update m4-monitor and retry.")
                ])
            }
            data.append(contentsOf: chunk.prefix(count))
            guard data.count <= 4 * 1024 * 1024 else {
                throw CocoaError(.fileReadTooLarge)
            }
        }
        return try JSONDecoder().decode(MonitorSnapshot.self, from: data)
    }

    func fetch(completion: @escaping @MainActor (Result<MonitorSnapshot, Error>) -> Void) {
        guard pending == nil else { return }
        pending = completion
        do {
            if process == nil { try launch() }
            guard process != nil, let output, let input else { throw failure(localText("Pengambil data tidak tersedia", "Sampler unavailable")) }
            try input.write(contentsOf: Data([10]))
            let id = UUID()
            requestID = id
            reader.async { [weak self] in
                let result = Result { try SnapshotPoller.readFrame(output) }
                Task { @MainActor [weak self] in
                    guard let self, self.requestID == id else { return }
                    self.finish(result)
                }
            }
            timeout = Task { [weak self, deadline] in
                do { try await Task.sleep(for: deadline) } catch { return }
                guard let self, !Task.isCancelled else { return }
                self.finish(.failure(self.failure(localText("Waktu pengambilan data habis", "Sampler timeout"))))
            }
        } catch { finish(.failure(error)) }
    }

    private func finish(_ result: Result<MonitorSnapshot, Error>) {
        timeout?.cancel()
        timeout = nil
        let callback = pending
        pending = nil
        requestID = nil
        switch result {
        case .success(var snapshot):
            snapshot.network_session_down_bytes = down.record(snapshot.network_session_down_bytes)
            snapshot.network_session_up_bytes = up.record(snapshot.network_session_up_bytes)
            callback?(.success(snapshot))
        case .failure:
            stop()
            callback?(result)
        }
    }

    func stop() {
        timeout?.cancel()
        timeout = nil
        pending = nil
        requestID = nil
        try? input?.close()
        if let child = process, child.isRunning {
            child.terminate()
            Task {
                try? await Task.sleep(for: .seconds(1))
                if child.isRunning { kill(child.processIdentifier, SIGKILL) }
            }
        }
        process = nil
        input = nil
        output = nil
    }

}

enum Metric: Int, CaseIterable {
    case cpu, gpu, memory, download, fan, upload

    // Network samples stay in decimal MB/s throughout history and statistics.
    func display(_ value: Double?) -> (number: String, unit: String) {
        guard let value else { return ("—", "") }
        switch self {
        case .download, .upload:
            if value < 0.001 { return (String(format: "%.0f", value * 1_000_000), " B/s") }
            if value < 1 { return (String(format: "%.1f", value * 1000), " kB/s") }
            return (String(format: "%.1f", value), " MB/s")
        case .fan: return (String(format: "%.0f", value), " RPM")
        case .memory: return (String(format: "%.1f", value), " GiB")
        case .cpu, .gpu: return (String(format: "%.1f", value), "%")
        }
    }

    func format(_ value: Double?) -> String {
        let parts = display(value)
        return parts.number + parts.unit
    }
}

struct DashboardHistory {
    struct Reading {
        let time: Date
        let values: [Double?]
        subscript(_ metric: Metric) -> Double? { values[metric.rawValue] }
    }

    private(set) var samples: [Reading] = []

    mutating func record(_ s: MonitorSnapshot, at time: Date) {
        let values: [Double?] = [
            s.cpu_percent, s.gpu_percent,
            s.memory_used_bytes.map { Double($0) / 1_073_741_824 },
            s.network_down_bps.map { Double($0) / 1_000_000 },
            s.fan_rpm.map { Double($0) },
            s.network_up_bps.map { Double($0) / 1_000_000 }
        ]
        append(values, at: time)
    }

    mutating func append(_ values: [Double?], at time: Date) {
        precondition(values.count == Metric.allCases.count)
        let clean = values.map { value -> Double? in
            guard let value, value.isFinite, value >= 0 else { return nil }
            return value
        }
        samples.append(Reading(time: time, values: clean))
        if samples.count > 60 { samples.removeFirst() }
    }

    func stats(_ metric: Metric) -> (count: Int, average: Double?, peak: Double?) {
        let valid = samples.compactMap { $0[metric] }
        return (valid.count, valid.isEmpty ? nil : valid.reduce(0, +) / Double(valid.count), valid.max())
    }

    func chartLimit(_ metric: Metric, physicalLimit: Double) -> Double {
        let peak = stats(metric).peak ?? 0
        switch metric {
        case .cpu, .gpu:
            return [10.0, 25, 50, 75, 100].first { $0 >= peak } ?? peak
        case .download, .upload:
            let rate = max(stats(.download).peak ?? 0, stats(.upload).peak ?? 0)
            let step: Double = pow(10.0, floor(log10(max(rate, 0.001))))
            return [step, 2 * step, 5 * step, 10 * step].first { $0 >= rate } ?? rate
        case .memory, .fan:
            return max(1, physicalLimit, peak)
        }
    }

    func position(_ index: Int) -> Double {
        guard let first = samples.first, let last = samples.last else { return 0 }
        let duration = last.time.timeIntervalSince(first.time)
        guard duration > 0 else { return 1 }
        return min(1, max(0, samples[index].time.timeIntervalSince(first.time) / duration))
    }

    func nearest(_ fraction: Double) -> Int? {
        samples.indices.min { abs(position($0) - fraction) < abs(position($1) - fraction) }
    }

    func gap(before index: Int) -> Bool {
        guard index > 0 else { return false }
        let delta = samples[index].time.timeIntervalSince(samples[index - 1].time)
        return delta > 4 || delta < 0
    }

    var span: Int {
        guard let a = samples.first, let b = samples.last else { return 0 }
        return max(0, Int(b.time.timeIntervalSince(a.time).rounded()))
    }
}


// Respect the first supported language in the macOS preference list.
private let useIndonesian = Bundle.preferredLocalizations(
    from: ["en", "id"], forPreferences: Locale.preferredLanguages
).first == "id"

func localText(_ indonesian: String, _ english: String) -> String {
    useIndonesian ? indonesian : english
}
