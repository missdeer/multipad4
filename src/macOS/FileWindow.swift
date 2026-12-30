import AppKit

final class FileWindow: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    private let panel = NSPanel(
        contentRect: NSRect(x: 0, y: 0, width: 820, height: 380),
        styleMask: [.titled, .closable, .resizable, .utilityWindow], backing: .buffered, defer: false)
    private let table = NSTableView()
    private var items: [Document] = []
    private var column: Int?
    private var ascending = true
    private var controls: [NSButton] = []

    override init() {
        super.init()
        panel.title = tr("File Windows", "文件窗口")
        panel.isFloatingPanel = true
        panel.isReleasedWhenClosed = false
        panel.minSize = NSSize(width: 500, height: 250)
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
        table.allowsMultipleSelection = true
        table.usesAlternatingRowBackgroundColors = true
        let headers = [tr("Name", "名称"), tr("Path", "路径"), tr("Type", "类型"), tr("Bytes", "字节"), tr("Modified", "修改时间")]
        for (i, header) in headers.enumerated() {
            let column = NSTableColumn(identifier: .init(String(i)))
            column.title = header
            column.width = [155, 210, 125, 85, 160][i]
            table.addTableColumn(column)
        }
        table.delegate = self
        table.dataSource = self
        table.target = self
        table.doubleAction = #selector(activate)
        scroll.documentView = table
        let names = [tr("Activate", "转到"), tr("Save", "保存"), tr("Close", "关闭"), tr("Apply Tab Order", "应用标签顺序")]
        controls = names.enumerated().map { i, name in
            let button = NSButton(title: name, target: self, action: #selector(action))
            button.tag = i
            return button
        }
        let row = NSStackView(views: controls)
        let stack = NSStackView(views: [scroll, row])
        stack.orientation = .vertical
        stack.alignment = .trailing
        stack.edgeInsets = NSEdgeInsets(top: 8, left: 8, bottom: 8, right: 8)
        scroll.widthAnchor.constraint(equalTo: stack.widthAnchor, constant: -16).isActive = true
        stack.frame = panel.contentView!.bounds
        panel.contentView = stack
        panel.center()
    }
    func removed(_ doc: Document) {
        if items.contains(doc) { refresh(selected) }
    }
    func show(_ app: Application) {
        guard let doc = app.active else { return }
        items = doc.tabs
        refresh([doc])
        panel.makeKeyAndOrderFront(nil)
    }
    var selected: [Document] {
        table.selectedRowIndexes.compactMap { items.indices.contains($0) ? items[$0] : nil }
    }
    func numberOfRows(in tableView: NSTableView) -> Int { items.count }
    func size(_ doc: Document) -> Int {
        if let large = doc.large { return large.totalBytes(doc.editor) }
        return doc.editor.length
    }
    func value(_ doc: Document, _ index: Int) -> String {
        switch index {
        case 0: return doc.name
        case 1: return doc.url?.deletingLastPathComponent().path ?? ""
        case 2: return doc.editor.language.name
        case 3: return String(size(doc))
        default: return doc.stamp?.date.formatted() ?? ""
        }
    }
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let doc = items[row]
        let i = Int(tableColumn?.identifier.rawValue ?? "") ?? 0
        let text = value(doc, i)
        let field = NSTextField(labelWithString: (i == 0 && doc.dirty ? "● " : "") + text)
        field.lineBreakMode = .byTruncatingMiddle
        field.toolTip = text
        return field
    }
    func tableView(_ tableView: NSTableView, didClick tableColumn: NSTableColumn) {
        guard let index = Int(tableColumn.identifier.rawValue) else { return }
        ascending = column == index ? !ascending : true
        column = index
        for col in table.tableColumns {
            table.setIndicatorImage(
                col === tableColumn
                    ? NSImage(
                        systemSymbolName: ascending ? "chevron.up" : "chevron.down",
                        accessibilityDescription: nil) : nil, in: col)
        }
        refresh(selected)
    }
    func tableViewSelectionDidChange(_ notification: Notification) {
        controls[0].isEnabled = selected.count == 1
        controls[1].isEnabled = !selected.isEmpty
        controls[2].isEnabled = !selected.isEmpty
        controls[3].isEnabled = items.count > 1
    }
    private func refresh(_ selection: [Document]) {
        items.removeAll { !$0.app.documents.contains($0) }
        if let column {
            items.sort { left, right in
                let (a, b) = ascending ? (left, right) : (right, left)
                if column == 3 { return size(a) < size(b) }
                if column == 4 { return (a.stamp?.date ?? .distantPast) < (b.stamp?.date ?? .distantPast) }
                return value(a, column).localizedStandardCompare(value(b, column)) == .orderedAscending
            }
        }
        table.reloadData()
        table.selectRowIndexes(
            IndexSet(items.indices.filter { selection.contains(items[$0]) }), byExtendingSelection: false)
        if items.isEmpty { panel.orderOut(nil) }
    }
    @objc private func activate() {
        if let doc = selected.first, doc.app.documents.contains(doc) {
            panel.orderOut(nil)
            doc.focus()
        }
    }
    @objc private func action(_ sender: NSButton) {
        let docs = selected.filter { $0.app.documents.contains($0) }
        switch sender.tag {
        case 0: activate()
        case 1: for doc in docs { if !doc.save() { break } }
        case 2: docs.first?.app.close(docs)
        default:
            if let group = items.first?.fixedGroup {
                group.reorder(items)
                return
            }
            guard let group = items.first?.window.tabGroup else { return }
            let current = group.selectedWindow
            for (index, doc) in items.filter({ $0.window.tabGroup === group }).enumerated() {
                if group.windows[index] !== doc.window { group.insertWindow(doc.window, at: index) }
            }
            if let current { group.selectedWindow = current }
        }
        refresh(docs)
    }
}
