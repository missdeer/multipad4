import AppKit

struct PrintSettings {
    var header = prefs.object(forKey: "printHeader") as? Int ?? 1
    var footer = prefs.integer(forKey: "printFooter")
    var color = prefs.object(forKey: "printColor") as? Int ?? 3
    var zoom = prefs.object(forKey: "printZoom") as? Int ?? 100
    var margins = ["Left", "Right", "Top", "Bottom"].map { prefs.object(forKey: "margin" + $0) as? Double ?? 15 }

    func configure() {
        let alert = NSAlert()
        alert.messageText = tr("Print Options", "打印选项")
        func list(_ titles: [String], _ value: Int) -> NSPopUpButton {
            let popup = NSPopUpButton()
            popup.addItems(withTitles: titles)
            popup.selectItem(at: min(max(value, 0), titles.count - 1))
            return popup
        }
        let headers = list(
            [
                tr("File, date and time", "文件名、日期和时间"), tr("File and date", "文件名和日期"),
                tr("File name", "文件名"), tr("None", "无"),
            ], header)
        let footers = list([tr("Page number", "页码"), tr("None", "无")], footer)
        let colors = list(
            [
                tr("Normal", "正常"), tr("Invert brightness", "反转亮度"), tr("Black on white", "白底黑字"),
                tr("Color on white", "白底彩色"), tr("White default background", "默认白色背景"),
                tr("Screen colors", "屏幕颜色"),
            ], color)
        let scale = NSTextField(string: String(zoom))
        let fields = margins.map { NSTextField(string: String($0)) }
        var rows: [[NSView]] = [
            [NSTextField(labelWithString: tr("Header", "页眉")), headers],
            [NSTextField(labelWithString: tr("Footer", "页脚")), footers],
            [NSTextField(labelWithString: tr("Colors", "颜色")), colors],
            [NSTextField(labelWithString: tr("Scale (%)", "缩放 (%)")), scale],
        ]
        for (title, field) in zip([tr("Left", "左"), tr("Right", "右"), tr("Top", "上"), tr("Bottom", "下")], fields) {
            rows.append([NSTextField(labelWithString: title + tr(" margin (mm)", "边距 (mm)")), field])
        }
        let grid = NSGridView(views: rows)
        grid.column(at: 1).width = 240
        grid.frame.size = grid.fittingSize
        alert.accessoryView = grid
        alert.addButton(withTitle: tr("Apply", "应用"))
        alert.addButton(withTitle: tr("Cancel", "取消"))
        guard alert.runModal() == .alertFirstButtonReturn else { return }
        guard (10...500).contains(scale.integerValue),
            fields.allSatisfy({ (0...300).contains(Double($0.stringValue) ?? -1) })
        else {
            report(Failure(tr("Use a scale from 10 to 500% and valid margins.", "请输入 10–500% 的缩放比例和有效边距。")))
            return
        }
        prefs.set(headers.indexOfSelectedItem, forKey: "printHeader")
        prefs.set(footers.indexOfSelectedItem, forKey: "printFooter")
        prefs.set(colors.indexOfSelectedItem, forKey: "printColor")
        prefs.set(scale.integerValue, forKey: "printZoom")
        for (key, field) in zip(["Left", "Right", "Top", "Bottom"], fields) {
            prefs.set(field.doubleValue, forKey: "margin" + key)
        }
    }
}

// Each page gets a TextKit container. Line fragments never straddle pages,
// and printing does not change the editor's zoom, selection or viewport.
final class PrintPages: NSView {
    let storage: NSTextStorage
    let layoutManagerForPrint = NSLayoutManager()
    let title: String
    let settings: PrintSettings
    let date = Date()
    private var pageSize = NSSize.zero
    private var body = NSRect.zero
    var pages: Int { layoutManagerForPrint.textContainers.count }
    override var isFlipped: Bool { true }

    init(editor: Editor, title: String, selection: Bool, settings: PrintSettings) {
        self.title = title
        self.settings = settings
        storage = NSTextStorage(
            attributedString: editor.attributedText(
                selection ? editor.selection : 0..<editor.length,
                zoom: settings.zoom, colors: settings.color))
        let paragraph = NSMutableParagraphStyle()
        paragraph.tabStops = []
        let font = storage.length == 0 ? nil : storage.attribute(.font, at: 0, effectiveRange: nil) as? NSFont
        paragraph.defaultTabInterval =
            (" " as NSString).size(withAttributes: [.font: font ?? NSFont.systemFont(ofSize: 12)]).width
            * CGFloat(editor.send(SCI_GETTABWIDTH))
        storage.addAttribute(.paragraphStyle, value: paragraph, range: NSRange(location: 0, length: storage.length))
        super.init(frame: .zero)
        storage.addLayoutManager(layoutManagerForPrint)
    }
    required init?(coder: NSCoder) { nil }

