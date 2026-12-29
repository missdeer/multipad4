import AppKit
import UniformTypeIdentifiers

extension XMLElement {
    subscript(_ key: String) -> String { attribute(forName: key)?.stringValue ?? "" }
    fileprivate func value(_ key: String) -> String { elements(forName: key).first?.stringValue ?? "" }
}

struct Style {
    let fg: Int?
    let bg: Int?
    let bold: Bool
    let italic: Bool
    let font: String?
    let size: Int?
    let decorations: Int?
    let clear: Set<String>
    func apply(_ e: Editor, index: Int) {
        if let font, NSFont(name: font, size: 12) != nil { e.string(SCI_STYLESETFONT, index, font) }
        if let size, (2...512).contains(size) { e.send(SCI_STYLESETSIZE, index, size) }
        if let decorations {
            e.send(SCI_STYLESETBOLD, index, decorations & 1)
            e.send(SCI_STYLESETITALIC, index, (decorations >> 1) & 1)
            e.send(SCI_STYLESETUNDERLINE, index, (decorations >> 2) & 1)
        }
    }
    init(_ element: XMLElement) {
        let spec = element["legacy"].isEmpty ? element.stringValue ?? "" : element["legacy"]
        func color(_ attribute: String, _ legacy: String) -> Int? {
            var hex = element[attribute]
            if hex.isEmpty, let range = spec.range(of: legacy) { hex = String(spec[range.upperBound...].prefix(6)) }
            guard hex.count == 6, let rgb = Int(hex, radix: 16), rgb >= 0 else { return nil }
            return rgb >> 16 | (rgb & 0xff00) | (rgb & 255) << 16
        }
        fg = color("fg", "fore:#")
        bg = color("bg", "back:#")
        font = element["font"].isEmpty ? nil : element["font"]
        size = Int(element["size"])
        decorations = Int(element["decorations"])
        clear = Set(element["clear"].split(separator: ",").map(String.init))
        let traits = decorations ?? 0
        bold = spec.contains("bold") || traits & 1 != 0
        italic = spec.contains("italic") || traits & 2 != 0
    }
}

struct Language {
    let id: String
    let name: String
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
    var variants: [(String, Int, [String])] = []
    var keywords: [(Int, String)] = []
    var styles: [(String, Int, Style)] = []

    init(_ element: XMLElement) {
        id = element["id"]
        name = element.value("name")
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
        extensions = element.value("extensions").lowercased().components(separatedBy: CharacterSet(charactersIn: "; "))
        if let list = element.elements(forName: "variants").first {
            dialect = Int(list["default"]) ?? 0
            for variant in list.elements(forName: "variant") {
                let label = variant["id"].split(separator: ".").last.map(String.init) ?? ""
                variants.append(
                    (
                        label.replacingOccurrences(of: "_", with: " ").uppercased(), Int(variant["parameter"]) ?? 0,
                        variant["extensions"].components(separatedBy: ";")
                    ))
            }
        }
        for slot in element.elements(forName: "keywords").first?.elements(forName: "slot") ?? [] {
            let attr = Int(slot["attributes"]) ?? 0
            if attr & 4 == 0, let index = Int(slot["index"]), let words = slot.stringValue, !words.isEmpty {
                keywords.append((index | ((attr & 3) << 8), words))
            }
        }
        for item in element.elements(forName: "styles").first?.elements(forName: "style") ?? [] {
            var packed = Int(item["packed"]) ?? 0
            repeat {
                styles.append((item["id"], packed & 255, Style(item)))
                packed >>= 8
            } while packed > 0
        }
    }

