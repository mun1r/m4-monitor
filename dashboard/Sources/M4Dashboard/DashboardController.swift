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
    private(set) var snapshot: MonitorSnapshot?
    private(set) var errorMessage: String?
    private var powerError: String?
    private var cpuTimes: [Date] = []
    private var netTimes: [Date] = []
    private(set) var lastSample: Date?
    private var pauseGeneration: UInt = 0
    var onUpdate: (() -> Void)?
    private(set) var paused = false {
        didSet { if paused { pauseGeneration &+= 1 } }
    }

    private var cpuHistory: [Float] = []
    private var downHistory: [Float] = []
    private var upHistory: [Float] = []

    private static let nullAssertionID = IOPMAssertionID(kIOPMNullAssertionID)
    private var assertionID: IOPMAssertionID = DashboardController.nullAssertionID
    private var keepAwakeActive: Bool = false

    private let headerHeightPt: CGFloat = 82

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

    func togglePause() {
        paused.toggle()
        onUpdate?()
        canvasView?.requestRender(immediateWake: true)
        if !paused { pollNow() }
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
            case .failure(let err):
                self.errorMessage = err.localizedDescription
            }
            self.onUpdate?()
            self.canvasView?.requestRender(immediateWake: true)
        }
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
        let a = tabBar.step(dt: dt, reduceMotion: reduceMotion)
        scrollY.viewportExtent = Float(max(1, viewportPt.height - headerHeightPt))
        scrollY.contentExtent = max(scrollY.viewportExtent, lastContentHeight)
        let b = scrollY.step(dt: dt, reduceMotion: reduceMotion)
        return a || b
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
            togglePause()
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
            togglePause()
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
                endY = drawInventory(into: ctx, x: pad, y: startY, width: innerW, clip: contentRect)
            } else {
                endY = drawOverview(into: ctx, x: pad, y: startY, width: innerW, clip: contentRect)
            }
            let totalH = (endY - startY) + 28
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

        // Left: title & hardware subtitle (shifted right of macOS traffic lights)
        let titleX: Float = 84
        ctx.drawText("Nadi", xPt: titleX, yPt: 18, role: .semibold, sizePt: 15,
                     ink: ctx.ink(.primary), layer: .glassChrome)

        let subtitle: String
        if let err = powerError ?? errorMessage {
            let age = lastSample.map { "Last sample \(max(0, Int(-$0.timeIntervalSinceNow)))s ago" } ?? ""
            subtitle = age.isEmpty ? err : age + " · " + err
        } else if let s = snapshot {
            let chip = s.chip ?? (s.model ?? "System")
            let os = s.macos_version.map { "macOS \($0)" } ?? "Live"
            let up = MonitorFormat.uptime(s.uptime_seconds)
            let load = MonitorFormat.loadAvg(s.load_average)
            subtitle = "\(chip) · \(os) · up \(up) · load \(load)"
        } else {
            subtitle = "Waiting for the first sample…"
        }
        ctx.drawText(subtitle, xPt: 24, yPt: 54, role: .mono, sizePt: 11.5,
                     ink: (powerError ?? errorMessage) != nil ? ctx.ink(.warn) : ctx.ink(.secondary),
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

        // Active alert badges (right side of subtitle row)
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
                let r = CGRect(x: bx, y: 52, width: tw, height: 18)
                ctx.addRect(r, radiusPt: 9, fill: col, layer: .glassChrome)
                ctx.drawLabel(text, in: r, role: .semibold, sizePt: 11,
                              ink: ctx.ink(.primary, on: .filled(col)),
                              alignment: .center, layer: .glassChrome)
                bx -= 8
            }
        }
    }

    // MARK: - Overview Tab

    private func drawOverview(into ctx: RenderContext, x: CGFloat, y: CGFloat, width: CGFloat, clip: CGRect) -> CGFloat {
        let pal = ctx.palette
        let gap: CGFloat = 14
        var curY = y
        let s = snapshot

        // 1. KPI Strip (4 equal cards)
        let kpiCount = 4
        let kpiW = (width - gap * CGFloat(kpiCount - 1)) / CGFloat(kpiCount)
        let kpiH: CGFloat = 88

        // CPU KPI
        let cpuVal = s?.cpu_percent
        let cpuSub: String = {
            if let p = s?.cpu_p_percent, let e = s?.cpu_e_percent {
                return String(format: "P %.0f%% · E %.0f%%", p, e)
            }
            return s?.logical_cpus.map { "\($0) cores" } ?? "--"
        }()
        drawKPICard(
            into: ctx,
            rect: CGRect(x: x, y: curY, width: kpiW, height: kpiH),
            title: "CPU",
            meta: cpuSub,
            value: MonitorFormat.percent(cpuVal),
            progress: cpuVal.map { Float(max(0, min(1, $0 / 100.0))) },
            barColor: pal.accent,
            clip: clip
        )

        // GPU KPI
        let gpuVal = s?.gpu_percent
        let gpuSub = "Activity"
        drawKPICard(
            into: ctx,
            rect: CGRect(x: x + (kpiW + gap), y: curY, width: kpiW, height: kpiH),
            title: "GPU",
            meta: gpuSub,
            value: MonitorFormat.percent(gpuVal),
            progress: gpuVal.map { Float(max(0, min(1, $0 / 100.0))) },
            barColor: SIMD4<Float>(0.31, 0.66, 0.54, 1.0),
            clip: clip
        )

        // Memory KPI
        let memRatio: Float? = {
            guard let u = s?.memory_used_bytes, let t = s?.memory_total_bytes, t > 0 else { return nil }
            return Float(max(0, min(1, Double(u) / Double(t))))
        }()
        let memColor: SIMD4<Float> = {
            let lv = s?.memory_pressure_level ?? 1
            if lv >= 4 { return pal.danger }
            if lv >= 2 { return pal.warn }
            return pal.accent
        }()
        drawKPICard(
            into: ctx,
            rect: CGRect(x: x + (kpiW + gap) * 2, y: curY, width: kpiW, height: kpiH),
            title: "MEMORY",
            meta: s?.memory_pressure ?? "--",
            metaColor: memColor,
            value: MonitorFormat.memPair(used: s?.memory_used_bytes, total: s?.memory_total_bytes),
            progress: memRatio,
            barColor: memColor,
            clip: clip
        )

        // System KPI
        let thermalStr = s?.thermal_state ?? "--"
        let thermCol: SIMD4<Float> = {
            if thermalStr == "Critical" || thermalStr == "Serious" { return pal.danger }
            if thermalStr == "Fair" { return pal.warn }
            return pal.good
        }()
        let systemMeta = s?.processes.map { $0 == 1 ? "1 process" : "\($0) processes" } ?? ""
        let lpmStr = s?.low_power_mode.map { $0 ? "Low Power On" : "Low Power Off" } ?? "Low Power --"
        let pwrStr = s?.power_source ?? "--"
        drawKPICard(
            into: ctx,
            rect: CGRect(x: x + (kpiW + gap) * 3, y: curY, width: kpiW, height: kpiH),
            title: "SYSTEM",
            meta: systemMeta,
            value: thermalStr,
            valueColor: thermalStr == "Nominal" ? pal.textPrimary : thermCol,
            footer: "\(pwrStr) · \(lpmStr)",
            clip: clip
        )

        curY += kpiH + gap

        // 2. Two-column body (Left 7/12, Right 5/12)
        let leftW = floor((width - gap) * 0.58)
        let rightW = width - gap - leftW
        let leftX = x
        let rightX = x + leftW + gap

        var leftY = curY
        let coreColumns = max(1, Int((leftW - 24) / 78))
        let count = snapshot?.cpu_cores?.count ?? 0
        let extraRows = max(0, (count + coreColumns - 1) / coreColumns - 2)
        let cpuHeight = 220 + CGFloat(extraRows) * 38
        leftY += drawCPUCard(into: ctx, rect: CGRect(x: leftX, y: leftY, width: leftW, height: cpuHeight), clip: clip) + gap
        leftY += drawMemoryCard(into: ctx, rect: CGRect(x: leftX, y: leftY, width: leftW, height: 156), clip: clip) + gap
        leftY += drawGPUCard(into: ctx, rect: CGRect(x: leftX, y: leftY, width: leftW, height: 122), clip: clip)

        var rightY = curY
        rightY += drawNetworkCard(into: ctx, rect: CGRect(x: rightX, y: rightY, width: rightW, height: 220), clip: clip) + gap
        rightY += drawDiskCard(into: ctx, rect: CGRect(x: rightX, y: rightY, width: rightW, height: 182), clip: clip) + gap
        rightY += drawCoolingCard(into: ctx, rect: CGRect(x: rightX, y: rightY, width: rightW, height: 96), clip: clip)

        return max(leftY, rightY)
    }

    private func drawCard(into ctx: RenderContext, rect: CGRect, title: String, rightMeta: String? = nil, rightColor: SIMD4<Float>? = nil, sourceHelp: String? = nil, clip: CGRect) {
        let pal = ctx.palette
        ctx.addRect(rect, radiusPt: ctx.themeRadius(14), fill: pal.surface, border: pal.border, borderWidthPt: 0.75, clipPt: clip, layer: .cards)
        ctx.drawText(title, xPt: Float(rect.minX + 16), yPt: Float(rect.minY + 14), role: .semibold, sizePt: 13,
                     ink: ctx.ink(.primary), clipPt: clip, layer: .cards)
        if let help = sourceHelp {
            let heading = CGRect(x: rect.minX + 16, y: rect.minY + 10,
                                 width: ctx.measureWidth(title, role: .semibold, sizePt: 13), height: 24)
            ctx.registerHit(HitRegion(id: "source.\(title)", rectPt: heading, clipRectPt: clip,
                                      role: .staticText, label: title, help: help, isInteractive: false))
        }
        if let meta = rightMeta {
            let metaRect = CGRect(x: rect.minX + 16, y: rect.minY + 12, width: rect.width - 32, height: 18)
            ctx.drawLabel(meta, in: metaRect, role: .mono, sizePt: 11.5,
                          ink: rightColor.map { .solid($0) } ?? ctx.ink(.secondary),
                          alignment: .trailing, clipPt: clip, layer: .cards)
        }
    }

    private func drawKPICard(
        into ctx: RenderContext,
        rect: CGRect,
        title: String,
        meta: String,
        metaColor: SIMD4<Float>? = nil,
        value: String,
        valueColor: SIMD4<Float>? = nil,
        progress: Float? = nil,
        barColor: SIMD4<Float>? = nil,
        footer: String? = nil,
        clip: CGRect
    ) {
        let pal = ctx.palette
        ctx.addRect(rect, radiusPt: ctx.themeRadius(14), fill: pal.surface, border: pal.border, borderWidthPt: 0.75, clipPt: clip, layer: .cards)
        ctx.drawText(title, xPt: Float(rect.minX + 16), yPt: Float(rect.minY + 13), role: .semibold, sizePt: 11,
                     trackingPt: 0.35, ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
        let metaOffset = 24 + ctx.measureWidth(title, role: .semibold, sizePt: 11, trackingPt: 0.35)
        ctx.drawLabel(meta, in: CGRect(x: rect.minX + metaOffset, y: rect.minY + 11, width: rect.width - metaOffset - 16, height: 16),
                      role: .mono, sizePt: 11.5, ink: metaColor.map { .solid($0) } ?? ctx.ink(.secondary),
                      alignment: .trailing, clipPt: clip, layer: .cards)
        let width = ctx.measureWidth(value, role: .monoMedium, sizePt: 22)
        let valueSize: CGFloat = max(14, min(22, 22 * (rect.width - 32) / max(width, 1)))
        ctx.drawText(value, xPt: Float(rect.minX + 16), yPt: Float(rect.minY + 33), role: .monoMedium, sizePt: valueSize,
                     ink: valueColor.map { .solid($0) } ?? ctx.ink(.primary),
                     maxWidthPt: rect.width - 32, clipPt: clip, layer: .cards)
        if let p = progress, let col = barColor {
            drawBar(into: ctx, rect: CGRect(x: rect.minX + 16, y: rect.maxY - 16, width: rect.width - 32, height: 6),
                    ratio: p, color: col, clip: clip)
        } else if let foot = footer {
            ctx.drawText(foot, xPt: Float(rect.minX + 16), yPt: Float(rect.maxY - 21), role: .mono, sizePt: 11.5,
                         ink: ctx.ink(.secondary), maxWidthPt: rect.width - 32, clipPt: clip, layer: .cards)
        }
    }

    private func drawBar(into ctx: RenderContext, rect: CGRect, ratio: Float, color: SIMD4<Float>, clip: CGRect) {
        let pal = ctx.palette
        let r = Float(rect.height * 0.5)
        ctx.addRect(rect, radiusPt: r, fill: pal.surfaceSubtle, clipPt: clip, layer: .cards)
        let clamped = max(0, min(1, ratio))
        if clamped >= 0.005 {
            let fillW = max(rect.height, rect.width * CGFloat(clamped))
            ctx.addRect(CGRect(x: rect.minX, y: rect.minY, width: min(rect.width, fillW), height: rect.height),
                        radiusPt: r, fill: color, clipPt: clip, layer: .cards)
        }
    }

    // Reserve space inside the existing card so labels never cover the trace.
    private func chartAxes(_ ctx: RenderContext, card: CGRect, top: String,
                           times: [Date], clip: CGRect) -> CGRect {
        let gutter = ceil(ctx.measureWidth(top, role: .mono, sizePt: 11)) + 8
        let plot = CGRect(x: card.minX + 16 + gutter, y: card.minY + 40,
                          width: card.width - 32 - gutter, height: 72)
        func tick(_ text: String, _ x: CGFloat, _ y: CGFloat, anchor: CGFloat) {
            let w = ctx.measureWidth(text, role: .mono, sizePt: 11)
            ctx.drawText(text, xPt: Float(x - w * anchor), yPt: Float(y), role: .mono,
                         sizePt: 11, ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
        }
        tick(top, plot.minX - 8, plot.minY, anchor: 1)
        tick("0", plot.minX - 8, plot.maxY - 14, anchor: 1)
        let duration = span(times)
        let y = plot.maxY + 4
        if duration > 0 { tick("−\(duration)s", plot.minX, y, anchor: 0) }
        if duration > 1 && plot.width >= 160 {
            tick("−\(duration / 2)s", plot.midX, y, anchor: 0.5)
        }
        if !times.isEmpty {
            tick(paused || errorMessage != nil ? "Last" : "Now", plot.maxX, y, anchor: 1)
        }
        return plot
    }

    private func drawCPUCard(into ctx: RenderContext, rect: CGRect, clip: CGRect) -> CGFloat {
        let pal = ctx.palette
        drawCard(into: ctx, rect: rect, title: "CPU History & Clusters", rightMeta: "\(cpuHistory.count) samples · \(span(cpuTimes))s", clip: clip)

        let chartRect = chartAxes(ctx, card: rect, top: "100%", times: cpuTimes, clip: clip)
        ctx.addRect(chartRect, radiusPt: 8, fill: pal.surfaceSubtle, clipPt: clip, layer: .cards)
        for frac in [0.25, 0.5, 0.75] {
            let gy = chartRect.minY + chartRect.height * CGFloat(frac)
            ctx.addLine(from: CGPoint(x: chartRect.minX, y: gy), to: CGPoint(x: chartRect.maxX, y: gy),
                        widthPt: 0.5, color: pal.border, clipPt: clip, layer: .cards)
        }
        if cpuHistory.count >= 2 {
            ctx.addSparkline(
                values: cpuHistory,
                in: chartRect.insetBy(dx: 2, dy: 4),
                minValue: 0, maxValue: 100, widthPt: 2.0,
                color: pal.accent,
                fillTopColor: SIMD4<Float>(pal.accent.x, pal.accent.y, pal.accent.z, 0.25),
                fillBottomColor: SIMD4<Float>(pal.accent.x, pal.accent.y, pal.accent.z, 0.02),
                clipPt: clip, layer: .cards
            )
        }


        // Grow the card on narrow displays and higher core counts.
        let cores = snapshot?.cpu_cores ?? []
        if !cores.isEmpty {
            let cols = min(max(1, Int((rect.width - 24) / 78)), (cores.count + 1) / 2)
            let cg: CGFloat = 8
            let cellW = (rect.width - 32 - cg * CGFloat(cols - 1)) / CGFloat(cols)
            let cellH: CGFloat = 30
            let gridTop = chartRect.maxY + 26
            for (idx, c) in cores.enumerated() {
                let row = idx / cols
                let col = idx % cols
                let cr = CGRect(x: rect.minX + 16 + CGFloat(col) * (cellW + cg),
                                y: gridTop + CGFloat(row) * (cellH + 8),
                                width: cellW, height: cellH)
                ctx.addRect(cr, radiusPt: 6, fill: pal.surfaceSubtle, clipPt: clip, layer: .cards)
                let kindTag = (c.kind == "P" || c.kind == "E") ? "\(c.kind!)\(c.id ?? idx)" : "C\(c.id ?? idx)"
                let pct = c.percent ?? 0
                ctx.drawText(kindTag, xPt: Float(cr.minX + 6), yPt: Float(cr.minY + 4), role: .mono, sizePt: 11.5,
                             ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
                ctx.drawLabel(c.percent == nil ? "--" : String(format: "%.0f%%", pct),
                              in: CGRect(x: cr.minX + 6, y: cr.minY + 3, width: cr.width - 12, height: 14),
                              role: .mono, sizePt: 11.5, ink: ctx.ink(.primary), alignment: .trailing,
                              clipPt: clip, layer: .cards)
                let barCol = (c.kind == "E") ? SIMD4<Float>(0.31, 0.66, 0.54, 1.0) : pal.accent
                drawBar(into: ctx, rect: CGRect(x: cr.minX + 6, y: cr.maxY - 8, width: cr.width - 12, height: 4),
                        ratio: pct.rounded() >= 1 ? Float(max(0, min(1, pct / 100.0))) : 0, color: barCol, clip: clip)
            }
        }
        return rect.height
    }

    private func drawMemoryCard(into ctx: RenderContext, rect: CGRect, clip: CGRect) -> CGFloat {
        let pal = ctx.palette
        let s = snapshot
        let swapText = MonitorFormat.swap(used: s?.swap_used_bytes, total: s?.swap_total_bytes)
        drawCard(into: ctx, rect: rect, title: "Memory Breakdown", rightMeta: swapText, clip: clip)

        let total = Double(max(1, s?.memory_total_bytes ?? 1))
        let app = Double(max(0, s?.memory_app_bytes ?? 0))
        let wired = Double(max(0, s?.memory_wired_bytes ?? 0))
        let comp = Double(max(0, s?.memory_compressed_bytes ?? 0))
        let cache = Double(max(0, s?.memory_cache_bytes ?? 0))

        let barRect = CGRect(x: rect.minX + 16, y: rect.minY + 44, width: rect.width - 32, height: 12)
        ctx.addRect(barRect, radiusPt: 6, fill: pal.surfaceSubtle, clipPt: clip, layer: .cards)

        let segs: [(Double, SIMD4<Float>)] = [
            (app, pal.accent),
            (wired, SIMD4<Float>(0.31, 0.66, 0.54, 1.0)),
            (comp, pal.warn),
            (cache, SIMD4<Float>(0.55, 0.48, 0.78, 1.0))
        ]
        var segX = barRect.minX
        for (val, col) in segs where val > 0 {
            let w = min(barRect.maxX - segX, barRect.width * CGFloat(val / total))
            if w > 1 {
                ctx.addRect(CGRect(x: segX, y: barRect.minY, width: w, height: barRect.height),
                            radiusPt: 2, fill: col, clipPt: clip, layer: .cards)
                segX += w
            }
        }

        let items: [(String, String, SIMD4<Float>)] = [
            ("App", MonitorFormat.bytes(s?.memory_app_bytes), pal.accent),
            ("Wired", MonitorFormat.bytes(s?.memory_wired_bytes), SIMD4<Float>(0.31, 0.66, 0.54, 1.0)),
            ("Compressed", MonitorFormat.bytes(s?.memory_compressed_bytes), pal.warn),
            ("Cached", MonitorFormat.bytes(s?.memory_cache_bytes), SIMD4<Float>(0.55, 0.48, 0.78, 1.0))
        ]
        let colW = (rect.width - 32) / 4
        for (i, item) in items.enumerated() {
            let cx = rect.minX + 16 + CGFloat(i) * colW
            let cy = barRect.maxY + 16
            ctx.addRect(CGRect(x: cx, y: cy + 3, width: 8, height: 8), radiusPt: 2, fill: item.2, clipPt: clip, layer: .cards)
            ctx.drawText(item.0, xPt: Float(cx + 13), yPt: Float(cy), role: .regular, sizePt: 12,
                         ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
            ctx.drawText(item.1, xPt: Float(cx), yPt: Float(cy + 18), role: .monoMedium, sizePt: 12.5,
                         ink: ctx.ink(.primary), clipPt: clip, layer: .cards)
        }

        let divY = rect.maxY - 34
        ctx.addLine(from: CGPoint(x: rect.minX + 16, y: divY), to: CGPoint(x: rect.maxX - 16, y: divY),
                    widthPt: 0.75, color: pal.border, clipPt: clip, layer: .cards)
        let vmLine = "Pageouts \(MonitorFormat.count(s?.vm_pageouts)) · Compressions \(MonitorFormat.count(s?.vm_compressions)) · Decompressions \(MonitorFormat.count(s?.vm_decompressions))"
        ctx.drawText(vmLine, xPt: Float(rect.minX + 16), yPt: Float(divY + 10), role: .mono, sizePt: 11.5,
                     ink: ctx.ink(.secondary), maxWidthPt: rect.width - 32, clipPt: clip, layer: .cards)
        return rect.height
    }

    private func drawGPUCard(into ctx: RenderContext, rect: CGRect, clip: CGRect) -> CGFloat {
        let pal = ctx.palette
        let s = snapshot
        drawCard(into: ctx, rect: rect, title: "GPU Activity", sourceHelp: "GPU utilization from IOAccelerator", clip: clip)
        let rows: [(String, Double?, SIMD4<Float>)] = [
            ("Device", s?.gpu_percent, SIMD4<Float>(0.31, 0.66, 0.54, 1.0)),
            ("Renderer", s?.gpu_renderer_percent, pal.accent),
            ("Tiler", s?.gpu_tiler_percent, SIMD4<Float>(0.55, 0.48, 0.78, 1.0))
        ]
        for (i, row) in rows.enumerated() {
            let ry = rect.minY + 44 + CGFloat(i) * 24
            ctx.drawText(row.0, xPt: Float(rect.minX + 16), yPt: Float(ry), role: .regular, sizePt: 12,
                         ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
            let barR = CGRect(x: rect.minX + 94, y: ry + 5, width: rect.width - 170, height: 6)
            drawBar(into: ctx, rect: barR, ratio: Float((row.1 ?? 0) / 100.0), color: row.2, clip: clip)
            ctx.drawLabel(MonitorFormat.percent(row.1),
                          in: CGRect(x: rect.maxX - 70, y: ry - 1, width: 54, height: 18),
                          role: .mono, sizePt: 12, ink: ctx.ink(.primary), alignment: .trailing,
                          clipPt: clip, layer: .cards)
        }
        return rect.height
    }

    private func drawNetworkCard(into ctx: RenderContext, rect: CGRect, clip: CGRect) -> CGFloat {
        let pal = ctx.palette
        let s = snapshot
        let upColor = SIMD4<Float>(0.31, 0.66, 0.54, 1.0)
        drawCard(into: ctx, rect: rect, title: "Network", clip: clip)

        let upText = "↑ \(MonitorFormat.rate(s?.network_up_bps))"
        let downText = "↓ \(MonitorFormat.rate(s?.network_down_bps))"
        let upW = CGFloat(ctx.measureWidth(upText, role: .mono, sizePt: 11.5))
        let downW = CGFloat(ctx.measureWidth(downText, role: .mono, sizePt: 11.5))
        let upX = rect.maxX - 16 - upW
        let downX = upX - 12 - downW
        let legY = Float(rect.minY + 14)
        ctx.drawText(downText, xPt: Float(downX), yPt: legY, role: .mono, sizePt: 11.5,
                     ink: .solid(pal.accent), clipPt: clip, layer: .cards)
        ctx.drawText(upText, xPt: Float(upX), yPt: legY, role: .mono, sizePt: 11.5,
                     ink: .solid(upColor), clipPt: clip, layer: .cards)

        let peak = max(1.0, (downHistory.max() ?? 0), (upHistory.max() ?? 0))
        let chartRect = chartAxes(ctx, card: rect, top: String(format: "%.1f MiB/s", peak),
                                  times: netTimes, clip: clip)
        ctx.addRect(chartRect, radiusPt: 8, fill: pal.surfaceSubtle, clipPt: clip, layer: .cards)
        if downHistory.count >= 2 {
            ctx.addSparkline(
                values: downHistory,
                in: chartRect.insetBy(dx: 2, dy: 4),
                minValue: 0, maxValue: peak, widthPt: 1.8,
                color: pal.accent,
                fillTopColor: SIMD4<Float>(pal.accent.x, pal.accent.y, pal.accent.z, 0.22),
                fillBottomColor: SIMD4<Float>(pal.accent.x, pal.accent.y, pal.accent.z, 0.02),
                clipPt: clip, layer: .cards
            )
        }
        if upHistory.count >= 2 {
            ctx.addSparkline(
                values: upHistory,
                in: chartRect.insetBy(dx: 2, dy: 4),
                minValue: 0, maxValue: peak, widthPt: 1.5,
                color: upColor,
                clipPt: clip, layer: .cards
            )
        }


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
        let sessStr = "Session ↓ \(MonitorFormat.bytes(s?.network_session_down_bytes)) · ↑ \(MonitorFormat.bytes(s?.network_session_up_bytes))"

        let lines: [(String, String)] = [("Ethernet", ethStr), ("Wi-Fi", wifiStr), ("Total", sessStr)]
        for (i, row) in lines.enumerated() {
            let ly = chartRect.maxY + 26 + CGFloat(i) * 22
            ctx.drawText(row.0, xPt: Float(rect.minX + 16), yPt: Float(ly), role: .regular, sizePt: 12,
                         ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
            ctx.drawLabel(row.1, in: CGRect(x: rect.minX + 76, y: ly - 1, width: rect.width - 92, height: 18),
                          role: .mono, sizePt: 11.5, ink: ctx.ink(.primary), alignment: .trailing,
                          clipPt: clip, layer: .cards)
        }
        return rect.height
    }

    private func drawDiskCard(into ctx: RenderContext, rect: CGRect, clip: CGRect) -> CGFloat {
        let pal = ctx.palette
        let s = snapshot
        let smartOk = s?.smart?.status_ok
        let smartTag = smartOk == true ? "SMART OK" : (smartOk == false ? "SMART WARN" : "SMART --")
        let smartCol = smartOk == true ? pal.good : (smartOk == false ? pal.danger : pal.textMuted)
        drawCard(into: ctx, rect: rect, title: "Disk & NVMe SMART", rightMeta: smartTag, rightColor: smartCol, clip: clip)

        let used = s?.root_statvfs_used_bytes
        let total = s?.root_statvfs_total_bytes
        let ratio: Float = {
            guard let u = used, let t = total, t > 0 else { return 0 }
            return Float(max(0, min(1, Double(u) / Double(t))))
        }()
        let capCol = ratio >= 0.90 ? pal.danger : (ratio >= 0.75 ? pal.warn : pal.accent)
        ctx.drawText("Root (/)", xPt: Float(rect.minX + 16), yPt: Float(rect.minY + 40), role: .regular, sizePt: 12,
                     ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
        ctx.drawLabel("\(MonitorFormat.bytes(used)) / \(MonitorFormat.bytes(total))",
                      in: CGRect(x: rect.minX + 90, y: rect.minY + 38, width: rect.width - 106, height: 18),
                      role: .mono, sizePt: 12, ink: ctx.ink(.primary), alignment: .trailing,
                      clipPt: clip, layer: .cards)
        drawBar(into: ctx, rect: CGRect(x: rect.minX + 16, y: rect.minY + 62, width: rect.width - 32, height: 7),
                ratio: ratio, color: capCol, clip: clip)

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
            let gy = rect.minY + 82 + CGFloat(row) * 36
            ctx.drawText(lbl, xPt: Float(gx), yPt: Float(gy), role: .regular, sizePt: 12,
                         ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
            ctx.drawText(val, xPt: Float(gx), yPt: Float(gy + 15), role: .monoMedium, sizePt: 12,
                         ink: ctx.ink(.primary), maxWidthPt: halfW, clipPt: clip, layer: .cards)
        }

        let hours = s?.smart?.power_on_hours.map { $0 == 1 ? "1 hour" : "\($0) hours" } ?? "--"
        let cycles = s?.smart?.power_cycles.map { $0 == 1 ? "1 cycle" : "\($0) cycles" } ?? "--"
        let foot = "\(s?.smart?.model ?? "--") · \(hours) · \(cycles)"
        ctx.drawText(foot, xPt: Float(rect.minX + 16), yPt: Float(rect.maxY - 22), role: .mono, sizePt: 11.5,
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
        drawCard(into: ctx, rect: rect, title: "Cooling & Power", rightMeta: fanMeta, clip: clip)
        let ratio: Float = {
            guard let r = s?.fan_rpm, let m = s?.fan_max_rpm, m > 0 else { return 0 }
            return Float(max(0, min(1, Double(r) / Double(m))))
        }()
        if rect.height < 150 {
            drawBar(into: ctx, rect: CGRect(x: rect.minX + 16, y: rect.minY + 44, width: rect.width - 32, height: 7),
                    ratio: ratio, color: pal.accent, clip: clip)
            let rating = s?.adapter_rating_w.map { " (\($0)W rated)" } ?? ""
            ctx.drawText("Source: \(s?.power_source ?? "--")\(rating)", xPt: Float(rect.minX + 16), yPt: Float(rect.maxY - 26),
                         role: .mono, sizePt: 11.5, ink: ctx.ink(.secondary), maxWidthPt: rect.width - 32,
                         clipPt: clip, layer: .cards)
        } else {
            let fanPct: String = {
                guard s?.fan_rpm != nil, let m = s?.fan_max_rpm, m > 0 else { return "--" }
                return String(format: "%.0f%%", ratio * 100)
            }()
            ctx.drawText("Fan Speed", xPt: Float(rect.minX + 16), yPt: Float(rect.minY + 40), role: .regular, sizePt: 12,
                         ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
            ctx.drawLabel(fanPct,
                          in: CGRect(x: rect.minX + 90, y: rect.minY + 38, width: rect.width - 106, height: 18),
                          role: .mono, sizePt: 12, ink: ctx.ink(.primary), alignment: .trailing,
                          clipPt: clip, layer: .cards)
            drawBar(into: ctx, rect: CGRect(x: rect.minX + 16, y: rect.minY + 62, width: rect.width - 32, height: 7),
                    ratio: ratio, color: pal.accent, clip: clip)

            let halfW = (rect.width - 44) * 0.5
            let grid: [(String, String, Int, Int)] = [
                ("Power Source", s?.power_source ?? "--", 0, 0),
                ("Adapter Rating", s?.adapter_rating_w.map { "\($0) W" } ?? "--", 1, 0),
                ("Thermal State", s?.thermal_state ?? "--", 0, 1),
                ("Low Power Mode", s?.low_power_mode.map { $0 ? "On" : "Off" } ?? "--", 1, 1)
            ]
            for (lbl, val, col, row) in grid {
                let gx = rect.minX + 16 + CGFloat(col) * (halfW + 12)
                let gy = rect.minY + 82 + CGFloat(row) * 36
                ctx.drawText(lbl, xPt: Float(gx), yPt: Float(gy), role: .regular, sizePt: 12,
                             ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
                ctx.drawText(val, xPt: Float(gx), yPt: Float(gy + 15), role: .monoMedium, sizePt: 12,
                             ink: ctx.ink(.primary), maxWidthPt: halfW, clipPt: clip, layer: .cards)
            }

            let foot = "Keep Awake: \(keepAwakeActive ? "Active" : "Off")"
            ctx.drawText(foot, xPt: Float(rect.minX + 16), yPt: Float(rect.maxY - 22), role: .mono, sizePt: 11.5,
                         ink: ctx.ink(.secondary), maxWidthPt: rect.width - 32, clipPt: clip, layer: .cards)
        }
        return rect.height
    }

    // MARK: - Inventory Tab

    private func drawInventory(into ctx: RenderContext, x: CGFloat, y: CGFloat, width: CGFloat, clip: CGRect) -> CGFloat {
        let gap: CGFloat = 16
        let halfW = (width - gap) * 0.5
        let inv = snapshot?.inventory

        let s = snapshot
        let specs: [[(String, String)]] = [
            [("Model", s?.model ?? "--"), ("Chip", s?.chip ?? "--"),
             ("Logical CPUs", s?.logical_cpus.map { String($0) } ?? "--"),
             ("Memory", MonitorFormat.bytes(s?.memory_total_bytes))],
            [("macOS", s?.macos_version ?? "--"), ("Uptime", MonitorFormat.uptime(s?.uptime_seconds)),
             ("Processes", s?.processes.map { String($0) } ?? "--"),
             ("Load", MonitorFormat.loadAvg(s?.load_average))]
        ]
        for (column, rows) in specs.enumerated() {
            let left = x + CGFloat(column) * (halfW + gap)
            let card = CGRect(x: left, y: y, width: halfW, height: 156)
            drawCard(into: ctx, rect: card, title: column == 0 ? "Hardware" : "Operating System", clip: clip)
            for (i, row) in rows.enumerated() {
                let top = y + 46 + CGFloat(i) * 26
                ctx.drawText(row.0, xPt: Float(left + 16), yPt: Float(top), role: .regular, sizePt: 12,
                             ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
                ctx.drawLabel(row.1, in: CGRect(x: left + 116, y: top, width: halfW - 132, height: 18),
                              role: .mono, sizePt: 12, ink: ctx.ink(.primary), alignment: .trailing,
                              clipPt: clip, layer: .cards)
            }
        }
        let detailsY = y + 156 + gap
        _ = drawDiskCard(into: ctx, rect: CGRect(x: x, y: detailsY, width: halfW, height: 182), clip: clip)
        _ = drawCoolingCard(into: ctx, rect: CGRect(x: x + halfW + gap, y: detailsY, width: halfW, height: 182), clip: clip)
        let y = detailsY + 182 + gap
        let displays = inv?.displays ?? []
        let dispH = CGFloat(max(130, 56 + displays.count * 26))
        drawCard(into: ctx, rect: CGRect(x: x, y: y, width: halfW, height: dispH), title: "Displays", sourceHelp: "Display modes from CoreGraphics", clip: clip)
        if displays.isEmpty {
            ctx.drawText("No display inventory available.", xPt: Float(x + 16), yPt: Float(y + 48),
                         role: .regular, sizePt: 12, ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
        } else {
            for (i, d) in displays.enumerated() {
                let ry = y + 46 + CGFloat(i) * 26
                let hz = d.refresh_hz.map { String(format: "%.0f Hz", $0) } ?? "--"
                ctx.drawText("Display \(i + 1)", xPt: Float(x + 16), yPt: Float(ry), role: .regular, sizePt: 12,
                             ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
                ctx.drawLabel("\(d.width_px ?? 0) × \(d.height_px ?? 0) px · \(hz)",
                              in: CGRect(x: x + 96, y: ry - 1, width: halfW - 112, height: 18),
                              role: .mono, sizePt: 12, ink: ctx.ink(.primary), alignment: .trailing,
                              clipPt: clip, layer: .cards)
            }
        }

        let netH: CGFloat = max(dispH, 130)
        let nx = x + halfW + gap
        drawCard(into: ctx, rect: CGRect(x: nx, y: y, width: halfW, height: netH), title: "Network & System", clip: clip)
        let dns = inv?.global_dns_servers?.joined(separator: ", ") ?? "--"
        let netRows: [(String, String)] = [
            ("IPv4 Router", inv?.ipv4_router ?? "--"),
            ("DNS Servers", dns),
            ("Open File Objects", inv?.open_file_objects.map { "\($0)" } ?? "--")
        ]
        for (i, row) in netRows.enumerated() {
            let ry = y + 46 + CGFloat(i) * 26
            ctx.drawText(row.0, xPt: Float(nx + 16), yPt: Float(ry), role: .regular, sizePt: 12,
                         ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
            ctx.drawLabel(row.1, in: CGRect(x: nx + 136, y: ry - 1, width: halfW - 152, height: 18),
                          role: .mono, sizePt: 12, ink: ctx.ink(.primary), alignment: .trailing,
                          clipPt: clip, layer: .cards)
        }

        let vols = inv?.other_local_volumes ?? []
        let volY = y + netH + gap
        let volH = CGFloat(max(110, 62 + max(1, vols.count) * 26))
        drawCard(into: ctx, rect: CGRect(x: x, y: volY, width: width, height: volH), title: "Mounted Volumes", sourceHelp: "Other local volumes mounted under /Volumes/", clip: clip)
        if vols.isEmpty {
            ctx.drawText(inv?.other_local_volumes == nil ? "Volume inventory unavailable." : "No additional local volumes mounted.", xPt: Float(x + 16), yPt: Float(volY + 48),
                         role: .regular, sizePt: 12, ink: ctx.ink(.secondary), clipPt: clip, layer: .cards)
        } else {
            for (i, v) in vols.enumerated() {
                let ry = volY + 48 + CGFloat(i) * 26
                ctx.drawText(v.mount ?? "--", xPt: Float(x + 16), yPt: Float(ry), role: .mono, sizePt: 12,
                             ink: ctx.ink(.primary), maxWidthPt: width * 0.5, clipPt: clip, layer: .cards)
                ctx.drawLabel("\(MonitorFormat.bytes(v.available_bytes)) free / \(MonitorFormat.bytes(v.total_bytes))",
                              in: CGRect(x: x + width * 0.5, y: ry - 1, width: width * 0.5 - 16, height: 18),
                              role: .mono, sizePt: 12, ink: ctx.ink(.secondary), alignment: .trailing,
                              clipPt: clip, layer: .cards)
            }
        }
        return volY + volH
    }
}