    func paginate(size: NSSize) throws {
        guard size != pageSize else { return }
        let top: CGFloat = settings.header == 3 ? 0 : 25
        let bottom: CGFloat = settings.footer == 1 ? 0 : 23
        let area = NSRect(x: 0, y: top, width: size.width, height: size.height - top - bottom)
        guard area.width >= 40, area.height >= 30 else {
            throw Failure(tr("Margins leave no printable area.", "页边距过大，没有可打印区域。"))
        }
        let manager = layoutManagerForPrint
        while !manager.textContainers.isEmpty { manager.removeTextContainer(at: 0) }
        var used = 0
        repeat {
            let container = NSTextContainer(size: area.size)
            container.lineFragmentPadding = 0
            manager.addTextContainer(container)
            let next = NSMaxRange(manager.glyphRange(for: container))
            if next == used && used < manager.numberOfGlyphs {
                throw Failure(tr("Text does not fit on this page.", "文字超出可打印区域。"))
            }
            used = next
        } while used < manager.numberOfGlyphs
        body = area
        pageSize = size
        setFrameSize(NSSize(width: size.width, height: CGFloat(pages) * size.height))
    }

    override func knowsPageRange(_ range: NSRangePointer) -> Bool {
        if let info = NSPrintOperation.current?.printInfo {
            do { try paginate(size: Self.printableSize(info)) } catch {
                range.pointee = NSRange(location: 1, length: 0)
                return true
            }
        }
        range.pointee = NSRange(location: 1, length: pages)
        return true
    }
    static func printableSize(_ info: NSPrintInfo) -> NSSize {
        NSSize(
            width: info.paperSize.width - info.leftMargin - info.rightMargin,
            height: info.paperSize.height - info.topMargin - info.bottomMargin)
    }
    override func rectForPage(_ page: Int) -> NSRect {
        NSRect(x: 0, y: CGFloat(page - 1) * pageSize.height, width: pageSize.width, height: pageSize.height)
    }
    override func draw(_ dirtyRect: NSRect) {
        guard pages > 0 else { return }
        let first = max(0, Int(floor(dirtyRect.minY / pageSize.height)))
        let end = min(pages, Int(ceil(dirtyRect.maxY / pageSize.height)))
        guard first < end else { return }
        let attrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.systemFont(ofSize: 10), .foregroundColor: NSColor.black,
        ]
        for index in first..<end {
            let rect = rectForPage(index + 1)
            NSColor.white.setFill()
            rect.fill()
            NSColor.darkGray.setFill()
            if settings.header != 3 {
                let formatted =
                    settings.header == 2
                    ? "" : date.formatted(date: .numeric, time: settings.header == 0 ? .shortened : .omitted)
                let width = (formatted as NSString).size(withAttributes: attrs).width
                (formatted as NSString).draw(at: NSPoint(x: rect.maxX - width, y: rect.minY), withAttributes: attrs)
                (title as NSString).draw(
                    with: NSRect(x: 0, y: rect.minY, width: max(0, rect.width - width - 8), height: 17),
                    options: [.usesLineFragmentOrigin, .truncatesLastVisibleLine], attributes: attrs)
                NSRect(x: 0, y: rect.minY + 18, width: rect.width, height: 0.5).fill()
            }
            if settings.footer == 0 {
                let label = (tr("Page ", "第 ") + String(index + 1) + tr("", " 页")) as NSString
                label.draw(
                    at: NSPoint(x: rect.maxX - label.size(withAttributes: attrs).width, y: rect.maxY - 14),
                    withAttributes: attrs)
                NSRect(x: 0, y: rect.maxY - 18, width: rect.width, height: 0.5).fill()
            }
            let range = layoutManagerForPrint.glyphRange(for: layoutManagerForPrint.textContainers[index])
            let origin = NSPoint(x: 0, y: rect.minY + body.minY)
            layoutManagerForPrint.drawBackground(forGlyphRange: range, at: origin)
            layoutManagerForPrint.drawGlyphs(forGlyphRange: range, at: origin)
        }
    }
}

extension Document {
    func printText(selection: Bool = false) {
        guard large == nil else {
            report(Failure(tr("Load the full file before printing.", "打印前请载入完整文件。")))
            return
        }
        let options = PrintSettings()
        let info = NSPrintInfo.shared.copy() as! NSPrintInfo
        let margins = options.margins.map { CGFloat($0) * 72 / 25.4 }
        info.leftMargin = margins[0]
        info.rightMargin = margins[1]
        info.topMargin = margins[2]
        info.bottomMargin = margins[3]
        info.horizontalPagination = .clip
        info.isHorizontallyCentered = false
        info.isVerticallyCentered = false
        let view = PrintPages(editor: editor, title: name, selection: selection, settings: options)
        do {
            try view.paginate(size: PrintPages.printableSize(info))
            let operation = NSPrintOperation(view: view, printInfo: info)
            operation.jobTitle = name
            operation.run()
        } catch { report(error) }
    }
}
