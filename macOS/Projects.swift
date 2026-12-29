import AppKit

struct ProjectLibrary: Codable, Equatable {
    struct Member: Codable, Equatable {
        var path: String
        var folder: Bool
        var url: URL { URL(fileURLWithPath: path, isDirectory: folder) }
    }
    struct Project: Codable, Equatable {
        var name: String
        var base = ""
        var autoLoad = false
        var members = [Member]()
        mutating func add(_ url: URL, folder: Bool = false) {
            let item = Member(path: url.standardizedFileURL.resolvingSymlinksInPath().path, folder: folder)
            if !members.contains(item) { members.append(item) }
        }
        func contains(_ url: URL) -> Bool {
            members.contains { member in
                let path = member.folder ? url.deletingLastPathComponent() : url
                return path.standardizedFileURL.resolvingSymlinksInPath().path
                    == member.url.resolvingSymlinksInPath().path
            }
        }
        func files() throws -> [URL] {
            var paths = [URL]()
            for member in members {
                if member.folder {
                    let files = try FileManager.default.contentsOfDirectory(
                        at: member.url, includingPropertiesForKeys: [.isRegularFileKey])
                    paths += files.filter {
                        (try? $0.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true
                    }
                    .sorted { $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending }
                } else {
                    paths.append(member.url)
                }
            }
            return paths
        }
    }
    var version = 1
    var active = 0
    var description = ""
    var projects = [Project(name: tr("Default", "默认"))]
    var current: Project {
        get { projects[active] }
        set { projects[active] = newValue }
    }

    func validate() throws {
        guard version == 1, projects.indices.contains(active),
            Set(projects.map { $0.name.lowercased() }).count == projects.count,
            projects.allSatisfy({
                !$0.name.isEmpty && !$0.name.contains("\0") && !$0.base.contains("\0")
                    && $0.members.allSatisfy { !$0.path.isEmpty && !$0.path.contains("\0") }
            })
        else { throw Failure(tr("Invalid project library or duplicate name.", "项目库格式无效或存在重名项目。")) }
    }
    mutating func paths(_ transform: (String) throws -> String) rethrows {
        for i in projects.indices {
            if !projects[i].base.isEmpty { projects[i].base = try transform(projects[i].base) }
            for j in projects[i].members.indices {
                projects[i].members[j].path = try transform(projects[i].members[j].path)
            }
        }
    }
    static func decode(_ data: Data, at url: URL) throws -> Self {
        var value = try JSONDecoder().decode(Self.self, from: data)
        try value.validate()
        try value.paths { raw in
            let path = raw.replacingOccurrences(of: "\\", with: "/")
            guard !path.hasPrefix("//"), path.range(of: #"^[a-zA-Z]:/"#, options: .regularExpression) == nil else {
                throw Failure(tr("Move the library with its projects using relative paths.", "请将项目库与项目一起移动，并使用相对路径。"))
            }
            return URL(fileURLWithPath: path, relativeTo: url.deletingLastPathComponent()).standardizedFileURL.path
        }
        return value
    }
    func save(to url: URL, expected: Data?) throws -> Data {
        try validate()
        let parent = url.deletingLastPathComponent()
        try FileManager.default.createDirectory(at: parent, withIntermediateDirectories: true)
        var copy = self
        let prefix = parent.path + "/"
        copy.paths { $0.hasPrefix(prefix) ? String($0.dropFirst(prefix.count)) : $0 }
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes]
        let data = try encoder.encode(copy) + Data([10])
        let lock = Darwin.open(url.path + ".lock", O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0o600)
        guard lock >= 0 else { throw Failure(tr("Project library is locked.", "项目库已锁定。")) }
        defer {
            Darwin.close(lock)
            Darwin.unlink(url.path + ".lock")
        }
        let disk = FileManager.default.fileExists(atPath: url.path) ? try Data(contentsOf: url) : nil
        guard disk == expected else {
            throw Failure(tr("Project library changed on disk. Reopen it.", "项目库已在磁盘上更改，请重新打开。"))
        }
        try data.write(to: url, options: .atomic)
        return data
    }
}

final class Projects {
    unowned let app: Application
    private let standard = support.appendingPathComponent("Project.mp4projects")
    private(set) var url: URL
    private(set) var library = ProjectLibrary()
    private var original: Data?
    private var loaded = false
    init(_ app: Application) {
        self.app = app
        url = prefs.string(forKey: "projectLibrary").map { URL(fileURLWithPath: $0) } ?? standard
    }

