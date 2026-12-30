import AppKit

// AppKit sizes system tabs to fill the window. In fixed mode a group keeps
// the same independent document windows, with only its selected member visible.
final class FixedGroup {
    private var windows: [NSWindow] = []
    weak var selected: Document?
    var members: [Document] {
        guard let app = selected?.app else { return [] }
        return windows.compactMap { window in app.documents.first { $0.window === window } }
    }
    func attach(_ doc: Document, after parent: Document? = nil) {
        doc.window.animationBehavior = .none
        doc.window.tabbingMode = .disallowed
        doc.fixedGroup = self
        if let parent, let pos = windows.firstIndex(of: parent.window) {
            windows.insert(doc.window, at: pos + 1)
        } else {
            windows.append(doc.window)
        }
        if selected == nil { selected = doc }
    }
    func activate(_ doc: Document) {
        guard windows.contains(doc.window) else { return }
        if let old = selected, old !== doc {
            doc.window.setFrame(old.window.frame, display: false)
            old.window.orderOut(nil)
        }
        selected = doc
        refresh()
    }
    func refresh() {
        guard let selected else { return }
        selected.tabBar.populate(members, selected: selected)
    }
    func reorder(_ docs: [Document]) {
        guard Set(docs.map(\.window)) == Set(windows), docs.count == windows.count else { return }
        windows = docs.map(\.window)
        refresh()
    }
    func move(_ doc: Document, to index: Int) {
        guard let old = windows.firstIndex(of: doc.window), windows.indices.contains(index) else { return }
        windows.remove(at: old)
        windows.insert(doc.window, at: index)
        refresh()
    }
    func remove(_ doc: Document) {
        guard let index = windows.firstIndex(of: doc.window) else { return }
        windows.remove(at: index)
        doc.fixedGroup = nil
        doc.tabBar.clear()
        if selected === doc {
            let current = members
            selected = current.isEmpty ? nil : current[min(index, current.count - 1)]
            selected?.window.setFrame(doc.window.frame, display: false)
            if !doc.app.quitting { selected?.focus() }
        } else {
            refresh()
        }
    }
}

private final class TabCell: NSView {
    weak var document: Document?
    let label = NSTextField(labelWithString: "")
    let close = NSButton()
    override var mouseDownCanMoveWindow: Bool { false }
    init(_ doc: Document, selected: Bool, frame: NSRect) {
        document = doc
        super.init(frame: frame)
        wantsLayer = true
        layer?.cornerRadius = 6
        layer?.backgroundColor =
            (selected ? NSColor.controlAccentColor.withAlphaComponent(0.18) : NSColor.controlBackgroundColor).cgColor
        toolTip = doc.url?.path ?? doc.name
        label.font = doc.app.tabSettings.font
        label.stringValue = doc.name
        label.lineBreakMode = .byTruncatingTail
        label.frame = NSRect(
            x: 6, y: (frame.height - label.intrinsicContentSize.height) / 2,
            width: max(1, frame.width - 29), height: label.intrinsicContentSize.height)
        addSubview(label)
        close.frame = NSRect(x: frame.width - 21, y: (frame.height - 18) / 2, width: 18, height: 18)
        close.image = NSImage(
            systemSymbolName: doc.dirty ? "circle.fill" : "xmark", accessibilityDescription: tr("Close", "关闭"))
        close.imageScaling = .scaleProportionallyDown
        close.target = self
        close.action = #selector(closeTab)
        close.isBordered = false
        close.toolTip = tr("Close", "关闭")
        addSubview(close)
        setAccessibilityElement(true)
        setAccessibilityRole(.radioButton)
        setAccessibilityLabel(doc.name)
        setAccessibilityValue(selected ? 1 : 0)
    }
    required init?(coder: NSCoder) { nil }
    override func accessibilityPerformPress() -> Bool {
        document?.focus()
        return true
    }
    @objc private func closeTab() { if let doc = document { doc.app.close([doc]) } }
    override func hitTest(_ point: NSPoint) -> NSView? {
        guard frame.contains(point) else { return nil }
        let local = convert(point, from: superview)
        return close.frame.contains(local) ? close : self
    }
    override func menu(for event: NSEvent) -> NSMenu? { document?.tabMenu() }
    override func mouseDown(with event: NSEvent) {
        guard let doc = document, let strip = superview, let group = doc.fixedGroup else { return }
        let start = event.locationInWindow
        var dragging = false
        while let next = NSApp.nextEvent(
            matching: [.leftMouseDragged, .leftMouseUp], until: .distantFuture, inMode: .eventTracking, dequeue: true)
        {
            let point = strip.convert(next.locationInWindow, from: nil)
            if abs(next.locationInWindow.x - start.x) > 4 || abs(next.locationInWindow.y - start.y) > 4 {
                dragging = true
            }
            if next.type == .leftMouseUp {
                if dragging && (point.y < -24 || point.y > strip.bounds.height + 24) {
                    doc.detachTab()
                    return
                }
                if dragging {
                    let index = min(group.members.count - 1, max(0, Int(point.x / (frame.width + 4))))
                    group.move(doc, to: index)
                }
                doc.focus()
                return
            }
            if dragging { strip.autoscroll(with: next) }
        }
    }
}