    static let defaults: [Language] = {
        guard let url = Bundle.main.url(forResource: "default", withExtension: "xml"),
            let root = try? XMLDocument(contentsOf: url).rootElement()
        else { return [Language(XMLElement(name: "text"))] }
        return root.elements(forName: "language").filter { $0["id"] != "global" }.map(Language.init)
    }()
    static var all = defaults
    static func detect(_ url: URL?, prefix: String) -> Language {
        let name = url?.lastPathComponent.lowercased() ?? ""
        let ext = url?.pathExtension.lowercased() ?? ""
        if name == "cmakelists.txt", let lang = all.first(where: { $0.id == "cmake" }) { return lang }
        if !ext.isEmpty, let id = prefs.string(forKey: "ext." + ext) ?? Themes.definition.extensions[ext],
            let language = all.first(where: { $0.id == id })
        {
            return language
        }
        if var match = all.first(where: {
            $0.extensions.contains(name) && !name.isEmpty || $0.extensions.contains(ext) && !ext.isEmpty
        }) {
            if let variant = match.variants.first(where: { $0.2.contains("." + ext) }) { match.dialect = variant.1 }
            if match.id == "csv" { match.dialect = ext == "tsv" ? 0x2209 : 0x222c }
            return match
        }
        let first = prefix.split(whereSeparator: \.isNewline).first ?? ""
        if first.hasPrefix("#!") {
            for key in ["python", "ruby", "perl", "bash", "lua", "swift"] where first.contains(key) {
                if let lang = all.first(where: { $0.id == key }) { return lang }
            }
        }
        return all[0]
    }
}

