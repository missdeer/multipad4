import AppKit

final class Attribution: NSResponder, NSPopoverDelegate {
    var enabled = true
    private var generation = 0
    private var line = -1
    private var revision = -1
    private var path: URL?
    private var inWorkTree: Bool?
    private var timer: Timer?

    private var commitHash = ""
    private let padding = "        "
    private var summary = ""
    private var cached = ""
    private var loading = false
    private var popover: NSPopover?
    private var pinned = false
    private var wantsCard = false
    private var tracking: [(NSView, NSTrackingArea)] = []
    private weak var pointerArea: NSTrackingArea?
    private var closeTimer: Timer?
    var cardVisible: Bool { popover?.isShown == true }
    private func track(_ view: NSView, rect: NSRect, inside: Bool) {
        var options: NSTrackingArea.Options = [.activeAlways, .mouseEnteredAndExited]
        if inside { options.insert(.assumeInside) }
        let area = NSTrackingArea(rect: rect, options: options, owner: self, userInfo: nil)
        tracking.append((view, area))
        view.addTrackingArea(area)
    }
    private func stopTracking() {
        closeTimer?.invalidate()
        closeTimer = nil
        pointerArea = nil
        for (view, area) in tracking { view.removeTrackingArea(area) }
        tracking.removeAll()
    }
    override func mouseEntered(with event: NSEvent) {
        pointerArea = event.trackingArea
        closeTimer?.invalidate()
        closeTimer = nil
    }
    override func mouseExited(with event: NSEvent) {
        guard !pinned, wantsCard else { return }
        // AppKit may deliver the new area's entry before the previous area's exit.
        if let pointerArea, let exited = event.trackingArea, pointerArea !== exited { return }
        pointerArea = nil
        closeTimer?.invalidate()
        closeTimer = Timer.scheduledTimer(withTimeInterval: 0.6, repeats: false) { [weak self] _ in
            self?.dismiss()
        }
    }
    func dismiss() {
        stopTracking()
        wantsCard = false
        pinned = false
        popover?.delegate = nil
        popover?.close()
        popover = nil
    }
    func popoverDidClose(_ notification: Notification) {
        popover = nil
        dismiss()
    }
    // Scintilla reports both dwell and position coordinates relative to the scroll view, including the ruler.
    func frame(_ editor: Editor) -> NSRect? {
        guard enabled, line >= 0, line == editor.line, revision == editor.revision, !commitHash.isEmpty else { return nil }
        let end = editor.send(SCI_GETLINEENDPOSITION, line)
        // Scintilla leaves one character of space before the annotation.
        let x = editor.send(SCI_POINTXFROMPOSITION, 0, end) + editor.string(SCI_TEXTWIDTH, 253, " " + padding)
        let y = editor.send(SCI_POINTYFROMPOSITION, 0, end)
        let height = editor.send(SCI_TEXTHEIGHT, line)
        let width = editor.string(SCI_TEXTWIDTH, 253, summary)
        return NSRect(x: x, y: y, width: width, height: height)
    }
    func click(_ doc: Document, event: NSEvent) -> Bool {
        guard event.window === doc.window, let rect = frame(doc.editor),
            let scroll = doc.editor.view.content().enclosingScrollView,
            rect.contains(scroll.convert(event.locationInWindow, from: nil))
        else { return false }
        present(doc, pin: true)
        return true
    }
    func hover(_ doc: Document, x: Int, y: Int) -> Bool {
        guard let rect = frame(doc.editor), rect.contains(NSPoint(x: x, y: y)) else { return false }
        present(doc, pin: false)
        return true
    }
    func present(_ doc: Document, pin: Bool) {
        guard !commitHash.isEmpty, let path = doc.url else { return }
        wantsCard = true
        if pin {
            pinned = true
            stopTracking()
        }
        let view = doc.editor.view.content()!
        let anchor = frame(doc.editor).map { view.convert($0, from: view.enclosingScrollView) }
        if !pinned, tracking.isEmpty, let anchor {
            track(view, rect: anchor, inside: true)
        }
        if cardVisible { return }
        if !cached.isEmpty {
            let pop = NSPopover()
            pop.delegate = self
            pop.behavior = .transient
            pop.animates = false
            pop.contentViewController = CommitCard(doc: doc, hash: commitHash, details: cached)
            popover = pop
            let fallback = NSRect(x: view.visibleRect.midX, y: view.visibleRect.midY, width: 1, height: 1)
            pop.show(relativeTo: anchor ?? fallback, of: view, preferredEdge: .maxY)
            if !pinned, let card = pop.contentViewController?.view {
                track(card, rect: card.bounds, inside: false)
            }
            return
        }
        guard !loading else { return }
        loading = true
        let request = generation
        execute(
            "/usr/bin/git", ["show", "--no-ext-diff", "--no-textconv", "--format=fuller", "--numstat", commitHash],
            dir: path.deletingLastPathComponent()
        ) { [weak self, weak doc] info in
            guard let self, let doc, self.generation == request else { return }
            self.loading = false
            guard doc.url == path, doc.editor.line == self.line, doc.editor.revision == self.revision else { return }
            self.cached = info
            if self.wantsCard && doc === doc.app.active && !info.isEmpty { self.present(doc, pin: self.pinned) }
        }
    }
    private func clear(_ editor: Editor) {
        dismiss()
        commitHash = ""
        cached = ""
        loading = false
        timer?.invalidate()
        generation &+= 1
        if !summary.isEmpty {
            // Edits may have moved the annotation. A caret move only affects the old line.
            if revision == editor.revision {
                editor.send(SCI_EOLANNOTATIONSETTEXT, line, 0)
            } else {
                editor.send(SCI_EOLANNOTATIONCLEARALL)
            }
            summary = ""
        }
        line = -1
    }
    func stop(_ doc: Document) {
        enabled = false
        clear(doc.editor)
    }
    private static func hasWorkTree(_ directory: URL) -> Bool {
        var root = directory
        while root.path != "/" {
            // Linked worktrees and submodules have a .git file instead of a directory.
            if FileManager.default.fileExists(atPath: root.appendingPathComponent(".git", isDirectory: false).path) {
                return true
            }
            root.deleteLastPathComponent()
        }
        return false
    }
    func update(_ doc: Document, force: Bool = false, details: Bool = false) {
        guard enabled || details else { return }
        let e = doc.editor
        guard let url = doc.url, doc.large == nil, e.length <= 16 * 1024 * 1024,
            e.eol != .cr, e.codec.encoding == .utf8
        else {
            if line >= 0 { clear(e) }
            if details {
                report(
                    Failure(
                        tr(
                            "Git blame needs a UTF-8 file up to 16 MiB with LF or CRLF endings.",
                            "Git 行信息需要使用 LF 或 CRLF 换行的 UTF-8 文件，最大 16 MiB。")))
            }
            return
        }
        if force || path != url { inWorkTree = nil }
        guard inWorkTree != false, force || e.line != line || revision != e.revision || path != url else { return }
        clear(e)
        line = e.line
        revision = e.revision
        path = url
        let request = generation
        let row = line
        let version = revision
        timer = Timer.scheduledTimer(withTimeInterval: force ? 0.01 : 0.6, repeats: false) { [weak doc, weak self] _ in
            guard let self, let doc, self.generation == request, doc.url == url,
                doc.editor.revision == version, doc.editor.line == row
            else { return }
            let directory = url.deletingLastPathComponent()
            if !force && self.inWorkTree == nil {
                self.inWorkTree = Self.hasWorkTree(directory)
                guard self.inWorkTree == true else { return }
            }
            let input = Data(doc.editor.codec.bom) + MPBytes(doc.editor.view, 0, doc.editor.length)
            execute(
                "/usr/bin/git",
                ["blame", "--porcelain", "--contents", "-", "-L", "\(row+1),\(row+1)", "--", url.lastPathComponent],
                dir: directory, input: input
            ) { [weak self, weak doc] output in
                guard let self, let doc, self.generation == request, doc.editor.revision == version, doc.url == url,
                    doc.editor.line == row
                else { return }
                let lines = output.components(separatedBy: "\n")
                let hash = String(lines.first?.split(separator: " ").first ?? "")
                guard [40, 64].contains(hash.count), hash.allSatisfy(\.isHexDigit) else {
                    if details { report(Failure(output)) }
                    return
                }
                func value(_ key: String) -> String {
                    String(lines.first(where: { $0.hasPrefix(key + " ") })?.dropFirst(key.count + 1) ?? "")
                }
                let date = Date(timeIntervalSince1970: TimeInterval(value("author-time")) ?? 0)
                let committed = !hash.allSatisfy { $0 == "0" }
                let title =
                    committed
                    ? [value("author"), date.formatted(date: .numeric, time: .omitted), value("summary")].joined(
                        separator: " · ")
                    : tr("Uncommitted changes", "尚未提交的更改")
                self.inWorkTree = true
                self.commitHash = committed ? hash : ""
                if self.enabled {
                    self.summary = title
                    let e = doc.editor
                    e.send(SCI_STYLESETFORE, 253, 0x90897d)
                    e.send(SCI_STYLESETITALIC, 253, 1)
                    e.string(SCI_EOLANNOTATIONSETTEXT, row, self.padding + title)
                    e.send(SCI_EOLANNOTATIONSETSTYLE, row, 253)
                    e.send(SCI_EOLANNOTATIONSETVISIBLE, 1)
                }
                guard details else { return }
                if !committed {
                    report(Failure(title))
                    return
                }
                self.present(doc, pin: true)
            }
        }
    }
}

