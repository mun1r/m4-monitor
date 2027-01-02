import AppKit
import ZeroKitCore
import ZeroKitUI

@MainActor
struct LivingView {
    typealias Color = SIMD4<Float>
    let ctx: RenderContext
    let light: Bool
    let hover: String?
    let focus: String?
    let enabled: Bool
    var layer: RenderLayer = .cards
    var clip: CGRect?

    func rgb(_ hex: Int) -> Color {
        Color(Float(hex >> 16) / 255, Float((hex >> 8) & 255) / 255, Float(hex & 255) / 255, 1)
    }
    var bg: Color { rgb(light ? 0xffffff : 0x111215) }
    var fg: Color { rgb(light ? 0x16191f : 0xf6f6f8) }
    var muted: Color { rgb(light ? 0x575d68 : 0xaaaab5) }
    var red: Color { rgb(light ? 0xbb231d : 0xff8d88) }
    var tones: [Color] {
        let codes = light ? [0x007556, 0x7149c4, 0x985009, 0x195fbd, 0x007556]
                          : [0x75e7c3, 0xc2a0ff, 0xffc587, 0x86c6ff, 0x75e7c3]
        return codes.map { rgb($0) }
    }

    func rect(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat) -> CGRect {
        CGRect(x: x, y: y, width: w, height: h)
    }

    func box(_ r: CGRect, _ color: Color, _ opacity: Float = 1, _ radius: Float = 0) {
        ctx.addRect(r, radiusPt: radius, fill: color, opacity: opacity, clipPt: clip, layer: layer)
    }

    func text(_ s: String, _ r: CGRect, _ size: CGFloat = 12, _ color: Color? = nil,
              _ align: LabelAlignment = .leading, bold: Bool = false) {
        ctx.drawLabel(s, in: r, role: bold ? .semibold : .regular, sizePt: size,
                      ink: .solid(color ?? fg), alignment: align, clipPt: clip, layer: layer)
    }

    func symbol(_ name: String, _ x: CGFloat, _ y: CGFloat, _ color: Color, _ size: CGFloat = 15) {
        ctx.drawSymbol(name, centerXPt: Float(x), centerYPt: Float(y), pointSize: size,
                       ink: .solid(color), clipPt: clip, layer: layer)
    }

    func hit(_ id: String, _ r: CGRect, _ title: String, selected: Bool = false) {
        guard enabled || layer == .overlay else { return }
        ctx.registerHit(HitRegion(id: id, rectPt: r, clipRectPt: clip, label: title,
                                  isSelected: selected, isFocused: focus == id, cursor: .pointingHand))
    }

    func button(_ id: String, _ r: CGRect, _ title: String, _ icon: String) {
        let color = fg
        let pressed = ctx.pressedElementID == id
        box(r, color, pressed ? 0.19 : (hover == id ? 0.12 : 0.055), 12)
        symbol(icon, r.width < 52 ? r.midX : r.minX + 20, r.midY, color)
        if r.width >= 52 { text(title, rect(r.minX + 35, r.minY, r.width - 40, r.height), 13, color) }
        hit(id, r, title)
    }

    func header(_ width: CGFloat, _ data: DashboardData, _ paused: Bool) {
        box(rect(0, 65, width, 1), fg, 0.1)
        symbol("waveform", 99, 33, tones[0], 24)
        text("Nadi", rect(120, 0, 60, 65), 22, fg, bold: true)
        let info = [data.s?.model, data.s?.chip, MonitorFormat.bytes(data.s?.memory_total_bytes)]
            .compactMap { $0 }.joined(separator: "  ·  ")
        let pauseX = width - 205
        text(info, rect(181, 0, pauseX - 181 - 12, 65), 12, muted)
        button("btn.pause", rect(pauseX, 14, 82, 37), paused ? "Lanjut" : "Jeda", paused ? "play.fill" : "pause.fill")
        if paused {
            symbol("arrow.clockwise", width - 93, 32.5, muted, 13)
        } else {
            button("btn.refresh", rect(width - 113, 14, 40, 37), "Segarkan", "arrow.clockwise")
        }
        button("theme", rect(width - 63, 14, 40, 37), "Tema", light ? "sun.max" : "moon")
    }

