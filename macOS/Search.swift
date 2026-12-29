import AppKit

struct Query {
    let regex: NSRegularExpression
    let template: String
    let literal: String?
    let literalReplacement: String
    let flags: Int
    let wrap: Bool
    var region: NSRange?

    init(
        _ pattern: String, replacement: String = "", mode: Int = 0, sensitive: Bool = false, word: Bool = false,
        wrap: Bool = true, dotAll: Bool = false
    ) throws {
        self.wrap = wrap
        guard !pattern.isEmpty else { throw Failure(tr("Enter text to find.", "请输入查找内容。")) }
        func expand(_ raw: String) -> String {
            guard mode == 1 else { return raw }
            var out = ""
            var iterator = raw.makeIterator()
            while let c = iterator.next() {
                if c == "\\", let next = iterator.next() {
                    out += ["n": "\n", "r": "\r", "t": "\t", "0": "\0", "\\": "\\"][next] ?? "\\" + String(next)
                } else {
                    out.append(c)
                }
            }
            return out
        }
        var value = mode == 2 ? pattern : NSRegularExpression.escapedPattern(for: expand(pattern))
        literalReplacement = expand(replacement)
        literal = mode == 2 ? nil : expand(pattern)
        flags = (sensitive ? Int(SCFIND_MATCHCASE) : 0) | (word ? Int(SCFIND_WHOLEWORD) : 0)
        if word { value = "(?<!\\w)(?:\(value))(?!\\w)" }
        if dotAll && mode == 2 { value = "(?s)" + value }
        regex = try NSRegularExpression(
            pattern: value, options: sensitive ? [.anchorsMatchLines] : [.anchorsMatchLines, .caseInsensitive])
        template = mode == 2 ? replacement : NSRegularExpression.escapedTemplate(for: expand(replacement))
    }
    func count(_ text: String) -> Int {
        regex.numberOfMatches(in: text, range: region ?? NSRange(location: 0, length: text.utf16.count))
    }
    func hits(_ text: String) -> [NSTextCheckingResult] {
        regex.matches(in: text, range: region ?? NSRange(location: 0, length: text.utf16.count))
    }
    func replace(_ text: String) -> String {
        regex.stringByReplacingMatches(
            in: text, range: region ?? NSRange(location: 0, length: text.utf16.count), withTemplate: template)
    }
    func replaceAll(_ editor: Editor) -> Int {
        guard !editor.readOnly else { return 0 }
        let text = editor.text
        let matches = hits(text)
        let edits = matches.map { regex.replacementString(for: $0, in: text, offset: 0, template: template) }
        let original = editor.selection
        let oldLength = editor.length
        apply(editor, hits: matches, edits: edits)
        if region != nil { editor.select(original.lowerBound..<(original.upperBound + editor.length - oldLength)) }
        return matches.count
    }
    func apply(_ editor: Editor, hits matches: [NSTextCheckingResult], edits: [String]) {
        editor.send(SCI_BEGINUNDOACTION)
        defer { editor.send(SCI_ENDUNDOACTION) }
        let ranges = editor.byteRanges(matches)
        for (string, range) in zip(edits.reversed(), ranges.reversed()) {
            editor.replace(range, with: string, selectResult: false)
        }
    }
}