    func load(_ file: URL, create: Bool = false) throws {
        let data = FileManager.default.fileExists(atPath: file.path) ? try Data(contentsOf: file) : nil
        var next = ProjectLibrary()
        if create {
            guard app.document(at: file) == nil else { throw Failure(tr("File is open.", "文件正在编辑。")) }
            original = try next.save(to: file, expected: data)
        } else if let data {
            next = try .decode(data, at: file)
            original = data
        } else if file == standard {
            if let existing = prefs.dictionary(forKey: "projects") as? [String: [String]], !existing.isEmpty {
                next.projects = existing.keys.sorted().map { key in
                    var entry = ProjectLibrary.Project(name: key)
                    for path in existing[key] ?? [] {
                        let member = URL(fileURLWithPath: path)
                        entry.add(member, folder: member.hasDirectoryPath)
                    }
                    return entry
                }
            }
            original = nil
        } else {
            throw CocoaError(.fileNoSuchFile)
        }
        library = next
        url = file
        loaded = true
        prefs.set(file.path, forKey: "projectLibrary")
    }
    private func ensure() throws {
        if !loaded { try load(url) }
    }
    private func store(_ next: ProjectLibrary) throws {
        guard app.document(at: url) == nil else {
            throw Failure(tr("Close the project library document before editing projects.", "请先关闭正在编辑的项目库文件。"))
        }
        original = try next.save(to: url, expected: original)
        library = next
    }
    private func open(_ project: ProjectLibrary.Project) {
        do { for path in try project.files() { app.open(path) } } catch { report(error) }
    }
    private func select(_ index: Int) {
        do {
            var next = library
            next.active = index
            try store(next)
            if next.current.autoLoad { open(next.current) }
            pane()
        } catch { report(error) }
    }
    private func pane() {
        let doc = app.active ?? app.new()
        var rows = [Row(tr("Switch Project…", "切换项目…")) { [weak self] in self?.choose() }]
        for member in library.current.members {
            rows.append(
                Row(
                    member.url.lastPathComponent, detail: member.path,
                    icon: NSWorkspace.shared.icon(forFile: member.path)
                ) { [weak self] in
                    if member.folder {
                        self?.open(.init(name: "", members: [member]))
                    } else {
                        self?.app.open(member.url)
                    }
                })
        }
        doc.showRows(library.current.name, rows)
    }
    private func choose() {
        let alert = NSAlert()
        alert.messageText = tr("Select Project", "选择项目")
        alert.informativeText = library.description
        let popup = NSPopUpButton(frame: NSRect(x: 0, y: 0, width: 340, height: 26))
        popup.addItems(withTitles: library.projects.map(\.name))
        popup.selectItem(at: library.active)
        alert.accessoryView = popup
        alert.addButton(withTitle: tr("Open", "打开"))
        alert.addButton(withTitle: tr("Cancel", "取消"))
        if alert.runModal() == .alertFirstButtonReturn { select(popup.indexOfSelectedItem) }
    }
    func menu(_ menu: NSMenu) {
        func command(_ title: String, _ body: @escaping () throws -> Void) {
            menu.add(title) {
                do {
                    try self.ensure()
                    try body()
                } catch { report(error) }
            }
        }
        command(tr("Project Pane", "项目面板")) { self.pane() }
        command(tr("Select Project…", "选择项目…")) { self.choose() }
        command(tr("Project Files…", "项目文件…")) { self.pane() }
        command(tr("Edit Projects…", "编辑项目…")) {
            let editor = ProjectEditor(self.library)
            if let result = editor.run() {
                try self.store(result)
                self.pane()
            }
        }
        menu.separator()
        for (i, title) in [
            tr("Add Current File", "添加当前文件"), tr("Remove Current File", "移除当前文件"),
            tr("Add All Open Files", "添加所有已打开文件"),
        ].enumerated() {
            command(title) {
                var next = self.library
                let paths = i == 2 ? self.app.ordered.compactMap(\.url) : [self.app.active?.url].compactMap { $0 }
                for path in paths {
                    if i == 1 {
                        next.current.members.removeAll { !$0.folder && $0.url.path == path.path }
                    } else {
                        next.current.add(path)
                    }
                }
                try self.store(next)
                self.pane()
            }
        }
        menu.separator()
        command(tr("Load Project", "加载项目")) { self.open(self.library.current) }
        command(tr("Close Project", "关闭项目")) {
            let project = self.library.current
            self.app.close(self.app.ordered.reversed().filter { $0.url.map(project.contains) ?? false })
        }
        command(tr("Next Project", "下一个项目")) { self.select((self.library.active + 1) % self.library.projects.count) }
        command(tr("Previous Project", "上一个项目")) {
            let n = self.library.projects.count
            self.select((self.library.active + n - 1) % n)
        }
        menu.separator()
        for create in [true, false] {
            menu.add(create ? tr("New Project Library…", "新建项目库…") : tr("Open Project Library…", "打开项目库…")) {
                let panel: NSSavePanel = create ? NSSavePanel() : NSOpenPanel()
                panel.nameFieldStringValue = "Project.mp4projects"
                guard panel.runModal() == .OK, let path = panel.url else { return }
                do {
                    try self.load(path, create: create)
                    self.pane()
                } catch { report(error) }
            }
        }
        menu.add(tr("Use Default Library", "使用默认项目库")) {
            do {
                try self.load(self.standard)
                self.pane()
            } catch { report(error) }
        }
        command(tr("Library Description…", "项目库说明…")) {
            var next = self.library
            if let value = prompt(tr("Description", "说明"), next.description) {
                next.description = value
                try self.store(next)
            }
        }
    }
}