    // Sample the prototype's polar curves and submit them to ZeroKit's Metal vector pass.
    func bloom(_ r: CGRect, _ item: Metric, _ phase: Double, _ strength: Double) {
        let hue = [163.0, 268, 36, 204, 154][item.rawValue]
        let petals = Double(4 + item.rawValue)
        let scale = Double(r.width) / 420
        let base = scale * (1 + 0.055 * sin(phase * 2))
        // Layer translucent disks for the soft central glow behind the contours.
        let accent = tones[item.rawValue]
        for j in 1...18 {
            let radius = r.width * CGFloat(j) / 39
            let disk = rect(r.midX - radius, r.midY - radius, radius * 2, radius * 2)
            box(disk, accent, light ? 0.005 : 0.012, Float(radius))
        }
        for i in 0..<64 {
            let f = Double(i) / 63
            let c = NSColor(calibratedHue: CGFloat((hue - 23 + 58 * f) / 360), saturation: 0.74,
                            brightness: light ? 0.63 : 1, alpha: 1).usingColorSpace(.sRGB) ?? NSColor.white
            let color = Color(Float(c.redComponent), Float(c.greenComponent), Float(c.blueComponent), 1)
            var points = [CGPoint]()
            points.reserveCapacity(120)
            for j in 0..<120 {
                let a = Double(j) * .pi / 60
                let wave = (0.11 + strength * 0.13) * sin(a * petals + f * 3 + phase * 0.72)
                let drift = 0.09 * cos(3 * a - phase * 0.6 + f) + 0.035 * sin(8 * a + f * 5)
                let radius = base * (50 + 96 * f) * (1 + wave + drift)
                points.append(CGPoint(x: r.midX + CGFloat(radius * cos(a)), y: r.midY + CGFloat(radius * sin(a))))
            }
            ctx.addPolyline(points, widthPt: 0.85, color: color, closed: true,
                            opacity: 0.22 + 0.38 * Float(f), clipPt: r, layer: layer)
        }
    }

    func trace(_ r: CGRect, _ history: DashboardHistory, _ item: Metric, _ cap: Double,
               _ color: Color, filled: Bool = false) {
        let n = history.samples.count
        let spacing = r.width / CGFloat(max(1, n - 1))
        var run: [Float] = []
        for i in 0...n {
            if i < n, let value = history.samples[i][item] {
                run.append(Float(value))
                continue
            }
            guard !run.isEmpty else { continue }
            let x = r.minX + CGFloat(i - run.count) * spacing
            let part = rect(x, r.minY, CGFloat(run.count - 1) * spacing, r.height)
            if run.count == 1 {
                let y = r.maxY - r.height * CGFloat(run[0]) / CGFloat(cap)
                box(rect(x - 2, y - 2, 4, 4), color, 1, 2)
            } else {
                var start = color
                start.w = 0.31
                var end = color
                end.w = 0
                ctx.addSparkline(values: run, in: part, minValue: 0, maxValue: Float(cap),
                                 widthPt: filled ? 2 : 1.4, color: color,
                                 fillTopColor: filled ? start : nil, fillBottomColor: filled ? end : nil,
                                 layer: layer)
            }
            run.removeAll(keepingCapacity: true)
        }
    }

    func metrics(_ r: CGRect, _ history: DashboardHistory, _ selected: Metric, _ limits: [Double]) {
        let titles = ["CPU", "GPU", "Memori", "Unduh", "Kipas"]
        let symbols = ["cpu", "display", "memorychip", "wifi", "fan"]
        let h = min(44, (r.height - 12) / 5)
        box(rect(r.minX, r.midY - h * 2.5, 1, h * 5), fg, 0.1)
        for i in titles.indices {
            guard let item = Metric(rawValue: i) else { continue }
            let row = rect(r.minX + 14, r.midY + CGFloat(i) * h - 2.5 * h, r.width - 14, h)
            let id = String(i + 1)
            let active = item == selected
            let color = tones[i]
            let value = item.format(history.samples.last?[item])
            let pressed = ctx.pressedElementID == id
            if active || hover == id || pressed {
                box(row, color, pressed ? 0.20 : (active ? 0.12 : 0.06), 12)
            }
            if active { box(rect(row.minX, row.midY - 9, 3, 18), color, 1, 1.5) }
            symbol(symbols[i], row.minX + 20, row.midY, color)
            text(titles[i], rect(row.minX + 37, row.minY, 60, h), 13, active ? color : fg, bold: active)
            text(value, row.insetBy(dx: 12, dy: 0), 14, active ? color : fg, .trailing)
            if row.width > 246 {
                let spark = rect(row.minX + 99, row.midY - 12, row.width - 207, 24)
                trace(spark, history, item, limits[i], color)
            }
            hit(id, row, titles[i] + " " + value, selected: active)
        }
    }