final class FixedTabBar: NSScrollView {
    private let strip = NSView()
    var tabWidths: [CGFloat] { strip.subviews.map { $0.frame.width } }
    var height: NSLayoutConstraint!
    override init(frame: NSRect) {
        super.init(frame: frame)
        drawsBackground = false
        hasHorizontalScroller = true
        scrollerStyle = .overlay
        autohidesScrollers = true
        documentView = strip
        height = heightAnchor.constraint(equalToConstant: 0)
        isHidden = true
    }
    required init?(coder: NSCoder) { nil }
    func clear() {
        strip.subviews = []
        height.constant = 0
        isHidden = true
    }
    func populate(_ docs: [Document], selected: Document) {
        let setting = selected.app.tabSettings
        let w = CGFloat(setting.width)
        let h = max(26, CGFloat(setting.size) + 12)
        let frames = docs.enumerated().map { i, doc in
            TabCell(
                doc, selected: doc === selected, frame: NSRect(x: 4 + CGFloat(i) * (w + 4), y: 2, width: w, height: h))
        }
        height.constant = h + 4
        isHidden = false
        strip.frame.size = NSSize(width: CGFloat(docs.count) * (w + 4) + 4, height: h + 4)
        strip.subviews = frames
        if let i = docs.firstIndex(of: selected) { strip.scrollToVisible(frames[i].frame) }
    }
}

extension Document {
    var tabs: [Document] {
        if let group = fixedGroup { return group.members }
        return (window.tabbedWindows ?? [window]).compactMap { win in app.documents.first { $0.window === win } }
    }
    func cycleTab(_ direction: Int) {
        let group = tabs
        guard let index = group.firstIndex(of: self) else { return }
        group[(index + direction + group.count) % group.count].focus()
    }
    func detachTab() {
        guard tabs.count > 1 else { return }
        if let group = fixedGroup {
            group.remove(self)
            FixedGroup().attach(self)
            window.setFrameOrigin(NSPoint(x: window.frame.minX + 22, y: window.frame.minY - 22))
            focus()
        } else {
            window.moveTabToNewWindow(nil)
        }
    }
    func tabMenu() -> NSMenu {
        let menu = NSMenu()
        menu.add(tr("Close", "关闭")) { [weak self] in if let self { self.app.close([self]) } }
        for (index, title) in [
            tr("Close Other Tabs", "关闭其他标签"), tr("Close Tabs to Left", "关闭左侧标签"), tr("Close Tabs to Right", "关闭右侧标签"),
        ].enumerated() {
            menu.add(title) { [weak self] in self?.closeRelative(index) }
        }
        menu.add(tr("Move Tab to New Window", "将标签移到新窗口")) { [weak self] in self?.detachTab() }
        if let url {
            menu.separator()
            menu.add(tr("Reveal in Finder", "在访达中显示")) { NSWorkspace.shared.activateFileViewerSelecting([url]) }
            menu.add(tr("Copy Path", "复制路径")) { clipboard(url.path) }
            menu.addItem(NSSharingServicePicker(items: [url]).standardShareMenuItem)
        }
        return menu
    }
    func closeRelative(_ mode: Int) {
        let group = tabs
        guard let pos = group.firstIndex(of: self) else { return }
        app.close(
            group.enumerated().compactMap { i, doc in
                doc !== self && (mode == 0 || (mode == 1 ? i < pos : i > pos)) ? doc : nil
            })
    }
}

extension Application {
    func setTabs(_ settings: TabSettings) {
        let focused = active
        let previous = tabSettings.fixed
        tabSettings = settings
        if previous != settings.fixed {
            var handled = Set<ObjectIdentifier>()
            for doc in ordered where !handled.contains(ObjectIdentifier(doc)) {
                let members = doc.tabs
                guard !members.isEmpty else { continue }
                for member in members { handled.insert(ObjectIdentifier(member)) }
                let selected = doc.fixedGroup?.selected ?? members.first(where: { $0.window.isVisible }) ?? doc
                let frame = selected.window.frame
                if settings.fixed {
                    let group = FixedGroup()
                    for member in members {
                        if member !== selected {
                            if let tabs = member.window.tabGroup, tabs.windows.count > 1 {
                                tabs.removeWindow(member.window)
                            }
                            member.window.orderOut(nil)
                        }
                        group.attach(member)
                    }
                    group.activate(selected)
                    selected.window.setFrame(frame, display: true)
                    selected.focus()
                } else {
                    for member in members {
                        member.fixedGroup = nil
                        member.tabBar.clear()
                        member.window.tabbingMode = .preferred
                    }
                    // Rebuild the group from a single visible anchor, using
                    // the same attach/show sequence as a newly opened file.
                    let anchor = members[0]
                    selected.window.orderOut(nil)
                    anchor.window.setFrame(frame, display: false)
                    anchor.focus()
                    for i in 1..<members.count {
                        members[i - 1].window.addTabbedWindow(members[i].window, ordered: .above)
                        members[i].focus()
                    }
                    selected.focus()
                }
            }
        }
        for doc in documents { doc.applyTabSettings() }
        focused?.focus()
    }
    func mergeTabs() {
        guard let active else { return }
        guard let target = active.fixedGroup else {
            active.window.mergeAllWindows(nil)
            return
        }
        for doc in ordered where doc.fixedGroup !== target {
            doc.fixedGroup?.remove(doc)
            doc.window.orderOut(nil)
            target.attach(doc)
        }
        active.focus()
    }
}
