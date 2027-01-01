import AppKit
import ZeroKitCore
import ZeroKitMac

@MainActor
final class DashboardAppDelegate: NSObject, NSApplicationDelegate {
    var window: NSWindow?
    let controller = DashboardController()

    func applicationDidFinishLaunching(_ notification: Notification) {
        let frame = NSRect(x: 0, y: 0, width: 1120, height: 740)
        let win = NSWindow(
            contentRect: frame,
            styleMask: [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView],
            backing: .buffered,
            defer: false
        )
        win.title = "m4-monitor"
        win.titleVisibility = .hidden
        win.titlebarAppearsTransparent = true
        win.minSize = NSSize(width: 820, height: 560)
        win.center()

        do {
            let canvas = try ZeroKitCanvasView(frame: frame)
            canvas.controller = controller
            controller.canvasView = canvas
            win.contentView = canvas
        } catch {
            fatalError("Failed to initialize ZeroKitCanvasView: \(error)")
        }

        win.makeKeyAndOrderFront(nil)
        NSApp.activate()
        self.window = win
        controller.startPolling()
    }

    func applicationWillTerminate(_ notification: Notification) {
        controller.stop()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }
}

@main
enum M4DashboardEntry {
    @MainActor
    static func main() {
        if ZeroKitAgentInspect.runIfRequested(
            defaultSize: CGSize(width: 1120, height: 740),
            makeController: { DashboardController() },
            configure: { canvas, ctrl, _ in
                if let dash = ctrl as? DashboardController {
                    dash.canvasView = canvas
                }
            }
        ) {
            exit(0)
        }

        let app = NSApplication.shared
        app.setActivationPolicy(.regular)
        let delegate = DashboardAppDelegate()
        app.delegate = delegate
        app.run()
    }
}
