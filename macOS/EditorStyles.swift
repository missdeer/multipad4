import AppKit

// Both the language catalog and native themes contain notepad4 style strings.
struct Style {
    var fg: Int?
    var bg: Int?
    var font: String?
    var size: Int?
    var relative = false
    var bold: Bool?
    var italic: Bool?
    var underline: Bool?
    var strike = false
    var overline = false
    var filled = false
    var alpha: Int?
    var outline: Int?
    var clear = Set<String>()

    init() {}
    init(_ element: XMLElement) {
        let spec = element["legacy"].isEmpty ? element.stringValue ?? "" : element["legacy"]
        var values = [String: String]()
        for part in spec.split(separator: ";") {
            let tokens = part.split(separator: ":", maxSplits: 1).map { $0.trimmingCharacters(in: .whitespaces) }
            if let key = tokens.first { values[key] = tokens.count == 2 ? tokens[1] : "" }
        }
        func color(_ key: String, _ legacy: String) -> Int? {
            let hex = element.attribute(forName: key)?.stringValue ?? String(values[legacy]?.dropFirst() ?? "")
            guard hex.utf8.count == 6, hex.allSatisfy(\.isHexDigit), let rgb = Int(hex, radix: 16) else { return nil }
            return rgb >> 16 | (rgb & 0xff00) | (rgb & 255) << 16
        }
        fg = color("fg", "fore")
        bg = color("bg", "back")
        font = element.attribute(forName: "font")?.stringValue ?? values["font"]
        let points = element.attribute(forName: "size")?.stringValue ?? values["size"] ?? ""
        size = Int(points)
        relative = points.hasPrefix("-") || points.hasPrefix("+")
        if let traits = Int(element["decorations"]) {
            bold = traits & 1 != 0
            italic = traits & 2 != 0
            underline = traits & 4 != 0
        } else {
            if values["bold"] != nil { bold = true }
            if values["italic"] != nil { italic = true }
            if values["underline"] != nil { underline = true }
        }
        strike = values["strike"] != nil
        overline = values["overline"] != nil
        filled = values["eolfilled"] != nil
        alpha = values["alpha"].flatMap(Int.init).map { min(255, max(0, $0)) }
        outline = values["outline"].flatMap(Int.init).map { min(255, max(0, $0)) }
        clear = Set(element["clear"].split(separator: ",").map(String.init))
        if font == "" { clear.insert("font") }
    }

    mutating func merge(_ patch: Style?, defaults: Style) {
        guard let patch else { return }
        fg = patch.clear.contains("fg") ? defaults.fg : patch.fg ?? fg
        bg = patch.clear.contains("bg") ? defaults.bg : patch.bg ?? bg
        font = patch.clear.contains("font") ? defaults.font : patch.font ?? font
        if patch.clear.contains("size") {
            size = defaults.size
            relative = false
        } else if let points = patch.size {
            size = points
            relative = patch.relative
        }
        let reset = patch.clear.contains("decorations")
        bold = reset ? false : patch.bold ?? bold
        italic = reset ? false : patch.italic ?? italic
        underline = reset ? false : patch.underline ?? underline
        strike = strike || patch.strike
        overline = overline || patch.overline
        filled = filled || patch.filled
        alpha = patch.alpha ?? alpha
        outline = patch.outline ?? outline
    }

    func apply(_ e: Editor, _ index: Int, baseSize: Int) {
        if let fg { e.send(SCI_STYLESETFORE, index, fg) }
        if let bg { e.send(SCI_STYLESETBACK, index, bg) }
        if let font {
            let face: String
            switch font {
            case "$(Code)": face = prefs.string(forKey: "font") ?? "Menlo"
            case "$(Text)": face = prefs.string(forKey: "textFont") ?? prefs.string(forKey: "font") ?? "Menlo"
            default: face = font
            }
            if NSFont(name: face, size: 12) != nil { e.string(SCI_STYLESETFONT, index, face) }
        }
        if let size {
            let points = min(512, max(-512, size))
            e.send(SCI_STYLESETSIZE, index, min(512, max(2, relative ? baseSize + points : points)))
        }
        if let bold { e.send(SCI_STYLESETBOLD, index, bold ? 1 : 0) }
        if let italic { e.send(SCI_STYLESETITALIC, index, italic ? 1 : 0) }
        if let underline { e.send(SCI_STYLESETUNDERLINE, index, underline ? 1 : 0) }
        if strike { e.send(SCI_STYLESETSTRIKE, index, 1) }
        if overline { e.send(SCI_STYLESETOVERLINE, index, 1) }
        if filled { e.send(SCI_STYLESETEOLFILLED, index, 1) }
    }
}