extension Editor {
    // Scintilla stores UTF-8 offsets and ICU returns UTF-16 offsets. Advance
    // from each previous match to avoid walking the document from byte zero.
    func byteRanges(_ hits: [NSTextCheckingResult]) -> [Range<Int>] {
        var cursor = 0
        var units = 0
        return hits.map { hit in
            let start = send(SCI_POSITIONRELATIVECODEUNITS, cursor, hit.range.location - units)
            cursor = send(SCI_POSITIONRELATIVECODEUNITS, start, hit.range.length)
            units = NSMaxRange(hit.range)
            return start..<cursor
        }
    }
    func byteRange(_ range: NSRange) -> Range<Int> {
        let start = send(SCI_POSITIONRELATIVECODEUNITS, 0, range.location)
        return start..<send(SCI_POSITIONRELATIVECODEUNITS, start, range.length)
    }
    func find(_ query: Query, previous: Bool = false, replace: Bool = false) -> Bool {
        if let literal = query.literal, !replace {
            send(SCI_SETSEARCHFLAGS, query.flags)
            let start = previous ? selection.lowerBound : selection.upperBound
            let limit = previous ? 0 : length
            for (a, b) in [(start, limit), (previous ? length : 0, start)].prefix(query.wrap ? 2 : 1) {
                send(SCI_SETTARGETRANGE, a, b)
                if string(SCI_SEARCHINTARGET, literal.utf8.count, literal) >= 0 {
                    select(send(SCI_GETTARGETSTART)..<send(SCI_GETTARGETEND))
                    return true
                }
            }
            return false
        }
        let text = self.text
        let hits = query.hits(text)
        let start = send(SCI_COUNTCODEUNITS, 0, selection.lowerBound)
        let end = start + send(SCI_COUNTCODEUNITS, selection.lowerBound, selection.upperBound)
        if replace, let hit = hits.first(where: { $0.range == NSRange(location: start, length: end - start) }) {
            let result = query.regex.replacementString(for: hit, in: text, offset: 0, template: query.template)
            self.replace(selection, with: result, selectResult: false)
            return true
        }
        let match =
            previous
            ? hits.last { NSMaxRange($0.range) <= start && $0.range.location < start } ?? (query.wrap ? hits.last : nil)
            : hits.first { $0.range.location >= end && NSMaxRange($0.range) > start } ?? (query.wrap ? hits.first : nil)
        guard let match else { return false }
        select(byteRange(match.range))
        return true
    }
}

final class SearchPanel: NSObject, NSWindowDelegate {
    unowned let app: Application
    let panel = NSPanel(
        contentRect: NSRect(x: 0, y: 0, width: 520, height: 240),
        styleMask: [.titled, .closable, .utilityWindow], backing: .buffered, defer: false)
    let find = NSSearchField()
    let replacement = NSTextField()
    let mode = NSPopUpButton()
    let scope = NSPopUpButton()
    let filter = NSTextField(string: "*")
    let folder = NSTextField()
    let sensitive = NSButton(checkboxWithTitle: tr("Match Case", "区分大小写"), target: nil, action: nil)
    let word = NSButton(checkboxWithTitle: tr("Whole Word", "全字匹配"), target: nil, action: nil)
    let wrap = NSButton(checkboxWithTitle: tr("Wrap Around", "循环查找"), target: nil, action: nil)
    let dot = NSButton(checkboxWithTitle: tr("Dot Matches Newline", "点号匹配换行"), target: nil, action: nil)
    let hidden = NSButton(checkboxWithTitle: tr("Hidden Folders", "隐藏文件夹"), target: nil, action: nil)
    let opacity = NSSlider(value: 100, minValue: 35, maxValue: 100, target: nil, action: nil)
    let fade = NSPopUpButton()
    private var history: [(String, SearchPages)] = []
    let recursive = NSButton(checkboxWithTitle: tr("Subfolders", "子文件夹"), target: nil, action: nil)
    let status = NSTextField(labelWithString: "")
    let queue = OperationQueue()
    var generation = 0
    private var activeScan: MPStore?
    private var folderSearch: FolderSearch?

