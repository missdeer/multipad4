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
        if let size, (6...96).contains(size) { e.send(SCI_STYLESETSIZE, style, size) }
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
        for (name, _, _) in language.styles {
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
        let edits = overrides.keywords
        for (index, words) in language.keywords {
            var list = words
            var flags = index
            for edit in [Themes.definition.words[language.id]?[index & 255], edits[index & 255]].compactMap({ $0 }) {
                list = edit.replace ? edit.value : list + " " + edit.value
                flags &= ~512
            }
            string(SCI_SETKEYWORDS, flags, list)
        }
    }
    func preview(_ value: LanguageOverride?) {
        localStyles[language.id] = value
        applyStyles()
        applyWords()
        send(SCI_COLOURISE, 0, -1)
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
    private let language: Language
    private let original: LanguageOverride?
    private var draft: LanguageOverride
    private let style = NSPopUpButton()
    private let names: [String]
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
    private var key: String { names[style.indexOfSelectedItem] }
    private var wordIndex: Int {
        slot.indexOfSelectedItem >= 0 ? language.keywords[slot.indexOfSelectedItem].0 & 255 : -1
    }
    init(_ editor: Editor) {
        self.editor = editor
        language = editor.language
        original = editor.localStyles[editor.language.id]
        draft = editor.overrides
        names = Array(Set(editor.language.styles.map { $0.0 })).sorted()
        super.init()
    }
    @objc func selectStyle() {
        loading = true
        defer { loading = false }
        guard let index = language.styles.first(where: { $0.0 == key })?.1 else { return }
        fg.color = .bgr(editor.send(SCI_STYLEGETFORE, index))
        bg.color = .bgr(editor.send(SCI_STYLEGETBACK, index))
        bold.state = editor.send(SCI_STYLEGETBOLD, index) != 0 ? .on : .off
        italic.state = editor.send(SCI_STYLEGETITALIC, index) != 0 ? .on : .off
        underline.state = editor.send(SCI_STYLEGETUNDERLINE, index) != 0 ? .on : .off
        fonts.selectItem(at: 0)
        if let font = draft.styles[key]?.font { fonts.selectItem(withTitle: font) }
        size.placeholderString = String(editor.send(SCI_STYLEGETSIZE, index))
        size.stringValue = draft.styles[key]?.size.map(String.init) ?? ""
        previewSample()
    }
    private func previewSample() {
        let name = draft.styles[key]?.font ?? prefs.string(forKey: "font") ?? "Menlo"
        let points = CGFloat(draft.styles[key]?.size ?? prefs.object(forKey: "size") as? Int ?? 14)
        var font = NSFont(name: name, size: points) ?? .monospacedSystemFont(ofSize: points, weight: .regular)
        if bold.state == .on { font = NSFontManager.shared.convert(font, toHaveTrait: .boldFontMask) }
        if italic.state == .on { font = NSFontManager.shared.convert(font, toHaveTrait: .italicFontMask) }
        sample.drawsBackground = true
        sample.backgroundColor = bg.color
        sample.attributedStringValue = NSAttributedString(
            string: "MultiPad4  Aa  0123  中文",
            attributes: [
                .font: font, .foregroundColor: fg.color, .underlineStyle: underline.state == .on ? 1 : 0,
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
            guard size.stringValue.isEmpty || (6...96).contains(size.integerValue) else { return }
            edit.size = size.stringValue.isEmpty ? nil : size.integerValue
        default: return
        }
        draft.styles[key] = edit
        editor.localStyles[language.id] = draft
        editor.applyStyles()
        previewSample()
    }
    @objc func reset() {
        draft.styles[key] = nil
        editor.localStyles[language.id] = draft
        editor.applyStyles()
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
        editor.preview(draft)
    }
    func controlTextDidEndEditing(_ obj: Notification) {
        if obj.object as? NSTextField === words { changeWords() } else { change(size) }
    }
    @objc func scope() { ext.isEnabled = only.state == .off }
    func run(_ app: Application) {
        guard !names.isEmpty else { return }
        let alert = NSAlert()
        alert.messageText = tr("Language and Style — ", "语言和样式 — ") + language.name
        style.addItems(withTitles: names.map { String($0.split(separator: ".").last ?? "").capitalized })
        fonts.addItem(withTitle: tr("Inherit Font", "继承字体"))
        fonts.addItems(withTitles: NSFontManager.shared.availableFonts.sorted())
        for value in language.keywords { slot.addItem(withTitle: tr("Set ", "集合 ") + String(value.0 & 255)) }
        mode.addItems(withTitles: [tr("Inherit", "继承"), tr("Append", "追加"), tr("Replace", "替换")])
        for control in [fg, bg, fonts, bold, italic, underline] as [NSControl] {
            control.target = self
            control.action = #selector(change)
        }
        for (control, action) in [
            (style, #selector(selectStyle)), (slot, #selector(selectSlot)), (mode, #selector(changeWords)),
        ] {
            control.target = self
            control.action = action
        }
        only.target = self
        only.action = #selector(scope)
        only.state = original == nil ? .off : .on
        ext.stringValue = draft.extensions.joined(separator: ";")
        ext.placeholderString = "foo;bar"
        size.delegate = self
        words.delegate = self
        let clear = NSButton(title: tr("Reset Style", "重置样式"), target: self, action: #selector(reset))
        func row(_ name: String, _ controls: NSView...) -> [NSView] {
            [NSTextField(labelWithString: name), NSStackView(views: controls)]
        }
        let grid = NSGridView(views: [
            row(tr("Style", "样式"), style, clear),
            row(tr("Foreground / Background", "前景色 / 背景色"), fg, bg, NSView()),
            row(tr("Font / Size", "字体 / 字号"), fonts, size),
            row(tr("Attributes", "属性"), bold, italic, underline, NSView()),
            row(tr("Preview", "预览"), sample), row(tr("Keywords", "关键词"), slot, mode),
            row(tr("Words", "词表"), words), row(tr("Extensions", "扩展名"), ext),
            row(tr("Scope", "范围"), only, NSView()),
        ])
        grid.column(at: 1).width = 360
        size.widthAnchor.constraint(equalToConstant: 56).isActive = true
        grid.row(at: 4).height = 48
        grid.rowSpacing = 8
        selectStyle()
        selectSlot()
        scope()
        grid.frame.size = grid.fittingSize
        alert.accessoryView = grid
        alert.addButton(withTitle: tr("Save and Close", "保存并关闭"))
        alert.addButton(withTitle: tr("Cancel", "取消"))
        alert.addButton(withTitle: tr("Reset Language", "重置语言"))
        let response = alert.runModal()
        guard response != .alertSecondButtonReturn else {
            editor.preview(original)
            return
        }
        if response == .alertThirdButtonReturn {
            draft = LanguageOverride()
        } else {
            guard size.stringValue.isEmpty || (6...96).contains(size.integerValue) else {
                editor.preview(original)
                report(Failure(tr("Use a font size from 6 to 96.", "请输入 6 至 96 的字号。")))
                return
            }
            change(size)
            changeWords()
            draft.extensions = ext.stringValue.lowercased().split(separator: ";").map {
                $0.trimmingCharacters(in: CharacterSet(charactersIn: ". "))
            }.filter { !$0.isEmpty }
        }
        if only.state == .on {
            editor.preview(draft)
            return
        }
        do {
            try draft.save(language)
            for doc in app.documents {
                doc.editor.localStyles[language.id] = nil
                if doc.editor.language.id == language.id { doc.editor.preview(nil) }
            }
        } catch {
            editor.preview(original)
            report(error)
        }
    }
}
