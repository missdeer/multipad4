import AppKit

private typealias JSON = [String: Any]
let configURL = support.appendingPathComponent("LSPClient.json")

struct Framer {
    var buffer = Data()
    mutating func read(_ bytes: Data) throws -> [Data] {
        buffer.append(bytes)
        var messages = [Data]()
        while let range = buffer.range(of: Data("\r\n\r\n".utf8)) {
            let header = String(decoding: buffer[..<range.lowerBound], as: UTF8.self)
            guard
                let line = header.split(whereSeparator: \.isNewline).first(where: {
                    $0.lowercased().hasPrefix("content-length:")
                }),
                let length = Int(line.dropFirst(15).trimmingCharacters(in: .whitespaces)),
                (0...64 * 1024 * 1024).contains(length)
            else { throw Failure(tr("Invalid LSP message", "无效的 LSP 消息")) }
            guard buffer.endIndex - range.upperBound >= length else { break }
            messages.append(Data(buffer[range.upperBound..<(range.upperBound + length)]))
            buffer.removeSubrange(buffer.startIndex..<(range.upperBound + length))
        }
        return messages
    }
}

private final class ServerConnection {
    struct Key: Hashable {
        let root: URL
        let command: [String]
    }
    private static var pool = [Key: ServerConnection]()
    private let key: Key
    private let input = Pipe()
    private let process = Process()
    private let writer = DispatchQueue(label: "MultiPad4.LSP")
    private var callbacks = [Int: (Any) -> Void]()
    private var nextID = 0
    private let settings: JSON
    private let clients = NSHashTable<LanguageServer>.weakObjects()
    private(set) var ready = false
    private(set) var message = ""
    private(set) var incremental = false
    private(set) var triggers = Set<String>()
    static func open(_ key: Key, settings: JSON, options: Any) throws -> ServerConnection {
        if let running = pool[key], running.process.isRunning { return running }
        let connection = try ServerConnection(key, settings: settings, options: options)
        pool[key] = connection
        return connection
    }
    private init(_ key: Key, settings: JSON, options: Any) throws {
        self.key = key
        self.settings = settings
        let output = Pipe()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/env")
        process.arguments = key.command
        process.currentDirectoryURL = key.root
        process.standardInput = input
        process.standardOutput = output
        process.standardError = FileHandle.nullDevice
        try process.run()
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            var framer = Framer()
            do {
                while true {
                    let bytes = output.fileHandleForReading.availableData
                    if bytes.isEmpty { break }
                    for data in try framer.read(bytes) {
                        if let json = try JSONSerialization.jsonObject(with: data) as? JSON {
                            DispatchQueue.main.async { [weak self] in self?.receive(json) }
                        }
                    }
                }
            } catch { DispatchQueue.main.async { [weak self] in self?.message = error.localizedDescription } }
            DispatchQueue.main.async { [weak self] in self?.disconnected() }
        }
        request(
            "initialize",
            [
                "processId": ProcessInfo.processInfo.processIdentifier,
                "rootUri": key.root.absoluteString,
                "capabilities": ["textDocument": ["completion": ["completionItem": ["snippetSupport": false]]]],
                "initializationOptions": options,
            ]
        ) { [weak self] result in
            guard let self else { return }
            let capabilities = (result as? JSON)?["capabilities"] as? JSON ?? [:]
            let sync = capabilities["textDocumentSync"]
            self.incremental = ((sync as? JSON)?["change"] as? Int ?? sync as? Int) == 2
            if let provider = capabilities["documentOnTypeFormattingProvider"] as? JSON,
                let first = provider["firstTriggerCharacter"] as? String
            {
                self.triggers = Set([first] + (provider["moreTriggerCharacter"] as? [String] ?? []))
            }
            self.notify("initialized", [:])
            self.notify("workspace/didChangeConfiguration", ["settings": self.settings])
            self.ready = true
            for client in self.clients.allObjects { client.connected() }
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + 15) { [weak self] in
            if let self, !self.ready { self.disconnected() }
        }
    }
    func attach(_ client: LanguageServer) {
        clients.add(client)
        if ready { client.connected() }
    }
    func detach(_ client: LanguageServer) {
        clients.remove(client)
        guard clients.allObjects.isEmpty else { return }
        if Self.pool[key] === self { Self.pool[key] = nil }
        if ready {
            send(["id": nextID + 1, "method": "shutdown", "params": NSNull()])
            notify("exit", [:])
        }
        writer.async { [input] in try? input.fileHandleForWriting.close() }
        DispatchQueue.global().asyncAfter(deadline: .now() + 1) { [process] in
            if process.isRunning { process.terminate() }
        }
    }
    private func disconnected() {
        if Self.pool[key] === self { Self.pool[key] = nil }
        callbacks.removeAll()
        if process.isRunning { process.terminate() }
        for client in clients.allObjects {
            if let doc = client.doc, doc.lsp === client {
                doc.app.lastServerMessage = message.isEmpty ? tr("Language server stopped.", "语言服务器已停止。") : message
                doc.lsp = nil
            }
        }
    }
    private func send(_ payload: JSON) {
        var json = payload
        json["jsonrpc"] = "2.0"
        guard let data = try? JSONSerialization.data(withJSONObject: json), data.count <= 64 * 1024 * 1024 else {
            return
        }
        let packet = Data("Content-Length: \(data.count)\r\n\r\n".utf8) + data
        writer.async { [input] in try? input.fileHandleForWriting.write(contentsOf: packet) }
    }
    func notify(_ method: String, _ params: JSON) { send(["method": method, "params": params]) }
    @discardableResult func request(_ method: String, _ params: JSON, _ reply: @escaping (Any) -> Void) -> Int {
        nextID += 1
        let id = nextID
        if callbacks.count >= 128, let oldest = callbacks.keys.min() { cancel(oldest) }
        callbacks[id] = reply
        send(["id": id, "method": method, "params": params])
        DispatchQueue.main.asyncAfter(deadline: .now() + 15) { [weak self] in self?.cancel(id) }
        return id
    }
    func cancel(_ id: Int) {
        if callbacks.removeValue(forKey: id) != nil { notify("$/cancelRequest", ["id": id]) }
    }
    private func receive(_ packet: JSON) {
        if let method = packet["method"] as? String {
            let params = packet["params"] as? JSON ?? [:]
            if let id = packet["id"] {
                if method == "workspace/configuration" {
                    let count = (params["items"] as? [JSON])?.count ?? 1
                    send(["id": id, "result": Array(repeating: settings, count: count)])
                } else {
                    send(["id": id, "error": ["code": -32601, "message": "Method not found"]])
                }
            } else if method == "textDocument/publishDiagnostics" {
                for client in clients.allObjects { client.diagnostics(params) }
            } else if let text = params["message"] as? String {
                message = text
            }
        } else if let id = packet["id"] as? Int, let callback = callbacks.removeValue(forKey: id) {
            if let error = packet["error"] as? JSON {
                message = error["message"] as? String ?? ""
                return
            }
            callback(packet["result"] ?? NSNull())
        }
    }
}

