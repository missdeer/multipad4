import AppKit

struct LineSort {
    enum Order: Int { case original, ascending, descending, shuffle }
    var order: Order = .ascending
    var merge = false
    var removeRepeated = false
    var removeUnique = false
    var ignoreCase = false
    var numeric = false
    var group = false
    var column = false

    func sorted(_ rows: [String], tab: Int, offset: Int) -> [String] {
        struct Item {
            let text: String
            let full: String
            let key: String
            let ext: String
        }
        var items = rows.map { text -> Item in
            let full = ignoreCase ? text.lowercased() : text
            var key = full
            if column && offset > 0 {
                var position = 0
                var start = full.startIndex
                while position < offset && start != full.endIndex {
                    position += full[start] == "\t" ? tab - position % tab : 1
                    start = full.index(after: start)
                }
                key = String(full[start...])
            }
            let ext = group ? key.lastIndex(of: ".").map { String(key[$0...]) } ?? "" : ""
            return Item(text: text, full: full, key: key, ext: ext)
        }
        if order == .shuffle {
            items.shuffle()
        } else if order != .original {
            func compare(_ a: String, _ b: String) -> ComparisonResult {
                if numeric { return a.compare(b, options: [.numeric, .literal]) }
                if a.utf8.elementsEqual(b.utf8) { return .orderedSame }
                return a.utf16.lexicographicallyPrecedes(b.utf16) ? .orderedAscending : .orderedDescending
            }
            items.sort { a, b in
                var comparison = group ? compare(a.ext, b.ext) : .orderedSame
                if comparison == .orderedSame { comparison = compare(a.key, b.key) }
                if comparison == .orderedSame && column { comparison = compare(a.full, b.full) }
                return comparison == (order == .ascending ? .orderedAscending : .orderedDescending)
            }
        }
        guard merge || removeRepeated || removeUnique else { return items.map(\.text) }
        var counts = [Data: Int]()
        if removeRepeated || removeUnique {
            for item in items { counts[Data(item.full.utf8), default: 0] += 1 }
        }
        var seen = Set<Data>()
        return items.compactMap {
            let key = Data($0.full.utf8)
            if removeRepeated && counts[key, default: 0] > 1 || removeUnique && counts[key] == 1 { return nil }
            if merge && !seen.insert(key).inserted { return nil }
            return $0.text
        }
    }

    static func choose(rectangular: Bool) -> LineSort? {
        let alert = NSAlert()
        alert.messageText = tr("Sort Lines", "行排序")
        let popup = NSPopUpButton()
        popup.addItems(withTitles: [
            tr("Keep Order", "保持原序"), tr("Ascending", "升序"), tr("Descending", "降序"), tr("Shuffle", "随机打乱"),
        ])
        popup.selectItem(at: Order(rawValue: prefs.object(forKey: "sortOrder") as? Int ?? 1)?.rawValue ?? 1)
        let titles = [
            tr("Merge Duplicates", "合并重复行"), tr("Remove All Repeated Lines", "删除所有重复行"),
            tr("Remove Unique Lines", "删除唯一行"), tr("Ignore Case", "忽略大小写"), tr("Compare Numbers", "按数字大小比较"),
            tr("Group by File Extension", "按文件扩展名分组"), tr("Sort from Current Column", "从当前列开始排序"),
        ]
        let controls = titles.enumerated().map { index, title in
            let box = NSButton(checkboxWithTitle: title, target: nil, action: nil)
            box.state = (index == 6 ? rectangular : prefs.bool(forKey: "sort.\(index)")) ? .on : .off
            return box
        }
        let stack = NSStackView(views: [popup] + controls)
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.frame.size = stack.fittingSize
        alert.accessoryView = stack
        alert.addButton(withTitle: tr("Apply", "应用"))
        alert.addButton(withTitle: tr("Cancel", "取消"))
        guard alert.runModal() == .alertFirstButtonReturn else { return nil }
        let flags = controls.map { $0.state == .on }
        prefs.set(popup.indexOfSelectedItem, forKey: "sortOrder")
        for i in 0..<6 { prefs.set(flags[i], forKey: "sort.\(i)") }
        return LineSort(
            order: Order(rawValue: popup.indexOfSelectedItem) ?? .ascending, merge: flags[0], removeRepeated: flags[1],
            removeUnique: flags[2], ignoreCase: flags[3], numeric: flags[4], group: flags[5], column: flags[6])
    }
}

