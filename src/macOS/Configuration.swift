import AppKit

enum Configuration {
    static var directory: URL { support.appendingPathComponent("config/languages", isDirectory: true) }
    static func root(_ data: Data, tag: String) throws -> XMLElement {
        let error = Failure(tr("Invalid configuration or unsupported version.", "配置无效或版本不受支持。"))
        guard data.count <= 8 * 1024 * 1024 else { throw error }
        let encoding: String.Encoding =
            data.starts(with: [255, 254]) || data.starts(with: [254, 255]) ? .utf16 : .utf8
        guard let text = String(data: data, encoding: encoding), !text.localizedCaseInsensitiveContains("<!DOCTYPE"),
            !text.utf8.contains(0),
            let root = try XMLDocument(xmlString: text, options: .nodeLoadExternalEntitiesNever).rootElement(),
            root.name == tag, root["version"] == "1"
        else { throw error }
        var nodes = 0
        func validate(_ node: XMLElement, _ depth: Int) throws {
            nodes += 1
            guard nodes <= 100000, depth <= 32, (node.attributes?.count ?? 0) <= 64 else { throw error }
            for child in node.children ?? [] {
                if let element = child as? XMLElement {
                    try validate(element, depth + 1)
                } else if (child.stringValue?.utf16.count ?? 0) > 2 * 1024 * 1024 {
                    throw error
                }
            }
        }
        try validate(root, 1)
        return root
    }
    static func extensions(_ text: String) throws -> [String] {
        let entries = text.lowercased().split(whereSeparator: { $0 == ";" || $0.isWhitespace }).map { String($0) }
        guard entries.allSatisfy({ !$0.contains("/") && !$0.contains("\\") && !$0.contains("*") && !$0.hasPrefix(".") })
        else { throw Failure(tr("Invalid file extension.", "文件扩展名无效。")) }
        return entries
    }
    static func merged(_ initial: [Language], files: [URL]) throws -> [Language] {
        var languages = initial
        for path in files.sorted(by: { $0.lastPathComponent < $1.lastPathComponent }) {
            let root = try root(Data(contentsOf: path), tag: "language-overrides")
            var seen = Set<String>()
            let invalid = Failure(tr("Invalid override in ", "无效的语言覆盖配置 ") + path.lastPathComponent)
            for case let node as XMLElement in root.children ?? [] {
                if node.name?.hasPrefix("x-") == true { continue }
                guard node.name == "language", let i = languages.firstIndex(where: { $0.id == node["id"] }),
                    seen.insert(node["id"]).inserted
                else { throw invalid }
                var language = languages[i]
                var keys = Set<String>()
                for case let property as XMLElement in node.children ?? [] {
                    let tag = property.name ?? ""
                    if tag.hasPrefix("x-") { continue }
                    let mode = property["mode"].isEmpty ? "replace" : property["mode"]
                    if mode == "inherit" { continue }
                    guard keys.insert(tag + property["name"] + property["index"]).inserted else { throw invalid }
                    switch tag {
                    case "extensions":
                        guard mode == "replace" else { throw invalid }
                        language.extensions = try extensions(property.stringValue ?? "")
                    case "field":
                        guard mode == "replace", let value = Int(property["value"]) else { throw invalid }
                        switch property["name"] {
                        case "defaultTabWidth" where (1...256).contains(value): language.width = value
                        case "defaultIndentWidth" where (0...256).contains(value): language.indent = value
                        case "defaultFoldLevelMask" where (0...65535).contains(value): language.foldMask = value
                        case "defaultFoldIgnoreInner" where (0...1).contains(value): language.ignoreInner = value == 1
                        case "bUseDefaultCodeStyle" where (0...1).contains(value): language.codeFont = value == 1
                        case "lexerAttr" where UInt32(exactly: value) != nil:
                            language.metadata.lexerAttr = UInt32(value)
                        default: throw invalid
                        }
                    case "slot":
                        guard let slot = Int(property["index"]),
                            let index = language.keywords.firstIndex(where: { $0.0 & 255 == slot }),
                            mode == "replace" || mode == "append"
                        else { throw invalid }
                        let previous = language.keywords[index]
                        let value = (mode == "append" ? previous.1 + " " : "") + (property.stringValue ?? "")
                        language.keywords[index] = (previous.0 & ~512, value)
                    default: throw invalid
                    }
                }
                languages[i] = language
            }
        }
        return languages
    }
}

extension Application {
    func reloadLanguages() throws {
        let directory = Configuration.directory
        let paths =
            FileManager.default.fileExists(atPath: directory.path)
            ? try FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil)
                .filter { $0.pathExtension.lowercased() == "xml" } : []
        let updated = try Configuration.merged(Language.defaults, files: paths)
        Language.all = updated
        for doc in documents {
            let e = doc.editor
            if var language = updated.first(where: { $0.id == e.language.id }) {
                language.restoreVariant(e.language.variantID, dialect: e.language.dialect)
                e.setLanguage(language)
            }
        }
        if let item = NSApp.mainMenu?.items.first(where: { $0.identifier?.rawValue == "languages" }) {
            item.submenu = options(4)
        }
    }
}