    func chart(_ r: CGRect, _ history: DashboardHistory, _ item: Metric, _ cap: Double,
               _ pointer: CGPoint?, _ stale: Bool) {
        let titles = ["Aktivitas CPU", "Aktivitas GPU", "Memori terpakai", "Unduh", "Putaran kipas"]
        let accent = tones[item.rawValue]
        let stats = history.stats(item)
        let y = r.midY - min(94, r.height / 2 - 5)
        let head = rect(r.minX, y, r.width, 19)
        text(titles[item.rawValue], head, 14, accent, bold: true)
        text("\(stats.count) sampel", head, 12, muted, .trailing)
        let (value, unit) = item.display(history.samples.last?[item])
        let slot = r.width * 0.46
        let unitWidth = CGFloat(ctx.measureWidth(unit, role: .regular, sizePt: 16))
        let natural = CGFloat(ctx.measureWidth(value, role: .regular, sizePt: 56))
        let reference = CGFloat(ctx.measureWidth(item == .fan ? "0000" : "00.0", role: .regular, sizePt: 56))
        let font = min(56, 56 * (slot - unitWidth - 8) / max(1, reference, natural))
        let measured = CGFloat(ctx.measureWidth(value, role: .regular, sizePt: font))
        text(value, rect(r.minX, y + 20, slot, 58), font)
        text(unit, rect(r.minX + measured + 3, y + 35, unitWidth + 4, 30), 16, muted)
        for (i, stat) in [stats.average, stats.peak].enumerated() {
            let x = r.minX + slot + CGFloat(i) * r.width * 0.27
            let label = rect(x, y + 27, r.width * 0.27, 20)
            text(i == 0 ? "Rata-rata" : "Puncak", label, 12, muted, .trailing)
            text(item.format(stat), label.offsetBy(dx: 0, dy: 21), r.width < 370 ? 12 : 14, fg, .trailing)
        }
        let plot = rect(r.minX, y + 84, r.width, max(28, 2 * (r.midY - y) - 109))
        for i in 0...3 { box(rect(plot.minX, plot.minY + CGFloat(i) * plot.height / 3, plot.width, 1), fg, 0.09) }
        trace(plot, history, item, cap, accent, filled: true)
        if item == .download { trace(plot, history, .upload, cap, tones[2]) }
        if stats.count == 0 && (item != .download || history.stats(.upload).count == 0) {
            let message = history.samples.isEmpty ? "Menunggu sampel…" : "Data belum tersedia"
            text(message, plot, 12, muted, .center)
        }
        let axis = rect(plot.minX, plot.maxY + 4, r.width, 18)
        if history.span > 0 { text("−\(history.span) dtk", axis, 11, muted) }
        if item == .download {
            text("↓ Unduh", rect(plot.minX, axis.minY, r.width * 0.35, 18), 11, accent, .trailing)
            text("0–" + item.format(cap), axis, 11, muted, .center)
            text("↑ Unggah", rect(plot.minX + r.width * 0.65, axis.minY, r.width * 0.35, 18), 11, tones[2])
        } else {
            text("0 – " + item.format(cap), axis, 11, muted, .center)
        }
        text(stale ? "Terakhir" : "Kini", axis, 11, muted, .trailing)
        guard let pointer, plot.contains(pointer), !history.samples.isEmpty else { return }
        let fraction = (pointer.x - plot.minX) / plot.width
        let index = Int((fraction * CGFloat(history.samples.count - 1)).rounded())
        let sample = history.samples[index]
        var tip = sample.time.formatted(date: .omitted, time: .standard) + " · " + item.format(sample[item])
        if item == .download { tip += " ↑ " + Metric.upload.format(sample[.upload]) }
        let width = min(plot.width, CGFloat(ctx.measureWidth(tip, role: .regular, sizePt: 12)) + 22)
        let sampleX = plot.minX + plot.width * CGFloat(index) / CGFloat(max(1, history.samples.count - 1))
        let x = max(plot.minX, min(sampleX - width / 2, plot.maxX - width))
        let nearTop = (sample[item] ?? 0) > cap / 2
        let bubble = rect(x, nearTop ? plot.maxY - 27 : plot.minY, width, 27)
        var overlay = self
        overlay.layer = .cardOverlays
        overlay.box(rect(sampleX, plot.minY, 1, plot.height), muted, 0.45)
        if let reading = sample[item] {
            let sampleY = plot.maxY - plot.height * CGFloat(reading / cap)
            overlay.box(rect(sampleX - 4, sampleY - 4, 8, 8), bg, 1, 4)
            overlay.box(rect(sampleX - 2.5, sampleY - 2.5, 5, 5), accent, 1, 2.5)
        }
        overlay.box(bubble, fg, 1, 8)
        overlay.text(tip, bubble, 12, bg, .center)
    }