final class LanguageServer {
    weak var doc: Document?
    private let connection: ServerConnection
    private var version = -1
    private let uri: String
    private let language: String
    private var pending: String?
    private var lastText = ""
    private var completionTimer: Timer?
    private var diagnosticVersion = -1
    var status: String {
        connection.message.isEmpty
            ? (connection.ready ? tr("Connected", "已连接") : tr("Starting…", "正在启动…")) : connection.message
    }
    func sharesServer(with other: LanguageServer) -> Bool { connection === other.connection }
    init(_ doc: Document, url: URL, configuration: URL = configURL) throws {
        self.doc = doc
        uri = url.absoluteString
        guard let config = try JSONSerialization.jsonObject(with: Data(contentsOf: configuration)) as? JSON,
            let servers = config["servers"] as? [JSON],
            let server = servers.first(where: {
                ($0["extensions"] as? [String])?.contains("." + url.pathExtension.lowercased()) == true
            }),
            let cmd = server["command"] as? [String], !cmd.isEmpty
        else {
            throw Failure(tr("No server configured for this file.", "尚未为该文件配置语言服务器。"))
        }
        language = server["languageId"] as? String ?? doc.editor.language.id
        let settings = server["settings"] as? JSON ?? [:]
        var root = url.deletingLastPathComponent()
        let markers = server["rootMarkers"] as? [String] ?? [".git"]
        while root.path != "/"
            && !markers.contains(where: { FileManager.default.fileExists(atPath: root.appendingPathComponent($0).path) }
            )
        {
            root.deleteLastPathComponent()
        }
        if root.path == "/" { root = url.deletingLastPathComponent() }
        connection = try ServerConnection.open(
            .init(root: root, command: cmd), settings: settings,
            options: server["initializationOptions"] ?? JSON())
        connection.attach(self)
    }
    fileprivate func connected() {
        sync()
        if let action = pending {
            pending = nil
            perform(action)
        }
    }
    func stop() {
        guard let doc else { return }
        completionTimer?.invalidate()
        if version >= 0 { connection.notify("textDocument/didClose", ["textDocument": ["uri": uri]]) }
        doc.editor.send(SCI_ANNOTATIONCLEARALL)
        doc.editor.send(SCI_SETINDICATORCURRENT, 11)
        doc.editor.send(SCI_INDICATORCLEARRANGE, 0, doc.editor.length)
        self.doc = nil
        connection.detach(self)
    }
    deinit { stop() }

