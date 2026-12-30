import AppKit

// The results pane lives in a second split. The navigator stays visible when
// a search, LSP lookup or recovery list is opened, floated or hidden.
final class ResultDock: NSObject, NSWindowDelegate {
    let split = NSSplitViewController()
    let results = Results()
    private let item: NSSplitViewItem
    private var panel: NSPanel?
    private(set) var edge: DockEdge
    var floating: Bool { panel != nil }
    var visible: Bool { floating || !item.isCollapsed }
    private weak var owner: NSWindow?
    init(main: NSViewController, owner: NSWindow) {
        self.owner = owner
        edge = DockEdge(rawValue: prefs.string(forKey: "resultsEdge") ?? "") ?? .bottom
        item = NSSplitViewItem(viewController: results)
        super.init()
        item.canCollapse = true
        item.minimumThickness = edge.vertical ? 220 : 110
        item.maximumThickness = 600
        item.isCollapsed = true
        split.splitView.isVertical = edge.vertical
        split.addSplitViewItem(NSSplitViewItem(viewController: main))
        split.insertSplitViewItem(item, at: edge.index)
        results.header.drag = { [weak self] point, ended in self?.drag(point, ended: ended) }
    }
    func show(_ title: String, _ rows: [Row]) {
        results.show(title, rows)
        if let panel {
            panel.title = title
            panel.orderFront(nil)
        } else if item.isCollapsed {
            item.isCollapsed = false
            size()
        }
    }
    private func size() {
        let available = edge.vertical ? split.view.frame.width : split.view.frame.height
        let preferred = CGFloat(
            prefs.object(forKey: edge.vertical ? "resultWidth" : "resultHeight") as? Double
                ?? (edge.vertical ? 320 : 200))
        let thickness = min(preferred, available * 0.5)
        split.splitView.setPosition(edge.index == 0 ? thickness : available - thickness, ofDividerAt: 0)
    }
    func rememberSize() {
        guard !floating && visible else { return }
        let extent = edge.vertical ? results.view.frame.width : results.view.frame.height
        if extent > 0 { prefs.set(Double(extent), forKey: edge.vertical ? "resultWidth" : "resultHeight") }
    }
    func toggle() {
        if floating { dock(edge) }
        if visible {
            rememberSize()
            item.isCollapsed = true
        } else {
            show(results.header.stringValue, results.rows)
        }
    }
    func dock(_ to: DockEdge) {
        if let panel {
            panel.delegate = nil
            panel.contentViewController = nil
            panel.orderOut(nil)
            self.panel = nil
        } else {
            rememberSize()
            split.removeSplitViewItem(item)
        }
        edge = to
        prefs.set(edge.rawValue, forKey: "resultsEdge")
        item.minimumThickness = edge.vertical ? 220 : 110
        split.splitView.isVertical = edge.vertical
        split.insertSplitViewItem(item, at: edge.index)
        item.isCollapsed = false
        size()
    }
    func detach() {
        guard !floating else { return }
        rememberSize()
        split.removeSplitViewItem(item)
        let window = NSPanel(
            contentRect: NSRect(x: 0, y: 0, width: 620, height: 300),
            styleMask: [.titled, .closable, .resizable, .utilityWindow],
            backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.isFloatingPanel = true
        window.title = results.header.stringValue
        window.contentViewController = results
        window.setContentSize(NSSize(width: 620, height: 300))
        window.delegate = self
        panel = window
        window.center()
        window.orderFront(nil)
    }
    private func drag(_ point: NSPoint, ended: Bool) {
        guard let frame = owner?.frame else { return }
        detach()
        if ended && frame.insetBy(dx: -20, dy: -20).contains(point) {
            let distances: [(DockEdge, CGFloat)] = [
                (.left, abs(point.x - frame.minX)), (.right, abs(point.x - frame.maxX)),
                (.top, abs(point.y - frame.maxY)), (.bottom, abs(point.y - frame.minY)),
            ]
            if let nearest = distances.min(by: { $0.1 < $1.1 }), nearest.1 < 80 {
                dock(nearest.0)
                return
            }
        }
        panel?.setFrameTopLeftPoint(NSPoint(x: point.x - 48, y: point.y + 40))
    }
    func windowWillClose(_ notification: Notification) { dock(edge) }
    func close() {
        rememberSize()
        panel?.delegate = nil
        panel?.close()
        panel = nil
    }
}

extension Document {
    func showResults(_ title: String, _ rows: [Row]) { resultDock.show(title, rows) }
}
