import AppKit

struct TabSettings: Equatable {
    var family = prefs.string(forKey: "tabFont") ?? ""
    var size = min(32, max(6, prefs.object(forKey: "tabSize") as? Int ?? 13))
    var width = min(1000, max(40, prefs.object(forKey: "tabWidth") as? Int ?? 100))
    var fixed = prefs.bool(forKey: "tabFixed")
    var font: NSFont { NSFont(name: family, size: CGFloat(size)) ?? .systemFont(ofSize: CGFloat(size)) }
    func save() {
        prefs.set(family, forKey: "tabFont")
        prefs.set(size, forKey: "tabSize")
        prefs.set(width, forKey: "tabWidth")
        prefs.set(fixed, forKey: "tabFixed")
    }
    func label(_ name: String) -> NSAttributedString? {
        if family.isEmpty && !fixed && size == 13 { return nil }
        let style: [NSAttributedString.Key: Any] = [.font: font]
        func label(_ text: String) -> NSAttributedString { NSAttributedString(string: text, attributes: style) }
        let full = label(name)
        guard fixed && full.size().width > CGFloat(width) else { return full }
        var left = 0
        var right = name.count
        while left < right {
            let n = (left + right + 1) / 2
            if label(String(name.prefix(n)) + "…").size().width > CGFloat(width) { right = n - 1 } else { left = n }
        }
        return label(String(name.prefix(left)) + "…")
    }
}

final class TabSettingsPanel: NSObject {
    let faces = NSPopUpButton()
    let point = NSStepper(), width = NSStepper()
    let pointValue = NSTextField(), widthValue = NSTextField()
    let fixed = NSButton(checkboxWithTitle: tr("Fixed tab width", "固定标签宽度"), target: nil, action: nil)
    let sample = NSTextField(labelWithString: "")
    var draft = TabSettings()
    @objc func preview(_ sender: NSControl) {
        if sender === pointValue { point.integerValue = min(32, max(6, sender.integerValue)) }
        if sender === widthValue { width.integerValue = min(1000, max(40, sender.integerValue)) }
        pointValue.integerValue = point.integerValue
        widthValue.integerValue = width.integerValue
        draft.family = faces.indexOfSelectedItem == 0 ? "" : faces.titleOfSelectedItem ?? ""
        draft.size = point.integerValue
        draft.width = width.integerValue
        draft.fixed = fixed.state == .on
        width.isEnabled = draft.fixed
        widthValue.isEnabled = draft.fixed
        let text = tr("Document Preview.swift", "文档标题预览.swift")
        sample.attributedStringValue = draft.label(text) ?? NSAttributedString(string: text)
    }
    func run() -> TabSettings? {
        let alert = NSAlert()
        alert.messageText = tr("Document Tab Settings", "文档标签设置")
        faces.addItem(withTitle: tr("System Font", "系统字体"))
        faces.addItems(withTitles: NSFontManager.shared.availableFonts.sorted())
        if !draft.family.isEmpty { faces.selectItem(withTitle: draft.family) }
        point.minValue = 6
        point.maxValue = 32
        point.integerValue = draft.size
        width.minValue = 40
        width.maxValue = 1000
        width.integerValue = draft.width
        fixed.state = draft.fixed ? .on : .off
        for control in [faces, point, pointValue, width, widthValue, fixed] as [NSControl] {
            control.target = self
            control.action = #selector(preview)
        }
        let grid = NSGridView(views: [
            [NSTextField(labelWithString: tr("Font", "字体")), faces, NSGridCell.emptyContentView],
            [NSTextField(labelWithString: tr("Size (pt)", "字号 (pt)")), pointValue, point],
            [fixed, widthValue, width],
            [NSTextField(labelWithString: tr("Preview", "预览")), sample, NSGridCell.emptyContentView],
        ])
        grid.column(at: 1).width = 260
        grid.row(at: 3).height = 48
        grid.frame.size = grid.fittingSize
        preview(faces)
        alert.accessoryView = grid
        alert.addButton(withTitle: tr("Apply", "应用"))
        alert.addButton(withTitle: tr("Cancel", "取消"))
        guard alert.runModal() == .alertFirstButtonReturn else { return nil }
        point.integerValue = min(32, max(6, pointValue.integerValue))
        width.integerValue = min(1000, max(40, widthValue.integerValue))
        preview(faces)
        return draft
    }
}