extension Themes.Definition {
    // Keep in sync with FindThemeStylePatch in ThemeConfiguration.cpp.
    private static let fallbacks = [
        "escapesequence": "string", "formatspecifier": "string", "macro": "preprocessor",
        "taskmarker": "comment", "formattedstring": "string", "triplequotedfstring": "triplequotedstring",
        "rawstring": "string", "bytes": "string", "triplequotedbytes": "triplequotedstring",
        "templateliteral": "string", "functiondefinition": "function",
    ]
    func patch(_ id: String) -> Style? {
        if let value = styles[id] { return value }
        guard let dot = id.firstIndex(of: "."),
              let fallback = Self.fallbacks[String(id[id.index(after: dot)...])] else { return nil }
        return styles[id[...dot] + fallback]
    }
    var dark: Bool {
        guard let bg = styles["editor.default"]?.bg else { return false }
        return (bg & 255) * 299 + (bg >> 8 & 255) * 587 + (bg >> 16 & 255) * 114 < 128000
    }
}

extension Editor {
    func styleFont(_ index: Int) -> String {
        let count = send(SCI_STYLEGETFONT, index)
        var bytes = [CChar](repeating: 0, count: count + 1)
        bytes.withUnsafeMutableBufferPointer { buffer in
            _ = send(SCI_STYLEGETFONT, index, Int(bitPattern: buffer.baseAddress))
        }
        return String(cString: bytes)
    }

    func applyStyles() {
        Themes.load(prefs.string(forKey: "theme") ?? Themes.systemName)
        applyStyles(localTheme?.definition ?? Themes.definition)
    }

