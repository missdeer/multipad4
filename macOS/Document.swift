import AppKit

final class Document: NSObject, NSWindowDelegate, NSToolbarDelegate {
    unowned let app: Application
    let editor = Editor()
    let window = NSWindow(
        contentRect: NSRect(x: 0, y: 0, width: 1040, height: 680),
        styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
    let untitled: String
    var url: URL?
    var stamp: FileStamp?
    var recoveredChanges = false
    var large: LargeFile?
    var dirty: Bool { editor.dirty || recoveredChanges || large?.store.modified == true }
    var name: String { url?.lastPathComponent ?? untitled }
    var fixedGroup: FixedGroup?
    let tabBar = FixedTabBar(frame: .zero)
    private let status = NSStackView()
    private var tabTitle = ""
    private var findRevision = -1
    private var findSummary = ""
    func showMatchCount(_ count: Int) {
        findRevision = editor.revision
        findSummary = tr("Found ", "匹配 ") + String(count)
        scheduleRefresh()
    }
    func applyTabSettings() {
        tabTitle = name
        window.tab.attributedTitle = app.tabSettings.fixed ? nil : app.tabSettings.label(name)
        if fixedGroup?.selected === self { fixedGroup?.refresh() }
        window.tab.toolTip = url?.path ?? name
    }
    private var statusHeight: NSLayoutConstraint!
    var showsStatus: Bool {
        get { !status.isHidden }
        set {
            status.isHidden = !newValue
            statusHeight.constant = newValue ? 26 : 0
        }
    }
    private let split = NSSplitViewController()
    private(set) var resultDock: ResultDock!
    let side = Results()
    lazy var browser = FileBrowser(self)
    private var detached: NSSplitViewItem?
    private(set) var dockEdge = DockEdge.left
    private var paneType: String?
    private var documentsKey = ""
    var paneLayout: PaneLayout? {
        guard let paneType, floating || !split.splitViewItems[dockEdge.index].isCollapsed else { return nil }
        return PaneLayout(
            kind: paneType, folder: paneType == "browser" ? browser.folder : nil,
            width: dockEdge.vertical ? side.view.frame.width : side.view.frame.height,
            floating: panel.map { NSStringFromRect($0.frame) }, edge: dockEdge)
    }
    func restorePane(_ layout: PaneLayout) {
        if layout.kind == "documents" {
            showDocuments()
        } else if let folder = layout.folder, folder.isFileURL, FileManager.default.fileExists(atPath: folder.path) {
            browse(folder)
        } else {
            return
        }
        setEdge(layout.edge ?? .left)
        let size = min(480, max(dockEdge.vertical ? 245 : 140, layout.width))
        let available = dockEdge.vertical ? split.view.frame.width : split.view.frame.height
        split.splitView.setPosition(dockEdge.index == 0 ? size : max(0, available - size), ofDividerAt: 0)
        if let frame = layout.floating {
            floatSidebar()
            panel?.restoreFrame(frame)
        }
    }
    func showDocuments() {
        documentsKey = ""
        paneType = "documents"
        updateDocuments()
    }
    func updateDocuments() {
        guard paneType == "documents" else { return }
        let list = app.ordered
        let key = list.map { String($0.serialNumber) + ($0.dirty ? "*" : "") + $0.name }.joined(separator: "/")
        guard key != documentsKey else { return }
        documentsKey = key
        showRows(
            tr("Open Documents", "打开的文档"),
            list.map { doc in
                Row(
                    (doc.dirty ? "●  " : "") + doc.name, detail: doc.url?.path ?? doc.name,
                    icon: doc.url.map { NSWorkspace.shared.icon(forFile: $0.path) }
                ) { [weak doc] in doc?.focus() }
            }, kind: "documents")
        if let current = app.active, let row = list.firstIndex(of: current) { side.select(row) }
    }
    private var serialNumber: Int { ObjectIdentifier(self).hashValue }
    private var panel: NSPanel?
    var floating: Bool { detached != nil }
    private var updatePending = false
    private var ignoredStamp: FileStamp?
    private var missing = false
    private var lastBackup = Date()
    private var backupRevision = -1
    private let draft = UUID().uuidString
    var lsp: LanguageServer?
    let attribution = Attribution()

    init(app: Application, title: String) {
        self.app = app
        untitled = title
        super.init()
        window.isReleasedWhenClosed = false
        window.tabbingMode = .preferred
        window.tabbingIdentifier = "MultiPad4"
        window.minSize = NSSize(width: 620, height: 360)
        window.delegate = self
        window.title = title
        let sidebar = NSSplitViewItem(sidebarWithViewController: side)
        sidebar.minimumThickness = 245
        sidebar.maximumThickness = 480
        sidebar.isCollapsed = true
        split.addSplitViewItem(sidebar)
        let main = NSViewController()
        main.view = NSView()
        resultDock = ResultDock(main: main, owner: window)
        split.addSplitViewItem(NSSplitViewItem(viewController: resultDock.split))
        let size = window.contentRect(forFrameRect: window.frame).size
        split.view.frame.size = size
        window.contentViewController = split
        window.setContentSize(size)
        let view = editor.view
        status.orientation = .horizontal
        status.spacing = 12
        status.edgeInsets = NSEdgeInsets(top: 3, left: 10, bottom: 3, right: 10)
        let fields = [
            "position", "stats", "selection", "space", "language", "indent", "eol", "codec", "mode", "column",
            "character", "lines", "find", "zoom",
        ]
        for index in [0, 9, 10, 2, 11, 12, 3, 4, 5, 7, 6, 8, 13, 1] {
            if fields[index] == "space" {
                let space = NSView()
                space.setContentHuggingPriority(.defaultLow, for: .horizontal)
                status.addArrangedSubview(space)
                continue
            }
            let button = NSButton(title: "", target: self, action: #selector(statusAction))
            button.isBordered = false
            button.font = NSFont.monospacedDigitSystemFont(ofSize: 11, weight: .regular)
            button.tag = index
            status.addArrangedSubview(button)
            status.setVisibilityPriority(
                [0, 4, 6, 7, 9].contains(index) ? .mustHold : .detachOnlyIfNecessary, for: button)
        }
        for child in [view, status, tabBar] {
            child.translatesAutoresizingMaskIntoConstraints = false
            main.view.addSubview(child)
            child.leadingAnchor.constraint(equalTo: main.view.leadingAnchor).isActive = true
            child.trailingAnchor.constraint(equalTo: main.view.trailingAnchor).isActive = true
        }
        statusHeight = status.heightAnchor.constraint(equalToConstant: 26)
        NSLayoutConstraint.activate([
            tabBar.topAnchor.constraint(equalTo: main.view.topAnchor), tabBar.height,
            view.topAnchor.constraint(equalTo: tabBar.bottomAnchor),
            view.bottomAnchor.constraint(equalTo: status.topAnchor),
            statusHeight,
            status.bottomAnchor.constraint(equalTo: main.view.bottomAnchor),
        ])
        showsStatus = !prefs.bool(forKey: "hideStatus")
        let bar = NSToolbar(identifier: "MultiPad4")
        bar.delegate = self
        bar.allowsUserCustomization = true
        bar.autosavesConfiguration = true
        bar.displayMode = .iconOnly
        if prefs.bool(forKey: "largeIcons") { bar.sizeMode = .regular }
        window.toolbar = bar
        side.header.drag = { [weak self] point, ending in self?.dragPane(point, ending: ending) }
        editor.onChange = { [weak self] in self?.scheduleRefresh() }
        editor.onCompletion = { [weak self] label, start in self?.lsp?.complete(label, start: start) }
        editor.onSignature = { [weak self] delta in self?.lsp?.followSignature(delta) }
        editor.onAnnotationHover = { [weak self] x, y in
            guard let self else { return false }
            return self.attribution.hover(self, x: x, y: y)
        }
        editor.onLeave = { [weak self] in self?.attribution.leave() }
        editor.onHover = { [weak self] pos in
            if prefs.bool(forKey: "lspHover") { self?.lsp?.perform("hover", at: pos) }
        }
        editor.onTyping = { [weak self] in self?.lsp?.typed($0) }
        editor.onDrop = { [weak app] in app?.open($0) }
    }

    @objc func newWindowForTab(_ sender: Any?) { app.new() }
    func windowDidResignMain(_ notification: Notification) { attribution.dismiss() }
    func windowDidBecomeMain(_ notification: Notification) {
        app.lastActive = self
        scheduleRefresh()
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool { sender !== window || app.quitting || requestClose() }
    func windowWillClose(_ notification: Notification) {
        if let closing = notification.object as? NSPanel, closing === panel {
            dockSidebar()
            return
        }
        if floating { dockSidebar() }
        fixedGroup?.remove(self)
        resultDock.close()
        attribution.stop(self)
        lsp?.stop()
        if app.pasteTarget === self { app.setPasteTarget(nil) }
        app.documents.removeAll { $0 === self }
        app.fileWindow.removed(self)
    }
    func focus() {
        app.lastActive = self
        fixedGroup?.activate(self)
        window.makeKeyAndOrderFront(nil)
        window.makeFirstResponder(editor.view.content())
    }
    func scheduleRefresh() {
        guard !updatePending else { return }
        updatePending = true
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            self.refresh()
            self.updatePending = false
        }
    }
    func refresh() {
        lsp?.changed()
        attribution.update(self)
        if paneType == "documents" { updateDocuments() }
        let e = editor
        if window.title != name { window.title = name }
        if window.isDocumentEdited != dirty {
            window.isDocumentEdited = dirty
            fixedGroup?.refresh()
        }
        if window.representedURL != url { window.representedURL = url }
        if tabTitle != name || window.tab.toolTip != (url?.path ?? name) { applyTabSettings() }
        let selection = e.selection
        let finalLine = e.send(SCI_LINEFROMPOSITION, selection.upperBound)
        let selectedLines =
            finalLine - e.send(SCI_LINEFROMPOSITION, selection.lowerBound)
            + (e.send(SCI_POSITIONFROMLINE, finalLine) == selection.upperBound ? 0 : 1)
        let zoom = e.send(SCI_GETZOOM)
        let base = max(1, e.send(SCI_STYLEGETSIZE, 32))
        let ch = e.caret < e.length ? e.slice(e.caret..<e.send(SCI_POSITIONAFTER, e.caret)).unicodeScalars.first : nil
        let values = [
            tr("Ln", "行") + " \(e.line + 1)/\(e.send(SCI_GETLINECOUNT))",
            "\(large?.totalBytes(e) ?? e.length) B",
            e.selection.isEmpty ? "" : tr("Sel ", "选区 ") + "\(e.selection.count) B",
            "", e.language.name,
            (e.send(SCI_GETUSETABS) == 1 ? tr("Tabs ", "制表符 ") : tr("Spaces ", "空格 ")) + "\(e.send(SCI_GETTABWIDTH))",
            e.eol.rawValue, e.codec.name,
            e.readOnly ? tr("Read Only", "只读") : (e.send(SCI_GETOVERTYPE) != 0 ? "OVR" : "INS"),
            tr("Col", "列") + " " + String(e.send(SCI_GETCOLUMN, e.caret) + 1),
            ch.map { String(format: "U+%04X", $0.value) } ?? "EOF",
            selection.isEmpty ? "" : String(selectedLines) + tr(" lines", " 行"),
            findRevision == e.revision ? findSummary : "",
            String((base + zoom) * 100 / base) + "%",
        ]
        for case let button as NSButton in status.arrangedSubviews where button.title != values[button.tag] {
            button.title = values[button.tag]
        }
        if let large {
            window.subtitle =
                tr("Region", "区段")
                + " \(large.region.lowerBound)–\(large.region.lowerBound + large.nativeOffset(e,e.length)) / \(large.totalBytes(e)) B"
        } else {
            e.highlight()
        }
    }
    @objc private func statusAction(_ sender: NSButton) {
        switch sender.tag {
        case 0: goToLine()
        case 9:
            if let text = prompt(tr("Go to Column", "转到列")), let col = Int(text), col > 0 {
                editor.send(SCI_GOTOPOS, editor.send(SCI_FINDCOLUMN, editor.line, col - 1))
            }
        case 10: editor.characterInfo()
        case 11: editor.select(editor.lines)
        case 12: app.search.show()
        case 13: editor.send(SCI_SETZOOM, 0)
        case 8: editor.send(SCI_SETOVERTYPE, 1 - editor.send(SCI_GETOVERTYPE))
        case 1: if let path = url { NSWorkspace.shared.activateFileViewerSelecting([path]) }
        case 2: editor.send(SCI_SELECTALL)
        case 4, 6, 7:
            let menu = app.options(sender.tag)
            menu.popUp(positioning: nil, at: .zero, in: sender)
        case 5: editor.send(SCI_SETUSETABS, 1 - editor.send(SCI_GETUSETABS))
        default: editor.readOnly.toggle()
        }
        refresh()
    }
    func goToLine() {
        if let raw = prompt(tr("Go to Line", "转到行"), String(editor.line + 1)), let n = Int(raw), n > 0 {
            if let large {
                do {
                    try large.flush(editor)
                    let pos = large.store.lineStart(n - 1)
                    if pos >= 0 {
                        try large.display(editor, at: pos)
                        refresh()
                    }
                } catch { report(error) }
            } else {
                editor.send(SCI_GOTOLINE, min(n, editor.send(SCI_GETLINECOUNT)) - 1)
            }
        }
    }
    func read(_ path: URL, as codec: Codec? = nil, full: Bool = false) throws {
        let before = FileStamp(path)
        if !full, codec == nil, let before, before.size >= LargeFile.threshold {
            let store = try LargeFile(path)
            try store.display(editor, at: 0, initial: true)
            large = store
        } else {
            let file = try FileText(Data(contentsOf: path), as: codec)
            guard before == FileStamp(path) else { throw Failure(tr("File changed during read", "读取时文件已更改")) }
            large = nil
            window.subtitle = ""
            editor.load(file, url: path)
        }
        guard before == FileStamp(path) else { throw Failure(tr("File changed during read", "读取时文件已更改")) }
        lsp?.stop()
        lsp = nil
        url = path
        stamp = before
        if fileLocked { editor.readOnly = true }
        ignoredStamp = nil
        missing = false
        recoveredChanges = false
        connectLanguageServer()
        refresh()
    }
    func reload(as codec: Codec? = nil, force: Bool = false) {
        guard let url, force || !dirty || confirm(tr("Discard edits to ", "放弃更改 ") + name + "?", tr("Reload", "重新载入"))
        else { return }
        do {
            let pos = editor.caret
            try read(url, as: codec)
            editor.send(SCI_GOTOPOS, min(editor.length, pos))
        } catch { report(error) }
    }
    func checkDisk() {
        guard let url else { return }
        guard let current = FileStamp(url) else {
            missing = true
            return
        }
        guard current != stamp || missing else { return }
        guard current != ignoredStamp else { return }
        ignoredStamp = current
        if !dirty || confirm(name + tr(" changed on disk. Discard your edits?", " 已在磁盘上更改。放弃编辑？"), tr("Reload", "重新载入"))
        {
            reload(as: large == nil ? editor.savedCodec : nil, force: true)
        }
    }
    @discardableResult func save(as choose: Bool = false, copy: Bool = false) -> Bool {
        var destination = url
        if choose || copy || destination == nil {
            let panel = NSSavePanel()
            panel.nameFieldStringValue = name
            panel.directoryURL = url?.deletingLastPathComponent()
            guard panel.runModal() == .OK else { return false }
            destination = panel.url?.standardizedFileURL.resolvingSymlinksInPath()
        }
        guard let path = destination else { return false }
        if app.document(at: path).map({ $0 !== self }) == true || (copy && path.path == url?.path) {
            report(Failure(tr("This file is already open.", "该文件已打开。")))
            return false
        }
        if !copy && prefs.bool(forKey: "formatOnSave") { lsp?.formatBeforeSave() }
        if path.path == url?.path, FileStamp(path) != stamp,
            !confirm(name + tr(" changed on disk.", " 在磁盘上已更改。"), tr("Overwrite", "覆盖"))
        {
            return false
        }
        do {
            if let large {
                try large.flush(editor)
                try large.store.save(path, copy: copy)
            } else {
                let backup = prefs.bool(forKey: "backup")
                if backup, app.document(at: path.appendingPathExtension("bak")) != nil {
                    throw Failure(tr("The backup is open.", "备份文件已打开。"))
                }
                try saveFile(editor.text, to: path, codec: editor.codec, backup: backup)
            }
            if !copy {
                if url != path && large == nil {
                    lsp?.stop()
                    lsp = nil
                    editor.setLanguage(.detect(path, prefix: editor.slice(0..<min(256, editor.length))))
                }
                url = path
                stamp = FileStamp(path)
                missing = false
                ignoredStamp = nil
                recoveredChanges = false
                editor.saved()
                app.remember(path)
                connectLanguageServer()
                lsp?.saved()
                refresh()
            }
            return true
        } catch {
            report(error)
            return false
        }
    }
    func requestClose() -> Bool {
        guard dirty else { return true }
        focus()
        let alert = NSAlert()
        alert.messageText = tr("Save changes to “\(name)”?", "保存对“\(name)”的更改？")
        alert.addButton(withTitle: tr("Save", "保存"))
        alert.addButton(withTitle: tr("Don’t Save", "不保存"))
        alert.addButton(withTitle: tr("Cancel", "取消")).keyEquivalent = "\u{1b}"
        switch alert.runModal() {
        case .alertFirstButtonReturn: return save()
        case .alertSecondButtonReturn: return true
        default: return false
        }
    }
    func autosave(force: Bool = false) {
        guard large == nil, dirty,
            force
                || (prefs.bool(forKey: "autosave") && Date().timeIntervalSince(lastBackup) >= Double(Recovery.interval)
                    && editor.revision != backupRevision)
        else { return }
        let snapshot = Recovery(self)
        lastBackup = snapshot.time
        backupRevision = editor.revision
        Recovery.queue.async { [weak self, draft, backupRevision] in
            do { try snapshot.write(to: Recovery.folder, id: draft, limit: Recovery.limit) } catch {
                DispatchQueue.main.async { [weak self] in
                    if self?.backupRevision == backupRevision { self?.backupRevision = -1 }
                    report(error)
                }
            }
        }
    }
    func showRows(_ title: String, _ rows: [Row], controls: NSView? = nil, kind: String? = nil) {
        paneType = kind
        side.show(title, rows, controls: controls)
        if let panel {
            panel.title = title
            panel.orderFront(nil)
        } else {
            split.splitViewItems[dockEdge.index].isCollapsed = false
        }
    }
    func toggleSidebar() {
        if floating {
            dockSidebar()
        } else if side.rows.isEmpty && paneType == nil {
            browse(url?.deletingLastPathComponent() ?? FileManager.default.homeDirectoryForCurrentUser)
        } else {
            split.splitViewItems[dockEdge.index].isCollapsed.toggle()
        }
    }
    func dragPane(_ point: NSPoint, ending: Bool) {
        if !floating { floatSidebar() }
        guard let panel else { return }
        let bounds = window.frame
        if ending && bounds.insetBy(dx: -20, dy: -20).contains(point) {
            let edges: [(DockEdge, CGFloat)] = [
                (.left, abs(point.x - bounds.minX)), (.right, abs(point.x - bounds.maxX)),
                (.bottom, abs(point.y - bounds.minY)), (.top, abs(point.y - bounds.maxY)),
            ]
            if let closest = edges.min(by: { $0.1 < $1.1 }), closest.1 < 80 {
                setEdge(closest.0)
                return
            }
        }
        let frame = NSRect(
            x: point.x - 48, y: point.y + 40 - panel.frame.height, width: panel.frame.width, height: panel.frame.height)
        let screen = NSScreen.screens.first(where: { $0.frame.contains(point) })
        panel.setFrame(panel.constrainFrameRect(frame, to: screen), display: true)
    }
    func floatSidebar() {
        guard !floating else { return }
        if side.rows.isEmpty && paneType == nil {
            browse(url?.deletingLastPathComponent() ?? FileManager.default.homeDirectoryForCurrentUser)
        }
        let item = split.splitViewItems[dockEdge.index]
        split.removeSplitViewItem(item)
        detached = item
        let floating = NSPanel(
            contentRect: NSRect(x: 0, y: 0, width: 360, height: 480),
            styleMask: [.titled, .closable, .resizable, .utilityWindow], backing: .buffered, defer: false)
        floating.isFloatingPanel = true
        floating.isReleasedWhenClosed = false
        floating.title = side.header.stringValue
        floating.contentViewController = side
        floating.setContentSize(NSSize(width: 360, height: 480))
        floating.minSize = NSSize(width: 220, height: 160)
        floating.delegate = self
        panel = floating
        floating.center()
        floating.orderFront(nil)
        focus()
    }
    func setEdge(_ edge: DockEdge) {
        if !floating && dockEdge == edge { return }
        if !floating {
            let item = split.splitViewItems[dockEdge.index]
            split.removeSplitViewItem(item)
            detached = item
        }
        dockEdge = edge
        dockSidebar()
    }
    func dockSidebar() {
        guard let item = detached else { return }
        panel?.delegate = nil
        panel?.orderOut(nil)
        panel?.contentViewController = nil
        self.panel = nil
        detached = nil
        split.splitView.isVertical = dockEdge.vertical
        item.minimumThickness = dockEdge.vertical ? 245 : 140
        split.insertSplitViewItem(item, at: dockEdge.index)
        item.isCollapsed = false
    }
    func browse(_ folder: URL) { browser.browse(folder) }
    private let tools: [(String, String, String)] = [
        ("sidebar.left", "Sidebar", "侧边栏"), ("doc.badge.plus", "New", "新建"), ("folder", "Open", "打开"),
        ("square.and.arrow.down", "Save", "保存"), ("arrow.uturn.backward", "Undo", "撤销"),
        ("arrow.uturn.forward", "Redo", "重做"), ("bookmark", "Bookmark", "书签"),
        ("text.word.spacing", "Word Wrap", "自动换行"), ("magnifyingglass", "Find", "查找"),
        ("printer", "Print", "打印"), ("list.bullet.rectangle", "Open Documents", "打开的文档"),
        ("scissors", "Cut", "剪切"), ("doc.on.doc", "Copy", "复制"), ("doc.on.clipboard", "Paste", "粘贴"),
        ("arrow.triangle.2.circlepath", "Replace", "替换"), ("plus.magnifyingglass", "Zoom In", "放大"),
        ("minus.magnifyingglass", "Zoom Out", "缩小"),
        ("chevron.left.forwardslash.chevron.right", "Language", "语言"), ("paintpalette", "Language and Style", "语言和样式"),
        ("power", "Quit", "退出"), ("square.and.arrow.down.on.square", "Save As", "另存为"),
        ("doc.badge.arrow.up", "Save Copy", "保存副本"),
        ("delete.left", "Delete", "删除"), ("star", "Favorites", "收藏夹"), ("star.fill", "Toggle Favorite", "切换收藏"),
        ("arrow.up.and.down.text.horizontal", "Toggle Folds", "切换折叠"), ("play", "Execute Document", "执行文档"),
        ("pin", "Always on Top", "总在最前"), ("macwindow.badge.plus", "New Window", "新建窗口"),
        ("folder.badge.gearshape", "Browse Folder", "浏览文件夹"), ("externaldrive", "Save All", "全部保存"),
        ("text.magnifyingglass", "Find in Files", "在文件中查找"),
        ("rectangle.bottomthird.inset.filled", "Search Results", "搜索结果"),
    ]
    func toolbarAllowedItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        tools.map { NSToolbarItem.Identifier($0.0) } + [.space, .flexibleSpace]
    }
    func toolbarDefaultItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        let ids = toolbarAllowedItemIdentifiers(toolbar)
        return [ids[0], .flexibleSpace, ids[1], ids[2], ids[3], .space, ids[4], ids[5], .space, ids[6], ids[8]]
    }
    func toolbar(
        _ toolbar: NSToolbar, itemForItemIdentifier id: NSToolbarItem.Identifier,
        willBeInsertedIntoToolbar flag: Bool
    ) -> NSToolbarItem? {
        guard let i = tools.firstIndex(where: { $0.0 == id.rawValue }) else { return nil }
        let item = NSToolbarItem(itemIdentifier: id)
        item.label = tr(tools[i].1, tools[i].2)
        item.toolTip = item.label
        item.image = NSImage(systemSymbolName: id.rawValue, accessibilityDescription: item.label)
        item.target = self
        item.tag = i
        item.action = #selector(toolbarAction)
        return item
    }
    @objc private func toolbarAction(_ item: NSToolbarItem) {
        switch item.tag {
        case 0:
            if side.rows.isEmpty && paneType == nil {
                browse(url?.deletingLastPathComponent() ?? FileManager.default.homeDirectoryForCurrentUser)
            } else {
                toggleSidebar()
            }
        case 1: app.new()
        case 2: app.chooseFiles()
        case 3: save()
        case 4: editor.send(SCI_UNDO)
        case 5: editor.send(SCI_REDO)
        case 6: editor.toggleBookmark(editor.line)
        case 7: editor.send(SCI_SETWRAPMODE, editor.send(SCI_GETWRAPMODE) == 0 ? 1 : 0)
        case 8: app.search.show()
        case 9: printText()
        case 10: app.listDocuments()
        case 11: editor.send(SCI_CUT)
        case 12: editor.send(SCI_COPY)
        case 13: editor.send(SCI_PASTE)
        case 14: app.search.show(replace: true)
        case 15: editor.send(SCI_ZOOMIN)
        case 16: editor.send(SCI_ZOOMOUT)
        case 17, 23:
            let menu = item.tag == 17 ? app.options(4) : NSMenu()
            if item.tag == 23 {
                menu.identifier = .init("favorites")
                app.menuNeedsUpdate(menu)
            }
            if let event = NSApp.currentEvent { NSMenu.popUpContextMenu(menu, with: event, for: window.contentView!) }
        case 18: app.customizeLanguage()
        case 19: NSApp.terminate(nil)
        case 20: save(as: true)
        case 21: save(copy: true)
        case 22: editor.send(SCI_CLEAR)
        case 24:
            if let path = url?.path {
                let values = prefs.stringArray(forKey: "favorites") ?? []
                prefs.set(values.contains(path) ? values.filter { $0 != path } : values + [path], forKey: "favorites")
            }
        case 25: editor.send(SCI_FOLDALL, Int(SC_FOLDACTION_TOGGLE))
        case 26: executeDocument()
        case 27: window.level = window.level == .floating ? .normal : .floating
        case 28: app.new(separate: true)
        case 29: browse(url?.deletingLastPathComponent() ?? FileManager.default.homeDirectoryForCurrentUser)
        case 30: for doc in app.ordered where doc.dirty { if !doc.save() { break } }
        case 31: app.search.show(files: true)
        default: app.search.showHistory()
        }
    }
}
