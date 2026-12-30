import AppKit

extension Editor {
    var lines: Range<Int> {
        let start = send(SCI_LINEFROMPOSITION, selection.lowerBound)
        var end = send(SCI_LINEFROMPOSITION, selection.upperBound)
        if end > start && send(SCI_POSITIONFROMLINE, end) == selection.upperBound { end -= 1 }
        return send(SCI_POSITIONFROMLINE, start)..<send(SCI_GETLINEENDPOSITION, end)
    }
    func transform(_ range: Range<Int>, _ operation: (String) -> String?) {
        guard !readOnly else {
            NSSound.beep()
            return
        }
        let original = slice(range)
        guard let result = operation(original) else {
            NSSound.beep()
            return
        }
        if !result.utf8.elementsEqual(original.utf8) { replace(range, with: result) }
    }
    func transformLines(_ operation: ([String]) -> [String]) {
        transform(lines) { input in
            let rows = input.split(omittingEmptySubsequences: false, whereSeparator: \.isNewline).map(String.init)
            let result = operation(rows)
            if result.count == rows.count {
                let breaks = input.filter(\.isNewline)
                return zip(result, breaks.map(String.init) + [""]).map(+).joined()
            }
            return result.joined(separator: self.eol.bytes)
        }
    }
    func comment(_ marker: String) {
        transformLines { rows in
            let uncomment = rows.allSatisfy { $0.isEmpty || $0.drop(while: \.isWhitespace).hasPrefix(marker) }
            return rows.map { row in
                if row.isEmpty { return row }
                let body = row.drop(while: \.isWhitespace)
                let prefix = String(row.prefix(row.count - body.count))
                if !uncomment { return prefix + marker + " " + body }
                let rest = body.dropFirst(marker.count)
                return prefix + (rest.first == " " ? rest.dropFirst() : rest)
            }
        }
    }
    func wrap(_ left: String, _ right: String) {
        transform(selection.isEmpty ? lines : selection) {
            if $0.count >= left.count + right.count && $0.hasPrefix(left) && $0.hasSuffix(right) {
                return String($0.dropFirst(left.count).dropLast(right.count))
            }
            return left + $0 + right
        }
    }
    func insert(_ string: String) { replace(selection, with: string, selectResult: false) }
}

func clipboard(_ text: String) {
    NSPasteboard.general.clearContents()
    NSPasteboard.general.setString(text, forType: .string)
}

