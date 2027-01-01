import QuartzCore
import AppKit
import CoreGraphics
import Foundation
import IOKit.pwr_mgt
import ZeroKitCore
import ZeroKitMac
import ZeroKitUI
import simd

@MainActor
final class DashboardController: ZeroKitPageController {
    weak var canvasView: ZeroKitCanvasView?
    private let poller = SnapshotPoller()
    private let inspector = InspectorOverlay()
    private var pollTimer: Timer?
    private var activeTheme: Theme = .apple
    private var snapshot: MonitorSnapshot?
    private var errorMessage: String?
    private var powerError: String?
    private var lastSample: Date?
    private var pauseGeneration: UInt = 0
    private var paused = false {
        didSet { if paused { pauseGeneration &+= 1 } }
    }

    private static let nullAssertionID = IOPMAssertionID(kIOPMNullAssertionID)
    private var assertionID: IOPMAssertionID = DashboardController.nullAssertionID
    private var keepAwakeActive: Bool = false

    private var history = DashboardHistory()
    private var metric: Metric = .cpu
    private var panel: String?
    private var scrollY = ScrollAxisState()
    private var phase = 0.0
    private var bloomTimer: Timer?
    private var lastBloom = 0.0

    init() {
        inspector.onThemeCycle = { [weak self] next in
            self?.activeTheme = next
            self?.canvasView?.requestRender(immediateWake: true)
        }
    }

