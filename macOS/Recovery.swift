import AppKit

struct Recovery: Codable {
    let title: String
    let path: URL?
    let time: Date
    let text: String
    let codec: Codec
    let caret: Int
    let language: String

    static let queue = DispatchQueue(label: "MultiPad4.Recovery", qos: .utility)
    static var folder: URL { support.appendingPathComponent("AutoSave", isDirectory: true) }
    static var interval: Int { min(86400, max(1, prefs.object(forKey: "autosaveInterval") as? Int ?? 60)) }
    static var limit: Int { min(1000, max(1, prefs.object(forKey: "autosaveCount") as? Int ?? 10)) }
    init(_ doc: Document) {
        title = doc.name
        path = doc.url
        time = Date()
        text = doc.editor.text
        codec = doc.editor.codec
        caret = doc.editor.caret
        language = doc.editor.language.id
    }
    func write(to folder: URL, id: String, limit: Int) throws {
        let manager = FileManager.default
        try manager.createDirectory(
            at: folder, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700])
        let url = folder.appendingPathComponent(
            id + "-" + String(Int64(time.timeIntervalSince1970 * 1000)) + "-" + UUID().uuidString + ".mp4draft")
        let encoder = PropertyListEncoder()
        encoder.outputFormat = .binary
        try encoder.encode(self).write(to: url, options: .atomic)
        let files = try manager.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)
            .filter { $0.pathExtension == "mp4draft" && $0.lastPathComponent.hasPrefix(id + "-") }
            .sorted { $0.lastPathComponent > $1.lastPathComponent }
        for file in files.dropFirst(max(1, limit)) { try manager.removeItem(at: file) }
    }
    static func read(_ path: URL) throws -> Self {
        let data = try Data(contentsOf: path)
        if path.pathExtension == "txt" {
            return Recovery(legacy: try FileText(data), url: path)
        }
        let record = try PropertyListDecoder().decode(Recovery.self, from: data)
        guard Codec.all.contains(record.codec) else { throw CocoaError(.fileReadCorruptFile) }
        return record
    }
    private init(legacy: FileText, url: URL) {
        title = url.lastPathComponent
        path = nil
        time = FileStamp(url)?.date ?? Date()
        text = legacy.text
        codec = legacy.codec
        caret = 0
        language = "text"
    }
    func restore(_ app: Application) {
        let doc = app.new()
        doc.editor.codec = codec
        doc.editor.eol = EOL.detect(text)
        doc.editor.insert(text)
        doc.recoveredChanges = true
        if let value = Language.all.first(where: { $0.id == language }) { doc.editor.setLanguage(value) }
        doc.editor.send(SCI_GOTOPOS, max(0, min(caret, doc.editor.length)))
        doc.window.subtitle = tr("Recovered ", "已恢复 ") + title
        doc.refresh()
    }
}

extension Application {
    func configureAutosave() {
        let enabled = NSButton(checkboxWithTitle: tr("Automatically save drafts", "自动保存草稿"), target: nil, action: nil)
        enabled.state = prefs.bool(forKey: "autosave") ? .on : .off
        let interval = NSTextField(string: String(Recovery.interval))
        let copies = NSTextField(string: String(Recovery.limit))
        let grid = NSGridView(views: [
            [enabled, NSGridCell.emptyContentView],
            [NSTextField(labelWithString: tr("Interval in seconds", "间隔秒数")), interval],
            [NSTextField(labelWithString: tr("Copies per document", "每份文档保留的副本数")), copies],
        ])
        grid.column(at: 1).width = 100
        grid.frame.size = grid.fittingSize
        let alert = NSAlert()
        alert.messageText = tr("Autosave Settings", "自动保存设置")
        alert.accessoryView = grid
        alert.addButton(withTitle: tr("Apply", "应用"))
        alert.addButton(withTitle: tr("Cancel", "取消"))
        if alert.runModal() == .alertFirstButtonReturn {
            prefs.set(enabled.state == .on, forKey: "autosave")
            prefs.set(min(86400, max(1, interval.integerValue)), forKey: "autosaveInterval")
            prefs.set(min(1000, max(1, copies.integerValue)), forKey: "autosaveCount")
        }
    }
    func recoveryHistory() {
        let owner = active ?? new()
        Recovery.queue.async { [weak self, weak owner] in
            guard let self else { return }
            do {
                let directory = Recovery.folder
                try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
                let files = try FileManager.default.contentsOfDirectory(
                    at: directory, includingPropertiesForKeys: [.contentModificationDateKey])
                let items = files.filter { ["mp4draft", "txt"].contains($0.pathExtension) }.sorted {
                    (FileStamp($0)?.date ?? .distantPast) > (FileStamp($1)?.date ?? .distantPast)
                }.compactMap { file -> Row? in
                    guard let entry = try? Recovery.read(file) else { return nil }
                    let title = entry.time.formatted() + "   " + entry.title
                    let action = Row(title, detail: entry.path?.path ?? title) { [weak self] in
                        guard let self else { return }
                        do { try Recovery.read(file).restore(self) } catch { report(error) }
                    }
                    return action
                }
                DispatchQueue.main.async { [weak owner] in
                    owner?.showResults(tr("Autosave History", "自动保存历史"), items)
                }
            } catch { DispatchQueue.main.async { report(error) } }
        }
    }
}