enum Themes {
    static let urls = (Bundle.main.urls(forResourcesWithExtension: "xml", subdirectory: "themes") ?? [])
        .sorted { $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending }
    static var current = ""
    static var palette: [String: Style] = [:]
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
        let allowed: Set<String> = ["id", "fg", "bg", "font", "size", "decorations", "legacy", "clear", "inherit"]
        for case let node as XMLElement in root.children ?? [] {
            if node.name?.hasPrefix("x-") == true { continue }
            if node.name == "style" {
                let id = node["id"]
                let style = Style(node)
                let clear = Set(node["clear"].split(separator: ",").map(String.init))
                guard !id.isEmpty, parsed.styles[id] == nil,
                    (node.attributes ?? []).allSatisfy({
                        allowed.contains($0.name ?? "") || $0.name?.hasPrefix("x-") == true
                    }),
                    clear.isSubset(of: ["fg", "bg", "font", "size", "decorations"]),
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
    static func activate(_ name: String) throws {
        guard let url = installed.first(where: { $0.deletingPathExtension().lastPathComponent == name }) else {
            throw CocoaError(.fileNoSuchFile)
        }
        let parsed = try decode(Data(contentsOf: url))
        definition = parsed
        palette = parsed.styles
        current = name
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
        if value < 10 { value += 48 }
        var bytes = UInt64(value).littleEndian
        withUnsafeBytes(of: &bytes) { buffer in
            "lexer.lang".withCString { key in
                _ = send(SCI_SETPROPERTY, Int(bitPattern: key), Int(bitPattern: buffer.baseAddress))
            }
        }
        send(SCI_SETTABWIDTH, max(1, language.width))
        send(SCI_SETINDENT, language.indent)
        applyStyles()
        applyWords()
        send(SCI_CLEARDOCUMENTSTYLE)
        send(SCI_COLOURISE, 0, send(SCI_GETLINECOUNT) > 500 ? send(SCI_POSITIONFROMLINE, 500) : -1)
    }

    func applyStyles() {
        let defaults = prefs
        let dark = NSApp.effectiveAppearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua
        Themes.load(defaults.string(forKey: "theme") ?? (dark ? "dark" : "light"))
        let theme = Themes.palette
        let fg = theme["editor.default"]?.fg ?? 0x30251a
        let bg = theme["editor.default"]?.bg ?? 0xffffff
        send(SCI_STYLERESETDEFAULT)
        let fontKey = language.codeFont ? "font" : "textFont"
        string(SCI_STYLESETFONT, Int(STYLE_DEFAULT), defaults.string(forKey: fontKey) ?? defaults.string(forKey: "font") ?? "Menlo")
        send(SCI_STYLESETSIZE, Int(STYLE_DEFAULT), max(8, defaults.object(forKey: "size") as? Int ?? 14))
        send(SCI_STYLESETFORE, Int(STYLE_DEFAULT), fg)
        send(SCI_STYLESETBACK, Int(STYLE_DEFAULT), bg)
        theme["editor.default"]?.apply(self, index: Int(STYLE_DEFAULT))
        send(SCI_STYLECLEARALL)
        send(SCI_STYLESETFORE, Int(STYLE_LINENUMBER), theme["global.marginlinenumber"]?.fg ?? 0x918679)
        send(SCI_STYLESETBACK, Int(STYLE_LINENUMBER), theme["global.marginlinenumber"]?.bg ?? bg)
        send(SCI_STYLESETFORE, 34, 0x47aa28)
        send(SCI_STYLESETFORE, 35, 0x2929ef)
        send(SCI_SETELEMENTCOLOUR, Int(SC_ELEMENT_CARET), fg | 0xff000000)
        send(SCI_SETELEMENTCOLOUR, Int(SC_ELEMENT_CARET_ADDITIONAL), fg | 0xff000000)
        send(SCI_SETSELECTIONLAYER, Int(SC_LAYER_OVER_TEXT))
        let selection = (theme["editor.selection"]?.bg ?? 0xff9025) | (95 << 24)
        for element in [SC_ELEMENT_SELECTION_BACK, SC_ELEMENT_SELECTION_ADDITIONAL_BACK,
                        SC_ELEMENT_SELECTION_SECONDARY_BACK, SC_ELEMENT_SELECTION_INACTIVE_BACK] {
            send(SCI_SETELEMENTCOLOUR, Int(element), selection)
        }
        send(SCI_SETCARETLINELAYER, Int(SC_LAYER_UNDER_TEXT))
        highlightCurrentLine = true
        send(SCI_SETFOLDMARGINCOLOUR, 1, bg)
        send(SCI_SETFOLDMARGINHICOLOUR, 1, bg)
        let changes = overrides.styles
        for (key, index, original) in language.styles {
            let patch = language.categories[index].flatMap { theme[$0] } ?? theme[key]
            if let color = patch?.fg ?? original.fg {
                send(SCI_STYLESETFORE, index, color)
            }
            if let color = patch?.bg ?? original.bg { send(SCI_STYLESETBACK, index, color) }
            if patch?.bold ?? original.bold { send(SCI_STYLESETBOLD, index, 1) }
            if patch?.italic ?? original.italic { send(SCI_STYLESETITALIC, index, 1) }
            patch?.apply(self, index: index)
            if patch?.clear.contains("fg") == true { send(SCI_STYLESETFORE, index, fg) }
            if patch?.clear.contains("bg") == true { send(SCI_STYLESETBACK, index, bg) }
            if patch?.clear.contains("decorations") == true {
                send(SCI_STYLESETBOLD, index, 0)
                send(SCI_STYLESETITALIC, index, 0)
                send(SCI_STYLESETUNDERLINE, index, 0)
            }
            changes[key]?.apply(self, index)
        }
        let link = Int(STYLE_LINK)
        send(SCI_STYLESETFORE, link, theme["global.link"]?.fg ?? 0xeb8324)
        send(SCI_STYLESETUNDERLINE, link, 1)
        send(SCI_STYLESETHOTSPOT, link, 1)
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
            let dark = NSApp.effectiveAppearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua
            do { try Themes.activate(name.isEmpty ? (dark ? "dark" : "light") : name) } catch {
                report(error)
                return
            }
            prefs.set(name.isEmpty ? nil : name, forKey: "theme")
            documents.forEach {
                $0.editor.applyStyles()
                $0.editor.applyWords()
            }
        }
        for name in [""] + Themes.installed.map({ $0.deletingPathExtension().lastPathComponent }) {
            menu.add(
                name.isEmpty ? tr("System", "跟随系统") : name, check: { (prefs.string(forKey: "theme") ?? "") == name }
            ) {
                apply(name)
            }
        }
        menu.separator()
        menu.add(tr("Reload Theme", "重新加载主题")) { apply(prefs.string(forKey: "theme") ?? "") }
        menu.add(tr("Theme Report", "主题报告")) {
            let alert = NSAlert()
            alert.messageText = Themes.current
            let value = Themes.definition
            let root = Themes.installed.first(where: { $0.deletingPathExtension().lastPathComponent == Themes.current })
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
