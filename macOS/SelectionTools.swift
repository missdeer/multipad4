import AppKit

enum Transliteration {
    static let readings: [Unicode.Scalar: Unicode.Scalar] = {
        guard let path = Bundle.main.url(forResource: "Hanja", withExtension: "txt"),
            let text = try? String(contentsOf: path, encoding: .utf8)
        else { return [:] }
        var table: [Unicode.Scalar: Unicode.Scalar] = [:]
        for row in text.split(separator: "\n") where row.unicodeScalars.count == 2 {
            table[row.unicodeScalars.first!] = row.unicodeScalars.last!
        }
        return table
    }()
    static func hangul(_ text: String) -> String {
        var result = ""
        for scalar in text.unicodeScalars { result.unicodeScalars.append(readings[scalar] ?? scalar) }
        return result
    }
    static func decompose(_ text: String) -> String {
        var result = ""
        for scalar in text.unicodeScalars {
            let ch = String(scalar)
            result += (0xac00...0xd7a3).contains(scalar.value) ? ch.decomposedStringWithCanonicalMapping : ch
        }
        return result
    }
}

extension Editor {
    func actionText(path: Bool = false) -> String {
        if !selection.isEmpty { return selected }
        if !path { return slice(send(SCI_WORDSTARTPOSITION, caret, 1)..<send(SCI_WORDENDPOSITION, caret, 1)) }
        let delimiters = Set("\r\n\t \"'<>|".utf8.map(Int.init))
        var lo = caret
        var hi = caret
        while lo > 0 && !delimiters.contains(send(SCI_GETCHARAT, lo - 1)) { lo -= 1 }
        while hi < length && !delimiters.contains(send(SCI_GETCHARAT, hi)) { hi += 1 }
        return slice(lo..<hi)
    }
}

struct SelectedPath {
    let url: URL
    var line: Int?
    var column: Int?
    init?(_ value: String, base: URL?) {
        let remove = CharacterSet.whitespacesAndNewlines.union(CharacterSet(charactersIn: "'\"<>"))
        var text = value.trimmingCharacters(in: remove)
        guard !text.isEmpty else { return nil }
        if let remote = URL(string: text), let scheme = remote.scheme?.lowercased(),
            ["file", "https", "http", "mailto"].contains(scheme)
        {
            url = remote
            return
        }
        if let range = text.range(of: #":\d+(?::\d+)?$"#, options: .regularExpression) {
            let parts = text[range].split(separator: ":")
            line = Int(parts[0])
            if parts.count == 2 { column = Int(parts[1]) }
            text = String(text[..<range.lowerBound]).trimmingCharacters(in: remove)
        }
        guard !text.isEmpty else { return nil }
        url = URL(fileURLWithPath: (text as NSString).expandingTildeInPath, relativeTo: base).standardizedFileURL
    }
}

extension Application {
    func openSelected(reveal: Bool) {
        guard let doc = active,
            let path = SelectedPath(doc.editor.actionText(path: true), base: doc.url?.deletingLastPathComponent())
        else { return }
        if !path.url.isFileURL {
            if !reveal { NSWorkspace.shared.open(path.url) }
            return
        }
        if reveal {
            NSWorkspace.shared.activateFileViewerSelecting([path.url])
            return
        }
        guard let target = open(path.url), let line = path.line, line > 0 else { return }
        let editor = target.editor
        let row = min(line - 1, editor.send(SCI_GETLINECOUNT) - 1)
        if let large = target.large {
            do {
                try large.flush(editor)
                let start = large.store.lineStart(line - 1)
                if start >= 0 { try large.display(editor, at: start) }
            } catch {
                report(error)
                return
            }
        } else {
            editor.send(SCI_GOTOLINE, row)
        }
        if let column = path.column, column > 0 {
            editor.send(SCI_GOTOPOS, editor.send(SCI_FINDCOLUMN, editor.line, column - 1))
        }
    }
    func selectionActions(_ menu: NSMenu) {
        menu.add(tr("Open File, Folder or Link", "打开文件、文件夹或链接")) { self.openSelected(reveal: false) }
        menu.add(tr("Open Containing Folder", "打开所在文件夹")) { self.openSelected(reveal: true) }
        let actions = [
            ("Google", "https://www.google.com/search?q=%s"), ("Bing", "https://www.bing.com/search?q=%s"),
            ("Wikipedia", "https://en.wikipedia.org/wiki/Special:Search?search=%s"),
            (tr("Custom Action 1", "自定义操作 1"), ""), (tr("Custom Action 2", "自定义操作 2"), ""),
        ]
        let edit = menu.group(tr("Configure Actions…", "配置操作…"))
        for (i, pair) in actions.enumerated() {
            let key = "action.\(i)"
            let title = i < 3 ? tr("Search ", "搜索 ") + pair.0 : pair.0
            func configure() {
                let hint = tr(
                    "URL or shell command. %s inserts the URL-encoded selection.", "网址或 Shell 命令，%s 代表经 URL 编码的选区。")
                if let input = prompt(title + "\n" + hint, prefs.string(forKey: key) ?? pair.1) {
                    prefs.set(input, forKey: key)
                }
            }
            edit.add(title) { configure() }
            menu.add(title, i < 3 ? "" : String(i - 2), [.command, .shift]) {
                let command = prefs.string(forKey: key) ?? pair.1
                guard !command.isEmpty else {
                    configure()
                    return
                }
                let allowed = CharacterSet(
                    charactersIn: "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~")
                guard
                    let value = self.active?.editor.actionText().addingPercentEncoding(withAllowedCharacters: allowed),
                    !value.isEmpty
                else { return }
                let result = command.replacingOccurrences(of: "%s", with: value)
                if let url = URL(string: result), ["https", "http", "mailto"].contains(url.scheme?.lowercased()) {
                    NSWorkspace.shared.open(url)
                } else {
                    self.run("/bin/zsh", ["-c", result], title: title)
                }
            }
        }
    }
}
