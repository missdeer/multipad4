import AppKit

struct LaunchOptions {
    var paths = [URL]()
    var source: Codec?
    var destination: Codec?
    var scheme: String?
    var title: String?
    var session: URL?
    var line: Int?
    var column = 1
    var visual = false
    var bytes = false
    var tab = 0
    var search: String?
    var mode = 0
    var backwards = false
    var readOnly = false
    var separate = false
    var pin: Bool?
    var clipboard = false
    var pasteBoard = false
    var quiet = false
    var printFile = false
    var minimize = false
    var eol: EOL?
    var help = false

    static func codec(_ value: String) -> Codec? {
        func key(_ string: String) -> String {
            string.lowercased().filter { $0.isLetter || $0.isNumber }.replacingOccurrences(of: "signature", with: "bom")
                .replacingOccurrences(of: "sig", with: "bom")
        }
        let raw = key(value)
        if ["w", "utf16bom", "unicodebom"].contains(raw) { return Codec.unicode[2] }
        if ["utf16", "unicode"].contains(raw) { return Codec.unicode[4] }
        if ["a", "ansi", "mbcs"].contains(raw) { return Codec.all.first { $0.name == "WINDOWS-1252" } }
        if raw == "oem" { return Codec.named("CP437") }
        return Codec.named(raw)
    }

    init(_ arguments: [String]) throws {
        var it = arguments.makeIterator()
        var onlyFiles = false
        while let raw = it.next() {
            if !onlyFiles && raw == "--" {
                onlyFiles = true
                continue
            }
            if !onlyFiles && (raw == "-" || raw == "+") { continue }
            if !onlyFiles
                && ["-AppleLanguages", "-AppleLocale", "-NSDocumentRevisionsDebugMode", "-NSOpen"].contains(raw)
            {
                _ = it.next()
                continue
            }
            if raw.hasPrefix("-psn_") { continue }
            let slash =
                raw.hasPrefix("/") && !raw.dropFirst().contains("/") && !FileManager.default.fileExists(atPath: raw)
            guard !onlyFiles && (raw.hasPrefix("-") || slash) else {
                paths.append(URL(fileURLWithPath: (raw as NSString).expandingTildeInPath))
                continue
            }
            let parts = raw.dropFirst(raw.hasPrefix("--") ? 2 : 1).split(
                maxSplits: 1, whereSeparator: { $0 == ":" || $0 == "=" })
            guard let key = parts.first else { continue }
            let flag = key.lowercased()
            func argument() throws -> String {
                if parts.count > 1 { return String(parts[1]) }
                guard let arg = it.next() else { throw Failure(tr("Missing argument for ", "选项缺少参数 ") + raw) }
                return arg
            }
            switch flag {
            case "?", "help": help = true
            case "session": session = URL(fileURLWithPath: try argument())
            case "e", "encoding":
                let name = try argument()
                guard let codec = Self.codec(name) else { throw Failure(tr("Unknown encoding ", "未知编码 ") + name) }
                source = codec
            case "g", "goto":
                let numbers = try argument().split(whereSeparator: { $0 == "," || $0 == " " })
                guard let first = numbers.first, let position = Int(first) else {
                    throw Failure(tr("Invalid line number.", "无效行号。"))
                }
                line = position
                visual = key.first == "G"
                if numbers.count > 1 { column = max(1, Int(numbers[1]) ?? 1) }
                if numbers.count > 2 {
                    let option = Int(numbers[2]) ?? 0
                    if visual { tab = min(256, max(0, option)) } else { bytes = option & 1 != 0 }
                }
            case "t", "title": title = try argument()
            case "s", "scheme": scheme = try argument()
            case "m", "mr", "mb", "m-", "mr-", "mb-":
                mode = flag.contains("r") ? 2 : flag.contains("b") ? 1 : 0
                backwards = flag.hasSuffix("-")
                search = try argument()
            case "d": scheme = "text"
            case "h": scheme = "html"
            case "x": scheme = "xml"
            case "crlf", "cr-lf": eol = .crlf
            case "lf": eol = .lf
            case "cr": eol = .cr
            case "ro", "read-only": readOnly = true
            case "n", "ns", "new-window": separate = true
            case "r", "rs": separate = false
            case "o": pin = true
            case "o-", "o0", "oo": pin = false
            case "q": quiet = true
            case "p": printFile = true
            case "i": minimize = true
            case "c": clipboard = true
            case "b":
                clipboard = true
                pasteBoard = true
            default:
                if let codec = Self.codec(flag) {
                    destination = codec
                } else if slash {
                    paths.append(URL(fileURLWithPath: raw))
                } else {
                    throw Failure(tr("Unknown option ", "未知选项 ") + raw)
                }
            }
        }
    }

