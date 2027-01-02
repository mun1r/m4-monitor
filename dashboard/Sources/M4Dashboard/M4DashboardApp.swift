import AppKit
import ZeroKitCore
import ZeroKitMac

@MainActor
final class DashboardAppDelegate: NSObject, NSApplicationDelegate {
    var window: ZeroKitWindow?
    let controller = DashboardController()

    func applicationDidFinishLaunching(_ notification: Notification) {
        setupMainMenu()

        let frame = NSRect(x: 0, y: 0, width: 1100, height: 680)
        let win = ZeroKitWindow(contentRect: frame, title: "Nadi")
        win.enableUnifiedToolbarChrome(bandHeightPt: 54)
        win.minSize = NSSize(width: 820, height: 580)

        do {
            let canvas = try ZeroKitCanvasView(frame: frame)
            canvas.followSystemAppearance = false
            canvas.isLightMode = false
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

    private func setupMainMenu() {
        let mainMenu = NSMenu()

        let appItem = NSMenuItem()
        let appMenu = NSMenu(title: "Nadi")
        appMenu.addItem(withTitle: localText("Keluar dari Nadi", "Quit Nadi"), action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        appItem.submenu = appMenu
        mainMenu.addItem(appItem)

        let windowItem = NSMenuItem()
        let windowMenu = NSMenu(title: localText("Jendela", "Window"))
        windowMenu.addItem(withTitle: localText("Tutup", "Close"), action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
        windowMenu.addItem(withTitle: localText("Minimalkan", "Minimize"), action: #selector(NSWindow.performMiniaturize(_:)), keyEquivalent: "m")
        windowItem.submenu = windowMenu
        mainMenu.addItem(windowItem)

        NSApp.mainMenu = mainMenu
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
            defaultSize: CGSize(width: 1100, height: 680),
            makeController: { DashboardController() },
            configure: { canvas, ctrl, _ in
                if let dash = ctrl as? DashboardController {
                    dash.canvasView = canvas
                }
            }
        ) {
            exit(0)
        }

        ProcessInfo.processInfo.processName = "Nadi"
        let app = NSApplication.shared
        app.setActivationPolicy(.regular)
        let delegate = DashboardAppDelegate()
        app.delegate = delegate
        app.run()
    }
}
