import AppKit
import WebKit

private final class IslandWindow: NSWindow {
    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { true }
}

@MainActor
final class LivingIsland: NSObject, WKScriptMessageHandler, WKNavigationDelegate {
    private let controller: DashboardController
    private let window: IslandWindow
    private let web: WKWebView
    private var anchor = NSPoint.zero
    private var ready = false
    private static let expanded = NSSize(width: 448, height: 324)
    private static let compact = NSSize(width: 324, height: 76)

    init(controller: DashboardController) {
        self.controller = controller
        let frame = NSRect(origin: .zero, size: Self.expanded)
        window = IslandWindow(contentRect: frame, styleMask: [.borderless, .closable, .miniaturizable],
                              backing: .buffered, defer: false)
        let configuration = WKWebViewConfiguration()
        configuration.websiteDataStore = .nonPersistent()
        web = WKWebView(frame: frame, configuration: configuration)
        super.init()

        window.title = "Nadi"
        window.isReleasedWhenClosed = false
        window.isOpaque = false
        window.backgroundColor = .clear
        window.hasShadow = true
        window.level = .floating
        web.underPageBackgroundColor = .clear
        web.setValue(false, forKey: "drawsBackground")
        web.navigationDelegate = self
        web.configuration.userContentController.add(self, name: "nadi")
        window.contentView = web
        window.center()
        controller.onUpdate = { [weak self] in self?.publish() }
        loadPage()
    }

    private func loadPage() {
        ready = false
        guard let url = Bundle.main.url(forResource: "Island", withExtension: "html")
                ?? Bundle.module.url(forResource: "Island", withExtension: "html") else {
            preconditionFailure("Missing Island.html")
        }
        web.loadFileURL(url, allowingReadAccessTo: url)
    }

    func webViewWebContentProcessDidTerminate(_ webView: WKWebView) {
        resize(to: Self.expanded)
        loadPage()
    }

    func show() {
        window.makeKeyAndOrderFront(nil)
        window.makeFirstResponder(web)
    }

    private func resize(to size: NSSize) {
        let old = window.frame
        var frame = NSRect(x: old.midX - size.width / 2, y: old.maxY - size.height,
                           width: size.width, height: size.height)
        if let visible = window.screen?.visibleFrame {
            frame.origin.x = max(visible.minX, min(frame.minX, visible.maxX - size.width))
            frame.origin.y = max(visible.minY, min(frame.minY, visible.maxY - size.height))
        }
        window.setFrame(frame, display: true)
        window.invalidateShadow()
    }

    func userContentController(_ userContentController: WKUserContentController,
                               didReceive message: WKScriptMessage) {
        guard message.frameInfo.isMainFrame, let command = message.body as? String else { return }
        switch command {
        case "ready":
            ready = true
            publish()
        case "pause": controller.togglePause()
        case "expand": resize(to: Self.expanded)
        case "compact": resize(to: Self.compact)
        case "anchor":
            let mouse = NSEvent.mouseLocation
            anchor = NSPoint(x: mouse.x - window.frame.minX, y: mouse.y - window.frame.minY)
        case "move":
            let mouse = NSEvent.mouseLocation
            window.setFrameOrigin(NSPoint(x: mouse.x - anchor.x, y: mouse.y - anchor.y))
        default: break
        }
    }

    private func publish() {
        guard ready else { return }
        let packet = IslandReading(controller.snapshot, time: controller.lastSample,
                                   paused: controller.paused, failed: controller.errorMessage != nil)
        guard let data = try? JSONEncoder().encode(packet) else { return }
        web.evaluateJavaScript("accept(\(String(decoding: data, as: UTF8.self)))", completionHandler: nil)
    }
}
