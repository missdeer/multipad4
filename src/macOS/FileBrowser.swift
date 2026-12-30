import AppKit

struct DirectoryEntry {
    let url: URL
    let folder: Bool
    let size: Int
    let modified: Date
    static func list(_ folder: URL, pattern: String, sort: Int, reversed: Bool, hidden: Bool) throws -> [DirectoryEntry]
    {
        let keys: Set<URLResourceKey> = [.isDirectoryKey, .fileSizeKey, .contentModificationDateKey]
        let paths = try FileManager.default.contentsOfDirectory(
            at: folder, includingPropertiesForKeys: Array(keys),
            options: hidden ? [] : [.skipsHiddenFiles])
        let filters = pattern.split(separator: ";").map { $0.trimmingCharacters(in: .whitespaces).lowercased() }
        return paths.compactMap { path -> DirectoryEntry? in
            guard let values = try? path.resourceValues(forKeys: keys) else { return nil }
            let dir = values.isDirectory == true
            if !dir && !filters.isEmpty
                && !filters.contains(where: { fnmatch($0, path.lastPathComponent.lowercased(), 0) == 0 })
            {
                return nil
            }
            return DirectoryEntry(
                url: path, folder: dir, size: values.fileSize ?? 0,
                modified: values.contentModificationDate ?? .distantPast)
        }.sorted { first, second in
            if first.folder != second.folder { return first.folder }
            let (a, b) = reversed ? (second, first) : (first, second)
            if sort == 1 && a.size != b.size { return a.size < b.size }
            if sort == 2 && a.modified != b.modified { return a.modified < b.modified }
            if sort == 3 && a.url.pathExtension != b.url.pathExtension {
                return a.url.pathExtension < b.url.pathExtension
            }
            return a.url.lastPathComponent.localizedStandardCompare(b.url.lastPathComponent) == .orderedAscending
        }
    }
}

final class FileBrowser: NSObject {
    weak var doc: Document?
    let controls = NSStackView()
    private let location = NSTextField()
    private let pattern = NSComboBox()
    private let sort = NSPopUpButton()
    private var reversed = prefs.bool(forKey: "browserReverse")
    private(set) var folder = FileManager.default.homeDirectoryForCurrentUser
    init(_ owner: Document) {
        doc = owner
        super.init()
        func button(_ symbol: String, _ title: String, _ tag: Int) -> NSButton {
            let button = NSButton(
                image: NSImage(systemSymbolName: symbol, accessibilityDescription: title)!, target: self,
                action: #selector(command))
            button.isBordered = false
            button.toolTip = title
            button.tag = tag
            return button
        }
        location.target = self
        location.action = #selector(go)
        location.lineBreakMode = .byTruncatingMiddle
        location.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        location.setAccessibilityLabel(tr("Folder Path", "文件夹路径"))
        pattern.addItems(withObjectValues: [
            "*", "*.txt;*.md", "*.c;*.h;*.cpp;*.hpp", "*.swift;*.m;*.mm", "*.js;*.ts;*.css;*.html",
            "*.xml;*.json;*.yaml", "*.go;*.py;*.rs",
        ])
        pattern.stringValue = prefs.string(forKey: "browserFilter") ?? "*"
        pattern.target = self
        pattern.action = #selector(refresh)
        pattern.setAccessibilityLabel(tr("File Filter", "文件过滤"))
        pattern.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        sort.addItems(withTitles: [tr("Name", "名称"), tr("Size", "大小"), tr("Date", "日期"), tr("Type", "类型")])
        sort.selectItem(at: min(3, max(0, prefs.integer(forKey: "browserOrder"))))
        sort.target = self
        sort.action = #selector(refresh)
        controls.orientation = .vertical
        controls.alignment = .leading
        let buttons = NSStackView(views: [
            button("arrow.up", tr("Parent Folder", "上级文件夹"), 0),
            button("folder", tr("Choose Folder", "选择文件夹"), 1),
            button("location", tr("Locate Current File", "定位当前文件"), 2),
            button("arrow.clockwise", tr("Refresh", "刷新"), 3),
            button("eye", tr("Hidden Files", "隐藏文件"), 4),
            button("arrow.up.arrow.down", tr("Reverse Order", "反向排序"), 5),
        ])
        let options = NSStackView(views: [pattern, sort])
        for item in [buttons, location, options] as [NSView] {
            controls.addArrangedSubview(item)
            if item !== buttons { item.widthAnchor.constraint(equalTo: controls.widthAnchor).isActive = true }
        }
    }
    @objc private func command(_ sender: NSButton) {
        switch sender.tag {
        case 0: browse(folder.deletingLastPathComponent())
        case 1:
            let panel = NSOpenPanel()
            panel.directoryURL = folder
            panel.canChooseDirectories = true
            panel.canChooseFiles = false
            if panel.runModal() == .OK, let path = panel.url { browse(path) }
        case 2:
            if let path = doc?.app.active?.url {
                pattern.stringValue = "*"
                browse(path.deletingLastPathComponent(), select: path)
            }
        case 4:
            prefs.set(!prefs.bool(forKey: "hidden"), forKey: "hidden")
            refresh()
        case 5:
            reversed.toggle()
            refresh()
        default: refresh()
        }
    }
    @objc private func go() {
        let target = URL(fileURLWithPath: (location.stringValue as NSString).expandingTildeInPath, relativeTo: folder)
        if target.hasDirectoryPath { browse(target.standardizedFileURL) } else { doc?.app.open(target) }
    }
    @objc func refresh() { browse(folder) }
    func browse(_ path: URL, select: URL? = nil) {
        guard let doc else { return }
        do {
            let entries = try DirectoryEntry.list(
                path, pattern: pattern.stringValue, sort: sort.indexOfSelectedItem,
                reversed: reversed, hidden: prefs.bool(forKey: "hidden"))
            folder = path
            location.stringValue = (folder.path as NSString).abbreviatingWithTildeInPath
            location.toolTip = folder.path
            prefs.set(folder.path, forKey: "browserFolder")
            prefs.set(pattern.stringValue, forKey: "browserFilter")
            prefs.set(sort.indexOfSelectedItem, forKey: "browserOrder")
            prefs.set(reversed, forKey: "browserReverse")
            let rows = entries.map { entry in
                Row(
                    entry.url.lastPathComponent, detail: entry.url.path,
                    icon: NSWorkspace.shared.icon(forFile: entry.url.path)
                ) { [weak self] in
                    if entry.folder { self?.browse(entry.url) } else { self?.doc?.app.open(entry.url) }
                }
            }
            doc.showRows(folder.lastPathComponent, rows, controls: controls, kind: "browser")
            if let path = select ?? doc.url, let row = entries.firstIndex(where: { $0.url.path == path.path }) {
                doc.side.select(row)
            }
        } catch { report(error) }
    }
}