extension Application {
    func editingMenus(_ menu: NSMenu) {
        func command(
            _ m: NSMenu, _ title: String, _ id: Int32, _ key: String = "", _ flags: NSEvent.ModifierFlags = .command
        ) {
            m.add(title, key, flags) { self.active?.editor.send(id) }
        }
        command(menu, tr("Duplicate", "重复"), SCI_SELECTIONDUPLICATE, "d", [.command, .shift])
        menu.add(tr("Swap with Clipboard", "与剪贴板交换")) {
            if let e = self.active?.editor, !e.readOnly, let value = NSPasteboard.general.string(forType: .string) {
                let old = e.selected
                e.insert(value)
                clipboard(old)
            }
        }
        menu.add(tr("Clear Clipboard", "清空剪贴板")) { NSPasteboard.general.clearContents() }
        let copy = menu.group(tr("Copy Special", "特殊复制"))
        copy.add(tr("Copy as RTF", "复制为富文本")) { self.active?.editor.copyRichText() }
        copy.add(tr("Copy All", "复制全部")) { if let e = self.active?.editor { clipboard(e.text) } }
        copy.add(tr("Append Selection", "追加选区")) {
            if let e = self.active?.editor {
                clipboard((NSPasteboard.general.string(forType: .string) ?? "") + e.selected)
            }
        }
        let insert = menu.group(tr("Insert", "插入"))
        for (title, get) in [
            (tr("File Name", "文件名"), { (url: URL) in url.deletingPathExtension().lastPathComponent }),
            (tr("File Name and Extension", "文件名和扩展名"), { $0.lastPathComponent }),
            (tr("Full Path", "完整路径"), { $0.path }),
        ] {
            copy.add(title) { if let url = self.active?.url { clipboard(get(url)) } }
            insert.add(title) { if let doc = self.active, let url = doc.url { doc.editor.insert(get(url)) } }
        }
        insert.add(tr("Script Shebang Line", "脚本解释器行")) {
            if let e = self.active?.editor { e.insert(e.shebang()) }
        }
        insert.add(tr("Update Timestamps", "更新时间戳"), enabled: { self.active?.large == nil }) {
            do {
                try self.active?.editor.updateTimestamps(prefs.string(forKey: "timestamp") ?? Editor.defaultTimestamp)
            } catch { report(error) }
        }
        insert.add(tr("Timestamp Pattern…", "时间戳格式…")) {
            if let value = prompt(
                tr("Regular Expression | Date Format", "正则表达式 | 日期格式"),
                prefs.string(forKey: "timestamp") ?? Editor.defaultTimestamp)
            {
                prefs.set(value, forKey: "timestamp")
            }
        }
        insert.add("UUID") { self.active?.editor.insert(UUID().uuidString) }
        insert.add(tr("Current Date", "当前日期")) {
            self.active?.editor.insert(Date().formatted(date: .numeric, time: .omitted))
        }
        insert.add(tr("Current Date and Time", "当前日期时间")) { self.active?.editor.insert(Date().formatted()) }
        insert.add(tr("UTC Date and Time", "UTC 日期时间")) {
            self.active?.editor.insert(ISO8601DateFormatter().string(from: Date()))
        }
        insert.add(tr("Encoding Identifier", "编码标识")) { if let e = self.active?.editor { e.insert(e.codec.name) } }
        for (unit, factor) in [("s", 1), ("ms", 1000), ("µs", 1_000_000), ("ns", 1_000_000_000)] {
            insert.add(tr("Unix Timestamp", "Unix 时间戳") + " (\(unit))") {
                self.active?.editor.insert(String(Int64(Date().timeIntervalSince1970 * Double(factor))))
            }
        }
        let control = insert.group(tr("Control Characters", "控制字符"))
        let names =
            "WJ ZWJ ZWNJ LRM RLM LRE RLE LRO RLO LRI RLI FSI PDI PDF NADS NODS ASS ISS AAFS IAFS ALM RS US LS PS ZWSP SHY"
        let codes = [
            0x2060, 0x200d, 0x200c, 0x200e, 0x200f, 0x202a, 0x202b, 0x202d, 0x202e, 0x2066, 0x2067, 0x2068, 0x2069,
            0x202c, 0x206e, 0x206f, 0x206b, 0x206a, 0x206d, 0x206c, 0x61c, 30, 31, 0x2028, 0x2029, 0x200b, 0xad,
        ]
        for (name, code) in zip(names.split(separator: " "), codes) {
            control.add("\(name)    " + String(format: "U+%04X", code)) {
                self.active?.editor.insert(String(UnicodeScalar(code)!))
            }
        }
        let select = menu.group(tr("Selection", "选区"))
        select.add(tr("Select Word", "选择单词")) {
            if let e = self.active?.editor {
                e.select(e.send(SCI_WORDSTARTPOSITION, e.caret, 1)..<e.send(SCI_WORDENDPOSITION, e.caret, 1))
            }
        }
        select.add(tr("Select Lines", "选择行")) { if let e = self.active?.editor { e.select(e.lines) } }
        command(select, tr("Add Next Occurrence", "添加下一匹配项"), SCI_MULTIPLESELECTADDNEXT, "d")
        command(select, tr("Add All Occurrences", "添加全部匹配项"), SCI_MULTIPLESELECTADDEACH)
        command(select, tr("To Document Start", "至文档开头"), SCI_DOCUMENTSTARTEXTEND)
        command(select, tr("To Document End", "至文档末尾"), SCI_DOCUMENTENDEXTEND)
        for (i, title) in [tr("Go to Matching Brace", "跳至匹配括号"), tr("Select to Matching Brace", "选至匹配括号")].enumerated()
        {
            select.add(title) {
                guard let e = self.active?.editor else { return }
                for p in [e.caret, e.caret - 1] where p >= 0 {
                    let target = e.send(SCI_BRACEMATCH, p, -1)
                    if target >= 0 {
                        e.send(SCI_SETSEL, i == 0 ? target : p, target)
                        break
                    }
                }
            }
        }
        let delete = menu.group(tr("Delete", "删除"))
        for (title, id) in [
            (tr("To Line Start", "至行首"), SCI_DELLINELEFT), (tr("To Line End", "至行尾"), SCI_DELLINERIGHT),
            (tr("Word Left", "左侧单词"), SCI_DELWORDLEFT), (tr("Word Right", "右侧单词"), SCI_DELWORDRIGHT),
            (tr("Clear Document", "清空文档"), SCI_CLEARALL),
        ] { command(delete, title, id) }
        menu.add(tr("Toggle Line Comment", "切换行注释"), "/") { self.active?.editor.toggleComment(block: false) }
        menu.add(tr("Toggle Block Comment", "切换块注释"), "/", [.command, .option]) {
            self.active?.editor.toggleComment(block: true)
        }
        let wrap = menu.group(tr("Enclose", "包围"))
        for s in ["'''", "\"\"\"", "" + String(repeating: "\u{60}", count: 3), "\"", "'"] {
            wrap.add(s) { self.active?.editor.wrap(s, s) }
        }
        wrap.add(tr("HTML/XML Tag…", "HTML/XML 标签…")) {
            if let tag = prompt(tr("Tag", "标签"), "div"), !tag.isEmpty {
                self.active?.editor.wrap("<\(tag)>", "</\(tag)>")
            }
        }
        wrap.add(tr("Custom…", "自定义…")) {
            if let a = prompt(tr("Prefix", "前缀")), let b = prompt(tr("Suffix", "后缀")) { self.active?.editor.wrap(a, b) }
        }
        let lines = menu.group(tr("Lines", "行操作"))
        command(lines, tr("Indent", "增加缩进"), SCI_LINEINDENT, "]")
        command(lines, tr("Unindent", "减少缩进"), SCI_LINEDEDENT, "[")
        for (title, id) in [
            (tr("Move Up", "上移"), SCI_MOVESELECTEDLINESUP), (tr("Move Down", "下移"), SCI_MOVESELECTEDLINESDOWN),
            (tr("Transpose", "交换"), SCI_LINETRANSPOSE), (tr("Duplicate Line", "重复行"), SCI_LINEDUPLICATE),
            (tr("Cut Line", "剪切行"), SCI_LINECUT), (tr("Copy Line", "复制行"), SCI_LINECOPY),
            (tr("Delete Line", "删除行"), SCI_LINEDELETE),
        ] {
            command(lines, title, id)
        }
        func rows(_ title: String, _ operation: @escaping ([String]) -> [String]) {
            lines.add(title) { self.active?.editor.transformLines(operation) }
        }
        lines.add(tr("Sort Lines…", "行排序…")) {
            if let e = self.active?.editor,
                let settings = LineSort.choose(rectangular: e.send(SCI_SELECTIONISRECTANGLE) != 0)
            {
                e.sortLines(settings)
            }
        }
        lines.add(tr("Sort Ascending", "升序排序")) { self.active?.editor.sortLines(LineSort()) }
        lines.add(tr("Sort Descending", "降序排序")) { self.active?.editor.sortLines(LineSort(order: .descending)) }
        lines.add(tr("Natural Sort", "自然排序")) { self.active?.editor.sortLines(LineSort(numeric: true)) }
        rows(tr("Reverse Order", "颠倒行序")) { $0.reversed() }
        rows(tr("Join Lines", "合并行")) { [$0.joined(separator: " ")] }
        rows(tr("Remove Blank Lines", "删除空行")) { $0.filter { !$0.allSatisfy(\.isWhitespace) } }
        rows(tr("Remove Duplicate Lines", "删除重复行")) { rows in
            var seen = Set<String>()
            return rows.filter { seen.insert($0).inserted }
        }
        rows(tr("Merge Duplicate Lines", "合并相邻重复行")) { $0.reduce(into: []) { if $0.last != $1 { $0.append($1) } } }
        rows(tr("Merge Blank Lines", "合并相邻空行")) {
            $0.reduce(into: []) { if !$1.isEmpty || $0.last != "" { $0.append($1) } }
        }
        rows(tr("Trim Trailing Blanks", "去除行尾空白")) {
            $0.map { String($0.reversed().drop(while: \.isWhitespace).reversed()) }
        }
        rows(tr("Trim Leading Blanks", "去除行首空白")) { $0.map { String($0.drop(while: \.isWhitespace)) } }
        rows(tr("Strip First Character", "删除首字符")) { $0.map { String($0.dropFirst()) } }
        rows(tr("Strip Last Character", "删除末字符")) { $0.map { String($0.dropLast()) } }
        rows(tr("Compress Whitespace", "压缩空白")) {
            $0.map { $0.replacingOccurrences(of: "[ \\t]+", with: " ", options: .regularExpression) }
        }
        rows(tr("Pad with Spaces", "空格补齐")) { rows in
            let width = rows.map(\.count).max() ?? 0
            return rows.map { $0 + String(repeating: " ", count: width - $0.count) }
        }
        let align = lines.group(tr("Align Lines", "行对齐"))
        for option in Alignment.allCases {
            align.add(option.title) {
                guard let e = self.active?.editor else { return }
                let tab = max(1, e.send(SCI_GETTABWIDTH))
                e.transformLines { option.apply($0, tab: tab) }
            }
        }
        lines.add(tr("Column Wrap…", "按列换行…")) {
            guard let e = self.active?.editor,
                let raw = prompt(tr("Wrap at Column", "换行列"), String(e.send(SCI_GETEDGECOLUMN))),
                let width = Int(raw), (1...100000).contains(width)
            else { return }
            e.columnWrap(width)
        }
        lines.add(tr("Split Lines", "拆分行")) {
            guard let e = self.active?.editor else { return }
            e.send(SCI_SETTARGETRANGE, e.lines.lowerBound, e.lines.upperBound)
            e.send(SCI_LINESSPLIT, 0)
        }
        rows(tr("Join Paragraphs", "合并段落")) { input in
            var output = [String]()
            for line in input {
                if !line.allSatisfy(\.isWhitespace), let previous = output.last, !previous.allSatisfy(\.isWhitespace) {
                    output[output.count - 1] += " " + line.drop(while: \.isWhitespace)
                } else {
                    output.append(line)
                }
            }
            return output
        }
        lines.add(tr("Modify Lines…", "修改行…")) { self.active?.editor.modifyDialog() }
        let convert = menu.group(tr("Convert", "转换"))
        convert.add(tr("Character Information…", "字符信息…")) { self.active?.editor.characterInfo() }
        func transform(_ title: String, _ operation: @escaping (String) -> String?) {
            convert.add(title) { if let e = self.active?.editor { e.transformSelections(operation) } }
        }
        transform(tr("Uppercase", "大写")) { $0.uppercased() }
        transform(tr("Lowercase", "小写")) { $0.lowercased() }
        transform(tr("Title Case", "标题大小写")) { $0.capitalized }
        transform(tr("Invert Case", "反转大小写")) { $0.map { $0.isUppercase ? $0.lowercased() : $0.uppercased() }.joined() }
        transform(tr("Sentence Case", "句首大写")) { $0.prefix(1).uppercased() + $0.dropFirst().lowercased() }
        for (radix, prefix) in [(2, "0b"), (8, "0o"), (10, ""), (16, "0x")] {
            transform(tr("To Base ", "转换为进制 ") + String(radix)) { raw in
                let value = raw.lowercased()
                let base = value.hasPrefix("0x") ? 16 : value.hasPrefix("0b") ? 2 : value.hasPrefix("0o") ? 8 : 10
                guard let n = UInt64(value.dropFirst(base == 10 ? 0 : 2), radix: base) else { return nil }
                return prefix + String(n, radix: radix, uppercase: true)
            }
        }
        transform(tr("Character to Hex", "字符转十六进制")) {
            $0.unicodeScalars.map { String(format: "U+%04X", $0.value) }.joined(separator: " ")
        }
        transform(tr("Hex to Character", "十六进制转字符")) { text in
            var result = ""
            for word in text.split(separator: " ") {
                guard let code = UInt32(word.replacingOccurrences(of: "U+", with: ""), radix: 16),
                    let scalar = UnicodeScalar(code)
                else { return nil }
                result.unicodeScalars.append(scalar)
            }
            return result
        }
        transform(tr("Escape C Characters", "C 字符转义")) {
            String(String(decoding: try! JSONEncoder().encode($0), as: UTF8.self).dropFirst().dropLast())
        }
        transform(tr("Unescape C Characters", "还原 C 转义")) {
            try? JSONDecoder().decode(String.self, from: Data(("\"" + $0 + "\"").utf8))
        }
        for (title, expand, indent) in [
            (tr("Tabs to Spaces", "制表符转空格"), true, false), (tr("Spaces to Tabs", "空格转制表符"), false, false),
            (tr("Indent with Spaces", "使用空格缩进"), true, true), (tr("Indent with Tabs", "使用制表符缩进"), false, true),
        ] {
            convert.add(title) { self.active?.editor.tabsToSpaces(expand, indent: indent) }
        }
    }
}