    func applyStyles(_ theme: Themes.Definition, previewElement: String? = nil) {
        let base = theme.dark ? Themes.darkBase : [:]
        let root = Int(STYLE_DEFAULT)
        let global = language.codeFont ? "global.defaultcodestyle" : "global.defaulttextstyle"
        let points = max(8, prefs.object(forKey: "size") as? Int ?? 14)
        let changes = overrides.styles
        let shared = (localStyles["global"] ?? LanguageOverride.saved(Language.global)).styles
        send(SCI_STYLERESETDEFAULT)
        send(SCI_STYLESETFORE, root, 0)
        send(SCI_STYLESETBACK, root, 0xffffff)
        send(SCI_STYLESETSIZE, root, points)
        // Resolve the language default before cloning it into all lexical styles.
        let first = language.styles.first
        base["editor.default"]?.apply(self, root, baseSize: points)
        Language.globalStyles[global]?.apply(self, root, baseSize: points)
        first?.2.apply(self, root, baseSize: points)
        base[global]?.apply(self, root, baseSize: points)
        if let first { base[first.0]?.apply(self, root, baseSize: points) }
        theme.styles["editor.default"]?.apply(self, root, baseSize: points)
        theme.styles[global]?.apply(self, root, baseSize: points)
        if let first { theme.styles[first.0]?.apply(self, root, baseSize: points) }
        shared["editor.default"]?.apply(self, root)
        shared[global]?.apply(self, root)
        if let first { changes[first.0]?.apply(self, root) }
        send(SCI_STYLECLEARALL)
        var defaults = Style()
        let foreground = send(SCI_STYLEGETFORE, root)
        let background = send(SCI_STYLEGETBACK, root)
        defaults.fg = foreground
        defaults.bg = background
        defaults.font = styleFont(root)
        let size = send(SCI_STYLEGETSIZE, root)
        defaults.size = size

        func resolved(_ key: String, _ original: Style) -> Style {
            var value = original
            value.merge(base[key], defaults: defaults)
            value.merge(theme.patch(key), defaults: defaults)
            return value
        }
        func group(_ key: String) -> Style {
            var style = resolved(key, Language.globalStyles[key] ?? Style())
            if let edit = shared[key] {
                style.fg = edit.foreground ?? style.fg
                style.bg = edit.background ?? style.bg
                if let size = edit.size {
                    style.size = size
                    style.relative = false
                }
                style.font = edit.font ?? style.font
                style.bold = edit.bold ?? style.bold
                style.italic = edit.italic ?? style.italic
                style.underline = edit.underline ?? style.underline
            }
            return style
        }
        for (key, index) in [
            ("global.marginlinenumber", STYLE_LINENUMBER), ("global.controlcharacter", STYLE_CONTROLCHAR),
            ("global.indentationguide", STYLE_INDENTGUIDE), ("global.foldellipsis", STYLE_FOLDDISPLAYTEXT),
            ("global.calltip", STYLE_CALLTIP), ("global.link", STYLE_LINK),
            ("global.matchingbrace", STYLE_BRACELIGHT), ("global.matchingbraceerror", STYLE_BRACEBAD),
        ] {
            group(key).apply(self, Int(index), baseSize: size)
        }
        send(SCI_STYLESETUNDERLINE, Int(STYLE_LINK), 1)
        send(SCI_STYLESETHOTSPOT, Int(STYLE_LINK), 1)

        func apply(_ source: Language, offset: Int = 0, htmlOnly: Bool = false) {
            let edits = source.id == language.id ? changes : (localStyles[source.id] ?? LanguageOverride.saved(source)).styles
            for (key, native, original) in source.styles.dropFirst() {
                let index = offset + native
                var style = resolved(key, original)
                let category = source.categories[native]
                if let category, category != key, !htmlOnly {
                    style.merge(base[category], defaults: defaults)
                    style.merge(theme.patch(category), defaults: defaults)
                }
                style.apply(self, index, baseSize: size)
                edits[key]?.apply(self, index)
                if let category, category != key, !htmlOnly { edits[category]?.apply(self, index) }
                if htmlOnly && native == SCE_H_QUESTION { break }
            }
        }
        apply(language)
        if ["html", "xml", "php"].contains(language.id) {
            for (id, offset) in [("javascript", MPJavaScriptOffset), ("css", MPCSSOffset)] {
                if let embedded = Language.all.first(where: { $0.id == id }) { apply(embedded, offset: Int(offset)) }
            }
        }
        if ["markdown", "php"].contains(language.id), let html = Language.all.first(where: { $0.id == "html" }) {
            apply(html, htmlOnly: true)
        }
        applyElements(group, foreground: foreground, background: background)
        // Only the style dialog's hidden editor requests this projection.
        if let key = previewElement {
            var style = group(key)
            func element(_ id: Int32) -> Int? {
                send(SCI_GETELEMENTISSET, Int(id)) == 0 ? nil : send(SCI_GETELEMENTCOLOUR, Int(id)) & 0xffffff
            }
            switch key {
            case "editor.selection":
                style.fg = element(SC_ELEMENT_SELECTION_TEXT)
                style.bg = element(SC_ELEMENT_SELECTION_BACK)
            case "editor.selection.additional":
                style.fg = element(SC_ELEMENT_SELECTION_ADDITIONAL_TEXT)
                style.bg = element(SC_ELEMENT_SELECTION_ADDITIONAL_BACK)
            case "editor.caret": style.fg = element(SC_ELEMENT_CARET)
            case "editor.caret.additional": style.fg = element(SC_ELEMENT_CARET_ADDITIONAL)
            case "global.markoccurrences": style.fg = send(SCI_INDICGETFORE, 9)
            default: break
            }
            style.apply(self, root, baseSize: size)
        }
    }
}