    init(app: Application) {
        self.app = app
        super.init()
        panel.isReleasedWhenClosed = false
        panel.delegate = self
        panel.isFloatingPanel = true
        panel.title = tr("Find and Replace", "查找和替换")
        panel.center()
        mode.addItems(withTitles: [tr("Plain Text", "普通文本"), tr("Extended", "扩展转义"), tr("Regular Expression", "正则表达式")])
        scope.addItems(withTitles: [tr("Current Tab", "当前标签"), tr("All Tabs", "所有标签"), tr("Folder", "文件夹")])
        recursive.state = prefs.bool(forKey: "noRecursive") ? .off : .on
        scope.addItem(withTitle: tr("Selection", "选区"))
        wrap.state = prefs.bool(forKey: "noWrapSearch") ? .off : .on
        dot.state = prefs.bool(forKey: "searchDot") ? .on : .off
        sensitive.state = prefs.bool(forKey: "searchCase") ? .on : .off
        word.state = prefs.bool(forKey: "searchWord") ? .on : .off
        hidden.state = prefs.bool(forKey: "searchHidden") ? .on : .off
        mode.selectItem(at: min(2, max(0, prefs.integer(forKey: "searchMode"))))
        fade.addItems(withTitles: [tr("Opaque", "不透明"), tr("Always", "总是透明"), tr("When Inactive", "失焦时透明")])
        for item in [fade, opacity] as [NSControl] {
            item.target = self
            item.action = #selector(transparency)
        }
        opacity.doubleValue = 78
        opacity.widthAnchor.constraint(equalToConstant: 108).isActive = true
        queue.maxConcurrentOperationCount = 1
        func button(_ title: String, _ tag: Int) -> NSButton {
            let button = NSButton(title: title, target: self, action: #selector(action))
            button.tag = tag
            return button
        }
        let next = button(tr("Next", "下一个"), 0)
        next.keyEquivalent = "\r"
        find.placeholderString = tr("Find", "查找")
        replacement.placeholderString = tr("Replace with", "替换为")
        folder.placeholderString = tr("Folder", "文件夹")
        filter.toolTip = tr("File patterns, e.g. *.swift;*.h", "文件过滤，例如 *.swift;*.h")
        filter.widthAnchor.constraint(equalToConstant: 92).isActive = true
        let rows: [[NSView]] = [
            [find, button(tr("Previous", "上一个"), 1), next],
            [replacement, button(tr("Replace", "替换"), 2), button(tr("Replace All", "全部替换"), 3)],
            [mode, sensitive, word, NSView(), scope],
            [wrap, dot, hidden, NSView(), button(tr("Swap", "交换"), 10), button(tr("Copy →", "复制到替换"), 11)],
            [folder, button("…", 4), button(tr("Current", "当前目录"), 12), filter, recursive],
            [
                button(tr("Find All", "查找全部"), 5), button(tr("Count", "计数"), 6), button(tr("Mark", "标记"), 7),
                button(tr("Clear Marks", "清除标记"), 8), NSView(), button(tr("Stop", "停止"), 9),
            ],
            [status, NSView(), fade, opacity],
        ]
        let stack = NSStackView()
        stack.orientation = .vertical
        stack.spacing = 9
        stack.edgeInsets = NSEdgeInsets(top: 14, left: 14, bottom: 14, right: 14)
        for row in rows {
            let line = NSStackView(views: row)
            stack.addArrangedSubview(line)
            line.widthAnchor.constraint(equalTo: stack.widthAnchor, constant: -28).isActive = true
        }
        stack.frame = panel.contentView!.bounds
        panel.contentView = stack
        panel.setContentSize(NSSize(width: max(550, stack.fittingSize.width), height: stack.fittingSize.height))
    }

    @objc private func transparency() {
        panel.alphaValue =
            fade.indexOfSelectedItem == 1 || (fade.indexOfSelectedItem == 2 && !panel.isKeyWindow)
            ? opacity.doubleValue / 100 : 1
        opacity.isEnabled = fade.indexOfSelectedItem != 0
    }
    func windowDidBecomeKey(_ notification: Notification) { transparency() }
    func windowDidResignKey(_ notification: Notification) { transparency() }
    private func publish(_ pages: SearchPages, owner: Document) {
        history.insert((find.stringValue, pages), at: 0)
        if history.count > 10 { history.removeLast() }
        pages.show(owner)
    }
    func showHistory() {
        guard let doc = app.active else { return }
        var rows = history.map { title, pages in
            Row("\(pages.count)   " + title) { [weak doc] in if let doc { pages.show(doc) } }
        }
        rows.append(
            Row(tr("Clear Search History", "清空搜索历史")) { [weak self, weak doc] in
                self?.history.removeAll()
                doc?.showResults(tr("Search Results", "搜索结果"), [])
            })
        doc.showResults(tr("Search Results", "搜索结果"), rows)
    }
    func stop() {
        folderSearch?.cancel()
        folderSearch = nil
        activeScan?.cancel()
        activeScan = nil
        queue.cancelAllOperations()
        generation += 1
        status.stringValue = tr("Stopped", "已停止")
    }
    func windowWillClose(_ notification: Notification) { stop() }
    func show(files: Bool = false, replace: Bool = false) {
        if let doc = app.active {
            if (1...512).contains(doc.editor.selection.count) { find.stringValue = doc.editor.selected }
            if folder.stringValue.isEmpty { folder.stringValue = doc.url?.deletingLastPathComponent().path ?? "" }
        }
        if queue.operationCount == 0 { status.stringValue = "" }
        scope.selectItem(at: files ? 2 : 0)
        panel.makeKeyAndOrderFront(nil)
        panel.makeFirstResponder(replace && !find.stringValue.isEmpty ? replacement : find)
    }
    func query() throws -> Query {
        if !prefs.bool(forKey: "noSearchMemory") {
            prefs.set(sensitive.state == .on, forKey: "searchCase")
            prefs.set(word.state == .on, forKey: "searchWord")
            prefs.set(mode.indexOfSelectedItem, forKey: "searchMode")
            prefs.set(dot.state == .on, forKey: "searchDot")
            prefs.set(hidden.state == .on, forKey: "searchHidden")
            prefs.set(wrap.state == .off, forKey: "noWrapSearch")
            prefs.set(recursive.state == .off, forKey: "noRecursive")
        }
        return try Query(
            find.stringValue, replacement: replacement.stringValue, mode: mode.indexOfSelectedItem,
            sensitive: sensitive.state == .on, word: word.state == .on, wrap: wrap.state == .on,
            dotAll: dot.state == .on)
    }
    func step(previous: Bool = false, replace: Bool = false) {
        if find.stringValue.isEmpty {
            show()
            return
        }
        do {
            let q = try query()
            let found: Bool
            if let doc = app.active, let large = doc.large {
                stop()
                if replace && !doc.editor.selection.isEmpty && !doc.editor.readOnly {
                    let text = doc.editor.text
                    let selected = doc.editor.selection
                    let range = NSRange(
                        location: doc.editor.send(SCI_COUNTCODEUNITS, 0, selected.lowerBound),
                        length: doc.editor.send(SCI_COUNTCODEUNITS, selected.lowerBound, selected.upperBound))
                    if let hit = q.hits(text).first(where: { $0.range == range }) {
                        doc.editor.insert(
                            q.regex.replacementString(for: hit, in: text, offset: 0, template: q.template))
                        doc.refresh()
                        status.stringValue = ""
                        return
                    }
                }
                try scan(doc, large: large, query: q, action: previous ? 1 : 0)
                return
            } else {
                found = app.active?.editor.find(q, previous: previous, replace: replace) ?? false
            }
            status.stringValue = found ? "" : tr("No matches", "未找到")
            if !found { NSSound.beep() }
        } catch { report(error) }
    }
    @objc func action(_ button: NSButton) {
        let tag = button.tag
        if tag < 3 {
            step(previous: tag == 1, replace: tag == 2)
            return
        }
        if tag == 10 {
            let value = find.stringValue
            find.stringValue = replacement.stringValue
            replacement.stringValue = value
            return
        }
        if tag == 11 {
            replacement.stringValue = find.stringValue
            return
        }
        if tag == 12 {
            folder.stringValue = app.active?.url?.deletingLastPathComponent().path ?? ""
            scope.selectItem(at: 2)
            return
        }
        if tag == 4 {
            let picker = NSOpenPanel()
            picker.canChooseDirectories = true
            picker.canChooseFiles = false
            if picker.runModal() == .OK, let path = picker.url {
                folder.stringValue = path.path
                scope.selectItem(at: 2)
            }
            return
        }
        stop()
        if tag == 9 { return }
        status.stringValue = ""
        guard let doc = app.active else { return }
        let docs = [0, 3].contains(scope.indexOfSelectedItem) ? [doc] : app.ordered
        if tag == 7 && scope.indexOfSelectedItem == 2 {
            status.stringValue = tr("Choose a tab scope to mark matches.", "请先选择当前标签或所有标签。")
            return
        }
        if tag == 8 {
            for item in docs {
                item.large?.setMarks(nil, editor: item.editor)
                item.editor.send(SCI_SETINDICATORCURRENT, 8)
                item.editor.send(SCI_INDICATORCLEARRANGE, 0, item.editor.length)
            }
            return
        }
        do {
            var q = try query()
            if scope.indexOfSelectedItem == 3 {
                let e = doc.editor
                let r = e.selection
                guard !r.isEmpty else {
                    status.stringValue = tr("Select text first.", "请先选择文本。")
                    return
                }
                q.region = NSRange(
                    location: e.send(SCI_COUNTCODEUNITS, 0, r.lowerBound),
                    length: e.send(SCI_COUNTCODEUNITS, r.lowerBound, r.upperBound))
            }
            if scope.indexOfSelectedItem == 2, tag != 7 {
                try directory(q, replace: tag == 3, countOnly: tag == 6)
                return
            }
            if q.region == nil, docs.count == 1, let large = doc.large {
                try scan(doc, large: large, query: q, action: tag)
                return
            }
            if q.region == nil && (docs.count > 1 || doc.editor.length > 1024 * 1024) {
                try searchTabs(docs, owner: doc, query: q, action: tag)
                return
            }
            let pages = tag == 5 ? try SearchPages() : nil
            var count = 0
            for item in docs {
                let e = item.editor
                if tag == 3 {
                    count += q.replaceAll(e)
                    continue
                }
                let text = e.text
                if let pages {
                    try pages.append(q, text: text, doc: item, url: item.url)
                    count = pages.count
                    continue
                }
                if tag == 6 {
                    count += q.count(text)
                    continue
                }
                let matches = q.hits(text)
                count += matches.count
                if tag == 7 {
                    e.send(SCI_SETINDICATORCURRENT, 8)
                    e.send(SCI_INDICATORCLEARRANGE, 0, e.length)
                    for r in e.byteRanges(matches) {
                        e.send(SCI_INDICATORFILLRANGE, r.lowerBound, r.count)
                    }
                }
            }
            status.stringValue = "\(count) " + tr("matches", "处匹配")
            doc.showMatchCount(count)
            if let pages { publish(pages, owner: doc) }
        } catch { report(error) }
    }

    func searchTabs(_ docs: [Document], owner: Document, query: Query, action: Int) throws {
        let task = try FolderSearch(
            app: app, query: query, replace: action == 3, countOnly: action == 6, mark: action == 7)
        folderSearch = task
        let token = generation
        status.stringValue = tr("Searching…", "正在搜索…")
        let operation = BlockOperation()
        operation.addExecutionBlock { [weak operation, weak self, weak owner] in
            guard let operation else { return }
            let summary = task.run(tabs: docs, operation: operation)
            DispatchQueue.main.async { [weak self, weak owner] in
                guard let self, self.generation == token, self.folderSearch === task else { return }
                self.folderSearch = nil
                self.status.stringValue = summary
                if let owner, let pages = task.pages { self.publish(pages, owner: owner) }
            }
        }
        queue.addOperation(operation)
    }
    func directory(_ query: Query, replace: Bool, countOnly: Bool) throws {
        let root = URL(fileURLWithPath: folder.stringValue, isDirectory: true).resolvingSymlinksInPath()
        guard !folder.stringValue.isEmpty, (try? root.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) == true
        else {
            throw Failure(tr("Choose a folder.", "请选择文件夹。"))
        }
        if replace
            && !confirm(tr("Replace in matching files?", "替换匹配文件中的内容？"), tr("Replace All", "全部替换"), details: root.path)
        {
            return
        }
        try searchFolder(root, query: query, replace: replace, countOnly: countOnly)
    }
    func searchFolder(_ root: URL, query: Query, replace: Bool, countOnly: Bool) throws {
        let patterns = filter.stringValue.split(separator: ";").map {
            $0.trimmingCharacters(in: .whitespaces).lowercased()
        }
        var options: FileManager.DirectoryEnumerationOptions = hidden.state == .on ? [] : [.skipsHiddenFiles]
        if recursive.state == .off { options.insert(.skipsSubdirectoryDescendants) }
        let owner = app.active
        let token = generation
        status.stringValue = tr("Searching…", "正在搜索…")
        let task = try FolderSearch(app: app, query: query, replace: replace, countOnly: countOnly)
        folderSearch = task
        let operation = BlockOperation()
        let scanOptions = options
        operation.addExecutionBlock { [weak operation, weak self, weak owner] in
            guard let operation else { return }
            let summary = task.run(root: root, patterns: patterns, options: scanOptions, operation: operation)
            DispatchQueue.main.async { [weak self, weak owner] in
                guard let self, self.generation == token, self.folderSearch === task else { return }
                self.folderSearch = nil
                self.status.stringValue = summary
                if let owner, let pages = task.pages { self.publish(pages, owner: owner) }
            }
        }
        queue.addOperation(operation)
    }
}

extension SearchPanel {
    // Work on an immutable source version. Only the owner thread may
    // publish changes, and only when no edits occurred during the scan.
    func scan(_ doc: Document, large: LargeFile, query: Query, action: Int) throws {
        let editor = doc.editor
        guard action != 3 || !editor.readOnly else {
            NSSound.beep()
            return
        }
        try large.flush(editor)
        let token = generation
        let work = large.store.branch()
        let direction = action == 1 ? -1 : action == 0 ? 1 : 0
        let offset = direction < 0 ? editor.selection.lowerBound : editor.selection.upperBound
        let start = large.region.lowerBound + large.nativeOffset(editor, offset)
        if action == 5 || action == 7 { work.recordHits() }
        let limit = direction == 0 ? 0 : 1
        let input = try query.literal.map { try large.encode($0) }
        let replacement = action == 3 ? try large.encode(query.literalReplacement) : nil
        activeScan = work
        status.stringValue = tr("Searching…", "正在搜索…")
        queue.addOperation { [weak self, weak doc, weak large] in
            let result = Result { () -> (Int, [NSRange]) in
                let hits = NSMutableArray()
                if let input, query.flags == SCFIND_MATCHCASE, direction != 0 {
                    var found = work.find(input, from: start, back: direction < 0)
                    if found < 0 && query.wrap {
                        found = work.find(input, from: direction < 0 ? work.length : 0, back: direction < 0)
                    }
                    return found < 0 ? (0, []) : (1, [NSRange(location: found, length: input.count)])
                }
                if let input, query.flags == SCFIND_MATCHCASE, direction == 0 {
                    let count = try work.scan(input, replacement: replacement, hits: nil)
                    return (count.intValue, [])
                }
                func search(from offset: Int) throws -> Int {
                    try work.search(
                        query.regex.pattern, replacement: action == 3 ? query.template : nil,
                        sensitive: query.flags & Int(SCFIND_MATCHCASE) != 0, direction: direction, from: offset,
                        limit: limit, ranges: hits
                    ).intValue
                }
                var count = try search(from: start)
                if count == 0 && query.wrap && direction != 0 {
                    count = try search(from: direction < 0 ? work.length : 0)
                }
                return (count, hits.compactMap { ($0 as? NSValue)?.rangeValue })
            }
            DispatchQueue.main.async { [weak self, weak doc, weak large] in
                guard let self, self.generation == token, self.activeScan === work else { return }
                self.activeScan = nil
                guard let doc, let large, doc.large === large, self.app.documents.contains(doc) else {
                    self.status.stringValue = tr("Document closed or reloaded", "文档已关闭或重新载入")
                    return
                }
                do {
                    let (count, positions) = try result.get()
                    guard !doc.editor.dirty, action != 3 || !doc.editor.readOnly, large.store.commit(work) else {
                        self.status.stringValue = tr("Document changed. Search again.", "文档已更改，请重新搜索。")
                        return
                    }
                    self.status.stringValue = "\(count) " + tr("matches", "处匹配")
                    if direction != 0 {
                        if let hit = positions.first {
                            try large.display(doc.editor, at: hit.location, match: hit.length)
                            self.status.stringValue = ""
                            doc.refresh()
                        }
                        return
                    }
                    if action == 3 && count > 0 {
                        try large.display(doc.editor, at: 0)
                        doc.refresh()
                    }
                    if action == 7 { large.setMarks(work, editor: doc.editor) }
                    if action == 5 { doc.showHits(work, large: large, total: count, first: 0) }
                } catch { report(error) }
            }
        }
    }
}

extension Document {
    func showHits(_ archive: MPStore, large: LargeFile, total: Int, first: Int) {
        let page = archive.page(first, count: 64).map(\.rangeValue)
        var rows = page.map { hit in
            Row(tr("Byte ", "字节 ") + String(hit.location)) { [weak self, weak large] in
                guard let self, let large, self.large === large else { return }
                do {
                    try large.flush(self.editor)
                    guard large.store.matchesSnapshot(archive) else {
                        NSSound.beep()
                        return
                    }
                    try large.display(self.editor, at: hit.location, match: hit.length)
                    self.refresh()
                } catch { report(error) }
            }
        }
        func navigation(_ title: String, _ pos: Int) -> Row {
            Row(title) { [weak self, weak large] in
                if let self, let large, self.large === large {
                    self.showHits(archive, large: large, total: total, first: pos)
                }
            }
        }
        if first > 0 { rows.insert(navigation(tr("Previous Page", "上一页"), max(0, first - 64)), at: 0) }
        if first + page.count < total && !page.isEmpty { rows.append(navigation(tr("Next Page", "下一页"), first + 64)) }
        showResults("\(total) " + tr("matches", "处匹配") + " · \(first/64+1)/\(max(1,(total+63)/64))", rows)
    }
}