extension Editor {
    func copyRichText() {
        let range = selection.isEmpty ? 0..<length : selection
        guard !range.isEmpty else { return }
        let rich = attributedText(range)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.writeObjects([rich])
    }
    func attributedText(_ range: Range<Int>, zoom: Int = 100, colors: Int = 5) -> NSMutableAttributedString {
        send(SCI_COLOURISE, 0, range.upperBound)
        let rich = NSMutableAttributedString()
        var cursor = range.lowerBound
        let end = range.upperBound
        let size = CGFloat(send(SCI_STYLEGETSIZE, Int(STYLE_DEFAULT))) * CGFloat(zoom) / 100
        let base =
            NSFont(name: prefs.string(forKey: "font") ?? "Menlo", size: size)
            ?? .monospacedSystemFont(ofSize: size, weight: .regular)
        func color(_ value: Int) -> NSColor {
            NSColor(
                srgbRed: CGFloat(value & 255) / 255, green: CGFloat(value >> 8 & 255) / 255,
                blue: CGFloat(value >> 16 & 255) / 255, alpha: 1)
        }
        var styles = [Int: [NSAttributedString.Key: Any]]()
        while cursor < end {
            let style = send(SCI_GETSTYLEINDEXAT, cursor) & 255
            var next = cursor + 1
            while next < end && send(SCI_GETSTYLEINDEXAT, next) & 255 == style { next += 1 }
            if styles[style] == nil {
                var traits = NSFontTraitMask()
                if send(SCI_STYLEGETBOLD, style) != 0 { traits.insert(.boldFontMask) }
                if send(SCI_STYLEGETITALIC, style) != 0 { traits.insert(.italicFontMask) }
                var fg = color(send(SCI_STYLEGETFORE, style))
                var bg = color(send(SCI_STYLEGETBACK, style))
                switch colors {
                case 1:
                    func invert(_ c: NSColor) -> NSColor {
                        NSColor(
                            calibratedHue: c.hueComponent, saturation: c.saturationComponent,
                            brightness: 1 - c.brightnessComponent, alpha: 1)
                    }
                    fg = invert(fg)
                    bg = invert(bg)
                case 2:
                    fg = .black
                    bg = .white
                case 3, 4:
                    if fg.brightnessComponent > 0.86 && fg.saturationComponent < 0.35 { fg = .black }
                    if colors == 3 || send(SCI_STYLEGETBACK, style) == send(SCI_STYLEGETBACK, Int(STYLE_DEFAULT)) { bg = .white }
                default: break
                }
                styles[style] = [
                    .font: NSFontManager.shared.convert(base, toHaveTrait: traits),
                    .foregroundColor: fg, .backgroundColor: bg,
                ]
            }
            rich.append(NSAttributedString(string: slice(cursor..<next), attributes: styles[style]))
            cursor = next
        }
        return rich
    }
}

