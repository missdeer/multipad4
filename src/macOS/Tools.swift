import AppKit
import JavaScriptCore
import UniformTypeIdentifiers

extension Application {
    func toolsMenu(_ menu: NSMenu) {
        func transform(_ m: NSMenu, _ title: String, _ operation: @escaping (String) -> String?) {
            m.add(title) {
                guard let e = self.active?.editor, !e.selection.isEmpty else {
                    NSSound.beep()
                    return
                }
                e.transformSelections(operation)
            }
        }
        let base = menu.group("Base64")
        func encode(_ value: String) -> String { Data(value.utf8).base64EncodedString() }
        func decode(_ value: String) -> Data? {
            var input = value.filter { !$0.isWhitespace }.replacingOccurrences(of: "-", with: "+").replacingOccurrences(
                of: "_", with: "/")
            input += String(repeating: "=", count: (4 - input.utf8.count % 4) % 4)
            return Data(base64Encoded: input)
        }
        transform(base, tr("Encode", "编码"), encode)
        transform(base, tr("URL Safe Encode", "URL 安全编码")) {
            encode($0).replacingOccurrences(of: "+", with: "-").replacingOccurrences(of: "/", with: "_")
                .replacingOccurrences(of: "=", with: "")
        }
        transform(base, tr("Decode", "解码")) { decode($0).flatMap { String(data: $0, encoding: .utf8) } }
        transform(base, tr("Decode as Hex", "解码为十六进制")) {
            decode($0)?.map { String(format: "%02X", $0) }.joined(separator: " ")
        }
        base.add(tr("Embed Image in HTML…", "嵌入 HTML 图片…")) {
            let panel = NSOpenPanel()
            panel.allowedContentTypes = [.image]
            if panel.runModal() == .OK, let path = panel.url {
                do {
                    let type =
                        try path.resourceValues(forKeys: [.contentTypeKey]).contentType?.preferredMIMEType
                        ?? "application/octet-stream"
                    let data = try Data(contentsOf: path)
                    self.active?.editor.insert("<img src=\"data:\(type);base64,\(data.base64EncodedString())\">")
                } catch { report(error) }
            }
        }
        let translit = menu.group(tr("Transliteration", "文字转换"))
        for (title, rule) in [
            (tr("Traditional to Simplified", "繁体转简体"), "Traditional-Simplified"),
            (tr("Simplified to Traditional", "简体转繁体"), "Simplified-Traditional"),
            (tr("Halfwidth to Fullwidth", "半角转全角"), "Halfwidth-Fullwidth"),
            (tr("Fullwidth to Halfwidth", "全角转半角"), "Fullwidth-Halfwidth"),
            (tr("Hiragana to Katakana", "平假名转片假名"), "Hiragana-Katakana"),
            (tr("Katakana to Hiragana", "片假名转平假名"), "Katakana-Hiragana"),
            (tr("Bengali to Latin", "孟加拉文转拉丁字母"), "Bengali-Latin"),
            (tr("Cyrillic to Latin", "西里尔文转拉丁字母"), "Cyrillic-Latin"),
            (tr("Devanagari to Latin", "天城文转拉丁字母"), "Devanagari-Latin"),
            (tr("Malayalam to Latin", "马拉雅拉姆文转拉丁字母"), "Malayalam-Latin"),
            (tr("To Latin", "转拉丁字母"), "Any-Latin"),
        ] {
            transform(translit, title) { $0.applyingTransform(StringTransform(rule), reverse: false) }
        }
        transform(translit, tr("Hanja to Hangul", "韩语汉字转谚文"), Transliteration.hangul)
        transform(translit, tr("Hangul Decomposition", "韩文分解"), Transliteration.decompose)
        let web = menu.group(tr("Web Tools", "网页工具"))
        for pretty in [true, false] {
            web.add(
                pretty
                    ? tr("Format CSS, JS or JSON", "格式化 CSS、JS 或 JSON")
                    : tr("Compress CSS, JS or JSON", "压缩 CSS、JS 或 JSON"),
                enabled: {
                    self.active.map {
                        $0.large == nil && ["css", "javascript", "typescript", "json"].contains($0.editor.language.id)
                    } ?? false
                }
            ) {
                self.active?.editor.formatWeb(pretty: pretty)
            }
        }
        transform(web, tr("URL Encode", "URL 编码")) { $0.addingPercentEncoding(withAllowedCharacters: .urlQueryAllowed) }
        transform(web, tr("URL Component Encode", "URL 组件编码")) {
            $0.addingPercentEncoding(withAllowedCharacters: .alphanumerics)
        }
        transform(web, tr("URL Decode", "URL 解码")) { $0.removingPercentEncoding }
        let entities = [("&", "&amp;"), ("<", "&lt;"), (">", "&gt;"), ("\"", "&quot;"), ("'", "&#39;")]
        transform(web, tr("Escape HTML/XML", "HTML/XML 转义")) { input in
            entities.reduce(input) { $0.replacingOccurrences(of: $1.0, with: $1.1) }
        }
        transform(web, tr("Unescape HTML/XML", "还原 HTML/XML 转义")) { input in
            entities.reversed().reduce(input) { $0.replacingOccurrences(of: $1.1, with: $1.0) }
        }
        for pretty in [true, false] {
            transform(web, pretty ? tr("Format JSON", "格式化 JSON") : tr("Minify JSON", "压缩 JSON")) { input in
                guard let value = try? JSONSerialization.jsonObject(with: Data(input.utf8), options: .fragmentsAllowed),
                    let output = try? JSONSerialization.data(
                        withJSONObject: value,
                        options: pretty ? [.prettyPrinted, .fragmentsAllowed] : [.fragmentsAllowed])
                else { return nil }
                return String(decoding: output, as: UTF8.self)
            }
        }
        for math in [true, false] {
            transform(web, math ? tr("Calculate Expression", "计算表达式") : tr("Evaluate JavaScript", "执行 JavaScript")) {
                expression in
                guard let context = JSContext(),
                    let value = context.evaluateScript(math ? "with(Math){(\(expression))}" : expression),
                    context.exception == nil
                else { return nil }
                return value.toString()
            }
        }
        let action = menu.group(tr("Actions on Selection", "选区操作"))
        selectionActions(action)
        menu.add(tr("Execute Document", "执行文档"), enabled: { self.active?.url != nil }) {
            self.active?.executeDocument()
        }
        menu.toggle(tr("Save Before Running Tools", "运行工具前保存"), "noSaveBeforeRun", inverse: true)
        menu.add(tr("Run Command…", "运行命令…")) {
            guard let command = prompt(tr("Shell Command", "Shell 命令")), !command.isEmpty else { return }
            if let doc = self.active, doc.dirty, !prefs.bool(forKey: "noSaveBeforeRun"), !doc.save() { return }
            self.run("/bin/zsh", ["-c", command], title: command)
        }
        let git = menu.group("Git")
        git.add(tr("Inline Blame", "行内提交信息"), check: { self.active?.attribution.enabled == true }) {
            guard let doc = self.active else { return }
            if doc.attribution.enabled {
                doc.attribution.stop(doc)
            } else {
                doc.attribution.enabled = true
                doc.attribution.update(doc, force: true)
            }
        }
        git.add(tr("Refresh Blame", "刷新提交信息")) {
            if let doc = self.active {
                doc.attribution.enabled = true
                doc.attribution.update(doc, force: true)
            }
        }
        git.add(tr("Commit Details…", "提交详情…")) {
            if let doc = self.active { doc.attribution.update(doc, force: true, details: true) }
        }
        git.add(tr("Git Diff", "Git 差异")) {
            if let url = self.active?.url {
                self.run("/usr/bin/git", ["diff", "HEAD", "--", url.lastPathComponent], title: "Git Diff")
            }
        }
        languageServerMenu(menu.group(tr("Language Server", "语言服务器")))
    }

