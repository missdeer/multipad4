import AppKit

struct StyleOverride: Codable, Equatable {
    var foreground: Int?
    var background: Int?
    var font: String?
    var size: Int?
    var bold: Bool?
    var italic: Bool?
    var underline: Bool?
    func apply(_ e: Editor, _ style: Int) {
        if let foreground { e.send(SCI_STYLESETFORE, style, foreground) }
        if let background { e.send(SCI_STYLESETBACK, style, background) }
        if let font, NSFont(name: font, size: 12) != nil { e.string(SCI_STYLESETFONT, style, font) }
        if let size, (2...512).contains(size) { e.send(SCI_STYLESETSIZE, style, size) }
        if let bold { e.send(SCI_STYLESETBOLD, style, bold ? 1 : 0) }
        if let italic { e.send(SCI_STYLESETITALIC, style, italic ? 1 : 0) }
        if let underline { e.send(SCI_STYLESETUNDERLINE, style, underline ? 1 : 0) }
    }
}
struct LanguageOverride: Codable, Equatable {
    struct Words: Codable, Equatable {
        var replace: Bool
        var value: String
    }
    var styles = [String: StyleOverride]()
    var keywords = [Int: Words]()
    var extensions = [String]()
    static func saved(_ language: Language) -> Self {
        if let bytes = prefs.object(forKey: "language." + language.id) as? Data,
            let result = try? JSONDecoder().decode(Self.self, from: bytes)
        {
            return result
        }
        var value = Self()
        if let old = prefs.string(forKey: "keywords." + language.id) {
            value.keywords[0] = Words(replace: false, value: old)
        }
        for name in language.styleNames.keys {
            if let old = prefs.object(forKey: "color." + name) as? Int {
                value.styles[name] = StyleOverride(foreground: old)
            }
        }
        return value
    }
    func save(_ language: Language) throws {
        let bytes = try JSONEncoder().encode(self)
        for ext in Self.saved(language).extensions where prefs.string(forKey: "ext." + ext) == language.id {
            prefs.removeObject(forKey: "ext." + ext)
        }
        for ext in extensions { prefs.set(language.id, forKey: "ext." + ext) }
        prefs.set(bytes, forKey: "language." + language.id)
    }
}

extension Editor {
    var overrides: LanguageOverride { localStyles[language.id] ?? LanguageOverride.saved(language) }
    func applyWords() {
        let theme = localTheme?.definition ?? Themes.definition
        let edits = overrides.keywords
        // Several languages share a lexer. Clear unused slots on every switch.
        var populated = 0
        for (index, words) in language.keywords {
            populated |= 1 << (index & 255)
            var list = words
            var flags = index
            for edit in [theme.words[language.id]?[index & 255], edits[index & 255]].compactMap({ $0 }) {
                list = edit.replace ? edit.value : list + " " + edit.value
                flags &= ~512
            }
            string(SCI_SETKEYWORDS, flags, list)
        }
        for slot in 0..<16 where populated & (1 << slot) == 0 { string(SCI_SETKEYWORDS, slot, "") }
    }
    func preview(_ value: LanguageOverride?) {
        localStyles[language.id] = value
        refreshTheme()
    }
    func refreshTheme() {
        applyStyles()
        applyWords()
        let start = send(SCI_GETENDSTYLED)
        if start < length {
            let end = send(SCI_GETLINECOUNT) > 500 ? send(SCI_POSITIONFROMLINE, 500) : length
            if start < end { send(SCI_COLOURISE, start, end) }
        }
    }
}

extension NSColor {
    fileprivate static func bgr(_ n: Int) -> NSColor {
        NSColor(
            srgbRed: CGFloat(n & 255) / 255, green: CGFloat(n >> 8 & 255) / 255, blue: CGFloat(n >> 16 & 255) / 255,
            alpha: 1)
    }
    fileprivate var bgr: Int? {
        guard let rgb = usingColorSpace(.sRGB) else { return nil }
        return Int((rgb.redComponent * 255).rounded()) | Int((rgb.greenComponent * 255).rounded()) << 8 | Int(
            (rgb.blueComponent * 255).rounded()) << 16
    }
}

