import AppKit
import UniformTypeIdentifiers

extension XMLElement {
    subscript(_ key: String) -> String { attribute(forName: key)?.stringValue ?? "" }
    fileprivate func value(_ key: String) -> String { elements(forName: key).first?.stringValue ?? "" }
}

struct Language {
    let id: String
    let name: String
    let aliases: [String]
    let lexer: Int
    var metadata: MultiPadLexerMetadata
    var extensions: [String]
    var width: Int
    var indent: Int
    var foldMask: Int
    var ignoreInner: Bool
    var codeFont: Bool
    var categories = [Int: String]()
    var dialect = 0
    var variantID: String?
    var styleNames = [String: String]()
    var variants: [(String, Int, [String])] = []
    var keywords: [(Int, String)] = []
    var styles: [(String, Int, Style)] = []

    init(_ element: XMLElement) {
        id = element["id"]
        name = element.value("name")
        aliases = element.elements(forName: "aliases").first?.elements(forName: "alias").compactMap(\.stringValue) ?? []
        let fields = element.elements(forName: "field")
        func number(_ key: String) -> Int? { Int(fields.first { $0["name"] == key }?["value"] ?? "") }
        lexer = number("iLexer") ?? 1
        func attribute(_ name: String) -> UInt32 { UInt32(truncatingIfNeeded: number(name) ?? 0) }
        metadata = MultiPadLexerMetadata(
            iLexer: Int32(lexer), lexerAttr: attribute("lexerAttr"),
            commentStyleMarker: attribute("commentStyleMarker"),
            escapeCharacterStyle: attribute("escapeCharacterStyle"),
            operatorStyle: attribute("operatorStyle"), operatorStyle2: attribute("operatorStyle2"),
            stringStyleFirst: attribute("stringStyleFirst"), stringStyleLast: attribute("stringStyleLast"))
        width = number("defaultTabWidth") ?? 4
        indent = number("defaultIndentWidth") ?? width
        foldMask = number("defaultFoldLevelMask") ?? 3
        ignoreInner = number("defaultFoldIgnoreInner") == 1
        codeFont = number("bUseDefaultCodeStyle") != 0
        for item in element.elements(forName: "categories").first?.elements(forName: "category") ?? [] {
            if let index = Int(item["native"]) { categories[index] = item["id"] }
        }
        extensions = element.value("extensions").lowercased().split { $0 == ";" || $0.isWhitespace }.map(String.init)
        if let list = element.elements(forName: "variants").first {
            dialect = Int(list["default"]) ?? 0
            for variant in list.elements(forName: "variant") {
                let parameter = Int(variant["parameter"]) ?? 0
                variants.append((variant["id"], parameter, variant["extensions"].components(separatedBy: ";")))
                if variant["command"] == list["defaultCommand"] { variantID = variant["id"] }
            }
        }
        for slot in element.elements(forName: "keywords").first?.elements(forName: "slot") ?? [] {
            let attr = Int(slot["attributes"]) ?? 0
            if attr & 4 == 0, let index = Int(slot["index"]) {
                keywords.append((index | ((attr & 3) << 8), slot.stringValue ?? ""))
            }
        }
        for item in element.elements(forName: "styles").first?.elements(forName: "style") ?? [] {
            var packed = Int(item["packed"]) ?? 0
            let style = Style(item)
            styleNames[item["id"]] = item["name"]
            if id == "global" {
                styles.append((item["id"], packed, style))
                continue
            }
            repeat {
                styles.append((item["id"], packed & 255, style))
                packed >>= 8
            } while packed > 0
        }
    }

    private static let catalog: [Language] = {
        guard let url = Bundle.main.url(forResource: "default", withExtension: "xml"),
            let root = try? XMLDocument(contentsOf: url).rootElement()
        else { return [] }
        return root.elements(forName: "language").map(Language.init)
    }()
    static let global = catalog.first { $0.id == "global" } ?? Language(XMLElement(name: "global"))
    static let globalStyles = Dictionary(global.styles.map { ($0.0, $0.2) }, uniquingKeysWith: { first, _ in first })
    static let defaults: [Language] = {
        let entries = catalog.filter { $0.id != "global" }
        return entries.isEmpty ? [Language(XMLElement(name: "text"))] : entries
    }()
    static var all = defaults {
        didSet { associations = index(all) }
    }
    private static func index(_ entries: [Language]) -> [String: Int] {
        var result = [String: Int]()
        for (i, item) in entries.enumerated().reversed() {
            for ext in item.extensions { result[ext] = i }
        }
        return result
    }
    static private(set) var associations = index(defaults)
}

