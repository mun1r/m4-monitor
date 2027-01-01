import AppKit
import CoreGraphics
import Foundation
import IOKit.pwr_mgt
import ZeroKitCore
import ZeroKitMac
import ZeroKitUI
import simd

/// Adaptive perceptual series hues calibrated for both Light and Dark mode.
private struct NadiSeriesPalette {
    let accent: SIMD4<Float>
    let emerald: SIMD4<Float>
    let violet: SIMD4<Float>
    let amber: SIMD4<Float>

    init(isLightMode: Bool, palette: ColorPalette) {
        self.accent = palette.accent
        self.emerald = isLightMode
            ? SIMD4<Float>(0.12, 0.56, 0.42, 1.0)
            : SIMD4<Float>(0.26, 0.78, 0.60, 1.0)
        self.violet = isLightMode
            ? SIMD4<Float>(0.45, 0.36, 0.76, 1.0)
            : SIMD4<Float>(0.64, 0.56, 0.92, 1.0)
        self.amber = palette.warn
    }
}

@MainActor
final class DashboardController: ZeroKitPageController {
    weak var canvasView: ZeroKitCanvasView?
    private let poller = SnapshotPoller()
    private let inspector = InspectorOverlay()
    private let tabBar = LiquidGlassTabBar(
        tabs: [
            .init(id: "overview", title: "Overview", symbol: "gauge.with.dots.needle.33percent"),
            .init(id: "inventory", title: "Inventory", symbol: "internaldrive")
        ],
        selectedID: "overview"
    )

    private var scrollY = ScrollAxisState()
    private var pollTimer: Timer?
    private var lastContentHeight: Float = 640
    private var activeTheme: Theme = .apple
    private var snapshot: MonitorSnapshot?
    private var errorMessage: String?
    private var powerError: String?
    private var cpuTimes: [Date] = []
    private var netTimes: [Date] = []
    private var lastSample: Date?
    private var pauseGeneration: UInt = 0
    private var paused = false {
        didSet { if paused { pauseGeneration &+= 1 } }
    }

    private var cpuHistory: [Float] = []
    private var downHistory: [Float] = []
    private var upHistory: [Float] = []

    // Critically-damped springs for live bar updates and one-shot heartbeat bloom.
    private var cpuSpring = Spring1D.apple(response: 0.36, dampingFraction: 1.0)
    private var memSpring = Spring1D.apple(response: 0.36, dampingFraction: 1.0)
    private var gpuSpring = Spring1D.apple(response: 0.36, dampingFraction: 1.0)
    private var gpuRendererSpring = Spring1D.apple(response: 0.36, dampingFraction: 1.0)
    private var gpuTilerSpring = Spring1D.apple(response: 0.36, dampingFraction: 1.0)
    private var diskSpring = Spring1D.apple(response: 0.36, dampingFraction: 1.0)
    private var fanSpring = Spring1D.apple(response: 0.36, dampingFraction: 1.0)
    private var pulseSpring = Spring1D.apple(response: 0.65, dampingFraction: 1.0)
    private var hasInitialSample = false

    private static let nullAssertionID = IOPMAssertionID(kIOPMNullAssertionID)
    private var assertionID: IOPMAssertionID = DashboardController.nullAssertionID
    private var keepAwakeActive: Bool = false

