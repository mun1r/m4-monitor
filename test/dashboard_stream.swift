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
        let sampleJSON = Data("""
        {"cpu_percent":0,"memory_used_bytes":1073741824,"memory_total_bytes":17179869184,
         "network_down_bps":1250000}
        """.utf8)
        let snapshot = try JSONDecoder().decode(MonitorSnapshot.self, from: sampleJSON)
        let island = IslandReading(snapshot, time: Date(timeIntervalSince1970: 60), paused: false, failed: false)
        precondition(island.values == [0, nil, 1, 1.25])
        precondition(island.time == 60 && island.capacity == 16)
        let empty = IslandReading(nil, time: nil, paused: true, failed: true)
        precondition(empty.values.allSatisfy { $0 == nil })
        _ = try JSONEncoder().encode(empty)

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