enum Themes {
    static let urls = (Bundle.main.urls(forResourcesWithExtension: "xml", subdirectory: "themes") ?? [])
        .sorted { $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending }
    static var current = ""
    static let darkBase: [String: Style] = {
        guard let url = urls.first(where: { $0.lastPathComponent == "dark.xml" }),
              let parsed = try? decode(Data(contentsOf: url)) else { return [:] }
        return parsed.styles
    }()
    static var directory: URL { support.appendingPathComponent("Themes", isDirectory: true) }
    static var installed: [URL] {
        let custom =
            (try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil)) ?? []
        return urls
            + custom.filter { $0.pathExtension.lowercased() == "xml" }.sorted {
                $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending
            }
    }
    struct Definition {
        var styles = [String: Style]()
        var extensions = [String: String]()
        var words = [String: [Int: LanguageOverride.Words]]()
    }
    static var definition = Definition()
    static func decode(_ data: Data) throws -> Definition {
        let root = try Configuration.root(data, tag: "theme")
        let invalid = Failure(tr("Invalid theme style, language or keyword set.", "主题样式、语言或关键词集合无效。"))
        var parsed = Definition()
        var seen = Set<String>()
        let allowed: Set<String> = ["id", "fg", "bg", "font", "size", "decorations", "legacy", "clear", "inherit"]
        for case let node as XMLElement in root.children ?? [] {
            if node.name?.hasPrefix("x-") == true { continue }
            if node.name == "style" {
                let id = node["id"]
                let style = Style(node)
                guard !id.isEmpty, seen.insert(id).inserted, ["", "true", "false"].contains(node["inherit"]),
                    (node.attributes ?? []).allSatisfy({
                        allowed.contains($0.name ?? "") || $0.name?.hasPrefix("x-") == true
                    }),
                    style.clear.isSubset(of: ["fg", "bg", "font", "size", "decorations"]),
                    node["fg"].isEmpty || style.fg != nil, node["bg"].isEmpty || style.bg != nil,
                    node["size"].isEmpty || (2...512).contains(Int(node["size"]) ?? -1),
                    node["decorations"].isEmpty || (0...7).contains(Int(node["decorations"]) ?? -1),
                    node["font"].count <= 128, !node["font"].contains(";"), node["legacy"].count <= 8192
                else { throw invalid }
                if node["inherit"] != "true" { parsed.styles[id] = style }
            } else {
                guard let lang = Language.all.first(where: { $0.id == node["language"] }) else { throw invalid }
                let value = node.stringValue ?? ""
                switch node.name {
                case "extensions":
                    for ext in try Configuration.extensions(value) { parsed.extensions[ext] = lang.id }
                case "keywords":
                    guard let slot = Int(node["slot"]), lang.keywords.contains(where: { $0.0 & 255 == slot }),
                        parsed.words[lang.id]?[slot] == nil
                    else { throw invalid }
                    let mode = node["mode"]
                    guard ["append", "replace", "inherit", ""].contains(mode) else { throw invalid }
                    if mode != "inherit" {
                        parsed.words[lang.id, default: [:]][slot] = .init(replace: mode == "replace", value: value)
                    }
                default: throw invalid
                }
            }
        }
        guard !parsed.styles.isEmpty || !parsed.extensions.isEmpty || !parsed.words.isEmpty else { throw invalid }
        return parsed
    }
    static func parse(_ data: Data) throws -> [String: Style] { try decode(data).styles }
    struct Selection {
        let name: String
        let definition: Definition
    }
    static var systemName: String {
        NSApp.effectiveAppearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua ? "dark" : "light"
    }
    static func selection(_ name: String) throws -> Selection {
        let resolved = name.isEmpty ? systemName : name
        guard let url = installed.first(where: { $0.deletingPathExtension().lastPathComponent == resolved }) else {
            throw CocoaError(.fileNoSuchFile)
        }
        return Selection(name: name, definition: try decode(Data(contentsOf: url)))
    }
    static func activate(_ name: String) throws {
        definition = try selection(name).definition
        current = name.isEmpty ? systemName : name
    }
    static func load(_ name: String) {
        guard current != name else { return }
        do { try activate(name) } catch {
            if current.isEmpty && name != "light" { try? activate("light") }
        }
    }
}

