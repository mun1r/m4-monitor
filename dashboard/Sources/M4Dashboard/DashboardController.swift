import QuartzCore
import AppKit
import CoreGraphics
import Foundation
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
    private var lastSample: Date?
    private var pauseGeneration: UInt = 0
    private var paused = false {
        didSet { if paused { pauseGeneration &+= 1 } }
    }

    private var history = DashboardHistory()
    private var limits = Metric.allCases.map { DashboardHistory().chartLimit($0, physicalLimit: 1) }
    private var metric: Metric = .cpu
    private var panel: String?
    private var scrollY = ScrollAxisState()
    private var phase = 0.0
    private var hue = 163.0
    private var targetHue: Double { [163, 268, 36, 204, 154][metric.rawValue] }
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
                // Rescale once per sample, independently of the bloom animation.
                self.limits = Metric.allCases.map { item in
                    self.history.chartLimit(item, physicalLimit: self.maximum(item))
                }
            case .failure(let err):
                self.errorMessage = err.localizedDescription
            }
            self.canvasView?.requestRender(immediateWake: true)
        }
    }

    // MARK: - ZeroKitPageController

    private func animateBloom() {
        guard !paused, panel == nil, errorMessage == nil,
              !NSWorkspace.shared.accessibilityDisplayShouldReduceMotion,
              let canvasView, canvasView.window?.occlusionState.contains(.visible) == true,
              let value = history.samples.last?[metric] else { return }
        let now = CACurrentMediaTime()
        let strength = min(1, value / maximum(metric))
        let dt = min(0.08, now - lastBloom)
        hue += (targetHue - hue) * (1 - exp(-dt * 18))
        phase += dt * (0.4 + strength * 0.95)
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
        let keys = ["r": "btn.refresh", "p": "btn.pause", " ": "btn.pause",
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
        let data = DashboardData(s: snapshot)
        let bounds = CGRect(origin: .zero, size: viewportPt)
        ctx.addRect(bounds, fill: view.bg, layer: .baseChrome)
        let w = bounds.width
        let h = bounds.height
        let cores = snapshot?.cpu_cores ?? []
        let cols = max(1, Int((w - 200) / 49))
        let rows = max(1, (cores.count + cols - 1) / cols)
        let coreH = min(h * 0.27, 26 + CGFloat(rows) * 53)
        let footerY = h - 48
        let groupY = footerY - min(196, h * 0.28)
        let coreY = groupY - coreH
        let heroH = coreY - 66
        view.header(w, data, paused)
        let accent = view.tones[metric.rawValue]
        let size = min(248, w * 0.245, heroH - 6)
        let flower = CGRect(x: w * 0.13 - size / 2, y: 66 + (heroH - size) / 2, width: size, height: size)
        let still = paused || NSWorkspace.shared.accessibilityDisplayShouldReduceMotion || errorMessage != nil
        view.bloom(flower, metric, still ? targetHue : hue, phase, min(1, (history.samples.last?[metric] ?? 0) / maximum(metric)))
        view.hit("flower", flower, localText("Metrik berikutnya", "Next metric"))
        let chart = CGRect(x: w * 0.264, y: 66, width: w * 0.39, height: heroH)
        // Keep the bloom tied to physical load even as the plot zooms in.
        let limit = limits[metric.rawValue]
        view.chart(chart, history, metric, limit, panel == nil ? pointerPt : nil,
                   paused || errorMessage != nil)
        view.metrics(CGRect(x: w * 0.68, y: 66, width: w * 0.32 - 18, height: heroH), history, metric, limits)
        let strip = CGRect(x: 0, y: coreY, width: w, height: coreH)
        if metric == .cpu {
            view.cores(strip, data, rows)
        } else {
            view.context(strip, metric, data)
        }
        view.groups(CGRect(x: 0, y: groupY, width: w, height: footerY - groupY), data, panel == nil ? pointerPt : nil)
        var status = paused ? localText("Dijeda", "Paused") : (lastSample == nil ? localText("Memuat…", "Loading…") : localText("Aktif · 2 dtk", "Live · 2 s"))
        if let error = errorMessage {
            let age = lastSample.map { "\(max(0, Int(-$0.timeIntervalSinceNow)))" + localText(" dtk lalu · ", " s ago · ") } ?? ""
            status = age + error
        } else if !data.alerts.isEmpty {
            status += " · " + data.alerts.joined(separator: " · ")
        } else if let s = snapshot {
            status += "     macOS \(s.macos_version ?? "—") · \(s.processes.map { String($0) } ?? "—") \(localText("proses", "processes")) · \(MonitorFormat.uptime(s.uptime_seconds))"
        }
        view.footer(w, footerY, status, !data.alerts.isEmpty || errorMessage != nil, paused || lastSample == nil)
        if let panel, let index = Int(panel) {
            view.sheet(bounds, index, data.rows(panel), accent, &scrollY)
        }
        inspector.draw(into: ctx, viewportPt: viewportPt, hoveredID: hoveredID, pointerPt: pointerPt)
    }
}