final class StyleEditor: NSObject, NSTextFieldDelegate {
    let editor: Editor
    private let languages = [Language.global] + Language.all
    private var language: Language
    private let original: [String: LanguageOverride]
    private let originalTheme: Themes.Selection?
    private let inspector = Editor()
    private let theme = NSPopUpButton(), languageList = NSPopUpButton(), style = NSPopUpButton()
    private let themeNames = [""] + Themes.installed.map { $0.deletingPathExtension().lastPathComponent }
    private let detailed = NSButton(checkboxWithTitle: tr("Show detailed styles", "显示详细样式"), target: nil, action: nil)
    private var draft: LanguageOverride
    private var entries = [(key: String, index: Int, label: String)]()
    private static let roles = [
        ("editor.default", tr("Default Style", "默认样式")),
        ("editor.selection", tr("Selected Text", "选中文本")),
        ("editor.selection.additional", tr("Additional Selections", "附加选区")),
        ("editor.caret", tr("Caret", "光标")),
        ("editor.caret.additional", tr("Additional Carets", "附加光标")),
        ("editor.fold.margin", tr("Fold Margin", "折叠栏")),
    ]
    private static let globalIndices: [String: Int32] = [
        "editor.default": STYLE_DEFAULT,
        "global.defaultcodestyle": STYLE_DEFAULT, "global.defaulttextstyle": STYLE_DEFAULT,
        "global.marginlinenumber": STYLE_LINENUMBER, "global.matchingbrace": STYLE_BRACELIGHT,
        "global.matchingbraceerror": STYLE_BRACEBAD, "global.controlcharacter": STYLE_CONTROLCHAR,
        "global.indentationguide": STYLE_INDENTGUIDE, "global.foldellipsis": STYLE_FOLDDISPLAYTEXT,
        "global.calltip": STYLE_CALLTIP, "global.link": STYLE_LINK,
    ]
    private let fg = NSColorWell(), bg = NSColorWell()
    private let fonts = NSPopUpButton()
    private let size = NSTextField()
    private let bold = NSButton(checkboxWithTitle: tr("Bold", "粗体"), target: nil, action: nil)
    private let italic = NSButton(checkboxWithTitle: tr("Italic", "斜体"), target: nil, action: nil)
    private let underline = NSButton(checkboxWithTitle: tr("Underline", "下划线"), target: nil, action: nil)
    private let sample = NSTextField(labelWithString: "MultiPad4  Aa  0123  中文")
    private let slot = NSPopUpButton(), mode = NSPopUpButton()
    private let words = NSTextField(), ext = NSTextField()
    private let only = NSButton(checkboxWithTitle: tr("This document only", "仅当前文档"), target: nil, action: nil)
    private var loading = false
    private var key: String { entries[style.indexOfSelectedItem].key }
    private var native: Int { entries[style.indexOfSelectedItem].index }
    private var wordIndex: Int {
        slot.indexOfSelectedItem >= 0 ? language.keywords[slot.indexOfSelectedItem].0 & 255 : -1
    }
    init(_ editor: Editor) {
        self.editor = editor
        language = editor.language
        original = editor.localStyles
        originalTheme = editor.localTheme
        draft = editor.overrides
        super.init()
    }
    private func preview(words: Bool = false) {
        editor.localStyles[language.id] = draft
        if words && language.id == editor.language.id { editor.refreshTheme() }
        else { editor.applyStyles() }
    }
    private func restore() {
        editor.localStyles = original
        editor.localTheme = originalTheme
        editor.refreshTheme()
    }
    @objc func selectTheme() {
        let name = themeNames[theme.indexOfSelectedItem]
        do {
            editor.localTheme = try Themes.selection(name)
            editor.refreshTheme()
            selectStyle()
        } catch {
            theme.selectItem(at: themeNames.firstIndex(of: editor.localTheme?.name ?? Themes.current) ?? 0)
            report(error)
        }
    }
    @objc func selectLanguage() {
        language = languages[languageList.indexOfSelectedItem]
        draft = editor.localStyles[language.id] ?? LanguageOverride.saved(language)
        ext.stringValue = draft.extensions.joined(separator: ";")
        slot.removeAllItems()
        if language.id != "global" {
            for value in language.keywords { slot.addItem(withTitle: tr("Set ", "集合 ") + String(value.0 & 255)) }
        }
        slot.isEnabled = slot.numberOfItems > 0
        mode.isEnabled = slot.isEnabled
        words.stringValue = ""
        words.placeholderString = ""
        scope()
        selectSlot()
        populateStyles()
    }
    @objc func populateStyles() {
        let previous = style.indexOfSelectedItem >= 0 ? key : ""
        style.removeAllItems()
        entries.removeAll()
        if language.id == "global" {
            entries = Self.roles.map { ($0.0, Int(STYLE_DEFAULT), $0.1) }
        }
        var seen = Set<String>()
        for (id, index, _) in language.styles {
            let label = language.styleNames[id] ?? id
            if language.id == "global" {
                if id != "global.selectedtext" && id != "global.caret" && id != "global.codefolding" {
                    entries.append((id, Int(Self.globalIndices[id] ?? STYLE_DEFAULT), label))
                }
                continue
            }
            if seen.insert(id).inserted { entries.append((id, index, label)) }
            if detailed.state == .on, let category = language.categories[index], category != id,
               seen.insert(category).inserted {
                let suffix = category.hasPrefix(id + ".") ? category.dropFirst(id.count + 1) : category.dropFirst(language.id.count + 1)
                let detail = suffix.replacingOccurrences(of: "_", with: " ").replacingOccurrences(of: ".", with: " ")
                entries.append((category, index, label + " › " + detail.capitalized))
            }
        }
        detailed.isEnabled = language.id != "global"
        for entry in entries {
            // NSPopUpButton.addItem(withTitle:) silently coalesces duplicate labels.
            style.menu?.addItem(withTitle: entry.label, action: nil, keyEquivalent: "")
        }
        if !entries.isEmpty {
            style.selectItem(at: entries.firstIndex { $0.key == previous } ?? 0)
            selectStyle()
        }
    }
    @objc func selectStyle() {
        loading = true
        defer { loading = false }
        guard style.indexOfSelectedItem >= 0 else { return }
        inspector.language = language.id == "global" ? editor.language : language
        if key == "global.defaultcodestyle" { inspector.language.codeFont = true }
        if key == "global.defaulttextstyle" { inspector.language.codeFont = false }
        inspector.localStyles = editor.localStyles
        let element = language.id == "global" && Self.globalIndices[key] == nil
        inspector.applyStyles(editor.localTheme?.definition ?? Themes.definition, previewElement: element ? key : nil)
        for control in [fonts, bold, italic, underline] as [NSControl] { control.isEnabled = !element }
        size.isEnabled = !element || ["global.currentline", "global.whitespace", "global.extralinespacing"].contains(key)
        fg.isEnabled = key != "global.extralinespacing"
        bg.isEnabled = !element || ["editor.selection", "editor.selection.additional", "editor.fold.margin",
                                   "global.currentline", "global.whitespace", "global.foldingmarker",
                                   "global.changehistorymarker"].contains(key)
        fg.color = .bgr(inspector.send(SCI_STYLEGETFORE, native))
        bg.color = .bgr(inspector.send(SCI_STYLEGETBACK, native))
        bold.state = inspector.send(SCI_STYLEGETBOLD, native) != 0 ? .on : .off
        italic.state = inspector.send(SCI_STYLEGETITALIC, native) != 0 ? .on : .off
        underline.state = inspector.send(SCI_STYLEGETUNDERLINE, native) != 0 ? .on : .off
        fonts.item(at: 0)?.title = tr("Inherit", "继承") + " (" + inspector.styleFont(native) + ")"
        fonts.selectItem(at: 0)
        if let font = draft.styles[key]?.font { fonts.selectItem(withTitle: font) }
        size.placeholderString = String(inspector.send(SCI_STYLEGETSIZE, native))
        size.stringValue = draft.styles[key]?.size.map(String.init) ?? ""
        previewSample()
    }
    private func previewSample() {
        let name = inspector.styleFont(native)
        let points = CGFloat(min(36, inspector.send(SCI_STYLEGETSIZE, native)))
        var font = NSFont(name: name, size: points) ?? .monospacedSystemFont(ofSize: points, weight: .regular)
        if bold.state == .on { font = NSFontManager.shared.convert(font, toHaveTrait: .boldFontMask) }
        if italic.state == .on { font = NSFontManager.shared.convert(font, toHaveTrait: .italicFontMask) }
        sample.drawsBackground = true
        sample.backgroundColor = bg.color
        let paragraph = NSMutableParagraphStyle()
        paragraph.alignment = .center
        sample.attributedStringValue = NSAttributedString(
            string: "MultiPad4  Aa  0123  中文",
            attributes: [
                .paragraphStyle: paragraph, .font: font, .foregroundColor: fg.color, .underlineStyle: underline.state == .on ? 1 : 0,
            ])
    }
    @objc func change(_ sender: NSControl) {
        guard !loading else { return }
        var edit = draft.styles[key] ?? StyleOverride()
        switch sender {
        case fg: edit.foreground = fg.color.bgr
        case bg: edit.background = bg.color.bgr
        case fonts: edit.font = fonts.indexOfSelectedItem == 0 ? nil : fonts.titleOfSelectedItem
        case bold: edit.bold = bold.state == .on
        case italic: edit.italic = italic.state == .on
        case underline: edit.underline = underline.state == .on
        case size:
            guard size.stringValue.isEmpty || (2...512).contains(Int(size.stringValue) ?? 0) else { return }
            edit.size = size.stringValue.isEmpty ? nil : size.integerValue
        default: return
        }
        draft.styles[key] = edit == StyleOverride() ? nil : edit
        preview()
        selectStyle()
    }
    @objc func reset() {
        draft.styles[key] = nil
        preview()
        selectStyle()
    }
    @objc func selectSlot() {
        guard wordIndex >= 0 else {
            mode.isEnabled = false
            words.isEnabled = false
            return
        }
        let change = draft.keywords[wordIndex]
        mode.selectItem(at: change == nil ? 0 : change!.replace ? 2 : 1)
        words.stringValue = change?.value ?? ""
        words.isEnabled = change != nil
        words.placeholderString = String(language.keywords[slot.indexOfSelectedItem].1.prefix(120))
    }
    @objc func changeWords() {
        guard wordIndex >= 0 else { return }
        words.isEnabled = mode.indexOfSelectedItem != 0
        draft.keywords[wordIndex] =
            words.isEnabled ? .init(replace: mode.indexOfSelectedItem == 2, value: words.stringValue) : nil
        preview(words: true)
    }
    func controlTextDidEndEditing(_ obj: Notification) {
        if obj.object as? NSTextField === words { changeWords() }
        else if obj.object as? NSTextField === size { change(size) }
        else if obj.object as? NSTextField === ext {
            let extensions = ext.stringValue.lowercased().split(separator: ";").map {
                $0.trimmingCharacters(in: CharacterSet(charactersIn: ". "))
            }.filter { !$0.isEmpty }
            if extensions != draft.extensions {
                draft.extensions = extensions
                editor.localStyles[language.id] = draft
            }
        }
    }
    @objc func scope() { ext.isEnabled = only.state == .off && language.id != "global" }
    func run(_ app: Application) {
        guard !language.styles.isEmpty else { return }
        let alert = NSAlert()
        alert.messageText = tr("Language and Style", "语言与样式")
        theme.addItems(withTitles: [tr("System", "跟随系统")] + themeNames.dropFirst())
        theme.selectItem(at: themeNames.firstIndex(of: originalTheme?.name ?? prefs.string(forKey: "theme") ?? "") ?? 0)
        languageList.addItems(withTitles: [tr("Global Styles", "全局样式")] + Language.all.map(\.name))
        languageList.selectItem(at: languages.firstIndex { $0.id == language.id } ?? 0)
        detailed.target = self
        detailed.action = #selector(populateStyles)
        fonts.addItem(withTitle: tr("Inherit Font", "继承字体"))
        fonts.addItems(withTitles: NSFontManager.shared.availableFonts.sorted())
        mode.addItems(withTitles: [tr("Inherit", "继承"), tr("Append", "追加"), tr("Replace", "替换")])
        for control in [fg, bg, fonts, bold, italic, underline] as [NSControl] {
            control.target = self
            control.action = #selector(change)
        }
        for (control, action) in [
            (theme, #selector(selectTheme)), (languageList, #selector(selectLanguage)),
            (style, #selector(selectStyle)), (slot, #selector(selectSlot)), (mode, #selector(changeWords)),
        ] {
            control.target = self
            control.action = action
        }
        only.target = self
        only.action = #selector(scope)
        only.state = original[language.id] == nil && originalTheme == nil ? .off : .on
        ext.delegate = self
        ext.placeholderString = "foo;bar"
        size.delegate = self
        words.delegate = self
        let clear = NSButton(title: tr("Reset Style", "重置样式"), target: self, action: #selector(reset))
        func row(_ name: String, _ controls: NSView...) -> [NSView] {
            let view = controls.count == 1 ? controls[0] : NSStackView(views: controls)
            return [NSTextField(labelWithString: name), view]
        }
        let grid = NSGridView(views: [
            row(tr("Theme", "主题"), theme),
            row(tr("Language", "语言"), languageList, detailed),
            row(tr("Style", "样式"), style, clear),
            row(tr("Foreground / Background", "前景色 / 背景色"), fg, bg, NSView()),
            row(tr("Font / Size", "字体 / 字号"), fonts, size),
            row(tr("Attributes", "属性"), bold, italic, underline, NSView()),
            row(tr("Preview", "预览"), sample), row(tr("Keywords", "关键词"), slot, mode),
            row(tr("Words", "词表"), words), row(tr("Extensions", "扩展名"), ext),
            row(tr("Scope", "范围"), only, NSView()),
        ])
        grid.column(at: 1).width = 380
        grid.column(at: 1).xPlacement = .fill
        for field in [words, ext, sample] {
            field.lineBreakMode = .byTruncatingTail
            field.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        }
        sample.alignment = .center
        sample.setContentCompressionResistancePriority(.defaultLow, for: .vertical)
        size.widthAnchor.constraint(equalToConstant: 56).isActive = true
        grid.row(at: 6).height = 32
        grid.rowSpacing = 8
        selectLanguage()
        grid.frame.size = grid.fittingSize
        alert.accessoryView = grid
        alert.window.initialFirstResponder = theme
        alert.addButton(withTitle: tr("Save and Close", "保存并关闭"))
        alert.addButton(withTitle: tr("Cancel", "取消"))
        alert.addButton(withTitle: tr("Reset Language", "重置语言"))
        let response = alert.runModal()
        alert.window.makeFirstResponder(nil)
        guard response == .alertFirstButtonReturn || response == .alertThirdButtonReturn else {
            restore()
            return
        }
        if response == .alertThirdButtonReturn {
            draft = LanguageOverride()
            preview(words: true)
        } else if !size.stringValue.isEmpty && !(2...512).contains(Int(size.stringValue) ?? 0) {
            restore()
            report(Failure(tr("Use a font size from 2 to 512.", "请输入 2 至 512 的字号。")))
            return
        }
        guard only.state == .off else { return }
        do {
            let changed = languages.filter {
                editor.localStyles[$0.id] != original[$0.id] || ($0.id == language.id && original[$0.id] != nil)
            }
            for item in changed { try editor.localStyles[item.id]?.save(item) }
            let selected = editor.localTheme
            if let selected {
                Themes.definition = selected.definition
                Themes.current = selected.name.isEmpty ? Themes.systemName : selected.name
                prefs.set(selected.name.isEmpty ? nil : selected.name, forKey: "theme")
            }
            for doc in app.documents {
                if selected != nil { doc.editor.localTheme = nil }
                if doc.editor === editor { for item in changed { editor.localStyles[item.id] = nil } }
                doc.editor.refreshTheme()
            }
        } catch {
            restore()
            report(error)
        }
    }
}
