import AppKit

enum Alignment: CaseIterable {
    case left, right, center, justify, paragraph
    var title: String {
        switch self {
        case .left: return tr("Left", "左对齐")
        case .right: return tr("Right", "右对齐")
        case .center: return tr("Center", "居中")
        case .justify: return tr("Justify", "两端对齐")
        case .paragraph: return tr("Justify Paragraph", "段落两端对齐")
        }
    }

    func apply(_ rows: [String], tab: Int) -> [String] {
        func columns(_ line: Substring) -> Int {
            line.unicodeScalars.reduce(0) { col, c in col + (c == "\t" ? tab - col % tab : 1) }
        }
        let indent =
            rows.filter { !$0.allSatisfy(\.isWhitespace) }.map { columns($0.prefix(while: \.isWhitespace)) }.min() ?? 0
        let width = max(0, (rows.map { columns($0[...]) }.max() ?? 0) - indent)
        return rows.enumerated().map { i, line in
            let words = line.split(whereSeparator: \.isWhitespace)
            if words.isEmpty { return "" }
            let letters = words.reduce(0) { $0 + $1.utf16.count }
            let gaps = words.count - 1
            let pad = max(0, width - letters - gaps)
            let last = i + 1 == rows.count || rows[i + 1].allSatisfy(\.isWhitespace)
            let justify =
                self == .justify || (self == .paragraph && (!last || rows.count == 1 || letters * 4 > width * 3))
            var result = String(repeating: " ", count: indent + (self == .right ? pad : self == .center ? pad / 2 : 0))
            for (index, word) in words.enumerated() {
                result += word
                if index < gaps {
                    let extra = justify ? pad / gaps + (index >= gaps - pad % gaps ? 1 : 0) : 0
                    result += String(repeating: " ", count: 1 + extra)
                }
            }
            return result
        }
    }
}

extension Editor {
    func columnWrap(_ width: Int) {
        guard width > 0 else { return }
        transformLines { input in
            input.map { line in
                var rest = line[...]
                var result = ""
                while !rest.isEmpty {
                    var col = 0
                    var split = rest.startIndex
                    var space = rest.startIndex
                    for index in rest.indices {
                        let ch = rest[index]
                        if ch == " " { space = index }
                        col += ch.utf16.count
                        if col > width && index != rest.startIndex { break }
                        split = rest.index(after: index)
                    }
                    if split == rest.endIndex {
                        result += rest
                        break
                    }
                    if space > rest.startIndex { split = space }
                    result += rest[..<split]
                    rest = rest[split...].drop(while: { $0 == " " })
                    if !rest.isEmpty { result += self.eol.bytes }
                }
                return result
            }
        }
    }
    func tabsToSpaces(_ expand: Bool, indent: Bool) {
        let tab = max(1, send(SCI_GETTABWIDTH))
        let target = indent ? lines : selection
        let base = send(SCI_GETCOLUMN, target.lowerBound)
        transform(target) { input in
            var column = base
            var pending = 0
            var result = ""
            var leading = true
            for c in input {
                if c == " " && !expand && (leading || !indent) {
                    column += 1
                    pending += 1
                    if column % tab == 0 {
                        result += pending == 1 ? " " : "\t"
                        pending = 0
                    }
                    continue
                }
                if pending != 0 {
                    result += String(repeating: " ", count: pending)
                    pending = 0
                }
                if c == "\t" {
                    let n = tab - column % tab
                    result += expand && (leading || !indent) ? String(repeating: " ", count: n) : "\t"
                    column += n
                } else {
                    result.append(c)
                    if c.isNewline {
                        column = 0
                        leading = true
                    } else {
                        column += 1
                        if c != " " { leading = false }
                    }
                }
            }
            return result + String(repeating: " ", count: pending)
        }
    }
}