    fileprivate func diagnostics(_ params: JSON) {
        guard params["uri"] as? String == uri, let items = params["diagnostics"] as? [JSON],
            let e = doc?.editor, version == e.revision, (params["version"] as? Int ?? version) == version
        else { return }
        diagnosticVersion = version
        e.send(SCI_ANNOTATIONCLEARALL)
        e.send(SCI_INDICSETSTYLE, 11, Int(INDIC_SQUIGGLE))
        e.send(SCI_INDICSETFORE, 11, 0x3333de)
        e.send(SCI_SETINDICATORCURRENT, 11)
        e.send(SCI_INDICATORCLEARRANGE, 0, e.length)
        for item in items.prefix(2000) {
            guard let range = item["range"] as? JSON, let start = e.position(range["start"]),
                let end = e.position(range["end"]), end >= start, let text = item["message"] as? String
            else { continue }
            e.send(SCI_INDICATORFILLRANGE, start, max(1, end - start))
            e.string(SCI_ANNOTATIONSETTEXT, e.send(SCI_LINEFROMPOSITION, start), text)
        }
        e.send(SCI_ANNOTATIONSETVISIBLE, 2)
    }
    func changed() {
        guard let e = doc?.editor, diagnosticVersion >= 0 && diagnosticVersion != e.revision else { return }
        diagnosticVersion = -1
        e.send(SCI_ANNOTATIONCLEARALL)
        e.send(SCI_SETINDICATORCURRENT, 11)
        e.send(SCI_INDICATORCLEARRANGE, 0, e.length)
    }
    static func change(from old: String, to new: String, incremental: Bool) -> [String: Any] {
        let a = old.utf8
        let b = new.utf8
        var first = 0
        var tail = 0
        if incremental {
            let limit = min(a.count, b.count)
            while first < limit
                && a[a.index(a.startIndex, offsetBy: first)] == b[b.index(b.startIndex, offsetBy: first)]
            { first += 1 }
            while first > 0 && first < a.count
                && (a[a.index(a.startIndex, offsetBy: first)] & 0xc0 == 0x80
                    || a[a.index(a.startIndex, offsetBy: first - 1)] == 13)
            { first -= 1 }
            while tail < limit - first
                && a[a.index(a.endIndex, offsetBy: -1 - tail)] == b[b.index(b.endIndex, offsetBy: -1 - tail)]
            { tail += 1 }
            while tail > 0
                && (a[a.index(a.endIndex, offsetBy: -tail)] & 0xc0 == 0x80
                    || a[a.index(a.endIndex, offsetBy: -tail)] == 10)
            { tail -= 1 }
        }
        func position(_ byte: Int) -> [String: Int] {
            let prefix = String(decoding: a.prefix(byte), as: UTF8.self)
            let lines = prefix.split(omittingEmptySubsequences: false, whereSeparator: \.isNewline)
            return ["line": max(0, lines.count - 1), "character": lines.last?.utf16.count ?? 0]
        }
        return [
            "range": ["start": position(first), "end": position(a.count - tail)],
            "text": String(decoding: b.dropFirst(first).dropLast(tail), as: UTF8.self),
        ]
    }
    func sync() {
        guard connection.ready, let e = doc?.editor, version != e.revision, e.length <= 8 * 1024 * 1024 else { return }
        let initial = version == -1
        version = e.revision
        let text = e.text
        if initial {
            connection.notify(
                "textDocument/didOpen",
                ["textDocument": ["uri": uri, "languageId": language, "version": version, "text": text]])
        } else {
            let update: JSON =
                connection.incremental
                ? Self.change(from: lastText, to: text, incremental: !prefs.bool(forKey: "noIncremental"))
                : ["text": text]
            connection.notify(
                "textDocument/didChange",
                ["textDocument": ["uri": uri, "version": version], "contentChanges": [update]])
        }
        lastText = text
    }
    func saved() {
        sync()
        if version >= 0 { connection.notify("textDocument/didSave", ["textDocument": ["uri": uri]]) }
    }
    func typed(_ code: Int32) {
        completionTimer?.invalidate()
        guard let scalar = UnicodeScalar(UInt32(bitPattern: code)) else { return }
        if connection.triggers.contains(String(scalar)), prefs.bool(forKey: "formatOnType") {
            perform("onTypeFormatting", trigger: String(scalar))
        }
        if code == 40 || code == 44 {
            perform("signatureHelp")
            return
        }
        guard !prefs.bool(forKey: "noCompletion"),
            code == 46 || code == 95 || CharacterSet.alphanumerics.contains(scalar)
        else { return }
        completionTimer = Timer.scheduledTimer(withTimeInterval: 0.2, repeats: false) { [weak self] _ in
            guard let self, let doc = self.doc, doc.app.active === doc, doc.window.isKeyWindow else { return }
            self.perform("completion")
        }
    }
    private var completionItems = [String: JSON]()
    private var completionVersion = -1
    private var completionPosition = -1
    private var signatures = [JSON]()
    private var overload = 0
    private var parameter = 0
    func followSignature(_ delta: Int) {
        guard let e = doc?.editor, !signatures.isEmpty else { return }
        overload = (overload + signatures.count + delta) % signatures.count
        let info = signatures[overload]
        guard let label = info["label"] as? String else { return }
        let prefix = signatures.count > 1 ? "\u{1}\(overload+1)/\(signatures.count)\u{2} " : ""
        e.string(SCI_CALLTIPSHOW, e.caret, prefix + String(label.prefix(16000)))
        guard let params = info["parameters"] as? [JSON], params.indices.contains(parameter) else { return }
        let value = params[parameter]["label"]
        let range: NSRange
        if let offsets = value as? [Int], offsets.count == 2, offsets[0] >= 0, offsets[1] >= offsets[0],
            offsets[1] <= label.utf16.count
        {
            range = NSRange(location: offsets[0], length: offsets[1] - offsets[0])
        } else if let name = value as? String {
            range = (label as NSString).range(of: name)
        } else {
            return
        }
        if let segment = Range(range, in: label) {
            let start = prefix.utf8.count + label[..<segment.lowerBound].utf8.count
            e.send(SCI_CALLTIPSETHLT, start, start + label[segment].utf8.count)
        }
    }