extension Editor {
    private func applyElements(_ group: (String) -> Style, foreground: Int, background: Int) {
        func color(_ element: Int32, _ value: Int?, _ alpha: Int = 255) {
            if let value { send(SCI_SETELEMENTCOLOUR, Int(element), value | alpha << 24) }
            else { send(SCI_RESETELEMENTCOLOUR, Int(element)) }
        }
        let primary = group("editor.selection")
        let additional = group("editor.selection.additional")
        let selected = group("global.selectedtext")
        let selection = selected.bg ?? 0xff9025
        let alpha = selected.alpha ?? 95
        let extra = selected.fg ?? selection
        send(SCI_SETSELECTIONLAYER, Int(SC_LAYER_OVER_TEXT))
        color(SC_ELEMENT_SELECTION_BACK, primary.bg ?? selection, alpha)
        color(SC_ELEMENT_SELECTION_TEXT, primary.fg)
        color(SC_ELEMENT_SELECTION_ADDITIONAL_TEXT, additional.fg)
        color(SC_ELEMENT_SELECTION_ADDITIONAL_BACK, additional.bg ?? extra, selected.outline ?? alpha)
        color(SC_ELEMENT_SELECTION_SECONDARY_BACK, extra, selected.outline ?? alpha)
        color(SC_ELEMENT_SELECTION_INACTIVE_BACK, extra, selected.outline ?? alpha)
        send(SCI_SETSELEOLFILLED, selected.filled ? 1 : 0)
        let caret = group("global.caret")
        color(SC_ELEMENT_CARET, group("editor.caret").fg ?? caret.fg ?? foreground)
        color(SC_ELEMENT_CARET_ADDITIONAL, group("editor.caret.additional").fg ?? caret.bg ?? foreground)
        let spaces = group("global.whitespace")
        color(SC_ELEMENT_WHITE_SPACE, spaces.fg, spaces.alpha ?? 255)
        color(SC_ELEMENT_WHITE_SPACE_BACK, spaces.bg)
        send(SCI_SETWHITESPACESIZE, min(16, max(1, spaces.size ?? 2)))
        send(SCI_SETEDGECOLOUR, group("global.longlinemarker").fg ?? 0x00c0ff)
        let spacing = min(32, max(0, group("global.extralinespacing").size ?? 2))
        send(SCI_SETEXTRAASCENT, spacing / 2)
        send(SCI_SETEXTRADESCENT, spacing - spacing / 2)
        let ime = group("global.imeindicator").fg ?? 0x108010
        for indicator in INDICATOR_IME...INDICATOR_IME_MAX { send(SCI_INDICSETFORE, Int(indicator), ime) }
        let occurrence = group("global.markoccurrences")
        send(SCI_INDICSETFORE, 9, occurrence.fg ?? 0x55bc56)
        send(SCI_INDICSETALPHA, 9, occurrence.alpha ?? 25)
        send(SCI_INDICSETOUTLINEALPHA, 9, occurrence.outline ?? 150)

        let margin = group("editor.fold.margin")
        send(SCI_SETFOLDMARGINCOLOUR, 1, margin.bg ?? background)
        send(SCI_SETFOLDMARGINHICOLOUR, 1, margin.fg ?? margin.bg ?? background)
        let fold = group("global.foldingmarker")
        for i in SC_MARKNUM_FOLDEREND...SC_MARKNUM_FOLDEROPEN {
            send(SCI_MARKERSETFORETRANSLUCENT, Int(i), (fold.fg ?? background) | 0xff000000)
            send(SCI_MARKERSETBACKTRANSLUCENT, Int(i), (fold.bg ?? foreground) | 0xff000000)
        }
        let bookmark = group("global.bookmark")
        send(SCI_MARKERSETBACKTRANSLUCENT, 0, (bookmark.fg ?? 0x408040) | 0xff000000)
        let history = group("global.changehistorymarker")
        let lineBack = send(SCI_STYLEGETBACK, Int(STYLE_LINENUMBER))
        for i in SC_MARKNUM_HISTORY_REVERTED_TO_ORIGIN...SC_MARKNUM_HISTORY_REVERTED_TO_MODIFIED {
            let ink = i <= SC_MARKNUM_HISTORY_SAVED ? history.fg ?? 0x008000 : history.bg ?? 0xff8000
            let solid = i == SC_MARKNUM_HISTORY_SAVED || i == SC_MARKNUM_HISTORY_MODIFIED
            send(SCI_MARKERSETFORETRANSLUCENT, Int(i), ink | 0xff000000)
            send(SCI_MARKERSETBACKTRANSLUCENT, Int(i), (solid ? ink : lineBack) | 0xff000000)
        }
        currentLineStyle = group("global.currentline")
        updateCurrentLine()
    }

    func updateCurrentLine() {
        let line = currentLineStyle
        let outline = send(SCI_GETCARETLINEFRAME) != 0
        if outline { send(SCI_SETCARETLINEFRAME, min(32, max(1, line.size ?? 2))) }
        send(SCI_SETCARETLINELAYER, Int(SC_LAYER_UNDER_TEXT))
        let rgb = outline ? line.fg ?? 0xc3c0c2 : line.bg ?? 0x00ffff
        let alpha = outline ? line.outline : line.alpha
        send(highlightCurrentLine ? SCI_SETELEMENTCOLOUR : SCI_RESETELEMENTCOLOUR,
             Int(SC_ELEMENT_CARET_LINE_BACK), rgb | ((alpha ?? 90) << 24))
    }
}
