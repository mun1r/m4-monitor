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
        precondition(MonitorFormat.swap(used: 0, total: 0) == localText("Swap: Belum dialokasikan", "Swap: Not allocated"))
        precondition(MonitorFormat.swap(used: nil, total: nil) == "Swap: —")
        precondition(MonitorFormat.swap(used: 0, total: 1024) == "Swap: 0 B / 1.0 KiB")
        var history = DashboardHistory()
        let start = Date(timeIntervalSince1970: 0)
        history.append([100, nil, -1, 0, .nan, .infinity], at: start)
        precondition(history.stats(.memory).average == nil && history.stats(.fan).peak == nil)
        precondition(history.stats(.upload).count == 0 && history.stats(.download).average == 0)
        var zoom = DashboardHistory()
        zoom.append([3.2, 12, 9, 0.0005, nil, 0.04], at: start)
        precondition(zoom.chartLimit(.cpu, physicalLimit: 100) == 10)
        precondition(zoom.chartLimit(.gpu, physicalLimit: 100) == 25)
        precondition(zoom.chartLimit(.memory, physicalLimit: 16) == 16)
        precondition(zoom.chartLimit(.download, physicalLimit: 1) >= 0.04)
        precondition(zoom.chartLimit(.download, physicalLimit: 1) == zoom.chartLimit(.upload, physicalLimit: 1))
        precondition(Metric.download.format(0.000511) == "511 B/s")
        precondition(Metric.download.format(0) == "0 B/s")
        precondition(Metric.upload.format(nil) == "—")
        zoom.append([99, nil, nil, nil, nil, nil], at: start.addingTimeInterval(2))
        precondition(zoom.chartLimit(.cpu, physicalLimit: 100) == 100)
        precondition(zoom.stats(.gpu).count == 1)
        zoom.append([1, 1, 1, 1, 1, 1], at: start.addingTimeInterval(20))
        precondition(zoom.position(1) == 0.1 && zoom.nearest(0.25) == 1)
        precondition(!zoom.gap(before: 1) && zoom.gap(before: 2))
        precondition(MonitorFormat.rate(1250000) == Metric.download.format(1.25))
        precondition(MonitorFormat.rate(nil) == "—")
        let fixture = Data("""
        {"cpu_percent":0,"memory_used_bytes":1073741824,"network_down_bps":1250000,"gpu_renderer_percent":0,"gpu_tiler_percent":12,"fan_max_rpm":4800,"fan_rpm":1200,"power_source":"AC Power","low_power_mode":false,"memory_app_bytes":512}
        """.utf8)
        let reading = try JSONDecoder().decode(MonitorSnapshot.self, from: fixture)
        history.record(reading, at: start.addingTimeInterval(2))
        precondition(history.stats(.cpu).average == 50 && history.stats(.gpu).count == 0)
        precondition(history.samples.last?[.memory] == 1 && history.samples.last?[.download] == 1.25)
        precondition(history.stats(.fan).peak == 1200)
        for n in 1...59 {
            history.append([Double(n), nil, nil, nil, nil, nil], at: start.addingTimeInterval(Double(n + 1) * 2))
        }
        precondition(history.samples.count == 60 && history.span == 118)
        precondition(history.stats(.cpu).peak == 59 && history.stats(.cpu).average == 29.5)
        let data = DashboardData(s: reading)
        precondition(data.summaries.count == 4)
        precondition(data.context(.gpu).map { $0.1 } == ["—", "0.0%", "12.0%"])
        precondition(data.context(.memory).count == 5)
        precondition(data.context(.download)[0].1 == data.summaries[1][0].1)
        precondition(data.context(.fan)[2].1 == "25.0%")
        precondition(data.power == localText("Daya AC", "AC power") && data.lowPower == localText("Nonaktif", "Off"))
        precondition(data.memorySegments[0] == 512 && data.memorySegments.count == DashboardData.memoryLabels.count)
        precondition(data.rows("3").contains { $0.0 == localText("Mode hemat daya", "Low power mode") && $0.1 == data.lowPower })
        precondition(!data.rows("3").contains { $0.0 == "Keep Awake" })
        precondition(!data.rows("help").contains { $0.1 == "A" })
        for index in DashboardData.names.indices {
            precondition(!data.rows(String(index)).isEmpty)
        }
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
            precondition(error.localizedDescription == localText("Waktu pengambilan data habis", "Sampler timeout"))
        }
    }
}