    func complete(_ label: String, start: Int) {
        guard let e = doc?.editor, let item = completionItems[label] else { return }
        e.send(SCI_AUTOCCANCEL)
        guard e.revision == completionVersion, e.caret == completionPosition else { return }
        var edits = item["additionalTextEdits"] as? [JSON] ?? []
        if let edit = item["textEdit"] as? JSON {
            edits.insert(edit, at: 0)
            e.applyServerEdits(edits)
        } else {
            e.applyServerEdits(edits, primary: (start..<e.caret, item["insertText"] as? String ?? label))
        }
    }

    func formatBeforeSave() {
        guard let doc, connection.ready, !doc.editor.readOnly, doc.editor.length <= 8 * 1024 * 1024 else { return }
        sync()
        let e = doc.editor
        let revision = e.revision
        let options: JSON = ["tabSize": e.send(SCI_GETTABWIDTH), "insertSpaces": e.send(SCI_GETUSETABS) == 0]
        var done = false
        let id = connection.request("textDocument/formatting", ["textDocument": ["uri": uri], "options": options]) {
            [weak self] response in
            defer { done = true }
            guard self?.doc === doc, e.revision == revision, let array = response as? [JSON] else { return }
            e.applyServerEdits(array)
        }
        let end = Date().addingTimeInterval(1)
        while !done && Date() < end { RunLoop.main.run(until: Date().addingTimeInterval(0.01)) }
        if !done { connection.cancel(id) }
    }