    private let headerHeightPt: CGFloat = 78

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
    }

    func stop() {
        pollTimer?.invalidate()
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
                if let cpu = snap.cpu_percent, cpu.isFinite {
                    self.poller.append(Float(max(0, min(100, cpu))), to: &self.cpuHistory)
                    self.poller.append(now, to: &self.cpuTimes)
                }
                if let down = snap.network_down_bps, let up = snap.network_up_bps {
                    self.poller.append(Float(down) / 1048576, to: &self.downHistory)
                    self.poller.append(Float(up) / 1048576, to: &self.upHistory)
                    self.poller.append(now, to: &self.netTimes)
                }
                self.updateMetricSprings(for: snap)
            case .failure(let err):
                self.errorMessage = err.localizedDescription
            }
            self.canvasView?.requestRender(immediateWake: true)
        }
    }

    private func normalizedPercent(_ value: Double?) -> Float {
        guard let value, value.isFinite else { return 0 }
        return Float(max(0, min(1, value / 100.0)))
    }

    private func updateMetricSprings(for snap: MonitorSnapshot) {
        let cpuTarget = normalizedPercent(snap.cpu_percent)
        let memTarget: Float = {
            guard let u = snap.memory_used_bytes, let t = snap.memory_total_bytes, t > 0 else { return 0 }
            return Float(max(0, min(1, Double(u) / Double(t))))
        }()
        let gpuTarget = normalizedPercent(snap.gpu_percent)
        let gpuRendererTarget = normalizedPercent(snap.gpu_renderer_percent)
        let gpuTilerTarget = normalizedPercent(snap.gpu_tiler_percent)
        let diskTarget: Float = {
            guard let u = snap.root_statvfs_used_bytes, let t = snap.root_statvfs_total_bytes, t > 0 else { return 0 }
            return Float(max(0, min(1, Double(u) / Double(t))))
        }()
        let fanTarget: Float = {
            guard let r = snap.fan_rpm, let m = snap.fan_max_rpm, m > 0 else { return 0 }
            return Float(max(0, min(1, Double(r) / Double(m))))
        }()

        let reduceMotion = NSWorkspace.shared.accessibilityDisplayShouldReduceMotion
        if !hasInitialSample || reduceMotion {
            cpuSpring.snap(to: cpuTarget)
            memSpring.snap(to: memTarget)
            gpuSpring.snap(to: gpuTarget)
            gpuRendererSpring.snap(to: gpuRendererTarget)
            gpuTilerSpring.snap(to: gpuTilerTarget)
            diskSpring.snap(to: diskTarget)
            fanSpring.snap(to: fanTarget)
            pulseSpring.snap(to: 0)
        } else {
            cpuSpring.animate(to: cpuTarget)
            memSpring.animate(to: memTarget)
            gpuSpring.animate(to: gpuTarget)
            gpuRendererSpring.animate(to: gpuRendererTarget)
            gpuTilerSpring.animate(to: gpuTilerTarget)
            diskSpring.animate(to: diskTarget)
            fanSpring.animate(to: fanTarget)
            pulseSpring.snap(to: 1.0)
            pulseSpring.animate(to: 0.0)
        }
        hasInitialSample = true
    }

    private func span(_ times: [Date]) -> Int {
        guard let first = times.first, let last = times.last else { return 0 }
        return max(0, Int(last.timeIntervalSince(first).rounded()))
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

    func step(dt: Float, viewportPt: CGSize, now: CFTimeInterval) -> Bool {
        let reduceMotion = NSWorkspace.shared.accessibilityDisplayShouldReduceMotion
        let tabActive = tabBar.step(dt: dt, reduceMotion: reduceMotion)
        scrollY.viewportExtent = Float(max(1, viewportPt.height - headerHeightPt))
        scrollY.contentExtent = max(scrollY.viewportExtent, lastContentHeight)
        let scrollActive = scrollY.step(dt: dt, reduceMotion: reduceMotion)

        var springsActive = false
        if reduceMotion {
            cpuSpring.snap(to: cpuSpring.target)
            memSpring.snap(to: memSpring.target)
            gpuSpring.snap(to: gpuSpring.target)
            gpuRendererSpring.snap(to: gpuRendererSpring.target)
            gpuTilerSpring.snap(to: gpuTilerSpring.target)
            diskSpring.snap(to: diskSpring.target)
            fanSpring.snap(to: fanSpring.target)
            pulseSpring.snap(to: 0)
        } else {
            springsActive = cpuSpring.step(dt: dt) || springsActive
            springsActive = memSpring.step(dt: dt) || springsActive
            springsActive = gpuSpring.step(dt: dt) || springsActive
            springsActive = gpuRendererSpring.step(dt: dt) || springsActive
            springsActive = gpuTilerSpring.step(dt: dt) || springsActive
            springsActive = diskSpring.step(dt: dt) || springsActive
            springsActive = fanSpring.step(dt: dt) || springsActive
            springsActive = pulseSpring.step(dt: dt) || springsActive
        }
        return tabActive || scrollActive || springsActive
    }

    func handleAction(id: String, pointPt: CGPoint, modifiers: KeyModifiers, clickCount: Int) {
        if inspector.handleAction(id: id, currentTheme: activeTheme) { return }
        if tabBar.handleAction(id: id) {
            scrollY.offset = 0
            scrollY.velocity = 0
            canvasView?.requestRender(immediateWake: true)
            return
        }
        switch id {
        case "btn.pause":
            paused.toggle()
            if !paused { pollNow() }
            canvasView?.requestRender(immediateWake: true)
        case "btn.awake":
            toggleKeepAwake()
        case "btn.refresh":
            pollNow()
        default:
            break
        }
    }

    func handleVerticalScroll(deltaY: Float, phase: NSEvent.Phase, momentumPhase: NSEvent.Phase,
                              isPrecise: Bool, viewportPt: CGSize) {
        scrollY.viewportExtent = Float(max(1, viewportPt.height - headerHeightPt))
        scrollY.contentExtent = max(scrollY.viewportExtent, lastContentHeight)
        scrollY.applyScrollInput(
            delta: deltaY,
            phase: isPrecise ? phase : [],
            momentumPhase: isPrecise ? momentumPhase : []
        )
    }

    var verticalScrollIndicatorState: ScrollIndicatorState? {
        let vp = scrollY.viewportExtent
        let ce = lastContentHeight
        guard ce > vp + 1 else { return nil }
        return ScrollIndicatorState(
            offset: scrollY.offset,
            contentExtent: ce,
            viewportExtent: vp,
            topInsetPt: headerHeightPt,
            bottomInsetPt: 16
        )
    }

    func handleVerticalScrollIndicatorDrag(toOffset offset: Float, viewportPt: CGSize) {
        let maxOff = max(0, lastContentHeight - Float(max(1, viewportPt.height - headerHeightPt)))
        scrollY.offset = min(maxOff, max(0, offset))
        scrollY.velocity = 0
        canvasView?.requestRender(immediateWake: true)
    }

    func handleKeyDown(_ event: KeyEvent) -> Bool {
        if inspector.handleKeyDown(event) { return true }
        let ch = event.charactersIgnoringModifiers.lowercased()
        if ch == " " || ch == "p" {
            paused.toggle()
            if !paused { pollNow() }
            canvasView?.requestRender(immediateWake: true)
            return true
        }
        if ch == "1" {
            tabBar.selectedID = "overview"
            scrollY.offset = 0
            canvasView?.requestRender(immediateWake: true)
            return true
        }
        if ch == "2" {
            tabBar.selectedID = "inventory"
            scrollY.offset = 0
            canvasView?.requestRender(immediateWake: true)
            return true
        }
        if ch == "a" {
            toggleKeepAwake()
            return true
        }
        if ch == "r" {
            pollNow()
            return true
        }
        return false
    }

    func buildScene(
        ctx: RenderContext,
        viewportPt: CGSize,
        scale: Float,
        isLightMode: Bool,
        hoveredID: String?,
        focusedID: String?,
        pointerPt: CGPoint?
    ) {
        ctx.theme = activeTheme
        ctx.drawsDefaultFocusRing = true
        let pal = ctx.palette
        let series = NadiSeriesPalette(isLightMode: isLightMode, palette: pal)
        let fullRect = CGRect(origin: .zero, size: viewportPt)
        ctx.addRect(fullRect, radiusPt: 0, fill: pal.canvasBg, layer: .baseChrome)

        let pad: CGFloat = 24
        let contentRect = CGRect(
            x: 0,
            y: headerHeightPt,
            width: viewportPt.width,
            height: max(0, viewportPt.height - headerHeightPt)
        )

        let scrollOff = CGFloat(scrollY.offset)
        ctx.withClip(contentRect) {
            let startY = headerHeightPt + 16 - scrollOff
            let innerW = max(320, viewportPt.width - pad * 2)
            let endY: CGFloat
            if tabBar.selectedID == "inventory" {
                endY = drawInventory(into: ctx, x: pad, y: startY, width: innerW, series: series, clip: contentRect)
            } else {
                endY = drawOverview(into: ctx, x: pad, y: startY, width: innerW, series: series, clip: contentRect)
            }
            let totalH = (endY - startY) + 24
            self.lastContentHeight = Float(max(contentRect.height, totalH))
        }

        drawHeader(into: ctx, viewportPt: viewportPt, hoveredID: hoveredID, focusedID: focusedID)
        inspector.draw(into: ctx, viewportPt: viewportPt, hoveredID: hoveredID, pointerPt: pointerPt)
    }

    // MARK: - Header & Floating Liquid Glass Tab Bar

    private func drawHeader(
        into ctx: RenderContext,
        viewportPt: CGSize,
        hoveredID: String?,
        focusedID: String?
    ) {
        let pal = ctx.palette
        let headerRect = CGRect(x: 0, y: 0, width: viewportPt.width, height: headerHeightPt)
        ctx.addRect(headerRect, radiusPt: 0, fill: pal.canvasBg, opacity: 0.94, layer: .glassChrome)
        ctx.addLine(
            from: CGPoint(x: 0, y: headerHeightPt - 0.5),
            to: CGPoint(x: viewportPt.width, y: headerHeightPt - 0.5),
            widthPt: 0.75,
            color: pal.border,
            layer: .glassChrome
        )

        // Signature Nadi heartbeat dot + title (shifted clear of macOS traffic lights)
        let activeError = powerError ?? errorMessage
        let dotColor: SIMD4<Float> = {
            if activeError != nil { return pal.danger }
            if paused { return pal.warn }
            if snapshot != nil { return pal.good }
            return pal.textMuted
        }()
        let dotCenterX: CGFloat = 89
        let dotCenterY: CGFloat = 27
        let pulse = max(0, min(1, pulseSpring.value))
        if activeError == nil && !paused && snapshot != nil && pulse > 0.01 {
            let hr = 3.5 + pulse * 4.0
            ctx.addRect(
                CGRect(x: dotCenterX - CGFloat(hr), y: dotCenterY - CGFloat(hr),
                       width: CGFloat(hr * 2), height: CGFloat(hr * 2)),
                radiusPt: hr,
                fill: dotColor,
                opacity: pulse * 0.30,
                continuous: true,
                layer: .glassChrome
            )
        }
        ctx.addRect(
            CGRect(x: dotCenterX - 3.5, y: dotCenterY - 3.5, width: 7, height: 7),
            radiusPt: 3.5,
            fill: dotColor,
            continuous: true,
            layer: .glassChrome
        )

        ctx.drawText("Nadi", xPt: 100, yPt: 18, role: .semibold, sizePt: 15.5,
                     trackingPt: -0.25, ink: ctx.ink(.primary), layer: .glassChrome)

        let subtitle: String
        if let err = activeError {
            let age = lastSample.map { "Last sample \(max(0, Int(-$0.timeIntervalSinceNow)))s ago" } ?? ""
            subtitle = age.isEmpty ? err : "\(age) · \(err)"
        } else if let s = snapshot {
            let chip = s.chip ?? (s.model ?? "System")
            let os = s.macos_version.map { "macOS \($0)" } ?? "Live"
            let up = MonitorFormat.uptime(s.uptime_seconds)
            let load = MonitorFormat.loadAvg(s.load_average)
            subtitle = "\(chip) · \(os) · up \(up) · load \(load)"
        } else {
            subtitle = "Waiting for the first sample…"
        }
        ctx.drawText(subtitle, xPt: 24, yPt: 51, role: .mono, sizePt: 11.5,
                     ink: activeError != nil ? ctx.ink(.warn) : ctx.ink(.secondary),
                     maxWidthPt: max(180, viewportPt.width - 280),
                     layer: .glassChrome)

        // Center: Floating Liquid Glass Tab Bar
        tabBar.draw(
            into: ctx,
            centerXPt: viewportPt.width * 0.5,
            topYPt: 11,
            hoveredID: hoveredID,
            focusedID: focusedID,
            pressedID: ctx.pressedElementID
        )

        // Right: Awake & Pause controls (dynamic width so labels never truncate)
        let btnH: CGFloat = 28
        let btnY: CGFloat = 14
        let awakeTitle = keepAwakeActive ? "Awake" : "Keep Awake"
        let awakeSym = keepAwakeActive ? "cup.and.saucer.fill" : "cup.and.saucer"
        let pauseTitle = paused ? "Resume" : "Pause"
        let pauseSym = paused ? "play.fill" : "pause.fill"
        let awakeW = max(88, ceil(ctx.measureWidth(awakeTitle, role: .medium, sizePt: 12) + ctx.measureSymbolSize(awakeSym, pointSize: 11.5, role: .semibold).width + 30))
        let pauseW = max(80, ceil(ctx.measureWidth(pauseTitle, role: .medium, sizePt: 12) + ctx.measureSymbolSize(pauseSym, pointSize: 11.5, role: .semibold).width + 30))
        let pauseRect = CGRect(x: viewportPt.width - 24 - pauseW, y: btnY, width: pauseW, height: btnH)
        let awakeRect = CGRect(x: pauseRect.minX - 8 - awakeW, y: btnY, width: awakeW, height: btnH)

        ButtonAtom.draw(
            into: ctx,
            id: "btn.awake",
            title: awakeTitle,
            symbol: awakeSym,
            variant: keepAwakeActive ? .primary : .secondary,
            rectPt: awakeRect,
            isHovered: hoveredID == "btn.awake",
            isPressed: ctx.pressedElementID == "btn.awake",
            isFocused: focusedID == "btn.awake",
            isSelected: keepAwakeActive,
            fontSizePt: 12,
            layer: .glassChrome
        )

        ButtonAtom.draw(
            into: ctx,
            id: "btn.pause",
            title: pauseTitle,
            symbol: pauseSym,
            variant: paused ? .primary : .secondary,
            rectPt: pauseRect,
            isHovered: hoveredID == "btn.pause",
            isPressed: ctx.pressedElementID == "btn.pause",
            isFocused: focusedID == "btn.pause",
            isSelected: paused,
            fontSizePt: 12,
            layer: .glassChrome
        )

        // Active alert pills (right side of subtitle row)
        if let s = snapshot {
            var bx = viewportPt.width - 24
            var badges: [(String, SIMD4<Float>)] = []
            if s.smart?.status_ok == false { badges.append(("SMART WARNING", pal.danger)) }
            if let mp = s.memory_pressure_level, mp >= 2 {
                badges.append((mp >= 4 ? "MEM CRITICAL" : "MEM WARNING", mp >= 4 ? pal.danger : pal.warn))
            }
            if let th = s.thermal_state, th != "Nominal" && th != "--" {
                let col = (th == "Critical" || th == "Serious") ? pal.danger : pal.warn
                badges.append(("THERMAL \(th.uppercased())", col))
            }
            for (text, col) in badges {
                let tw = CGFloat(ctx.measureWidth(text, role: .semibold, sizePt: 11)) + 16
                bx -= tw
                let r = CGRect(x: bx, y: 49, width: tw, height: 18)
                ctx.addRect(r, radiusPt: 9, fill: col, continuous: true, layer: .glassChrome)
                ctx.drawLabel(text, in: r, role: .semibold, sizePt: 11,
                              ink: ctx.ink(.primary, on: .filled(col)),
                              alignment: .center, layer: .glassChrome)
                bx -= 8
            }
        }
    }

    // MARK: - Overview Tab

    private func drawOverview(
        into ctx: RenderContext,
        x: CGFloat,
        y: CGFloat,
        width: CGFloat,
        series: NadiSeriesPalette,
        clip: CGRect
    ) -> CGFloat {
        let gap: CGFloat = 16
        var curY = y

        // 1. Unified Telemetry Ribbon (single continuous surface divided by hairlines)
        let ribbonH: CGFloat = 84
        drawTelemetryRibbon(
            into: ctx,
            rect: CGRect(x: x, y: curY, width: width, height: ribbonH),
            series: series,
            clip: clip
        )
        curY += ribbonH + gap

        // 2. Asymmetric Two-Column Operational Stage (Left 58%, Right 42%)
        let leftW = floor((width - gap) * 0.58)
        let rightW = width - gap - leftW
        let leftX = x
        let rightX = x + leftW + gap

        let coreCols = max(2, min(5, Int((leftW - 36) / 76)))
        let coreCount = snapshot?.cpu_cores?.count ?? 0
        let extraRows = max(0, (coreCount + coreCols - 1) / coreCols - 2)
        let cpuHeight = 256 + CGFloat(extraRows) * 36

        var leftY = curY
        leftY += drawCPUCard(
            into: ctx,
            rect: CGRect(x: leftX, y: leftY, width: leftW, height: cpuHeight),
            series: series,
            clip: clip
        ) + gap
        leftY += drawMemoryCard(
            into: ctx,
            rect: CGRect(x: leftX, y: leftY, width: leftW, height: 164),
            series: series,
            clip: clip
        ) + gap
        leftY += drawGPUCard(
            into: ctx,
            rect: CGRect(x: leftX, y: leftY, width: leftW, height: 124),
            series: series,
            clip: clip
        )

        var rightY = curY
        rightY += drawNetworkCard(
            into: ctx,
            rect: CGRect(x: rightX, y: rightY, width: rightW, height: 256),
            series: series,
            clip: clip
        ) + gap
        rightY += drawDiskCard(
            into: ctx,
            rect: CGRect(x: rightX, y: rightY, width: rightW, height: 188),
            clip: clip
        ) + gap
        rightY += drawCoolingCard(
            into: ctx,
            rect: CGRect(x: rightX, y: rightY, width: rightW, height: 100),
            clip: clip
        )

        return max(leftY, rightY)
    }

    private func drawTelemetryRibbon(
        into ctx: RenderContext,
        rect: CGRect,
        series: NadiSeriesPalette,
        clip: CGRect
    ) {
        let pal = ctx.palette
        let s = snapshot
        ctx.addRect(
            rect,
            radiusPt: ctx.themeRadius(16),
            fill: pal.surface,
            border: pal.border,
            borderWidthPt: 0.75,
            continuous: true,
            clipPt: clip,
            layer: .cards
        )

        let colW = rect.width / 4
        for i in 1..<4 {
            let lx = rect.minX + colW * CGFloat(i)
            ctx.addLine(
                from: CGPoint(x: lx, y: rect.minY + 16),
                to: CGPoint(x: lx, y: rect.maxY - 16),
                widthPt: 0.75,
                color: pal.border,
                clipPt: clip,
                layer: .cards
            )
        }

        // Cell 0: CPU
        let cpuSub: String = {
            if let p = s?.cpu_p_percent, let e = s?.cpu_e_percent {
                return String(format: "P %.0f%% · E %.0f%%", p, e)
            }
            return s?.logical_cpus.map { "\($0) cores" } ?? "--"
        }()
        drawRibbonCell(
            into: ctx,
            rect: CGRect(x: rect.minX, y: rect.minY, width: colW, height: rect.height),
            title: "CPU",
            meta: cpuSub,
            metaInk: ctx.ink(.secondary),
            value: MonitorFormat.percent(s?.cpu_percent),
            valueInk: ctx.ink(.primary),
            progress: cpuSpring.value,
            barColor: series.accent,
            footer: nil,
            clip: clip
        )

        // Cell 1: Memory
        let memPressureLevel = s?.memory_pressure_level ?? 1
        let memBarColor: SIMD4<Float> = {
            if memPressureLevel >= 4 { return pal.danger }
            if memPressureLevel >= 2 { return pal.warn }
            return series.accent
        }()
        let memMetaInk: Ink = {
            if memPressureLevel >= 4 { return ctx.ink(.danger) }
            if memPressureLevel >= 2 { return ctx.ink(.warn) }
            return ctx.ink(.accent)
        }()
        drawRibbonCell(
            into: ctx,
            rect: CGRect(x: rect.minX + colW, y: rect.minY, width: colW, height: rect.height),
            title: "MEMORY",
            meta: s?.memory_pressure ?? "--",
            metaInk: memMetaInk,
            value: MonitorFormat.memPair(used: s?.memory_used_bytes, total: s?.memory_total_bytes),
            valueInk: ctx.ink(.primary),
            progress: memSpring.value,
            barColor: memBarColor,
            footer: nil,
            clip: clip
        )

        // Cell 2: GPU
        let gpuSub: String = {
            if let r = s?.gpu_renderer_percent, let t = s?.gpu_tiler_percent {
                return String(format: "R %.0f%% · T %.0f%%", r, t)
            }
            return "Activity"
        }()
        drawRibbonCell(
            into: ctx,
            rect: CGRect(x: rect.minX + colW * 2, y: rect.minY, width: colW, height: rect.height),
            title: "GPU",
            meta: gpuSub,
            metaInk: ctx.ink(.secondary),
            value: MonitorFormat.percent(s?.gpu_percent),
            valueInk: ctx.ink(.primary),
            progress: gpuSpring.value,
            barColor: series.emerald,
            footer: nil,
            clip: clip
        )

        // Cell 3: System
        let thermalStr = s?.thermal_state ?? "--"
        let thermalInk: Ink = {
            if thermalStr == "Critical" || thermalStr == "Serious" { return ctx.ink(.danger) }
            if thermalStr == "Fair" { return ctx.ink(.warn) }
            return ctx.ink(.primary)
        }()
        let sysMeta: String = {
            if let rpm = s?.fan_rpm { return "\(rpm) RPM" }
            if let procs = s?.processes { return procs == 1 ? "1 proc" : "\(procs) procs" }
            return "--"
        }()
        let lpmStr: String = {
            if colW < 215 {
                return s?.low_power_mode.map { $0 ? "LPM On" : "LPM Off" } ?? "LPM --"
            }
            return s?.low_power_mode.map { $0 ? "Low Power On" : "Low Power Off" } ?? "Low Power --"
        }()
        let pwrStr = s?.power_source ?? "--"
        drawRibbonCell(
            into: ctx,
            rect: CGRect(x: rect.minX + colW * 3, y: rect.minY, width: colW, height: rect.height),
            title: "SYSTEM",
            meta: sysMeta,
            metaInk: ctx.ink(.secondary),
            value: thermalStr,
            valueInk: thermalInk,
            progress: nil,
            barColor: nil,
            footer: "\(pwrStr) · \(lpmStr)",
            clip: clip
        )
    }

    private func drawRibbonCell(
        into ctx: RenderContext,
        rect: CGRect,
        title: String,
        meta: String,
        metaInk: Ink,
        value: String,
        valueInk: Ink,
        progress: Float?,
        barColor: SIMD4<Float>?,
        footer: String?,
        clip: CGRect
    ) {
        let innerX = rect.minX + 16
        let innerW = max(20, rect.width - 32)
        ctx.drawText(title, xPt: Float(innerX), yPt: Float(rect.minY + 13), role: .semibold, sizePt: 10.5,
                     trackingPt: 0.5, ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
        let labelW = ctx.measureWidth(title, role: .semibold, sizePt: 10.5, trackingPt: 0.5)
        let metaX = innerX + labelW + 8
        let metaW = max(0, rect.maxX - 16 - metaX)
        if metaW > 8 {
            ctx.drawLabel(meta, in: CGRect(x: metaX, y: rect.minY + 11, width: metaW, height: 16),
                          role: .mono, sizePt: 11, ink: metaInk, alignment: .trailing, clipPt: clip, layer: .cards)
        }

        let measured = ctx.measureWidth(value, role: .monoMedium, sizePt: 22)
        let valueSize: CGFloat = max(15, min(22, 22 * innerW / max(measured, 1)))
        ctx.drawText(value, xPt: Float(innerX), yPt: Float(rect.minY + 33), role: .monoMedium, sizePt: valueSize,
                     trackingPt: -0.45, ink: valueInk, maxWidthPt: innerW, clipPt: clip, layer: .cards)

        if let p = progress, let col = barColor {
            drawBar(
                into: ctx,
                rect: CGRect(x: innerX, y: rect.maxY - 15, width: innerW, height: 4),
                ratio: p,
                color: col,
                clip: clip
            )
        } else if let foot = footer {
            ctx.drawText(foot, xPt: Float(innerX), yPt: Float(rect.maxY - 21), role: .mono, sizePt: 11,
                         ink: ctx.ink(.secondary), maxWidthPt: innerW, clipPt: clip, layer: .cards)
        }
    }

    private func drawCard(
        into ctx: RenderContext,
        rect: CGRect,
        title: String,
        rightMeta: String? = nil,
        rightInk: Ink? = nil,
        sourceHelp: String? = nil,
        clip: CGRect
    ) {
        let pal = ctx.palette
        ctx.addRect(
            rect,
            radiusPt: ctx.themeRadius(16),
            fill: pal.surface,
            border: pal.border,
            borderWidthPt: 0.75,
            continuous: true,
            clipPt: clip,
            layer: .cards
        )
        ctx.drawText(title, xPt: Float(rect.minX + 16), yPt: Float(rect.minY + 13), role: .semibold, sizePt: 13,
                     trackingPt: -0.15, ink: ctx.ink(.primary), clipPt: clip, layer: .cards)
        if let help = sourceHelp {
            let heading = CGRect(
                x: rect.minX + 16,
                y: rect.minY + 10,
                width: ctx.measureWidth(title, role: .semibold, sizePt: 13, trackingPt: -0.15),
                height: 24
            )
            ctx.registerHit(HitRegion(
                id: "source.\(title)",
                rectPt: heading,
                clipRectPt: clip,
                role: .staticText,
                label: title,
                help: help,
                isInteractive: false
            ))
        }
        if let meta = rightMeta {
            let metaRect = CGRect(x: rect.minX + 16, y: rect.minY + 12, width: rect.width - 32, height: 18)
            ctx.drawLabel(
                meta,
                in: metaRect,
                role: .mono,
                sizePt: 11.5,
                ink: rightInk ?? ctx.ink(.secondary),
                alignment: .trailing,
                clipPt: clip,
                layer: .cards
            )
        }
    }

    private func drawBar(into ctx: RenderContext, rect: CGRect, ratio: Float, color: SIMD4<Float>, clip: CGRect) {
        let pal = ctx.palette
        let r = Float(rect.height * 0.5)
        ctx.addRect(rect, radiusPt: r, fill: pal.surfaceSubtle, continuous: true, clipPt: clip, layer: .cards)
        let clamped = max(0, min(1, ratio))
        if clamped >= 0.005 {
            let fillW = max(rect.height, rect.width * CGFloat(clamped))
            ctx.addRect(
                CGRect(x: rect.minX, y: rect.minY, width: min(rect.width, fillW), height: rect.height),
                radiusPt: r,
                fill: color,
                continuous: true,
                clipPt: clip,
                layer: .cards
            )
        }
    }

    private func drawLiveDot(
        into ctx: RenderContext,
        traceRect: CGRect,
        value: Float,
        maxValue: Float,
        color: SIMD4<Float>,
        clip: CGRect
    ) {
        guard maxValue > 0 else { return }
        let ratio = max(0, min(1, value / maxValue))
        let dotX = traceRect.maxX
        let dotY = traceRect.maxY - traceRect.height * CGFloat(ratio)
        let pulse = max(0, min(1, pulseSpring.value))
        if !paused && (powerError ?? errorMessage) == nil && pulse > 0.01 {
            let hr = 3.0 + pulse * 4.5
            ctx.addRect(
                CGRect(x: dotX - CGFloat(hr), y: dotY - CGFloat(hr),
                       width: CGFloat(hr * 2), height: CGFloat(hr * 2)),
                radiusPt: hr,
                fill: color,
                opacity: pulse * 0.28,
                continuous: true,
                clipPt: clip,
                layer: .cards
            )
        }
        ctx.addRect(
            CGRect(x: dotX - 3, y: dotY - 3, width: 6, height: 6),
            radiusPt: 3,
            fill: color,
            continuous: true,
            clipPt: clip,
            layer: .cards
        )
    }

    // Reserve space inside the card so axis labels never overlap the trace.
    private func chartAxes(
        _ ctx: RenderContext,
        card: CGRect,
        top: String,
        times: [Date],
        height: CGFloat = 82,
        clip: CGRect
    ) -> CGRect {
        let gutter = ceil(ctx.measureWidth(top, role: .mono, sizePt: 11)) + 8
        let plot = CGRect(
            x: card.minX + 16 + gutter,
            y: card.minY + 40,
            width: card.width - 32 - gutter,
            height: height
        )
        func tick(_ text: String, _ x: CGFloat, _ y: CGFloat, anchor: CGFloat) {
            let w = ctx.measureWidth(text, role: .mono, sizePt: 11)
            ctx.drawText(text, xPt: Float(x - w * anchor), yPt: Float(y), role: .mono,
                         sizePt: 11, ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
        }
        tick(top, plot.minX - 8, plot.minY, anchor: 1)
        tick("0", plot.minX - 8, plot.maxY - 14, anchor: 1)
        let duration = span(times)
        let y = plot.maxY + 6
        if duration > 0 { tick("−\(duration)s", plot.minX, y, anchor: 0) }
        if duration > 1 && plot.width >= 160 {
            tick("−\(duration / 2)s", plot.midX, y, anchor: 0.5)
        }
        if !times.isEmpty {
            tick(paused || errorMessage != nil ? "Last" : "Now", plot.maxX, y, anchor: 1)
        }
        return plot
    }

    private func drawCPUCard(
        into ctx: RenderContext,
        rect: CGRect,
        series: NadiSeriesPalette,
        clip: CGRect
    ) -> CGFloat {
        let pal = ctx.palette
        let s = snapshot
        drawCard(
            into: ctx,
            rect: rect,
            title: "CPU & Clusters",
            rightMeta: "\(cpuHistory.count) samples · \(span(cpuTimes))s",
            sourceHelp: "CPU utilization and per-core cluster load",
            clip: clip
        )

        let chartRect = chartAxes(ctx, card: rect, top: "100%", times: cpuTimes, height: 82, clip: clip)
        ctx.addRect(chartRect, radiusPt: 8, fill: pal.surfaceSubtle, continuous: true, clipPt: clip, layer: .cards)
        for frac in [0.25, 0.5, 0.75] {
            let gy = chartRect.minY + chartRect.height * CGFloat(frac)
            ctx.addLine(
                from: CGPoint(x: chartRect.minX, y: gy),
                to: CGPoint(x: chartRect.maxX, y: gy),
                widthPt: 0.5,
                color: pal.border,
                clipPt: clip,
                layer: .cards
            )
        }
        let traceRect = chartRect.insetBy(dx: 2, dy: 4)
        if cpuHistory.count >= 2 {
            ctx.addSparkline(
                values: cpuHistory,
                in: traceRect,
                minValue: 0,
                maxValue: 100,
                widthPt: 2.0,
                color: series.accent,
                fillTopColor: SIMD4<Float>(series.accent.x, series.accent.y, series.accent.z, 0.24),
                fillBottomColor: SIMD4<Float>(series.accent.x, series.accent.y, series.accent.z, 0.02),
                clipPt: clip,
                layer: .cards
            )
            if let lastCPU = cpuHistory.last {
                drawLiveDot(into: ctx, traceRect: traceRect, value: lastCPU, maxValue: 100, color: series.accent, clip: clip)
            }
        }

        // Internal hairline divider aligned horizontally with Network card
        let divY = rect.minY + 148
        ctx.addLine(
            from: CGPoint(x: rect.minX + 16, y: divY),
            to: CGPoint(x: rect.maxX - 16, y: divY),
            widthPt: 0.75,
            color: pal.border,
            clipPt: clip,
            layer: .cards
        )

        // Inline cluster summary legend (no nested rounded cards)
        let cores = s?.cpu_cores ?? []
        let pCount = cores.filter { $0.kind == "P" }.count
        let eCount = cores.filter { $0.kind == "E" }.count
        let legendY = rect.minY + 156
        if pCount > 0 || eCount > 0 {
            var lx = rect.minX + 16
            if pCount > 0 {
                let pPct = s?.cpu_p_percent.map { String(format: "%.0f%%", $0) } ?? "--"
                let pText = "Performance (\(pCount)) \(pPct)"
                ctx.addRect(CGRect(x: lx, y: legendY + 4, width: 6, height: 6), radiusPt: 3,
                            fill: series.accent, continuous: true, clipPt: clip, layer: .cards)
                lx += 11
                ctx.drawText(pText, xPt: Float(lx), yPt: Float(legendY), role: .mono, sizePt: 11,
                             ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
                lx += CGFloat(ctx.measureWidth(pText, role: .mono, sizePt: 11)) + 16
            }
            if eCount > 0 {
                let ePct = s?.cpu_e_percent.map { String(format: "%.0f%%", $0) } ?? "--"
                let eText = "Efficiency (\(eCount)) \(ePct)"
                ctx.addRect(CGRect(x: lx, y: legendY + 4, width: 6, height: 6), radiusPt: 3,
                            fill: series.emerald, continuous: true, clipPt: clip, layer: .cards)
                lx += 11
                ctx.drawText(eText, xPt: Float(lx), yPt: Float(legendY), role: .mono, sizePt: 11,
                             ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
            }
        } else {
            ctx.drawText("Per-Core Load", xPt: Float(rect.minX + 16), yPt: Float(legendY), role: .mono, sizePt: 11,
                         ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
        }

        // Un-nested cluster bar matrix
        if !cores.isEmpty {
            let cols = max(2, min(5, Int((rect.width - 36) / 76)))
            let cg: CGFloat = 12
            let cellW = (rect.width - 32 - cg * CGFloat(cols - 1)) / CGFloat(cols)
            let rowH: CGFloat = 26
            let rowGap: CGFloat = 10
            let gridTop = rect.minY + 178
            for (idx, c) in cores.enumerated() {
                let row = idx / cols
                let col = idx % cols
                let cx = rect.minX + 16 + CGFloat(col) * (cellW + cg)
                let cy = gridTop + CGFloat(row) * (rowH + rowGap)
                let kindTag = (c.kind == "P" || c.kind == "E") ? "\(c.kind!)\(c.id ?? idx)" : "C\(c.id ?? idx)"
                let pct = c.percent ?? 0
                ctx.drawText(kindTag, xPt: Float(cx), yPt: Float(cy), role: .mono, sizePt: 11,
                             ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
                ctx.drawLabel(
                    c.percent == nil ? "--" : String(format: "%.0f%%", pct),
                    in: CGRect(x: cx, y: cy - 1, width: cellW, height: 15),
                    role: .mono,
                    sizePt: 11,
                    ink: ctx.ink(.primary),
                    alignment: .trailing,
                    clipPt: clip,
                    layer: .cards
                )
                let barCol = (c.kind == "E") ? series.emerald : series.accent
                drawBar(
                    into: ctx,
                    rect: CGRect(x: cx, y: cy + 19, width: cellW, height: 5),
                    ratio: pct.rounded() >= 1 ? Float(max(0, min(1, pct / 100.0))) : 0,
                    color: barCol,
                    clip: clip
                )
            }
        } else {
            ctx.drawText("Waiting for per-core CPU telemetry…", xPt: Float(rect.minX + 16), yPt: Float(rect.minY + 186),
                         role: .regular, sizePt: 12, ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
        }
        return rect.height
    }

    private func drawMemoryCard(
        into ctx: RenderContext,
        rect: CGRect,
        series: NadiSeriesPalette,
        clip: CGRect
    ) -> CGFloat {
        let pal = ctx.palette
        let s = snapshot
        let swapText = MonitorFormat.swap(used: s?.swap_used_bytes, total: s?.swap_total_bytes)
        drawCard(
            into: ctx,
            rect: rect,
            title: "Unified Memory",
            rightMeta: swapText,
            sourceHelp: "Mach VM memory breakdown and swap",
            clip: clip
        )

        let total = Double(max(1, s?.memory_total_bytes ?? 1))
        let app = Double(max(0, s?.memory_app_bytes ?? 0))
        let wired = Double(max(0, s?.memory_wired_bytes ?? 0))
        let comp = Double(max(0, s?.memory_compressed_bytes ?? 0))
        let cache = Double(max(0, s?.memory_cache_bytes ?? 0))

        let barRect = CGRect(x: rect.minX + 16, y: rect.minY + 46, width: rect.width - 32, height: 12)
        ctx.addRect(barRect, radiusPt: 6, fill: pal.surfaceSubtle, continuous: true, clipPt: clip, layer: .cards)

        let segs: [(Double, SIMD4<Float>)] = [
            (app, series.accent),
            (wired, series.emerald),
            (comp, series.amber),
            (cache, series.violet)
        ].filter { $0.0 > 0 }
        let segGap: CGFloat = 1.5
        var segX = barRect.minX
        for (idx, seg) in segs.enumerated() {
            let remaining = barRect.maxX - segX
            let rawW = barRect.width * CGFloat(seg.0 / total)
            let w = min(remaining, max(2, rawW - (idx < segs.count - 1 ? segGap : 0)))
            if w > 1 && remaining > 1 {
                ctx.addRect(
                    CGRect(x: segX, y: barRect.minY, width: w, height: barRect.height),
                    radiusPt: 3,
                    fill: seg.1,
                    continuous: true,
                    clipPt: clip,
                    layer: .cards
                )
                segX += w + segGap
            }
        }

        let items: [(String, String, SIMD4<Float>)] = [
            ("App", MonitorFormat.bytes(s?.memory_app_bytes), series.accent),
            ("Wired", MonitorFormat.bytes(s?.memory_wired_bytes), series.emerald),
            ("Compressed", MonitorFormat.bytes(s?.memory_compressed_bytes), series.amber),
            ("Cached", MonitorFormat.bytes(s?.memory_cache_bytes), series.violet)
        ]
        let colW = (rect.width - 32) / 4
        for (i, item) in items.enumerated() {
            let cx = rect.minX + 16 + CGFloat(i) * colW
            let cy = barRect.maxY + 18
            ctx.addRect(CGRect(x: cx, y: cy + 3, width: 7, height: 7), radiusPt: 2,
                        fill: item.2, continuous: true, clipPt: clip, layer: .cards)
            ctx.drawText(item.0, xPt: Float(cx + 12), yPt: Float(cy), role: .regular, sizePt: 11.5,
                         ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
            ctx.drawText(item.1, xPt: Float(cx), yPt: Float(cy + 18), role: .monoMedium, sizePt: 13,
                         ink: ctx.ink(.primary), clipPt: clip, layer: .cards)
        }

        let divY = rect.maxY - 36
        ctx.addLine(
            from: CGPoint(x: rect.minX + 16, y: divY),
            to: CGPoint(x: rect.maxX - 16, y: divY),
            widthPt: 0.75,
            color: pal.border,
            clipPt: clip,
            layer: .cards
        )
        let vmLine = "Pageouts \(MonitorFormat.count(s?.vm_pageouts)) · Compressions \(MonitorFormat.count(s?.vm_compressions)) · Decompressions \(MonitorFormat.count(s?.vm_decompressions))"
        ctx.drawText(vmLine, xPt: Float(rect.minX + 16), yPt: Float(divY + 10), role: .mono, sizePt: 11.5,
                     ink: ctx.ink(.secondary), maxWidthPt: rect.width - 32, clipPt: clip, layer: .cards)
        return rect.height
    }

    private func drawGPUCard(
        into ctx: RenderContext,
        rect: CGRect,
        series: NadiSeriesPalette,
        clip: CGRect
    ) -> CGFloat {
        let s = snapshot
        drawCard(
            into: ctx,
            rect: rect,
            title: "GPU Activity",
            rightMeta: MonitorFormat.percent(s?.gpu_percent),
            sourceHelp: "GPU utilization from IOAccelerator",
            clip: clip
        )
        let rows: [(String, Double?, Float, SIMD4<Float>)] = [
            ("Device", s?.gpu_percent, gpuSpring.value, series.emerald),
            ("Renderer", s?.gpu_renderer_percent, gpuRendererSpring.value, series.accent),
            ("Tiler", s?.gpu_tiler_percent, gpuTilerSpring.value, series.violet)
        ]
        for (i, row) in rows.enumerated() {
            let ry = rect.minY + 44 + CGFloat(i) * 25
            ctx.drawText(row.0, xPt: Float(rect.minX + 16), yPt: Float(ry), role: .regular, sizePt: 12,
                         ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
            let barR = CGRect(x: rect.minX + 94, y: ry + 5, width: max(40, rect.width - 170), height: 6)
            drawBar(into: ctx, rect: barR, ratio: row.2, color: row.3, clip: clip)
            ctx.drawLabel(
                MonitorFormat.percent(row.1),
                in: CGRect(x: rect.maxX - 70, y: ry - 1, width: 54, height: 18),
                role: .mono,
                sizePt: 12,
                ink: ctx.ink(.primary),
                alignment: .trailing,
                clipPt: clip,
                layer: .cards
            )
        }
        return rect.height
    }

    private func drawNetworkCard(
        into ctx: RenderContext,
        rect: CGRect,
        series: NadiSeriesPalette,
        clip: CGRect
    ) -> CGFloat {
        let pal = ctx.palette
        let s = snapshot
        drawCard(
            into: ctx,
            rect: rect,
            title: "Network",
            sourceHelp: "Live network throughput and active interfaces",
            clip: clip
        )

        let upText = "↑ \(MonitorFormat.rate(s?.network_up_bps))"
        let downText = "↓ \(MonitorFormat.rate(s?.network_down_bps))"
        let upW = CGFloat(ctx.measureWidth(upText, role: .mono, sizePt: 11.5))
        let downW = CGFloat(ctx.measureWidth(downText, role: .mono, sizePt: 11.5))
        let upX = rect.maxX - 16 - upW
        let downX = upX - 12 - downW
        let legY = Float(rect.minY + 13)
        ctx.drawText(downText, xPt: Float(downX), yPt: legY, role: .mono, sizePt: 11.5,
                     ink: ctx.ink(.accent), clipPt: clip, layer: .cards)
        ctx.drawText(upText, xPt: Float(upX), yPt: legY, role: .mono, sizePt: 11.5,
                     ink: ctx.ink(.good), clipPt: clip, layer: .cards)

        let peak = max(1.0, (downHistory.max() ?? 0), (upHistory.max() ?? 0))
        let chartRect = chartAxes(
            ctx,
            card: rect,
            top: String(format: "%.1f MiB/s", peak),
            times: netTimes,
            height: 82,
            clip: clip
        )
        ctx.addRect(chartRect, radiusPt: 8, fill: pal.surfaceSubtle, continuous: true, clipPt: clip, layer: .cards)
        let traceRect = chartRect.insetBy(dx: 2, dy: 4)
        if downHistory.count >= 2 {
            ctx.addSparkline(
                values: downHistory,
                in: traceRect,
                minValue: 0,
                maxValue: peak,
                widthPt: 1.8,
                color: series.accent,
                fillTopColor: SIMD4<Float>(series.accent.x, series.accent.y, series.accent.z, 0.22),
                fillBottomColor: SIMD4<Float>(series.accent.x, series.accent.y, series.accent.z, 0.02),
                clipPt: clip,
                layer: .cards
            )
            if let lastDown = downHistory.last {
                drawLiveDot(into: ctx, traceRect: traceRect, value: lastDown, maxValue: peak, color: series.accent, clip: clip)
            }
        }
        if upHistory.count >= 2 {
            ctx.addSparkline(
                values: upHistory,
                in: traceRect,
                minValue: 0,
                maxValue: peak,
                widthPt: 1.5,
                color: series.emerald,
                clipPt: clip,
                layer: .cards
            )
        }

        // Internal hairline divider aligned horizontally with CPU card
        let divY = rect.minY + 148
        ctx.addLine(
            from: CGPoint(x: rect.minX + 16, y: divY),
            to: CGPoint(x: rect.maxX - 16, y: divY),
            widthPt: 0.75,
            color: pal.border,
            clipPt: clip,
            layer: .cards
        )

        let ethStr: String = {
            guard let e = s?.ethernet, let name = e.interface else { return "--" }
            let ip = e.ipv4 ?? "--"
            let spd = MonitorFormat.linkSpeed(e.link_speed_bps)
            return "\(name) · \(ip) · \(spd)"
        }()
        let wifiStr: String = {
            guard let w = s?.wifi, let name = w.interface else { return "--" }
            let rssi = w.rssi_dbm.map { "\($0) dBm" } ?? "--"
            let phy = w.phy ?? ""
            return "\(name) · \(rssi) \(phy)".trimmingCharacters(in: .whitespaces)
        }()
        let sessStr = "↓ \(MonitorFormat.bytes(s?.network_session_down_bytes)) · ↑ \(MonitorFormat.bytes(s?.network_session_up_bytes))"

        let lines: [(String, String)] = [("Ethernet", ethStr), ("Wi-Fi", wifiStr), ("Session", sessStr)]
        for (i, row) in lines.enumerated() {
            let ly = rect.minY + 164 + CGFloat(i) * 26
            ctx.drawText(row.0, xPt: Float(rect.minX + 16), yPt: Float(ly), role: .regular, sizePt: 12,
                         ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
            ctx.drawLabel(
                row.1,
                in: CGRect(x: rect.minX + 78, y: ly - 1, width: max(40, rect.width - 94), height: 18),
                role: .mono,
                sizePt: 11.5,
                ink: ctx.ink(.primary),
                alignment: .trailing,
                clipPt: clip,
                layer: .cards
            )
        }
        return rect.height
    }

    private func drawDiskCard(into ctx: RenderContext, rect: CGRect, clip: CGRect) -> CGFloat {
        let pal = ctx.palette
        let s = snapshot
        let smartOk = s?.smart?.status_ok
        let smartTag = smartOk == true ? "SMART OK" : (smartOk == false ? "SMART WARN" : "SMART --")
        let smartInk: Ink = {
            if smartOk == true { return ctx.ink(.good) }
            if smartOk == false { return ctx.ink(.danger) }
            return ctx.ink(.secondary)
        }()
        drawCard(
            into: ctx,
            rect: rect,
            title: "Storage & SMART",
            rightMeta: smartTag,
            rightInk: smartInk,
            sourceHelp: "Root APFS volume and NVMe SMART telemetry",
            clip: clip
        )

        let used = s?.root_statvfs_used_bytes
        let total = s?.root_statvfs_total_bytes
        let ratio = diskSpring.value
        let capCol = ratio >= 0.90 ? pal.danger : (ratio >= 0.75 ? pal.warn : pal.accent)
        ctx.drawText("Root (/)", xPt: Float(rect.minX + 16), yPt: Float(rect.minY + 42), role: .regular, sizePt: 12,
                     ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
        ctx.drawLabel(
            "\(MonitorFormat.bytes(used)) / \(MonitorFormat.bytes(total))",
            in: CGRect(x: rect.minX + 90, y: rect.minY + 40, width: max(40, rect.width - 106), height: 18),
            role: .mono,
            sizePt: 12,
            ink: ctx.ink(.primary),
            alignment: .trailing,
            clipPt: clip,
            layer: .cards
        )
        drawBar(
            into: ctx,
            rect: CGRect(x: rect.minX + 16, y: rect.minY + 64, width: rect.width - 32, height: 7),
            ratio: ratio,
            color: capCol,
            clip: clip
        )

        let rw = "\(MonitorFormat.rate(s?.disk_read_bps)) / \(MonitorFormat.rate(s?.disk_write_bps))"
        let wear = s?.smart?.wear_remaining_percent.map { "\($0)%" } ?? "--"
        let tb = "\(MonitorFormat.tbX100(s?.smart?.written_tb_x100)) / \(MonitorFormat.tbX100(s?.smart?.read_tb_x100))"
        let tempErr: String = {
            let t = s?.smart?.temperature_c.map { String(format: "%.1f °C", $0) } ?? "--"
            let e = s?.smart?.media_errors.map { $0 == 1 ? "1 error" : "\($0) errors" } ?? "--"
            return "\(t) · \(e)"
        }()

        let halfW = (rect.width - 44) * 0.5
        let grid: [(String, String, Int, Int)] = [
            ("Read / Write", rw, 0, 0),
            ("Wear Remaining", wear, 1, 0),
            ("Written / Read", tb, 0, 1),
            ("Temp · Errors", tempErr, 1, 1)
        ]
        for (lbl, val, col, row) in grid {
            let gx = rect.minX + 16 + CGFloat(col) * (halfW + 12)
            let gy = rect.minY + 86 + CGFloat(row) * 36
            ctx.drawText(lbl, xPt: Float(gx), yPt: Float(gy), role: .regular, sizePt: 11.5,
                         ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
            ctx.drawText(val, xPt: Float(gx), yPt: Float(gy + 15), role: .monoMedium, sizePt: 12,
                         ink: ctx.ink(.primary), maxWidthPt: halfW, clipPt: clip, layer: .cards)
        }

        let hours = s?.smart?.power_on_hours.map { $0 == 1 ? "1 hour" : "\($0) hours" } ?? "--"
        let cycles = s?.smart?.power_cycles.map { $0 == 1 ? "1 cycle" : "\($0) cycles" } ?? "--"
        let foot = "\(s?.smart?.model ?? "--") · \(hours) · \(cycles)"
        ctx.drawText(foot, xPt: Float(rect.minX + 16), yPt: Float(rect.maxY - 24), role: .mono, sizePt: 11.5,
                     ink: ctx.ink(.secondary), maxWidthPt: rect.width - 32, clipPt: clip, layer: .cards)
        return rect.height
    }

    private func drawCoolingCard(into ctx: RenderContext, rect: CGRect, clip: CGRect) -> CGFloat {
        let pal = ctx.palette
        let s = snapshot
        let fanMeta: String = {
            if let r = s?.fan_rpm, let m = s?.fan_max_rpm, m > 0 { return "\(r) / \(m) RPM" }
            if let r = s?.fan_rpm { return "\(r) RPM" }
            return "--"
        }()
        drawCard(
            into: ctx,
            rect: rect,
            title: "Cooling & Power",
            rightMeta: fanMeta,
            sourceHelp: "SMC fan speed and IOPowerSources",
            clip: clip
        )
        drawBar(
            into: ctx,
            rect: CGRect(x: rect.minX + 16, y: rect.minY + 46, width: rect.width - 32, height: 7),
            ratio: fanSpring.value,
            color: pal.accent,
            clip: clip
        )
        let rating = s?.adapter_rating_w.map { " (\($0) W rated)" } ?? ""
        ctx.drawText("Source: \(s?.power_source ?? "--")\(rating)", xPt: Float(rect.minX + 16), yPt: Float(rect.maxY - 28),
                     role: .mono, sizePt: 11.5, ink: ctx.ink(.secondary), maxWidthPt: rect.width - 32,
                     clipPt: clip, layer: .cards)
        return rect.height
    }

    // MARK: - Inventory Tab (Reference Specification Sheet)

    private func drawSpecRows(
        into ctx: RenderContext,
        cardRect: CGRect,
        rows: [(String, String)],
        startY: CGFloat,
        step: CGFloat = 24,
        labelWidth: CGFloat = 124,
        clip: CGRect
    ) {
        let valX = cardRect.minX + 16 + labelWidth
        let valW = max(40, cardRect.maxX - 16 - valX)
        for (i, row) in rows.enumerated() {
            let ry = startY + CGFloat(i) * step
            ctx.drawText(row.0, xPt: Float(cardRect.minX + 16), yPt: Float(ry), role: .regular, sizePt: 12,
                         ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
            ctx.drawLabel(
                row.1,
                in: CGRect(x: valX, y: ry - 1, width: valW, height: 18),
                role: .mono,
                sizePt: 12,
                ink: ctx.ink(.primary),
                alignment: .trailing,
                clipPt: clip,
                layer: .cards
            )
        }
    }

    private func drawInventory(
        into ctx: RenderContext,
        x: CGFloat,
        y: CGFloat,
        width: CGFloat,
        series: NadiSeriesPalette,
        clip: CGRect
    ) -> CGFloat {
        _ = series
        let pal = ctx.palette
        let gap: CGFloat = 16
        let halfW = (width - gap) * 0.5
        let s = snapshot
        let inv = s?.inventory

        // Band 1: Machine & Silicon | macOS & Runtime
        let topH: CGFloat = 196
        let machineRect = CGRect(x: x, y: y, width: halfW, height: topH)
        let osRect = CGRect(x: x + halfW + gap, y: y, width: halfW, height: topH)
        drawCard(into: ctx, rect: machineRect, title: "Machine & Silicon", clip: clip)
        drawSpecRows(
            into: ctx,
            cardRect: machineRect,
            rows: [
                ("Model", s?.model ?? "--"),
                ("Chip", s?.chip ?? "--"),
                ("Logical CPUs", s?.logical_cpus.map { String($0) } ?? "--"),
                ("Unified Memory", MonitorFormat.bytes(s?.memory_total_bytes)),
                ("Power Source", s?.power_source ?? "--"),
                ("Adapter Rating", s?.adapter_rating_w.map { "\($0) W" } ?? "--")
            ],
            startY: y + 44,
            step: 24,
            labelWidth: 124,
            clip: clip
        )

        drawCard(into: ctx, rect: osRect, title: "macOS & Runtime", clip: clip)
        drawSpecRows(
            into: ctx,
            cardRect: osRect,
            rows: [
                ("macOS", s?.macos_version ?? "--"),
                ("Uptime", MonitorFormat.uptime(s?.uptime_seconds)),
                ("Processes", s?.processes.map { String($0) } ?? "--"),
                ("Load Average", MonitorFormat.loadAvg(s?.load_average)),
                ("Thermal State", s?.thermal_state ?? "--"),
                ("Low Power Mode", s?.low_power_mode.map { $0 ? "On" : "Off" } ?? "--")
            ],
            startY: y + 44,
            step: 24,
            labelWidth: 124,
            clip: clip
        )

        // Band 2: Displays | Network & Kernel
        let midY = y + topH + gap
        let displays = inv?.displays ?? []
        let midH = CGFloat(max(152, 56 + displays.count * 26))
        let dispRect = CGRect(x: x, y: midY, width: halfW, height: midH)
        let netRect = CGRect(x: x + halfW + gap, y: midY, width: halfW, height: midH)

        drawCard(
            into: ctx,
            rect: dispRect,
            title: "Displays",
            sourceHelp: "Display modes from CoreGraphics",
            clip: clip
        )
        if displays.isEmpty {
            ctx.drawText("No display inventory available.", xPt: Float(dispRect.minX + 16), yPt: Float(dispRect.minY + 48),
                         role: .regular, sizePt: 12, ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
        } else {
            let dispRows: [(String, String)] = displays.enumerated().map { idx, d in
                let hz = d.refresh_hz.map { String(format: "%.0f Hz", $0) } ?? "--"
                return ("Display \(idx + 1)", "\(d.width_px ?? 0) × \(d.height_px ?? 0) px · \(hz)")
            }
            drawSpecRows(into: ctx, cardRect: dispRect, rows: dispRows, startY: midY + 46, step: 26, labelWidth: 92, clip: clip)
        }

        drawCard(
            into: ctx,
            rect: netRect,
            title: "Network & Kernel",
            sourceHelp: "SystemConfiguration and XNU file table",
            clip: clip
        )
        let dns = inv?.global_dns_servers?.joined(separator: ", ") ?? "--"
        let activeLinks: String = {
            let names = [s?.ethernet?.interface, s?.wifi?.interface].compactMap { $0 }
            return names.isEmpty ? "--" : names.joined(separator: " · ")
        }()
        drawSpecRows(
            into: ctx,
            cardRect: netRect,
            rows: [
                ("IPv4 Router", inv?.ipv4_router ?? "--"),
                ("DNS Servers", dns),
                ("Open File Objects", inv?.open_file_objects.map { "\($0)" } ?? "--"),
                ("Active Links", activeLinks)
            ],
            startY: midY + 46,
            step: 24,
            labelWidth: 130,
            clip: clip
        )

        // Band 3: Storage & Mounted Volumes (full width)
        let volY = midY + midH + gap
        let vols = inv?.other_local_volumes ?? []
        let volH = CGFloat(max(122, 92 + max(1, vols.count) * 26))
        let volRect = CGRect(x: x, y: volY, width: width, height: volH)
        let smartOk = s?.smart?.status_ok
        let smartTag = smartOk == true ? "SMART OK" : (smartOk == false ? "SMART WARN" : "SMART --")
        let smartInk: Ink = {
            if smartOk == true { return ctx.ink(.good) }
            if smartOk == false { return ctx.ink(.danger) }
            return ctx.ink(.secondary)
        }()
        drawCard(
            into: ctx,
            rect: volRect,
            title: "Storage & Mounted Volumes",
            rightMeta: smartTag,
            rightInk: smartInk,
            sourceHelp: "Internal NVMe SMART profile and /Volumes/",
            clip: clip
        )

        let wear = s?.smart?.wear_remaining_percent.map { "Wear \($0)%" } ?? "Wear --"
        let temp = s?.smart?.temperature_c.map { String(format: "%.1f °C", $0) } ?? "-- °C"
        let hrs = s?.smart?.power_on_hours.map { $0 == 1 ? "1 hr" : "\($0) hrs" } ?? "--"
        let cyc = s?.smart?.power_cycles.map { $0 == 1 ? "1 cyc" : "\($0) cyc" } ?? "--"
        let errs = s?.smart?.media_errors.map { $0 == 1 ? "1 err" : "\($0) err" } ?? "--"
        let nvmeSummary = "\(s?.smart?.model ?? "--") · \(smartTag) · \(wear) · \(temp) · \(hrs) · \(cyc) · \(errs)"
        ctx.drawText(nvmeSummary, xPt: Float(volRect.minX + 16), yPt: Float(volRect.minY + 46),
                     role: .mono, sizePt: 11.5, ink: ctx.ink(.secondary),
                     maxWidthPt: width - 32, clipPt: clip, layer: .cards)

        ctx.addLine(
            from: CGPoint(x: volRect.minX + 16, y: volRect.minY + 72),
            to: CGPoint(x: volRect.maxX - 16, y: volRect.minY + 72),
            widthPt: 0.75,
            color: pal.border,
            clipPt: clip,
            layer: .cards
        )

        if vols.isEmpty {
            ctx.drawText(
                inv?.other_local_volumes == nil ? "Volume inventory unavailable." : "No additional local volumes mounted.",
                xPt: Float(volRect.minX + 16),
                yPt: Float(volRect.minY + 88),
                role: .regular,
                sizePt: 12,
                ink: ctx.ink(.secondary),
                clipPt: clip,
                layer: .cards
            )
        } else {
            for (i, v) in vols.enumerated() {
                let ry = volRect.minY + 86 + CGFloat(i) * 26
                ctx.drawText(v.mount ?? "--", xPt: Float(volRect.minX + 16), yPt: Float(ry), role: .mono, sizePt: 12,
                             ink: ctx.ink(.primary), maxWidthPt: width * 0.52, clipPt: clip, layer: .cards)
                ctx.drawLabel(
                    "\(MonitorFormat.bytes(v.available_bytes)) free / \(MonitorFormat.bytes(v.total_bytes))",
                    in: CGRect(x: volRect.minX + width * 0.52, y: ry - 1, width: width * 0.48 - 16, height: 18),
                    role: .mono,
                    sizePt: 12,
                    ink: ctx.ink(.secondary),
                    alignment: .trailing,
                    clipPt: clip,
                    layer: .cards
                )
            }
        }
        return volY + volH
    }
}
