import AppKit

@main enum Start {
    static func main() {
        let app = NSApplication.shared
        let delegate = Application()
        delegate.arguments = Array(CommandLine.arguments.dropFirst())
        app.setActivationPolicy(.regular)
        app.delegate = delegate
        withExtendedLifetime(delegate) { app.run() }
    }
}