private final class CommitCard: NSViewController {
    weak var doc: Document?
    private let commit: String
    private let details: String
    init(doc: Document, hash: String, details: String) {
        self.doc = doc
        commit = hash
        self.details = details
        super.init(nibName: nil, bundle: nil)
    }
    required init?(coder: NSCoder) { nil }
    override func loadView() {
        let title = NSTextField(labelWithString: String(commit.prefix(12)))
        title.font = .monospacedSystemFont(ofSize: 13, weight: .medium)
        let open = NSButton(title: tr("Open Commit", "打开提交"), target: self, action: #selector(openCommit))
        let copy = NSButton(title: tr("Copy Hash", "复制哈希值"), target: self, action: #selector(copyHash))
        let heading = NSStackView(views: [title, NSView(), copy, open])
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        let text = NSTextView(frame: NSRect(x: 0, y: 0, width: 480, height: 230))
        text.isEditable = false
        text.isVerticallyResizable = true
        text.drawsBackground = false
        text.textContainer?.widthTracksTextView = true
        text.font = .monospacedSystemFont(ofSize: 12, weight: .regular)
        text.string = details
        text.menu?.addItem(withTitle: tr("Copy Hash", "复制哈希值"), action: #selector(copyHash), keyEquivalent: "").target =
            self
        scroll.documentView = text
        let stack = NSStackView(views: [heading, scroll])
        stack.orientation = .vertical
        stack.edgeInsets = NSEdgeInsets(top: 12, left: 12, bottom: 12, right: 12)
        heading.widthAnchor.constraint(equalToConstant: 480).isActive = true
        scroll.widthAnchor.constraint(equalToConstant: 480).isActive = true
        scroll.heightAnchor.constraint(equalToConstant: 260).isActive = true
        stack.frame.size = stack.fittingSize
        view = stack
        preferredContentSize = stack.fittingSize
    }
    @objc func copyHash() { clipboard(commit) }
    @objc func openCommit() {
        guard let doc else { return }
        doc.attribution.dismiss()
        doc.focus()
        doc.app.run("/usr/bin/git", ["show", "--no-ext-diff", "--no-textconv", commit], title: commit)
    }
}
