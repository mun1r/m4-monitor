import Foundation

@main
struct DashboardStreamTest {
    @MainActor
    static func sample(_ poller: SnapshotPoller, checkOverlap: Bool = true) async throws -> MonitorSnapshot {
        try await withCheckedThrowingContinuation { continuation in
            poller.fetch { continuation.resume(with: $0) }
            // Launch errors can finish synchronously, before a second call.
            if checkOverlap {
                poller.fetch { _ in fatalError("Overlapping request was queued") }
            }
        }
    }

    @MainActor
    static func main() async throws {
        precondition(MonitorFormat.swap(used: 0, total: 0) == "Swap: Not allocated")
        precondition(MonitorFormat.swap(used: nil, total: nil) == "Swap: --")
        precondition(MonitorFormat.swap(used: 0, total: 1024) == "Swap: 0 B / 1.0 KiB")
        var history = MetricHistory()
        let start = Date(timeIntervalSince1970: 0)
        for invalid in [nil, -1, Double.nan, Double.infinity] {
            history.record(invalid, at: start)
        }
        precondition(history.average == nil && history.peak == nil)
        history.record(100, at: start)
        history.record(0, at: start.addingTimeInterval(2))
        precondition(history.average == 50 && history.peak == 100)
        for i in 1...59 {
            history.record(Double(i), at: start.addingTimeInterval(Double(i + 1) * 2))
        }
        precondition(history.samples.count == 60 && history.samples.first?.time == start.addingTimeInterval(2))
        precondition(history.average == 29.5 && history.peak == 59)
        precondition(HistoryMetric.cpu.format(12.5) == "12.5%")
        precondition(HistoryMetric.memory.format(1073741824) == "1.0 GiB")
        precondition(HistoryMetric.network.format(1024) == "1.0 KiB/s")
        precondition(HistoryMetric.gpu.format(nil) == "--")

        let poller = SnapshotPoller()
        defer { poller.stop() }
        let first = try await sample(poller)
        try await Task.sleep(for: .seconds(1))
        let second = try await sample(poller)
        precondition(first.logical_cpus != nil && second.inventory != nil)
        if let a = first.network_session_down_bytes, let b = second.network_session_down_bytes {
            precondition(b >= a)
        }

        let missing = SnapshotPoller(binary: "/no/such/m4-monitor")
        do {
            _ = try await sample(missing, checkOverlap: false)
            fatalError("Missing executable accepted")
        } catch { print("Missing binary handled") }

        let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: false)
        defer { try? FileManager.default.removeItem(at: dir) }
        let stub = dir.appendingPathComponent("sampler")
        let script = #"""
        #!/bin/sh
        n=0
        while read -r unused
        do
            n=$((n+1))
            printf '{"network_session_down_bytes":%s}\n' "$n"
        done
        """#
        try script.write(to: stub, atomically: true, encoding: .utf8)
        try FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: stub.path)
        let controlled = SnapshotPoller(binary: stub.path)
        let a = try await sample(controlled)
        try await Task.sleep(for: .milliseconds(100))
        let b = try await sample(controlled)
        precondition(a.network_session_down_bytes == 1 && b.network_session_down_bytes == 2)
        controlled.stop()
        let c = try await sample(controlled)
        precondition(c.network_session_down_bytes == 3)
        controlled.stop()

        try "#!/bin/sh\nexec /bin/sleep 20\n".write(to: stub, atomically: true, encoding: .utf8)
        try FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: stub.path)
        let hung = SnapshotPoller(binary: stub.path, deadline: .milliseconds(250))
        do {
            _ = try await sample(hung)
            fatalError("Hung sampler accepted")
        } catch {
            precondition(error.localizedDescription == "Sampler timeout")
        }
    }
}