    func perform(_ action: String, trigger: String? = nil, at hover: Int? = nil) {
        guard connection.ready else {
            pending = action
            return
        }
        guard let doc else { return }
        sync()
        let e = doc.editor
        let caret = e.caret
        let revision = e.revision
        let pos = hover ?? caret
        let row = e.send(SCI_LINEFROMPOSITION, pos)
        let column = e.send(SCI_COUNTCODEUNITS, e.send(SCI_POSITIONFROMLINE, row), pos)
        var params: JSON = ["textDocument": ["uri": uri], "position": ["line": row, "character": column]]
        if action == "references" { params["context"] = ["includeDeclaration": true] }
        if action == "selectionRange" { params["positions"] = [params.removeValue(forKey: "position")!] }
        if let trigger { params["ch"] = trigger }
        if action == "formatting" || action == "onTypeFormatting" {
            params["options"] =
                ["tabSize": e.send(SCI_GETTABWIDTH), "insertSpaces": e.send(SCI_GETUSETABS) == 0] as JSON
        }
        if action == "symbol" {
            guard let query = prompt(tr("Workspace Symbol", "工作区符号")) else { return }
            params = ["query": query]
        }
        connection.request((action == "symbol" ? "workspace/" : "textDocument/") + action, params) {
            [weak doc, weak self] result in
            guard let self, let doc, doc.lsp === self, doc.editor.revision == revision, doc.editor.caret == caret,
                doc.app.active === doc, doc.app.documents.contains(doc)
            else { return }
            let e = doc.editor
            let object = result as? JSON ?? [:]
            let array = result as? [JSON] ?? []
            switch action {
            case "completion":
                self.completionVersion = revision
                self.completionPosition = caret
                self.completionItems.removeAll(keepingCapacity: true)
                for item in (object["items"] as? [JSON] ?? array).prefix(1000)
                where item["insertTextFormat"] as? Int != 2 {
                    if let label = item["label"] as? String, !label.isEmpty, !label.contains("\n") {
                        self.completionItems[label] = item
                    }
                }
                guard !self.completionItems.isEmpty else { return }
                e.send(SCI_AUTOCSETSEPARATOR, 10)
                e.send(SCI_AUTOCSETTYPESEPARATOR, 0)
                e.send(SCI_AUTOCSETIGNORECASE, 1)
                e.string(
                    SCI_AUTOCSHOW, caret - e.send(SCI_WORDSTARTPOSITION, caret, 1),
                    self.completionItems.keys.sorted().joined(separator: "\n"))
            case "signatureHelp":
                self.signatures = object["signatures"] as? [JSON] ?? []
                self.overload = max(0, min(self.signatures.count - 1, object["activeSignature"] as? Int ?? 0))
                self.parameter = object["activeParameter"] as? Int ?? 0
                self.followSignature(0)
            case "hover":
                let value = object["contents"]
                let text = (value as? JSON)?["value"] as? String ?? value as? String
                if let text { e.string(SCI_CALLTIPSHOW, pos, String(text.prefix(16000))) }
            case "selectionRange":
                if let range = array.first?["range"] as? JSON, let start = e.position(range["start"]),
                    let end = e.position(range["end"]), start <= end
                {
                    e.select(start..<end)
                }
            case "documentHighlight":
                e.send(SCI_SETINDICATORCURRENT, 8)
                e.send(SCI_INDICATORCLEARRANGE, 0, e.length)
                for item in array {
                    if let range = item["range"] as? JSON, let start = e.position(range["start"]),
                        let end = e.position(range["end"]), end > start
                    {
                        e.send(SCI_INDICATORFILLRANGE, start, end - start)
                    }
                }
            case "formatting", "onTypeFormatting":
                e.applyServerEdits(array)
            default:
                let rows: [Row] = (array.isEmpty ? [object] : array).compactMap { item in
                    let loc = item["location"] as? JSON ?? item
                    guard let uri = loc["uri"] as? String, let url = URL(string: uri), url.isFileURL,
                        let range = loc["range"] as? JSON, let start = range["start"] as? JSON,
                        let line = start["line"] as? Int
                    else { return nil }
                    return Row((item["name"] as? String ?? url.lastPathComponent) + "  \(line+1)", detail: url.path) {
                        [weak doc] in
                        if let target = doc?.app.open(url)?.editor, let pos = target.position(start) {
                            target.send(SCI_GOTOPOS, pos)
                        }
                    }
                }
                if rows.count == 1 { rows[0].action() } else { doc.showResults(tr("Locations", "位置"), rows) }
            }
        }
    }
}