    func apply(_ doc: Document) throws {
        let editor = doc.editor
        if let title { doc.window.subtitle = title }
        if let pin { doc.window.level = pin ? .floating : .normal }
        if let destination, doc.large == nil { editor.codec = destination }
        if let eol, doc.large == nil, !editor.readOnly {
            editor.send(SCI_CONVERTEOLS, eol.mode)
            editor.eol = eol
        }
        if let scheme {
            let name = scheme.lowercased()
            if let value = Language.all.first(where: {
                $0.id == name || $0.name.lowercased() == name || $0.extensions.contains(name)
            }) {
                editor.setLanguage(value)
            } else {
                throw Failure(tr("Unknown language ", "未知语言 ") + name)
            }
        }
        if let line {
            if let large = doc.large {
                try large.flush(editor)
                let pos = line < 0 ? large.store.length : large.store.lineStart(max(1, line) - 1)
                if pos >= 0 { try large.display(editor, at: pos) }
            } else if line < 0 || line > editor.send(SCI_GETLINECOUNT) {
                editor.send(SCI_GOTOPOS, editor.length)
            } else {
                let row = max(1, line) - 1
                let start = editor.send(SCI_POSITIONFROMLINE, row)
                let end = editor.send(SCI_GETLINEENDPOSITION, row)
                let offset = min(column - 1, end - start)
                var position = start
                if visual {
                    let original = editor.send(SCI_GETTABWIDTH)
                    if tab > 0 { editor.send(SCI_SETTABWIDTH, tab) }
                    position = editor.send(SCI_FINDCOLUMN, row, min(column - 1, Int(Int32.max)))
                    if tab > 0 { editor.send(SCI_SETTABWIDTH, original) }
                } else if bytes {
                    position = start + offset
                    while position > start && editor.send(SCI_GETCHARAT, position) & 0xc0 == 0x80 { position -= 1 }
                } else {
                    position = editor.send(SCI_POSITIONRELATIVE, start, offset)
                }
                editor.send(SCI_GOTOPOS, min(end, max(start, position)))
            }
        }
        if let search {
            if line == nil { editor.send(SCI_GOTOPOS, backwards ? editor.length : 0) }
            doc.app.search.find.stringValue = search
            doc.app.search.mode.selectItem(at: mode)
            doc.app.search.step(previous: backwards)
        }
        if readOnly { editor.readOnly = true }
        if printFile { doc.printText() }
        if minimize { doc.window.miniaturize(nil) }
        doc.refresh()
    }
}

extension Application {
    func commandLine(_ arguments: [String]) throws {
        let options = try LaunchOptions(arguments)
        if options.help {
            commandHelp()
            return
        }
        var separate = options.separate
        if let path = options.session { restore(path) }
        if options.clipboard {
            let doc = new(separate: separate)
            doc.editor.send(SCI_PASTE)
            if options.pasteBoard { setPasteTarget(doc) }
            try options.apply(doc)
            separate = false
        }
        for url in options.paths {
            let doc: Document?
            if FileManager.default.fileExists(atPath: url.path) {
                doc = open(url, as: options.source, separate: separate)
            } else if options.quiet || confirm(tr("Create file?", "创建文件？"), tr("Create", "创建"), details: url.path) {
                try Data().write(to: url, options: .withoutOverwriting)
                doc = open(url, as: options.source, separate: separate)
            } else {
                continue
            }
            if let doc {
                try options.apply(doc)
                separate = false
            }
        }
        if options.paths.isEmpty && !options.clipboard && options.session == nil
            && (options.scheme != nil || options.eol != nil || options.destination != nil || options.readOnly
                || separate)
        {
            try options.apply(new(separate: separate))
        }
    }
    func commandHelp() {
        let alert = NSAlert()
        alert.messageText = tr("Command Line Help", "命令行帮助")
        alert.informativeText =
            tr("MultiPad4 [options] [--] files…", "MultiPad4 [选项] [--] 文件…") + "\n\n"
            + [
                ("-e UTF-8", tr("Input encoding", "源编码")), ("-g 12,3", tr("Go to line and column", "跳转到行列")),
                ("-s python", tr("Language", "语言")), ("-lf / -crlf / -cr", tr("Line ending", "换行符")),
                ("-ro", tr("Read only", "只读")), ("-m / -mr / -mb", tr("Plain, regex or extended find", "普通、正则或扩展查找")),
                ("-c", tr("Start from clipboard", "从剪贴板新建")), ("-session", tr("Open session", "打开会话")),
            ]
            .map { $0.0 + "    " + $0.1 }.joined(separator: "\n")
        alert.runModal()
    }
}