extension Editor {
    func sortLines(_ options: LineSort) {
        guard !readOnly else {
            NSSound.beep()
            return
        }
        let rectangular = send(SCI_SELECTIONISRECTANGLE) != 0
        let anchor = send(rectangular ? SCI_GETRECTANGULARSELECTIONANCHOR : SCI_GETANCHOR)
        let end = rectangular ? send(SCI_GETRECTANGULARSELECTIONCARET) : caret
        let startRow = send(SCI_LINEFROMPOSITION, anchor)
        let endRow = send(SCI_LINEFROMPOSITION, end)
        let startCol = send(SCI_GETCOLUMN, anchor)
        let endCol = send(SCI_GETCOLUMN, end)
        let column = rectangular ? min(startCol, endCol) : endCol
        let target: Range<Int>
        if rectangular {
            target =
                send(SCI_POSITIONFROMLINE, min(startRow, endRow))..<send(SCI_GETLINEENDPOSITION, max(startRow, endRow))
        } else if selection.isEmpty {
            let last = send(SCI_GETLINECOUNT) - 1
            let trailing = last > 0 && send(SCI_POSITIONFROMLINE, last) == length
            target = 0..<(trailing ? send(SCI_GETLINEENDPOSITION, last - 1) : length)
        } else {
            target = lines
        }
        let source = slice(target)
        let input = source.split(omittingEmptySubsequences: false, whereSeparator: \.isNewline).map(String.init)
        let output = options.sorted(input, tab: max(1, send(SCI_GETTABWIDTH)), offset: column)
        let value = output.joined(separator: eol.bytes)
        guard !source.utf8.elementsEqual(value.utf8) else { return }
        send(SCI_BEGINUNDOACTION)
        defer { send(SCI_ENDUNDOACTION) }
        let tail =
            output.isEmpty && send(SCI_LINEFROMPOSITION, target.upperBound) + 1 < send(SCI_GETLINECOUNT)
            ? send(SCI_POSITIONFROMLINE, send(SCI_LINEFROMPOSITION, target.upperBound) + 1) : target.upperBound
        replace(target.lowerBound..<tail, with: value)
        if rectangular && !output.isEmpty {
            let bottom = min(startRow, endRow) + output.count - 1
            send(SCI_SETSELECTIONMODE, Int(SC_SEL_RECTANGLE))
            send(SCI_SETRECTANGULARSELECTIONANCHOR, send(SCI_FINDCOLUMN, min(startRow, bottom), startCol))
            send(SCI_SETRECTANGULARSELECTIONCARET, send(SCI_FINDCOLUMN, min(endRow, bottom), endCol))
        }
    }

    func modifyLines(prefix: String, suffix: String, skipEmpty: Bool) {
        guard !readOnly else { return }
        let range = lines
        let start = send(SCI_LINEFROMPOSITION, range.lowerBound)
        let last = send(SCI_LINEFROMPOSITION, range.upperBound)
        let total = last - start + 1
        func format(_ pattern: String, _ row: Int, _ index: Int) -> String {
            guard pattern.contains("$(") else { return pattern }
            var text = pattern
            for (token, value, maxValue) in [
                ("L", row + 1, last + 1), ("N", index + 1, total), ("I", index, total - 1),
            ] {
                let number = String(value)
                let zeros = String(repeating: "0", count: max(0, String(maxValue).count - number.count))
                text = text.replacingOccurrences(of: "$(\(token))", with: number)
                    .replacingOccurrences(of: "$(0\(token))", with: zeros + number)
            }
            return text
        }
        let selected = !selection.isEmpty
        let rows = (start...last).filter {
            !skipEmpty || send(SCI_GETLINEENDPOSITION, $0) != send(SCI_POSITIONFROMLINE, $0)
        }
        send(SCI_BEGINUNDOACTION)
        defer { send(SCI_ENDUNDOACTION) }
        for (index, row) in rows.enumerated().reversed() {
            let end = send(SCI_GETLINEENDPOSITION, row)
            let begin = send(SCI_POSITIONFROMLINE, row)
            if !suffix.isEmpty { string(SCI_INSERTTEXT, end, format(suffix, row, index)) }
            if !prefix.isEmpty { string(SCI_INSERTTEXT, begin, format(prefix, row, index)) }
        }
        if selected { select(range.lowerBound..<send(SCI_GETLINEENDPOSITION, last)) }
    }
    func modifyDialog() {
        let alert = NSAlert()
        alert.messageText = tr("Modify Lines", "修改行")
        alert.informativeText = tr(
            "$(L) line number, $(N) sequence, $(I) zero-based index. Add 0 for padding, e.g. $(0N).",
            "$(L) 行号，$(N) 序号，$(I) 从零开始的索引。加 0 补齐位数，例如 $(0N)。")
        let prefix = NSTextField(string: prefs.string(forKey: "linePrefix") ?? "")
        let suffix = NSTextField(string: prefs.string(forKey: "lineSuffix") ?? "")
        let skip = NSButton(checkboxWithTitle: tr("Skip Empty Lines", "跳过空行"), target: nil, action: nil)
        skip.state = prefs.bool(forKey: "skipEmpty") ? .on : .off
        let grid = NSGridView(views: [
            [NSTextField(labelWithString: tr("Prefix", "前缀")), prefix],
            [NSTextField(labelWithString: tr("Suffix", "后缀")), suffix], [NSGridCell.emptyContentView, skip],
        ])
        grid.column(at: 1).width = 290
        grid.frame.size = grid.fittingSize
        alert.accessoryView = grid
        alert.addButton(withTitle: tr("Apply", "应用"))
        alert.addButton(withTitle: tr("Cancel", "取消"))
        guard alert.runModal() == .alertFirstButtonReturn else { return }
        prefs.set(prefix.stringValue, forKey: "linePrefix")
        prefs.set(suffix.stringValue, forKey: "lineSuffix")
        prefs.set(skip.state == .on, forKey: "skipEmpty")
        modifyLines(prefix: prefix.stringValue, suffix: suffix.stringValue, skipEmpty: skip.state == .on)
    }
}