    func startPolling() {
        guard pollTimer == nil else { return }
        pollNow()
        let timer = Timer(timeInterval: 2.0, repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self, !self.paused else { return }
                self.pollNow()
            }
        }
        RunLoop.main.add(timer, forMode: .common)
        self.pollTimer = timer
        bloomTimer = Timer.scheduledTimer(withTimeInterval: 0.05, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.animateBloom() }
        }
    }

    func stop() {
        pollTimer?.invalidate()
        bloomTimer?.invalidate()
        bloomTimer = nil
        pollTimer = nil
        poller.stop()
        releaseKeepAwake()
    }

    private func pollNow() {
        guard !paused else { return }
        let generation = pauseGeneration
        poller.fetch { [weak self] result in
            guard let self, !self.paused else { return }
            if generation != self.pauseGeneration {
                self.pollNow()
                return
            }
            switch result {
            case .success(let snap):
                let now = Date()
                self.snapshot = snap
                self.lastSample = now
                self.errorMessage = nil
                self.history.record(snap, at: now)
            case .failure(let err):
                self.errorMessage = err.localizedDescription
            }
            self.canvasView?.requestRender(immediateWake: true)
        }
    }

    private func toggleKeepAwake() {
        powerError = nil
        if keepAwakeActive {
            releaseKeepAwake()
        } else {
            var newID: IOPMAssertionID = Self.nullAssertionID
            let ret = IOPMAssertionCreateWithName(
                kIOPMAssertionTypePreventUserIdleSystemSleep as CFString,
                IOPMAssertionLevel(kIOPMAssertionLevelOn),
                "Nadi keeping Mac awake" as CFString,
                &newID
            )
            if ret == kIOReturnSuccess && newID != Self.nullAssertionID {
                assertionID = newID
                keepAwakeActive = true
            } else {
                powerError = String(format: "Keep Awake assertion failed (0x%x)", ret)
            }
        }
        canvasView?.requestRender(immediateWake: true)
    }

    private func releaseKeepAwake() {
        if assertionID != Self.nullAssertionID {
            let ret = IOPMAssertionRelease(assertionID)
            if ret != kIOReturnSuccess && ret != kIOReturnNotFound {
                powerError = "Release failed. Click Awake to retry."
                return
            }
            assertionID = Self.nullAssertionID
        }
        keepAwakeActive = false
    }

    // MARK: - ZeroKitPageController

    private func animateBloom() {
        guard !paused, panel == nil, errorMessage == nil,
              !NSWorkspace.shared.accessibilityDisplayShouldReduceMotion,
              let canvasView, canvasView.window?.occlusionState.contains(.visible) == true,
              let value = history.samples.last?[metric] else { return }
        let now = CACurrentMediaTime()
        let strength = min(1, value / maximum(metric))
        phase += min(0.08, now - lastBloom) * (0.52 + strength * 1.2)
        lastBloom = now
        canvasView.requestRender()
    }

    private func maximum(_ item: Metric) -> Double {
        switch item {
        case .cpu, .gpu: return 100
        case .memory: return max(1, Double(snapshot?.memory_total_bytes ?? 0) / 1_073_741_824)
        case .download, .upload: return max(1, history.stats(.download).peak ?? 0, history.stats(.upload).peak ?? 0)
        case .fan: return max(1, Double(snapshot?.fan_max_rpm ?? 0), history.stats(.fan).peak ?? 0)
        }
    }

    func step(dt: Float, viewportPt: CGSize, now: CFTimeInterval) -> Bool {
        guard panel != nil else { return false }
        return scrollY.step(dt: dt, reduceMotion: NSWorkspace.shared.accessibilityDisplayShouldReduceMotion)
    }

    func handleVerticalScroll(deltaY: Float, phase: NSEvent.Phase, momentumPhase: NSEvent.Phase,
                              isPrecise: Bool, viewportPt: CGSize) {
        guard panel != nil else { return }
        scrollY.applyScrollInput(delta: deltaY, phase: isPrecise ? phase : [],
                                 momentumPhase: isPrecise ? momentumPhase : [])
        canvasView?.requestRender(immediateWake: true)
    }

    private func perform(_ id: String) {
        guard panel == nil || id == "close" || id.hasPrefix("dismiss.") else { return }
        switch id {
        case "close", "dismiss.0", "dismiss.1", "dismiss.2", "dismiss.3": panel = nil
        case "flower": metric = Metric(rawValue: (metric.rawValue + 1) % 5) ?? .cpu
        case "btn.pause":
            paused.toggle()
            if !paused { pollNow() }
        case "btn.awake": toggleKeepAwake()
        case "btn.refresh": pollNow()
        case "theme": canvasView?.isLightMode.toggle()
        default:
            if id.hasPrefix("panel."), let index = Int(id.dropFirst(6)), DashboardData.names.indices.contains(index) {
                panel = String(index)
                scrollY = ScrollAxisState()
            } else if let key = Int(id), (1...5).contains(key), let item = Metric(rawValue: key - 1) {
                metric = item
            } else { return }
        }
        canvasView?.requestRender(immediateWake: true)
    }

    func handleAction(id: String, pointPt: CGPoint, modifiers: KeyModifiers, clickCount: Int) {
        if !inspector.handleAction(id: id, currentTheme: activeTheme) { perform(id) }
    }

    func handleKeyDown(_ event: KeyEvent) -> Bool {
        if inspector.handleKeyDown(event) { return true }
        let key = event.charactersIgnoringModifiers.lowercased()
        if panel != nil {
            if key == "\u{1b}" { perform("close") }
            return key == "\u{1b}"
        }
        let keys = ["a": "btn.awake", "r": "btn.refresh", "p": "btn.pause", " ": "btn.pause",
                    "t": "theme", "i": "panel.5", "?": "panel.6"]
        if let action = keys[key] { perform(action); return true }
        guard let n = Int(key), (1...5).contains(n) else { return false }
        perform(key)
        return true
    }

    func buildScene(ctx: RenderContext, viewportPt: CGSize, scale: Float, isLightMode: Bool,
                    hoveredID: String?, focusedID: String?, pointerPt: CGPoint?) {
        ctx.theme = activeTheme
        ctx.drawsDefaultFocusRing = true
        let view = LivingView(ctx: ctx, light: isLightMode, hover: hoveredID, focus: focusedID,
                              enabled: panel == nil)
        let data = DashboardData(s: snapshot, awake: keepAwakeActive)
        let bounds = CGRect(origin: .zero, size: viewportPt)
        ctx.addRect(bounds, fill: view.bg, layer: .baseChrome)
        let w = bounds.width
        let h = bounds.height
        let cores = snapshot?.cpu_cores ?? []
        let cols = max(1, Int((w - 200) / 49))
        let rows = max(1, (cores.count + cols - 1) / cols)
        let coreH = min(h * 0.32, 26 + CGFloat(rows) * 53)
        let footerY = h - 48
        let groupY = footerY - min(196, h * 0.28)
        let coreY = groupY - coreH
        let heroH = coreY - 66
        view.header(w, data, paused)
        let accent = view.tones[metric.rawValue]
        let size = min(248, w * 0.245, heroH - 6)
        let flower = CGRect(x: w * 0.13 - size / 2, y: 66 + (heroH - size) / 2, width: size, height: size)
        view.bloom(flower, metric, phase, min(1, (history.samples.last?[metric] ?? 0) / maximum(metric)))
        view.hit("flower", flower, "Metrik berikutnya")
        let chart = CGRect(x: w * 0.264, y: 66, width: w * 0.39, height: heroH)
        view.chart(chart, history, metric, maximum(metric), panel == nil ? pointerPt : nil,
                   paused || errorMessage != nil)
        view.metrics(CGRect(x: w * 0.68, y: 66, width: w * 0.32 - 18, height: heroH), history, metric)
        view.cores(CGRect(x: 0, y: coreY, width: w, height: coreH), data, rows)
        view.groups(CGRect(x: 0, y: groupY, width: w, height: footerY - groupY), data)
        var status = paused ? "Dijeda" : (lastSample == nil ? "Memuat…" : "Aktif · 2 dtk")
        if let error = powerError ?? errorMessage {
            let age = lastSample.map { "\(max(0, Int(-$0.timeIntervalSinceNow))) dtk lalu · " } ?? ""
            status = age + error
        } else if !data.alerts.isEmpty {
            status += " · " + data.alerts.joined(separator: " · ")
        } else if let s = snapshot {
            status += "     macOS \(s.macos_version ?? "—") · \(s.processes.map { String($0) } ?? "—") proses · \(data.thermal)"
        }
        view.footer(w, footerY, status, !data.alerts.isEmpty || powerError != nil || errorMessage != nil)
        if let panel, let index = Int(panel) {
            view.sheet(bounds, index, data.rows(panel), accent, &scrollY)
        }
        inspector.draw(into: ctx, viewportPt: viewportPt, hoveredID: hoveredID, pointerPt: pointerPt)
    }
}
