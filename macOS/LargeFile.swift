import AppKit

// The shared piece tree owns the complete file. Scintilla owns only the
// visible editable region. Commit that region before changing coordinates.
final class LargeFile {
    static let threshold = 300 * 1024 * 1024
    static let window = 128 * 1024
    let store: MPStore
    let codec: Codec
    private(set) var region = 0..<0

    private var marks: MPStore?
    func setMarks(_ archive: MPStore?, editor: Editor) {
        marks = archive
        editor.send(SCI_SETINDICATORCURRENT, 8)
        editor.send(SCI_INDICATORCLEARRANGE, 0, editor.length)
        guard let archive, store.matchesSnapshot(archive) else { return }
        var cursor = 0
        var native = 0
        var index = archive.firstHit(after: region.lowerBound)
        while index >= 0 {
            let page = archive.page(index, count: 512)
            guard !page.isEmpty else { break }
            for item in page {
                let range = item.rangeValue
                if range.location >= region.upperBound { return }
                let start = max(region.lowerBound, range.location) - region.lowerBound
                let end = min(region.upperBound, NSMaxRange(range)) - region.lowerBound
                guard end > start else { continue }
                let a = unit == 1 ? start : editor.send(SCI_POSITIONRELATIVECODEUNITS, cursor, (start - native) / 2)
                cursor = unit == 1 ? end : editor.send(SCI_POSITIONRELATIVECODEUNITS, a, (end - start) / 2)
                native = end
                editor.send(SCI_INDICATORFILLRANGE, a, cursor - a)
            }
            index += page.count
        }
    }
    let unit: Int
    private var little: Bool { codec.encoding == .utf16LittleEndian }

    init(_ url: URL) throws {
        let handle = try FileHandle(forReadingFrom: url)
        defer { try? handle.close() }
        let probe = try handle.read(upToCount: 4096) ?? Data()
        if let signature = Codec.unicode.first(where: { !$0.bom.isEmpty && probe.starts(with: $0.bom) }) {
            codec = signature
        } else if let guess = try? FileText(probe).codec,
            guess.encoding == .utf16LittleEndian || guess.encoding == .utf16BigEndian
        {
            codec = guess
        } else {
            codec = .utf8
        }
        unit = codec.encoding == .utf8 ? 1 : 2
        store = try MPStore(
            url: url, signature: Data(codec.bom), unit: unit, little: codec.encoding == .utf16LittleEndian)
    }

    func encode(_ text: String) throws -> Data {
        guard let bytes = text.data(using: codec.encoding) else { throw Failure(tr("Invalid text", "无效文本")) }
        return bytes
    }
    func nativeOffset(_ editor: Editor, _ position: Int) -> Int {
        unit == 1 ? position : 2 * editor.send(SCI_COUNTCODEUNITS, 0, position)
    }
    func totalBytes(_ editor: Editor) -> Int {
        store.length - region.count + nativeOffset(editor, editor.length)
    }
    func flush(_ editor: Editor) throws {
        guard editor.dirty else { return }
        let bytes = try unit == 1 ? MPBytes(editor.view, 0, editor.length) : encode(editor.text)
        try store.replace(NSRange(region), data: bytes)
        marks = nil
        region = region.lowerBound..<(region.lowerBound + bytes.count)
        editor.saved()
    }

    func display(_ editor: Editor, at offset: Int, match: Int = 0, initial: Bool = false) throws {
        if !initial { try flush(editor) }
        let length = store.length
        var position = min(length, max(0, offset))
        position -= position % unit
        let start = max(0, position - Self.window / 2)
        // A regex can span gigabytes. Keep the editable view bounded and
        // select the visible portion of a match that exceeds its capacity.
        let end = min(length, max(start + Self.window, position + min(Self.window, match) + 4))
        let bytes = try store.read(NSRange(location: start, length: end - start))
        var first = 0
        var last = bytes.count
        func code(_ i: Int) -> Int {
            if unit == 1 { return Int(bytes[i]) }
            return Int(bytes[i + (little ? 0 : 1)]) | Int(bytes[i + (little ? 1 : 0)]) << 8
        }
        func continuation(_ i: Int) -> Bool {
            unit == 1 ? code(i) & 0xc0 == 0x80 : (0xdc00...0xdfff).contains(code(i))
        }
        if start > 0 {
            while first < last && continuation(first) { first += unit }
            if first < last, code(first) == 10 { first += unit }
        }
        if end < length && last > first {
            if unit == 1 {
                var i = last - 1
                while i > first && continuation(i) { i -= 1 }
                let lead = code(i)
                let needed = lead < 128 ? 1 : lead < 224 ? 2 : lead < 240 ? 3 : 4
                if last - i < needed { last = i }
            } else if (0xd800...0xdbff).contains(code(last - 2)) {
                last -= 2
            }
            if last > first && code(last - unit) == 13 { last -= unit }
        }
        // Decode only after establishing both boundaries. Never substitute
        // invalid characters in an editable window that will be written back.
        let plain = Codec(codec.name, codec.encoding)
        let file = try FileText(bytes[first..<last], as: plain)
        let lower = start + first
        region = lower..<(start + last)
        editor.load(file)
        editor.codec = codec
        editor.saved()
        var local = max(first, min(last, position - start))
        while local > first && local < last && continuation(local) { local -= unit }
        let begin = local - first
        let finish = min(begin + match, region.count)
        let a = unit == 1 ? begin : editor.send(SCI_POSITIONRELATIVECODEUNITS, 0, begin / 2)
        let b = unit == 1 ? finish : editor.send(SCI_POSITIONRELATIVECODEUNITS, 0, finish / 2)
        editor.select(a..<b)
        if marks != nil { setMarks(marks, editor: editor) }
    }