    func cores(_ r: CGRect, _ data: DashboardData, _ rows: Int) {
        box(rect(0, r.minY, r.width, 1), fg, 0.1)
        box(rect(0, r.maxY, r.width, 1), fg, 0.1)
        let s = data.s
        let list = s?.cpu_cores ?? []
        let title = rect(24, r.midY - 20, 150, 20)
        text("CPU · \(s?.logical_cpus ?? list.count) inti", title, 14, fg, bold: true)
        let split = "E " + MonitorFormat.percent(s?.cpu_e_percent) + "   P " + MonitorFormat.percent(s?.cpu_p_percent)
        text(split, title.offsetBy(dx: 0, dy: 21), 12, muted)
        let cols = max(1, (list.count + rows - 1) / rows)
        let width = (r.width - 190) / CGFloat(cols)
        let height = (r.height - 8) / CGFloat(rows)
        for (i, core) in list.enumerated() {
            let x = 166 + CGFloat(i % cols) * width
            let y = r.minY + 4 + height * (CGFloat(i / cols) + 0.5)
            let label = "\(core.kind ?? "C")\(core.id ?? i)"
            text(label, rect(x, y - 23, width, 16), 11, muted, .center)
            let track = rect(x + 4, y - 2, width - 8, 4)
            box(track, fg, 0.1, 2)
            let ratio = max(0, min(1, (core.percent ?? 0) / 100))
            box(rect(track.minX, track.minY, track.width * CGFloat(ratio), 4), core.kind == "E" ? tones[0] : tones[3], 1, 2)
            let value = core.percent.map { String(format: "%.0f%%", $0) } ?? "—"
            text(value, rect(x, y + 6, width, 16), 12, fg, .center)
        }
    }

    func groups(_ r: CGRect, _ data: DashboardData, _ pointer: CGPoint?) {
        let w = r.width / 4
        let s = data.s
        let margin: CGFloat = w < 240 ? 13 : 24
        let h = (r.height - 50) / 5
        for (i, rows) in data.summaries.enumerated() {
            let left = CGFloat(i) * w
            let x = left + margin
            let width = w - margin * 2
            if i > 0 { box(rect(left, r.minY + 17, 1, r.height - 34), fg, 0.1) }
            let title = DashboardData.names[i]
            let head = rect(x, r.minY + 9, width, 32)
            let id = "panel.\(i)"
            if hover == id || ctx.pressedElementID == id {
                box(head.insetBy(dx: -5, dy: 0), fg, ctx.pressedElementID == id ? 0.13 : 0.06, 8)
            }
            hit(id, head, title)
            symbol(["memorychip", "wifi", "internaldrive", "fan"][i], x + 9, head.midY, muted)
            text(title, rect(x + 25, head.minY, width - 40, 32), 14, fg, bold: true)
            symbol("chevron.right", head.maxX - 6, head.midY, muted, 12)
            for (j, row) in rows.enumerated() {
                let offset = j > 0 && i != 1 ? 1 : 0
                let y = r.minY + 42 + CGFloat(j + offset) * h
                let size: CGFloat = w < 245 ? 11 : 12
                let labelW = min(width * 0.48, CGFloat(ctx.measureWidth(row.0, role: .regular, sizePt: size)) + 5)
                text(row.0, rect(x, y, labelW, h), size, muted)
                var color = fg
                if row.0 == "SMART" { color = data.smart == "Waspada" ? red : (data.smart == "OK" ? tones[0] : muted) }
                if row.0 == "Tekanan", let level = s?.memory_pressure_level { color = level >= 2 ? red : tones[0] }
                if row.0 == "Termal", s?.thermal_state != nil { color = data.thermal == "Nominal" ? tones[0] : red }
                text(row.1, rect(x + labelW, y, width - labelW, h), size, color, .trailing)
            }
            if i == 1 { continue }
            let y = r.minY + 42 + 1.5 * h - 3
            box(rect(x, y, width, 6), fg, 0.11, 3)
            let values: [Int64?]
            let total: Int64?
            switch i {
            case 0:
                values = data.memorySegments
                total = s?.memory_total_bytes
            case 2:
                values = [s?.root_statvfs_used_bytes]
                total = s?.root_statvfs_total_bytes
            default:
                values = [s?.fan_rpm]
                total = s?.fan_max_rpm
            }
            guard let total, total > 0 else { continue }
            var start = x
            for (j, value) in values.enumerated() {
                guard let value, value > 0 else { continue }
                let length = min(x + width - start, width * CGFloat(value) / CGFloat(total))
                let color = i == 0 ? tones[j] : (i == 2 ? tones[3] : tones[4])
                box(rect(start, y, length, 6), color, 1, 2)
                if i == 0, let pointer, rect(start, y - 6, length, 18).contains(pointer) {
                    var tip = self
                    tip.layer = .cardOverlays
                    let title = DashboardData.memoryLabels[j] + " · " + MonitorFormat.bytes(value)
                    let bubble = rect(x, y - 34, width, 26)
                    tip.box(bubble, fg, 1, 8)
                    tip.text(title, bubble, 11, bg, .center)
                }
                start += length
            }
        }
    }