// All edits are applied to a local value. Only OK publishes the revised library.
final class ProjectEditor: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    var draft: ProjectLibrary
    let projects = NSTableView(), members = NSTableView()
    private let directory = NSTextField(labelWithString: "")
    private let auto = NSButton(
        checkboxWithTitle: tr("Load files on project selection", "选择项目时加载文件"), target: nil, action: nil)
    private var refreshing = false
    private var buttons = [Int: NSButton]()
    init(_ value: ProjectLibrary) {
        draft = value
        super.init()
    }

    func numberOfRows(in tableView: NSTableView) -> Int {
        tableView === projects ? draft.projects.count : draft.current.members.count
    }
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let value = tableView === projects ? draft.projects[row].name : draft.current.members[row].path
        let text = NSTextField(labelWithString: value)
        text.lineBreakMode = .byTruncatingMiddle
        text.toolTip = value
        return text
    }
    func tableViewSelectionDidChange(_ notification: Notification) {
        guard !refreshing else { return }
        if notification.object as? NSTableView === projects, projects.selectedRow >= 0 {
            draft.active = projects.selectedRow
            refresh()
        } else {
            updateButtons()
        }
    }
    private func updateButtons() {
        let row = members.selectedRow
        buttons[2]?.isEnabled = draft.projects.count > 1
        buttons[3]?.isEnabled = draft.active > 0
        buttons[4]?.isEnabled = draft.active + 1 < draft.projects.count
        buttons[6]?.isEnabled = row >= 0
        buttons[7]?.isEnabled = row > 0
        buttons[8]?.isEnabled = row >= 0 && row + 1 < draft.current.members.count
    }
    func refresh(member: Int = -1) {
        refreshing = true
        defer { refreshing = false }
        projects.reloadData()
        projects.selectRowIndexes(IndexSet(integer: draft.active), byExtendingSelection: false)
        projects.scrollRowToVisible(draft.active)
        members.reloadData()
        if draft.current.members.indices.contains(member) {
            members.selectRowIndexes(IndexSet(integer: member), byExtendingSelection: false)
            members.scrollRowToVisible(member)
        } else {
            members.deselectAll(nil)
        }
        auto.state = draft.current.autoLoad ? .on : .off
        directory.stringValue = draft.current.base
        directory.toolTip = directory.stringValue
        updateButtons()
    }
    @objc func change(_ sender: NSButton) {
        var index = members.selectedRow
        let i = draft.active
        switch sender.tag {
        case 0, 1:
            let add = sender.tag == 0
            guard
                let name = prompt(
                    add ? tr("New Project", "新建项目") : tr("Rename Project", "重命名项目"), add ? "" : draft.current.name),
                !name.isEmpty
            else { return }
            if draft.projects.enumerated().contains(where: {
                (add || $0.offset != i) && $0.element.name.caseInsensitiveCompare(name) == .orderedSame
            }) {
                report(Failure(tr("A project with that name exists.", "已有同名项目。")))
                return
            }
            if add {
                draft.projects.append(.init(name: name))
                draft.active = draft.projects.count - 1
            } else {
                draft.current.name = name
            }
        case 2:
            guard draft.projects.count > 1 else { return }
            draft.projects.remove(at: i)
            draft.active = min(i, draft.projects.count - 1)
        case 3, 4:
            let next = i + (sender.tag == 3 ? -1 : 1)
            guard draft.projects.indices.contains(next) else { return }
            draft.projects.swapAt(i, next)
            draft.active = next
        case 5, 10:
            let panel = NSOpenPanel()
            panel.canChooseDirectories = true
            panel.canChooseFiles = sender.tag == 5
            panel.allowsMultipleSelection = sender.tag == 5
            if !draft.current.base.isEmpty { panel.directoryURL = URL(fileURLWithPath: draft.current.base) }
            guard panel.runModal() == .OK, let first = panel.urls.first else { return }
            if sender.tag == 10 {
                draft.current.base = first.path
            } else {
                for url in panel.urls { draft.current.add(url, folder: url.hasDirectoryPath) }
                index = draft.current.members.count - 1
            }
        case 6:
            guard index >= 0 else { return }
            draft.current.members.remove(at: index)
            index = min(index, draft.current.members.count - 1)
        case 7, 8:
            let target = index + (sender.tag == 7 ? -1 : 1)
            guard index >= 0, draft.current.members.indices.contains(target) else { return }
            draft.current.members.swapAt(index, target)
            index = target
        case 9:
            draft.current.members.sort {
                $0.url.lastPathComponent.localizedStandardCompare($1.url.lastPathComponent) == .orderedAscending
            }
        case 11: draft.current.base = ""
        default: draft.current.autoLoad = auto.state == .on
        }
        refresh(member: index)
    }
    func run() -> ProjectLibrary? {
        let alert = NSAlert()
        alert.messageText = tr("Edit Projects", "编辑项目")
        func list(_ table: NSTableView, _ title: String, _ width: CGFloat) -> NSScrollView {
            let col = NSTableColumn(identifier: .init("title"))
            col.title = title
            col.width = width - 18
            table.addTableColumn(col)
            table.dataSource = self
            table.delegate = self
            table.allowsEmptySelection = table !== projects
            table.usesAlternatingRowBackgroundColors = true
            let scroll = NSScrollView()
            scroll.borderType = .bezelBorder
            scroll.documentView = table
            scroll.hasVerticalScroller = true
            scroll.widthAnchor.constraint(equalToConstant: width).isActive = true
            scroll.heightAnchor.constraint(equalToConstant: 200).isActive = true
            return scroll
        }
        func button(_ label: String, _ id: Int) -> NSButton {
            let control = NSButton(title: label, target: self, action: #selector(change))
            control.tag = id
            buttons[id] = control
            return control
        }
        let left = NSStackView(views: [
            list(projects, tr("Projects", "项目"), 240),
            NSStackView(views: [
                button(tr("New…", "新建…"), 0), button(tr("Rename…", "重命名…"), 1), button(tr("Delete", "删除"), 2),
            ]),
            NSStackView(views: [button(tr("Move Up", "上移"), 3), button(tr("Move Down", "下移"), 4)]),
        ])
        let right = NSStackView(views: [
            list(members, tr("Files and Folders", "文件和文件夹"), 410),
            NSStackView(views: [
                button(tr("Add Files or Folders…", "添加文件或文件夹…"), 5), button(tr("Remove", "移除"), 6),
                button(tr("Sort by Name", "按名称排序"), 9),
            ]),
            NSStackView(views: [button(tr("Move Up", "上移"), 7), button(tr("Move Down", "下移"), 8)]),
        ])
        left.orientation = .vertical
        right.orientation = .vertical
        auto.target = self
        auto.action = #selector(change)
        auto.tag = 12
        directory.lineBreakMode = .byTruncatingMiddle
        directory.widthAnchor.constraint(equalToConstant: 360).isActive = true
        let base = NSStackView(views: [
            NSTextField(labelWithString: tr("Base Folder", "基准文件夹")), directory,
            button(tr("Browse…", "浏览…"), 10), button(tr("Clear", "清除"), 11),
        ])
        let stack = NSStackView(views: [NSStackView(views: [left, right]), base, auto])
        stack.orientation = .vertical
        stack.alignment = .leading
        refresh()
        stack.frame.size = stack.fittingSize
        alert.accessoryView = stack
        alert.addButton(withTitle: tr("OK", "确定"))
        alert.addButton(withTitle: tr("Cancel", "取消"))
        return alert.runModal() == .alertFirstButtonReturn ? draft : nil
    }
}