extension Editor {
    // Validate the complete response before touching Scintilla. All ranges
    // refer to the same revision, including edits preceding a completion.
    func applyServerEdits(_ items: [[String: Any]], primary: (Range<Int>, String)? = nil) {
        guard !readOnly else { return }
        var changes = [(Range<Int>, String)]()
        if let primary { changes.append(primary) }
        for edit in items {
            guard let range = (edit["replace"] ?? edit["range"]) as? JSON, let start = position(range["start"]),
                let end = position(range["end"]), start <= end, let value = edit["newText"] as? String
            else { return }
            changes.append((start..<end, value))
        }
        let ordered = changes.sorted { $0.0.lowerBound > $1.0.lowerBound }
        for (later, earlier) in zip(ordered, ordered.dropFirst()) where earlier.0.upperBound > later.0.lowerBound {
            return
        }
        var target = caret
        send(SCI_BEGINUNDOACTION)
        for (range, text) in ordered {
            if range.upperBound <= target {
                target += text.utf8.count - range.count
            } else if range.lowerBound <= target {
                target = range.lowerBound + text.utf8.count
            }
            replace(range, with: text, selectResult: false)
        }
        send(SCI_ENDUNDOACTION)
        send(SCI_GOTOPOS, min(length, max(0, target)))
    }
    fileprivate func position(_ value: Any?) -> Int? {
        guard let p = value as? JSON, let row = p["line"] as? Int, let column = p["character"] as? Int,
            row >= 0, row < send(SCI_GETLINECOUNT), column >= 0
        else { return nil }
        let start = send(SCI_POSITIONFROMLINE, row)
        let end = send(SCI_GETLINEENDPOSITION, row)
        guard column <= send(SCI_COUNTCODEUNITS, start, end) else { return nil }
        let pos = send(SCI_POSITIONRELATIVECODEUNITS, start, column)
        guard pos >= start, pos <= end, send(SCI_COUNTCODEUNITS, start, pos) == column else { return nil }
        return pos
    }
}