    func footer(_ w: CGFloat, _ y: CGFloat, _ status: String, _ warning: Bool, _ idle: Bool) {
        box(rect(0, y, w, 1), fg, 0.1)
        box(rect(25, y + 21, 7, 7), warning ? red : (idle ? muted : tones[0]), 1, 4)
        let area = rect(40, y, w - 278, 48)
        text(status, area, 12, warning ? red : muted)
        if enabled {
            ctx.registerHit(HitRegion(id: "status", rectPt: area, role: .staticText,
                                      label: status, help: status, isInteractive: false))
        }
        for (i, title) in ["GPU  ›", "Inventaris  ›", "keyboard"].enumerated() {
            let r = rect(w - CGFloat([227, 159, 61][i]), y + 6, CGFloat([64, 94, 40][i]), 36)
            let id = "panel.\(i + 4)"
            if hover == id || ctx.pressedElementID == id {
                box(r, fg, ctx.pressedElementID == id ? 0.15 : 0.08, 9)
            }
            if i == 2 { symbol(title, r.midX, r.midY, fg) }
            else { text(title, r, 12, fg, .center) }
            hit(id, r, DashboardData.names[i + 4])
        }
    }

    func sheet(_ bounds: CGRect, _ index: Int, _ rows: [DashboardData.Row], _ accent: Color,
               _ scroll: inout ScrollAxisState) {
        var v = self
        v.layer = .overlay
        let content = CGFloat(rows.count) * 35
        let height = min(bounds.height - 84, content + 90)
        let frame = rect(bounds.midX - 280, bounds.midY - height / 2, 560, height)
        let outside = [rect(0, 0, bounds.width, frame.minY),
                       rect(0, frame.maxY, bounds.width, bounds.height - frame.maxY),
                       rect(0, frame.minY, frame.minX, frame.height),
                       rect(frame.maxX, frame.minY, bounds.width - frame.maxX, frame.height)]
        for (i, area) in outside.enumerated() {
            ctx.registerHit(HitRegion(id: "dismiss.\(i)", actionID: "close", rectPt: area, label: "Tutup"))
        }
        v.box(bounds, rgb(0x060812), 0.62)
        v.box(frame, bg, 1, 23)
        v.text(DashboardData.names[index], rect(frame.minX + 24, frame.minY, 440, 62), 18, fg, bold: true)
        v.button("close", rect(frame.maxX - 58, frame.minY + 12, 38, 38), "Tutup", "xmark")
        v.box(rect(frame.minX, frame.minY + 62, 560, 1), fg, 0.12)
        let body = rect(frame.minX + 24, frame.minY + 68, 512, height - 84)
        scroll.viewportExtent = Float(body.height)
        scroll.contentExtent = Float(max(body.height, content))
        if content > body.height {
            let thumb = body.height * body.height / content
            let pos = CGFloat(scroll.offset) * body.height / content
            v.box(rect(frame.maxX - 10, body.minY + pos, 4, thumb), muted, 0.55, 2)
        }
        v.clip = body
        for (i, row) in rows.enumerated() {
            let y = body.minY + CGFloat(i) * 35 - CGFloat(scroll.offset)
            if y + 35 < body.minY || y > body.maxY { continue }
            if row.0.isEmpty {
                v.text(row.1, rect(body.minX, y, 512, 35), 13, accent, bold: true)
            } else {
                v.text(row.0, rect(body.minX, y, 212, 35), 13, muted)
                v.text(row.1, rect(body.minX + 216, y, 296, 35), 13, fg, .trailing)
                v.box(rect(body.minX, y + 34, 512, 1), fg, 0.08)
                ctx.registerHit(HitRegion(id: "detail.\(i)", rectPt: rect(body.minX, y, 512, 35),
                                          clipRectPt: body, role: .staticText, label: row.0, value: row.1,
                                          help: row.0 + " · " + row.1, isInteractive: false))
            }
        }
    }
}
