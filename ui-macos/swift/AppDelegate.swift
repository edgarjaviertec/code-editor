import AppKit

final class AppDelegate: NSObject, NSApplicationDelegate {
    private var engine: Engine?
    private var mainWindow: MainWindow?

    func applicationDidFinishLaunching(_ notification: Notification) {
        let name = Bundle.main.object(forInfoDictionaryKey: "CFBundleName") as? String ?? ""
        installMenu(appName: name)
        do {
            let engine = try Engine()
            let document = try engine.newDocument("a😀ñ")
            let window = MainWindow(title: name, subtitle: Engine.version,
                                    firstLine: try engine.line(0, in: document))
            window.show()
            self.engine = engine
            mainWindow = window
        } catch {
            NSAlert(error: error).runModal()
            NSApp.terminate(nil)
        }
        NSApp.activate(ignoringOtherApps: true)
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }

    private func installMenu(appName: String) {
        let appMenu = NSMenu()
        appMenu.addItem(withTitle: "Salir de \(appName)",
                        action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        let item = NSMenuItem()
        item.submenu = appMenu
        let menu = NSMenu()
        menu.addItem(item)
        NSApp.mainMenu = menu
    }
}
