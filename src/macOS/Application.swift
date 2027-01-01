import AppKit

func report(_ error: Error) {
    NSAlert(error: error).runModal()
}
func confirm(_ title: String, _ action: String, details: String = "") -> Bool {
    let alert = NSAlert()
    alert.messageText = title
    alert.informativeText = details
    alert.addButton(withTitle: action)
    alert.addButton(withTitle: tr("Cancel", "取消"))
    return alert.runModal() == .alertFirstButtonReturn
}
func prompt(_ title: String, _ value: String = "") -> String? {
    let alert = NSAlert()
    alert.messageText = title
    let field = NSTextField(string: value)
    field.frame.size = NSSize(width: 360, height: 24)
    alert.accessoryView = field
    alert.window.initialFirstResponder = field
    alert.addButton(withTitle: tr("OK", "确定"))
    alert.addButton(withTitle: tr("Cancel", "取消"))
    return alert.runModal() == .alertFirstButtonReturn ? field.stringValue : nil
}

struct Snapshot: Codable {
    let url: URL?
    let stamp: FileStamp?
    let text: String?
    let codec: Codec
    let language: String
    let caret: Int
    let zoom: Int
    let zoomPercent: Int?
    let region: Int?
    let dialect: Int?
    let variantID: String?
    let localTheme: String?
    let locked: Bool
    let bookmarks: [Int]
    let layout: PaneLayout?
    let styles: [String: LanguageOverride]?
    let selectionAnchor: Int?
    let wrapMode: Int?
    let firstVisible: Int?
    let windowFrame: String?
    let groupStart: Bool?
    let focused: Bool?
    let tabWidth: Int?
    let useTabs: Bool?
    init(_ doc: Document) {
        let e = doc.editor
        layout = doc.paneLayout
        styles = e.localStyles
        selectionAnchor = e.send(SCI_GETANCHOR)
        wrapMode = e.send(SCI_GETWRAPMODE)
        firstVisible = e.send(SCI_GETFIRSTVISIBLELINE)
        tabWidth = e.send(SCI_GETTABWIDTH)
        useTabs = e.send(SCI_GETUSETABS) != 0
        groupStart = doc.tabs.first === doc
        windowFrame = NSStringFromRect(doc.window.frame)
        focused = doc.app.active === doc
        url = doc.url
        stamp = doc.stamp
        text = doc.dirty || url == nil ? e.text : nil
        codec = e.codec
        language = e.language.id
        region = doc.large?.region.lowerBound
        dialect = e.language.dialect
        variantID = e.language.variantID
        localTheme = e.localTheme?.name
        caret = e.caret
        let percent = e.send(SCI_GETZOOM)
        zoomPercent = percent
        let base = max(1, e.send(SCI_STYLEGETSIZE, Int(STYLE_DEFAULT)))
        zoom = (base * percent + 50) / 100 - base
        locked = e.readOnly
        var values = [Int]()
        var pos = e.send(SCI_MARKERNEXT, 0, 1)
        while pos >= 0 {
            values.append(pos)
            pos = e.send(SCI_MARKERNEXT, pos + 1, 1)
        }
        bookmarks = values
    }
}

final class Application: NSObject, NSApplicationDelegate {
    var documents: [Document] = []
    private weak var startupBlank: Document?
    var arguments: [String] = []
    var serial = 0
    var tabSettings = TabSettings()
    private(set) var renderer = RenderingTechnology.initial(
        preferences: prefs, environment: ProcessInfo.processInfo.environment)
    var timer: Timer?
    var watching = false
    var quitting = false
    var checkingUpdates = false
    weak var pasteTarget: Document?
    var clipboardSequence = 0

    func setRenderer(_ value: RenderingTechnology) {
        guard value == .quartz || SCIContentView.supportsMetal() else { return }
        renderer = value
        prefs.set(value.rawValue, forKey: "renderer")
        for doc in documents { doc.editor.view.content().metalEnabled = value == .metal }
    }