    func run(_ executable: String, _ args: [String], title: String) {
        let dir = active?.url?.deletingLastPathComponent()
        execute(executable, args, dir: dir) { [weak self] output in
            guard let self else { return }
            let doc = self.new()
            doc.editor.insert(output)
            doc.editor.send(SCI_GOTOPOS, 0)
            doc.editor.readOnly = true
            doc.editor.saved()
            doc.window.subtitle = title
        }
    }
}

func execute(
    _ executable: String, _ args: [String], dir: URL?, input: Data? = nil, completion: @escaping (String) -> Void
) {
    DispatchQueue.global(qos: .userInitiated).async {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: executable)
        process.arguments = args
        process.currentDirectoryURL = dir
        let pipe = Pipe()
        process.standardOutput = pipe
        process.standardError = pipe
        let stdin = Pipe()
        process.standardInput = stdin
        do {
            try process.run()
            DispatchQueue.global().async {
                if let input {
                    // Git can reject an untracked file before reading the blame snapshot.
                    _ = fcntl(stdin.fileHandleForWriting.fileDescriptor, F_SETNOSIGPIPE, 1)
                    try? stdin.fileHandleForWriting.write(contentsOf: input)
                }
                try? stdin.fileHandleForWriting.close()
            }
            let data = pipe.fileHandleForReading.readDataToEndOfFile()
            process.waitUntilExit()
            DispatchQueue.main.async { completion(String(decoding: data, as: UTF8.self)) }
        } catch { DispatchQueue.main.async { report(error) } }
    }
}

extension Editor {
    func formatWeb(pretty: Bool) {
        guard !readOnly, ["css", "javascript", "typescript", "json"].contains(language.id) else {
            NSSound.beep()
            return
        }
        let target = selection.isEmpty ? 0..<length : selection
        guard let bytes = MPFormat(view, language.metadata, NSRange(target), pretty),
            let result = String(data: bytes, encoding: .utf8)
        else {
            NSSound.beep()
            return
        }
        if !result.utf8.elementsEqual(slice(target).utf8) { replace(target, with: result) }
    }
}

extension Document {
    func executeDocument() {
        guard let url else {
            NSSound.beep()
            return
        }
        if dirty && !prefs.bool(forKey: "noSaveBeforeRun") && !save() { return }
        if !NSWorkspace.shared.open(url) { report(Failure(tr("Cannot open this file.", "无法打开该文件。"))) }
    }
    func desktopAlias() {
        guard let url, let desktop = FileManager.default.urls(for: .desktopDirectory, in: .userDomainMask).first else {
            return
        }
        let destination = desktop.appendingPathComponent(url.lastPathComponent + tr(" alias", " 替身"))
        do {
            guard !FileManager.default.fileExists(atPath: destination.path) else {
                throw CocoaError(.fileWriteFileExists)
            }
            let bookmark = try url.bookmarkData(
                options: .suitableForBookmarkFile, includingResourceValuesForKeys: nil, relativeTo: nil)
            try URL.writeBookmarkData(bookmark, to: destination)
        } catch { report(error) }
    }
}