extension Application {
    func languageServerMenu(_ menu: NSMenu) {
        menu.add(tr("Configure Servers…", "配置服务器…")) {
            do {
                if !FileManager.default.fileExists(atPath: configURL.path) {
                    try FileManager.default.createDirectory(at: support, withIntermediateDirectories: true)
                    try FileManager.default.copyItem(
                        at: Bundle.main.url(forResource: "servers.example", withExtension: "json")!, to: configURL)
                }
                self.open(configURL)
            } catch { report(error) }
        }
        menu.toggle(tr("Start Configured Servers Automatically", "自动启动已配置的服务器"), "lspAuto") {
            if prefs.bool(forKey: "lspAuto") { self.documents.forEach { $0.connectLanguageServer() } }
        }
        menu.toggle(tr("Automatic Completion", "自动补全"), "noCompletion", inverse: true)
        menu.toggle(tr("Incremental Synchronization", "增量同步"), "noIncremental", inverse: true)
        menu.toggle(tr("Format on Save", "保存时格式化"), "formatOnSave")
        menu.toggle(tr("Show Hover Information", "显示悬停信息"), "lspHover")
        menu.toggle(tr("Format on Type", "输入时格式化"), "formatOnType")
        menu.add(tr("Status / Last Server Message", "状态和最近服务器消息")) {
            let alert = NSAlert()
            alert.messageText = self.active?.lsp?.status ?? self.lastServerMessage
            alert.runModal()
        }
        menu.add(tr("Restart Servers", "重启语言服务器")) {
            for doc in self.documents {
                doc.lsp?.stop()
                doc.lsp = nil
            }
            for doc in self.documents { doc.connectLanguageServer(force: true) }
        }
        menu.add(tr("Stop Servers", "停止服务器")) {
            for doc in self.documents {
                doc.lsp?.stop()
                doc.lsp = nil
            }
        }
        for (action, title) in [
            ("completion", tr("Complete Word", "补全单词")), ("signatureHelp", tr("Signature Help", "签名帮助")),
            ("hover", tr("Hover Information", "悬停信息")), ("definition", tr("Definition", "定义")),
            ("declaration", tr("Declaration", "声明")), ("implementation", tr("Implementation", "实现")),
            ("references", tr("References", "引用")), ("symbol", tr("Workspace Symbol…", "工作区符号…")),
            ("typeDefinition", tr("Type Definition", "类型定义")), ("selectionRange", tr("Selection Range", "选择范围")),
            ("documentHighlight", tr("Highlight References", "高亮引用")),
            ("formatting", tr("Format Document", "格式化文档")),
        ] {
            let key = ["completion", "signatureHelp"].contains(action) ? " " : action == "definition" ? "\u{f70f}" : ""
            let modifiers: NSEvent.ModifierFlags =
                action == "signatureHelp"
                ? [.control, .option, .shift] : action == "definition" ? [.option] : [.control, .option]
            menu.add(title, key, modifiers) {
                guard let doc = self.active, doc.large == nil, let url = doc.url, doc.editor.length <= 8 * 1024 * 1024
                else {
                    NSSound.beep()
                    return
                }
                do {
                    if doc.lsp == nil { doc.lsp = try LanguageServer(doc, url: url) }
                    doc.lsp?.perform(action)
                } catch { report(error) }
            }
        }
    }
}

extension Document {
    func connectLanguageServer(force: Bool = false) {
        guard force || prefs.bool(forKey: "lspAuto"), lsp == nil, large == nil, let url,
            url != configURL, editor.length <= 8 * 1024 * 1024, FileManager.default.fileExists(atPath: configURL.path)
        else { return }
        lsp = try? LanguageServer(self, url: url)
    }
}
