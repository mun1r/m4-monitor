import AppKit
import ZeroKitCore
import ZeroKitMac

@MainActor
final class DashboardAppDelegate: NSObject, NSApplicationDelegate {
    var window: ZeroKitWindow?
    let controller = DashboardController()

    private lazy var island = LivingIsland(controller: controller)

    func applicationDidFinishLaunching(_ notification: Notification) {
        setupMainMenu()
        showIsland()
        controller.startPolling()
        NSApp.activate()
    }

    @objc private func showIsland() {
        island.show()
    }

    @objc private func showDashboard() {
        if let window {
            window.makeKeyAndOrderFront(nil)
            return
        }

        let frame = NSRect(x: 0, y: 0, width: 1120, height: 800)
        let win = ZeroKitWindow(contentRect: frame, title: "Nadi")
        win.enableUnifiedToolbarChrome(bandHeightPt: 54)
        win.isReleasedWhenClosed = false
        win.minSize = NSSize(width: 820, height: 580)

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
    }

    private func setupMainMenu() {
        let mainMenu = NSMenu()

        let appItem = NSMenuItem()
        let appMenu = NSMenu(title: "Nadi")
        appMenu.addItem(withTitle: "Quit Nadi", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        appItem.submenu = appMenu
        mainMenu.addItem(appItem)

        let windowItem = NSMenuItem()
        let windowMenu = NSMenu(title: "Window")
        windowMenu.addItem(withTitle: "Living Island", action: #selector(showIsland), keyEquivalent: "1").target = self
        windowMenu.addItem(withTitle: "Dashboard", action: #selector(showDashboard), keyEquivalent: "2").target = self
        windowMenu.addItem(.separator())
        windowMenu.addItem(withTitle: "Close", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
        windowMenu.addItem(withTitle: "Minimize", action: #selector(NSWindow.performMiniaturize(_:)), keyEquivalent: "m")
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
            defaultSize: CGSize(width: 1120, height: 800),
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