extension Editor {
    func completeLaTeX() -> Bool {
        guard !readOnly, selection.isEmpty, send(SCI_GETSELECTIONS) == 1, send(SCI_AUTOCACTIVE) == 0,
            caret > 1, !view.content().hasMarkedText()
        else { return false }
        let end = caret
        let prefix = slice(max(0, end - 58)..<end)
        guard let slash = prefix.lastIndex(of: "\\") else { return false }
        let sequence = String(prefix[prefix.index(after: slash)...])
        let code = sequence.withCString { MPLaTeX($0, sequence.utf8.count) }
        guard code != 0 else { return false }
        var units = [UInt16(truncatingIfNeeded: code)]
        if code > 65535 { units.append(UInt16(code >> 16)) }
        replace(
            (end - sequence.utf8.count - 1)..<end, with: String(decoding: units, as: UTF16.self), selectResult: false)
        return true
    }
}

extension Editor {
    func characterInfo() {
        let range = selection.isEmpty ? caret..<send(SCI_POSITIONAFTER, caret) : selection
        guard !range.isEmpty else { return }
        let text = slice(range.lowerBound..<min(range.upperBound, range.lowerBound + 128))
        let alert = NSAlert()
        alert.messageText = tr("Character Information", "字符信息")
        alert.informativeText = text.unicodeScalars.prefix(12).map { scalar in
            let code = String(format: "U+%04X", scalar.value)
            let bytes = String(scalar).utf8.map { String(format: "%02X", $0) }.joined(separator: " ")
            return "\(code)    \(scalar.properties.name ?? "")\nUTF-8    \(bytes)"
        }.joined(separator: "\n\n")
        alert.runModal()
    }
}

