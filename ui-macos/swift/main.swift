import AppKit

let application = NSApplication.shared
// NSApplication no retiene a su delegado.
let delegate = AppDelegate()
application.delegate = delegate
application.setActivationPolicy(.regular)
application.run()