    // Recenter around the visible top line. If the caret is still in
    // the overlap, keep it on the same character after replacing the view.
    @discardableResult
    func scroll(_ editor: Editor, forward: Bool, keyboard: Bool) throws -> Bool {
        guard editor.selection.isEmpty, editor.send(SCI_GETSELECTIONS) == 1,
            !editor.view.content().hasMarkedText(), editor.send(SCI_AUTOCACTIVE) == 0
        else { return false }
        let top = editor.send(SCI_GETFIRSTVISIBLELINE)
        let rows = max(1, editor.send(SCI_LINESONSCREEN))
        let line = editor.send(SCI_DOCLINEFROMVISIBLE, top)
        let count = editor.send(SCI_GETLINECOUNT)
        let atBottom = line + rows >= count - 2
        let atTop = line <= 1
        if forward {
            guard region.upperBound < store.length, keyboard ? editor.line >= count - 1 : atBottom else { return false }
        } else {
            guard region.lowerBound > 0, keyboard ? editor.line == 0 : atTop else { return false }
        }
        let old = region
        let caret = old.lowerBound + nativeOffset(editor, editor.caret)
        let firstVisible = old.lowerBound + nativeOffset(editor, editor.send(SCI_POSITIONFROMLINE, max(0, line)))
        let target = forward ? old.lowerBound + nativeOffset(editor, editor.length) : old.lowerBound
        try display(editor, at: target)
        if region.contains(caret) {
            let local = caret - region.lowerBound
            let pos = unit == 1 ? local : editor.send(SCI_POSITIONRELATIVECODEUNITS, 0, local / 2)
            editor.send(SCI_GOTOPOS, pos)
        }
        if region.contains(firstVisible), count > 1 {
            let local = firstVisible - region.lowerBound
            let pos = unit == 1 ? local : editor.send(SCI_POSITIONRELATIVECODEUNITS, 0, local / 2)
            let visible = editor.send(SCI_VISIBLEFROMDOCLINE, editor.send(SCI_LINEFROMPOSITION, pos))
            editor.send(SCI_SETFIRSTVISIBLELINE, max(0, visible))
        }
        return true
    }

    func find(_ editor: Editor, needle: String, previous: Bool) throws -> Bool {
        try flush(editor)
        let bytes = try encode(needle)
        let start =
            region.lowerBound
            + nativeOffset(editor, previous ? editor.selection.lowerBound : editor.selection.upperBound)
        var position = store.find(bytes, from: start, back: previous)
        if position < 0 { position = store.find(bytes, from: previous ? store.length : 0, back: previous) }
        guard position >= 0 else { return false }
        try display(editor, at: position, match: bytes.count)
        return true
    }
}

extension Document {
    func navigateLarge(_ action: Int) {
        guard let large else { return }
        do {
            try large.flush(editor)
            var target = 0
            switch action {
            case 1: target = large.region.lowerBound
            case 2: target = large.region.upperBound
            case 3: target = large.store.length
            case 4, 5:
                target = large.store.moveHistory(action == 4)
                if target < 0 {
                    NSSound.beep()
                    return
                }
            case 6:
                guard let raw = prompt(tr("Go to Byte", "转到字节")), let n = Int(raw), n >= 0 else { return }
                target = n
            default: break
            }
            try large.display(editor, at: target)
            refresh()
        } catch { report(error) }
    }
}

extension Application {
    func largeMenu(_ menu: NSMenu) {
        let titles = [
            tr("Beginning", "开头"), tr("Previous Region", "上一段"), tr("Next Region", "下一段"),
            tr("End", "末尾"), tr("Undo Region Change", "撤销区段更改"), tr("Redo Region Change", "重做区段更改"),
            tr("Go to Byte…", "转到字节…"),
        ]
        for (index, title) in titles.enumerated() {
            menu.add(title, enabled: { self.active?.large != nil }) { self.active?.navigateLarge(index) }
        }
        menu.add(tr("Load Full Document…", "载入完整文档…"), enabled: { self.active?.large != nil }) {
            guard let doc = self.active, let url = doc.url,
                confirm(tr("Load the entire file into memory?", "将整个文件载入内存？"), tr("Load", "载入")),
                !doc.dirty || doc.save()
            else { return }
            do { try doc.read(url, full: true) } catch { report(error) }
        }
    }
}