extension Editor {
    // Validate every transformation before changing the first range. Failure
    // in one selection must leave all selections and the undo stack intact.
    func transformSelections(_ operation: (String) -> String?) {
        guard !readOnly else {
            NSSound.beep()
            return
        }
        let count = send(SCI_GETSELECTIONS)
        if count <= 1 {
            transform(selection, operation)
            return
        }
        var edits = [(Range<Int>, String)]()
        for i in 0..<count {
            let start = send(SCI_GETSELECTIONNSTART, i)
            let end = send(SCI_GETSELECTIONNEND, i)
            guard start >= 0, start <= end, end <= length else { return }
            if start == end { continue }
            guard let value = operation(slice(start..<end)) else {
                NSSound.beep()
                return
            }
            edits.append((start..<end, value))
        }
        guard !edits.isEmpty else { return }
        edits.sort { $0.0.lowerBound < $1.0.lowerBound }
        for (first, second) in zip(edits, edits.dropFirst()) where first.0.upperBound > second.0.lowerBound { return }
        send(SCI_BEGINUNDOACTION)
        defer { send(SCI_ENDUNDOACTION) }
        for (range, value) in edits.reversed() {
            send(SCI_SETTARGETRANGE, range.lowerBound, range.upperBound)
            string(SCI_REPLACETARGET, value.utf8.count, value)
        }
        send(SCI_CLEARSELECTIONS)
        var shift = 0
        for (index, edit) in edits.enumerated() {
            let start = edit.0.lowerBound + shift
            let end = start + edit.1.utf8.count
            send(index == 0 ? SCI_SETSELECTION : SCI_ADDSELECTION, end, start)
            shift += edit.1.utf8.count - edit.0.count
        }
    }
}