extension Editor {
    func setLanguage(_ language: Language) {
        self.language = language
        send(SCI_SETLEXER, language.lexer)
        view.setLexerProperty("fold", value: "1")
        var value = language.dialect
        if language.id == "csv" && value == 0 { value = 0x222c }
        if value < 10 && !["html", "xml", "csv"].contains(language.id) { value += 48 }
        var bytes = UInt64(value).littleEndian
        withUnsafeBytes(of: &bytes) { buffer in
            "lexer.lang".withCString { key in
                _ = send(SCI_SETPROPERTY, Int(bitPattern: key), Int(bitPattern: buffer.baseAddress))
            }
        }
        send(SCI_SETUSETABS, language.metadata.lexerAttr & 1 == 0 ? 1 : 0)
        send(SCI_SETTABWIDTH, max(1, language.width))
        send(SCI_SETINDENT, language.indent)
        applyStyles()
        applyWords()
        send(SCI_CLEARDOCUMENTSTYLE)
        send(SCI_COLOURISE, 0, send(SCI_GETLINECOUNT) > 500 ? send(SCI_POSITIONFROMLINE, 500) : -1)
    }
}

extension Application {
    func customizeLanguage() {
        guard let editor = active?.editor else { return }
        let panel = StyleEditor(editor)
        withExtendedLifetime(panel) { panel.run(self) }
    }
    func populateThemes(_ menu: NSMenu) {
        func apply(_ name: String) {
            do { try Themes.activate(name) } catch {
                report(error)
                return
            }
            prefs.set(name.isEmpty ? nil : name, forKey: "theme")
            documents.forEach {
                $0.editor.localTheme = nil
                $0.editor.refreshTheme()
            }
        }
        for name in [""] + Themes.installed.map({ $0.deletingPathExtension().lastPathComponent }) {
            menu.add(
                name.isEmpty ? tr("System", "跟随系统") : name,
                check: { (self.active?.editor.localTheme?.name ?? prefs.string(forKey: "theme") ?? "") == name }
            ) {
                apply(name)
            }
        }
        menu.separator()
        menu.add(tr("Reload Theme", "重新加载主题")) {
            if let editor = self.active?.editor, let local = editor.localTheme {
                do {
                    editor.localTheme = try Themes.selection(local.name)
                    editor.refreshTheme()
                } catch { report(error) }
            } else {
                apply(prefs.string(forKey: "theme") ?? "")
            }
        }
        menu.add(tr("Theme Report", "主题报告")) {
            let alert = NSAlert()
            let local = self.active?.editor.localTheme
            alert.messageText = local?.name == "" ? Themes.systemName : local?.name ?? Themes.current
            let value = local?.definition ?? Themes.definition
            let root = Themes.installed.first(where: { $0.deletingPathExtension().lastPathComponent == alert.messageText })
            alert.informativeText = [
                root?.path ?? "", tr("Styles ", "样式 ") + String(value.styles.count),
                tr("Extensions ", "扩展名 ") + String(value.extensions.count),
                tr("Keyword sets ", "关键词集合 ") + String(value.words.values.reduce(0) { $0 + $1.count }),
            ].joined(separator: "\n")
            alert.runModal()
        }
        menu.add(tr("Import Theme…", "导入主题…")) {
            let picker = NSOpenPanel()
            picker.allowedContentTypes = [.xml]
            guard picker.runModal() == .OK, let url = picker.url else { return }
            do {
                let data = try Data(contentsOf: url)
                _ = try Themes.parse(data)
                let manager = FileManager.default
                try manager.createDirectory(at: Themes.directory, withIntermediateDirectories: true)
                let base = url.deletingPathExtension().lastPathComponent
                var name = base
                var index = 1
                let names = Set(Themes.installed.map { $0.deletingPathExtension().lastPathComponent.lowercased() })
                while names.contains(name.lowercased()) {
                    index += 1
                    name = "\(base) \(index)"
                }
                try data.write(to: Themes.directory.appendingPathComponent(name + ".xml"), options: .withoutOverwriting)
                apply(name)
            } catch { report(error) }
        }
        menu.add(tr("Open Themes Folder", "打开主题文件夹")) {
            do {
                try FileManager.default.createDirectory(at: Themes.directory, withIntermediateDirectories: true)
                NSWorkspace.shared.open(Themes.directory)
            } catch { report(error) }
        }
    }
}