    func recordClipboard(_ board: NSPasteboard = .general) {
        guard let doc = pasteTarget, documents.contains(doc), board.changeCount != clipboardSequence else { return }
        clipboardSequence = board.changeCount
        guard !doc.editor.readOnly, let text = board.string(forType: .string), !text.isEmpty else { return }
        let e = doc.editor
        e.send(SCI_BEGINUNDOACTION)
        e.replace(e.length..<e.length, with: (e.length == 0 ? "" : e.eol.bytes) + text, selectResult: false)
        e.send(SCI_ENDUNDOACTION)
    }
    func setPasteTarget(_ doc: Document?, board: NSPasteboard = .general) {
        pasteTarget?.window.subtitle = ""
        pasteTarget = doc
        doc?.window.subtitle = tr("Clipboard capture enabled", "正在收集剪贴板文本")
        clipboardSequence = board.changeCount
    }
    var lastServerMessage = tr("No language server connected.", "未连接语言服务器。")
    private var keyMonitor: Any?
    private var appearance: NSKeyValueObservation?
    lazy var projects = Projects(self)
    lazy var search = SearchPanel(app: self)
    lazy var fileWindow = FileWindow()
    weak var lastActive: Document?
    var active: Document? {
        if let main = NSApp.mainWindow, let doc = documents.first(where: { $0.window === main }) { return doc }
        if let key = documents.first(where: { $0.window.isKeyWindow }) { return key }
        guard let lastActive, documents.contains(lastActive) else { return nil }
        return lastActive
    }
    var ordered: [Document] {
        var result: [Document] = []
        for doc in documents where !result.contains(doc) {
            result.append(contentsOf: doc.tabs)
        }
        return result
    }
    private let session = support.appendingPathComponent("Session.json")

