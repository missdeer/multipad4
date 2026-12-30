import AppKit

struct Row {
    let title: String
    let detail: String
    let icon: NSImage?
    let action: () -> Void
    var group: Int?
    var groupTitle: String?
    var highlight: NSRange?
    init(_ title: String, detail: String = "", icon: NSImage? = nil, action: @escaping () -> Void) {
        self.title = title
        self.detail = detail
        self.icon = icon
        self.action = action
    }
}

private final class ResultRowView: NSTableRowView {
    override func drawSelection(in dirtyRect: NSRect) {
        let fill = NSColor.controlAccentColor.withAlphaComponent(isEmphasized ? 0.28 : 0.16)
        fill.setFill()
        NSBezierPath(roundedRect: bounds.insetBy(dx: 3, dy: 1), xRadius: 6, yRadius: 6).fill()
    }
    override var interiorBackgroundStyle: NSView.BackgroundStyle {
        .normal
    }
}

final class PaneHeader: NSTextField {
    var drag: ((NSPoint, Bool) -> Void)?
    override var mouseDownCanMoveWindow: Bool { false }
    override func hitTest(_ point: NSPoint) -> NSView? { frame.contains(point) ? self : nil }
    override func mouseDown(with event: NSEvent) {
        let origin = NSEvent.mouseLocation
        var dragging = false
        while let next = NSApp.nextEvent(
            matching: [.leftMouseDragged, .leftMouseUp], until: .distantFuture, inMode: .eventTracking, dequeue: true)
        {
            let point = NSEvent.mouseLocation
            if hypot(point.x - origin.x, point.y - origin.y) >= 5 { dragging = true }
            let ending = next.type == .leftMouseUp
            if dragging { drag?(point, ending) }
            if ending { break }
        }
    }
}

private final class NavigationTable: NSTableView {
    override func keyDown(with event: NSEvent) {
        if [36, 76].contains(event.keyCode), let target = target as? Results {
            target.choose()
        } else {
            super.keyDown(with: event)
        }
    }
}

final class Results: NSViewController, NSTableViewDataSource, NSTableViewDelegate {
    private let table = NavigationTable()
    let header = PaneHeader(labelWithString: "")
    var rows: [Row] = []
    private var extra: NSView?
    private var extraWidth: NSLayoutConstraint?
    override func loadView() {
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        let col = NSTableColumn(identifier: .init("item"))
        col.resizingMask = .autoresizingMask
        table.addTableColumn(col)
        table.columnAutoresizingStyle = .lastColumnOnlyAutoresizingStyle
        table.headerView = nil
        table.style = .plain
        table.rowHeight = 26
        table.delegate = self
        table.dataSource = self
        table.target = self
        table.allowsMultipleSelection = true
        let actions = NSMenu()
        actions.add(tr("Copy Selected Rows", "复制所选行")) { [weak self] in
            guard let self else { return }
            let rows = self.table.selectedRowIndexes.compactMap {
                self.rows.indices.contains($0) ? self.rows[$0].title : nil
            }
            if !rows.isEmpty { clipboard(rows.joined(separator: "\n")) }
        }
        actions.add(tr("Select All", "全选")) { [weak self] in self?.table.selectAll(nil) }
        table.menu = actions
        table.doubleAction = #selector(choose)
        scroll.documentView = table
        header.toolTip = tr("Drag to float. Drop at a window edge to dock.", "拖出以浮动，拖回窗口边缘以停靠。")
        header.font = .boldSystemFont(ofSize: 12)
        header.textColor = .secondaryLabelColor
        header.lineBreakMode = .byTruncatingTail
        let stack = NSStackView(views: [header, scroll])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.edgeInsets = NSEdgeInsets(top: 10, left: 8, bottom: 0, right: 6)
        header.widthAnchor.constraint(equalTo: stack.widthAnchor, constant: -14).isActive = true
        scroll.widthAnchor.constraint(equalTo: stack.widthAnchor, constant: -14).isActive = true
        view = stack
    }
    func select(_ row: Int) {
        guard rows.indices.contains(row) else { return }
        table.selectRowIndexes(IndexSet(integer: row), byExtendingSelection: false)
        table.scrollRowToVisible(row)
    }
    func show(_ title: String, _ rows: [Row], controls: NSView? = nil) {
        if controls !== extra, let stack = view as? NSStackView {
            extraWidth?.isActive = false
            extra?.removeFromSuperview()
            extra = controls
            if let controls {
                stack.insertArrangedSubview(controls, at: 1)
                extraWidth = controls.widthAnchor.constraint(equalTo: stack.widthAnchor, constant: -14)
                extraWidth?.isActive = true
            }
        }
        self.rows = rows
        header.stringValue = title
        table.reloadData()
        table.sizeLastColumnToFit()
    }
    func tableView(_ tableView: NSTableView, rowViewForRow row: Int) -> NSTableRowView? { ResultRowView() }
    func numberOfRows(in tableView: NSTableView) -> Int { rows.count }
    @objc func choose() {
        if rows.indices.contains(table.selectedRow) { rows[table.selectedRow].action() }
    }
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let item = rows[row]
        let field = NSTextField(labelWithString: item.title)
        if let highlight = item.highlight, NSMaxRange(highlight) <= item.title.utf16.count {
            let value = NSMutableAttributedString(string: item.title)
            value.addAttributes(
                [
                    .backgroundColor: NSColor.systemYellow.withAlphaComponent(0.4),
                    .font: NSFont.boldSystemFont(ofSize: 12),
                ], range: highlight)
            field.attributedStringValue = value
        }
        field.lineBreakMode = .byTruncatingTail
        let stack = NSStackView()
        stack.toolTip = item.detail
        if let icon = item.icon {
            let image = NSImageView(image: icon)
            image.widthAnchor.constraint(equalToConstant: 16).isActive = true
            image.heightAnchor.constraint(equalToConstant: 16).isActive = true
            stack.addArrangedSubview(image)
        }
        stack.addArrangedSubview(field)
        return stack
    }
}

extension Application {
    func listDocuments() { active?.showDocuments() }
}

struct PaneLayout: Codable {
    let kind: String
    let folder: URL?
    let width: CGFloat
    let floating: String?
    let edge: DockEdge?
}

extension NSWindow {
    func restoreFrame(_ description: String) {
        let restored = NSRectFromString(description)
        if restored.width >= minSize.width && restored.height >= minSize.height,
            let screen = NSScreen.screens.first(where: { $0.visibleFrame.intersection(restored).width > 80 })
        {
            setFrame(constrainFrameRect(restored, to: screen), display: true)
        }
    }
}

enum DockEdge: String, Codable, CaseIterable {
    case left, right, top, bottom
    var vertical: Bool { self == .left || self == .right }
    var index: Int { self == .left || self == .top ? 0 : 1 }
    var label: String {
        switch self {
        case .left: return tr("Left", "左侧")
        case .right: return tr("Right", "右侧")
        case .top: return tr("Top", "顶部")
        case .bottom: return tr("Bottom", "底部")
        }
    }
}