    func applicationWillFinishLaunching(_ notification: Notification) {
        NSWindow.allowsAutomaticWindowTabbing = true
        do { try reloadLanguages() } catch { DispatchQueue.main.async { report(error) } }
        Themes.load(prefs.string(forKey: "theme") ?? Themes.systemName)
        installMenus()
        keyMonitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .scrollWheel, .leftMouseDown]) {
            [weak self] event in
            if event.type == .leftMouseDown {
                if let doc = self?.active, doc.attribution.click(doc, event: event) { return nil }
                return event
            }
            if event.type == .keyDown && event.keyCode == 53, let doc = self?.active, doc.attribution.cardVisible {
                doc.attribution.dismiss()
                return nil
            }
            if let doc = self?.active, let large = doc.large, event.window === doc.window {
                let editor = doc.editor
                let wheel = event.type == .scrollWheel
                let view = editor.view
                let point = view.convert(event.locationInWindow, from: nil)
                let drive =
                    wheel
                    ? view.bounds.contains(point) && abs(event.scrollingDeltaY) > 0
                    : doc.window.firstResponder === view.content() && [116, 121, 125, 126].contains(event.keyCode)
                        && event.modifierFlags.intersection([.command, .option, .shift, .control]).isEmpty
                if drive {
                    let forward = wheel ? event.scrollingDeltaY < 0 : event.keyCode == 121 || event.keyCode == 125
                    do {
                        if try large.scroll(editor, forward: forward, keyboard: !wheel) { doc.refresh() }
                    } catch {
                        report(error)
                        return nil
                    }
                }
            }
            guard event.type == .keyDown else { return event }
            if self?.editorKey(event) == true { return nil }
            guard event.keyCode == 48, prefs.bool(forKey: "latex"),
                event.modifierFlags.intersection([.command, .option, .control, .shift]).isEmpty,
                let doc = self?.active, event.window === doc.window,
                event.window?.firstResponder === doc.editor.view.content(),
                doc.editor.completeLaTeX()
            else { return event }
            return nil
        }
        appearance = NSApp.observe(\.effectiveAppearance) { [weak self] _, _ in
            if prefs.string(forKey: "theme") == nil { Themes.load(Themes.systemName) }
            self?.documents.forEach {
                let editor = $0.editor
                if editor.localTheme?.name == "" { editor.localTheme = try? Themes.selection("") }
                if (editor.localTheme?.name ?? prefs.string(forKey: "theme") ?? "").isEmpty { editor.refreshTheme() }
            }
        }
    }
    func applicationDidFinishLaunching(_ notification: Notification) {
        if let failure = prefs.failure { report(failure) }
        if let token = ProcessInfo.processInfo.environment["MULTIPAD4_RESTART"], UUID(uuidString: token) != nil {
            let path = support.appendingPathComponent("Restart-" + token + ".json")
            if restore(path) { try? FileManager.default.removeItem(at: path) }
        } else if prefs.bool(forKey: "restore"), FileManager.default.fileExists(atPath: session.path) {
            restore(session)
        }
        if prefs.bool(forKey: "automaticUpdates") { checkUpdates(automatic: true) }
        do { try commandLine(arguments) } catch { report(error) }
        createStartupDocumentIfNeeded()
        NSApp.activate(ignoringOtherApps: true)
        timer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in self?.poll() }
    }
    func application(_ sender: NSApplication, open urls: [URL]) { urls.forEach { open($0) } }
    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        if documents.isEmpty { new() }
        return true
    }
    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        if quitting { return .terminateNow }
        if prefs.bool(forKey: "restore") {
            guard saveSession(session) else { return .terminateCancel }
        } else {
            for doc in ordered where !doc.requestClose() { return .terminateCancel }
        }
        if !prefs.bool(forKey: "noSaveOnExit") && prefs.failure == nil && !savePreferences() {
            if !confirm(tr("Quit without saving settings?", "不保存设置并退出？"), tr("Quit", "退出")) { return .terminateCancel }
        }
        search.stop()
        for doc in documents { doc.lsp?.stop() }
        Recovery.queue.sync {}
        quitting = true
        return .terminateNow
    }
    func poll() {
        guard !watching, NSApp.modalWindow == nil else { return }
        watching = true
        recordClipboard()
        defer { watching = false }
        for doc in documents where documents.contains(doc) {
            if !prefs.bool(forKey: "noWatch") { doc.checkDisk() }
            doc.lsp?.sync()
            doc.autosave()
        }
    }
    func createStartupDocumentIfNeeded() {
        if documents.isEmpty { startupBlank = new() }
    }
    @discardableResult func new(separate: Bool = false) -> Document {
        serial += 1
        let doc = Document(app: self, title: tr("Untitled ", "未命名 ") + String(serial))
        doc.editor.load(try! FileText(Data()))
        doc.editor.codec = Codec.named(prefs.string(forKey: "newEncoding") ?? "UTF-8") ?? .utf8
        doc.editor.eol = EOL(rawValue: prefs.string(forKey: "newEnding") ?? "LF") ?? .lf
        doc.editor.saved()
        show(doc, separate: separate)
        return doc
    }
    func show(_ doc: Document, separate: Bool = false) {
        let parent = active ?? documents.last
        if separate { doc.window.tabbingMode = .disallowed }
        documents.append(doc)
        if tabSettings.fixed {
            let group = (!separate ? parent?.fixedGroup : nil) ?? FixedGroup()
            group.attach(doc, after: parent)
            if separate || parent == nil { doc.window.center() }
        } else if !separate, let parent {
            parent.window.addTabbedWindow(doc.window, ordered: .above)
        } else {
            doc.window.center()
            if let parent {
                doc.window.cascadeTopLeft(from: NSPoint(x: parent.window.frame.minX, y: parent.window.frame.maxY))
            }
        }
        doc.focus()
        if !tabSettings.fixed { doc.window.tabbingMode = .preferred }
        doc.refresh()
    }
    // URL equality also compares the base URL. Directory enumerators can
    // return relative URLs for a file already opened with an absolute path.
    func document(at path: URL) -> Document? {
        let canonical = path.standardizedFileURL.resolvingSymlinksInPath().path
        return documents.first { $0.url?.path == canonical }
    }
    @discardableResult func open(
        _ input: URL, as codec: Codec? = nil, separate: Bool = false, fromRecent: Bool = false
    ) -> Document? {
        let url = input.standardizedFileURL.resolvingSymlinksInPath()
        if let doc = document(at: url) {
            doc.focus()
            if let codec { doc.reload(as: codec) }
            return doc
        }
        if (try? url.resourceValues(forKeys: [.isDirectoryKey]))?.isDirectory == true {
            (active ?? new()).browse(url)
            return nil
        }
        do {
            let doc = Document(app: self, title: url.lastPathComponent)
            try doc.read(url, as: codec)
            // Only the sole launch placeholder is eligible. Showing a tab can trigger
            // window callbacks, so check its current contents immediately before closing.
            let blank = !separate && documents.count == 1 ? startupBlank : nil
            show(doc, separate: separate)
            remember(url)
            if let blank, documents.contains(blank), blank.url == nil, !blank.dirty, blank.editor.length == 0 {
                blank.window.close()
            }
            return doc
        } catch {
            updateRecentFiles(input, fromRecent: fromRecent, error: error as NSError)
            report(error)
            return nil
        }
    }
    func remember(_ url: URL) {
        NSDocumentController.shared.noteNewRecentDocumentURL(url)
        updateRecentFiles(url, fromRecent: false, error: nil)
    }
    private func updateRecentFiles(_ url: URL, fromRecent: Bool, error: NSError?) {
        let paths = prefs.stringArray(forKey: "recent") ?? []
        if let updated = MPRecentFilesAfterOpen(paths, url.path, fromRecent, error) {
            prefs.set(updated, forKey: "recent")
        }
    }
    func chooseFiles() {
        let panel = NSOpenPanel()
        panel.allowsMultipleSelection = true
        if panel.runModal() == .OK { panel.urls.forEach { open($0) } }
    }
    func close(_ docs: [Document]) {
        for doc in docs {
            guard doc.requestClose() else { break }
            doc.window.close()
        }
    }
    func saveSession(_ url: URL) -> Bool {
        do {
            for doc in documents where doc.large != nil && doc.dirty {
                guard
                    confirm(
                        tr("Save large file before saving the session?", "保存会话前需要先保存大文件。"), tr("Save", "保存"),
                        details: doc.name), doc.save()
                else { return false }
            }
            try FileManager.default.createDirectory(
                at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            guard document(at: url) == nil else {
                throw Failure(tr("The session destination is open for editing.", "会话目标文件已在编辑器中打开。"))
            }
            try JSONEncoder().encode(ordered.map(Snapshot.init)).write(to: url, options: .atomic)
            return true
        } catch {
            report(error)
            return false
        }
    }
    @discardableResult func restore(_ url: URL) -> Bool {
        do {
            let states = try JSONDecoder().decode([Snapshot].self, from: Data(contentsOf: url))
            guard states.allSatisfy({ Codec.all.contains($0.codec) && ($0.url?.isFileURL ?? true) }) else {
                throw Failure(tr("Unsupported session data.", "不支持的会话数据。"))
            }
            var focus: Document?
            var restored = [(Document, PaneLayout)]()
            var needsWindow = false
            for state in states {
                if state.groupStart == true { needsWindow = true }
                if let path = state.url, document(at: path) != nil { continue }
                let doc: Document
                if let text = state.text {
                    doc = new(separate: needsWindow)
                    doc.url = state.url
                    doc.stamp = state.stamp
                    doc.editor.codec = state.codec
                    doc.editor.eol = EOL.detect(text)
                    doc.editor.replace(0..<0, with: text)
                    if state.url != nil { doc.recoveredChanges = true }
                } else if let path = state.url,
                    let opened = open(
                        path, as: (state.stamp?.size ?? 0) >= LargeFile.threshold ? nil : state.codec,
                        separate: needsWindow)
                {
                    doc = opened
                } else {
                    continue
                }
                if state.focused == true { focus = doc }
                if needsWindow, let frame = state.windowFrame { doc.window.restoreFrame(frame) }
                needsWindow = false
                if let layout = state.layout { restored.append((doc, layout)) }
                let e = doc.editor
                e.localStyles = state.styles ?? [:]
                if let name = state.localTheme { e.localTheme = try? Themes.selection(name) }
                if let large = doc.large, let start = state.region {
                    let pos = min(max(0, start), large.store.length)
                    try large.display(e, at: pos + min(large.store.length - pos, LargeFile.window / 2))
                } else if var lang = Language.all.first(where: { $0.id == state.language }) {
                    lang.restoreVariant(state.variantID, dialect: state.dialect)
                    e.setLanguage(lang)
                }
                // Older sessions stored the point delta from the default font.
                let base = max(1, e.send(SCI_STYLEGETSIZE, Int(STYLE_DEFAULT)))
                let legacy = (base + min(100, max(-10, state.zoom))) * 100 / base
                e.send(SCI_SETZOOM, min(500, max(10, state.zoomPercent ?? legacy)))
                if let wrap = state.wrapMode { e.send(SCI_SETWRAPMODE, min(3, max(0, wrap))) }
                if let width = state.tabWidth, (1...64).contains(width) { e.send(SCI_SETTABWIDTH, width) }
                if let tabs = state.useTabs { e.send(SCI_SETUSETABS, tabs ? 1 : 0) }
                for row in state.bookmarks where row >= 0 && row < e.send(SCI_GETLINECOUNT) { e.toggleBookmark(row) }
                e.send(
                    SCI_SETSEL, max(0, min(state.selectionAnchor ?? state.caret, e.length)),
                    max(0, min(state.caret, e.length)))
                if let first = state.firstVisible {
                    e.send(SCI_SETFIRSTVISIBLELINE, max(0, min(first, e.send(SCI_GETLINECOUNT) - 1)))
                }
                e.readOnly = state.locked
                doc.refresh()
            }
            for (doc, layout) in restored { doc.restorePane(layout) }
            focus?.focus()
            return true
        } catch {
            report(error)
            return false
        }
    }
}
