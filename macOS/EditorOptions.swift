import AppKit

enum RenderingTechnology: String {
    case quartz, metal

    static func initial(preferences: Preferences, environment: [String: String]) -> Self {
        let explicit = environment["MULTIPAD4_RENDERER"].flatMap(Self.init(rawValue:))
        let saved = preferences.string(forKey: "renderer").flatMap(Self.init(rawValue:))
        if (explicit ?? saved) == .quartz { return .quartz }
        return SCIContentView.supportsMetal() ? .metal : .quartz
    }
}

enum BlockCommand: CaseIterable {
    case start, end, previous, next, previousSibling, nextSibling, select, toggle, level
    var title: String {
        switch self {
        case .start: return tr("Block Start", "块开头")
        case .end: return tr("Block End", "块末尾")
        case .previous: return tr("Previous Block", "上一块")
        case .next: return tr("Next Block", "下一块")
        case .previousSibling: return tr("Previous Sibling Block", "上一同级块")
        case .nextSibling: return tr("Next Sibling Block", "下一同级块")
        case .select: return tr("Select Current Block", "选择当前块")
        case .toggle: return tr("Toggle Current Block", "切换当前块")
        case .level: return tr("Toggle Current Level", "切换当前级别")
        }
    }
}

extension Editor {
    func block(_ command: BlockCommand) {
        send(SCI_COLOURISE, 0, -1)
        let current = line
        let count = send(SCI_GETLINECOUNT)
        let header = Int(SC_FOLDLEVELHEADERFLAG)
        let mask = Int(SC_FOLDLEVELNUMBERMASK)
        let level = send(SCI_GETFOLDLEVEL, current)
        let first = level & header != 0 ? current : send(SCI_GETFOLDPARENT, current)
        let last = first >= 0 ? send(SCI_GETLASTCHILD, first, -1) : -1
        var target = first
        switch command {
        case .start: break
        case .end: target = last
        case .toggle:
            if first >= 0 { send(SCI_TOGGLEFOLD, first) }
            return
        case .level:
            guard first >= 0 else { return }
            let depth = send(SCI_GETFOLDLEVEL, first) & mask
            let action = send(SCI_GETFOLDEXPANDED, first) == 0 ? 1 : 0
            for row in 0..<count where send(SCI_GETFOLDLEVEL, row) & (header | mask) == (header | depth) {
                send(SCI_FOLDLINE, row, action)
            }
            return
        case .select:
            guard first >= 0 else {
                send(SCI_SELECTALL)
                return
            }
            let start = send(SCI_POSITIONFROMLINE, first)
            let end = last + 1 < count ? send(SCI_POSITIONFROMLINE, last + 1) : length
            let backwards = caret < send(SCI_GETANCHOR) || (selection.isEmpty && last - current > current - first)
            send(SCI_SETSEL, backwards ? end : start, backwards ? start : end)
            return
        case .previous, .previousSibling, .next, .nextSibling:
            let forward = command == .next || command == .nextSibling
            let sibling = command == .previousSibling || command == .nextSibling
            var candidate = forward ? current + 1 : current - 1
            if forward { target = last }
            if forward && sibling && first == current { candidate = last + 1 }
            var fallback: Int?
            while candidate >= 0 && candidate < count {
                let flags = send(SCI_GETFOLDLEVEL, candidate)
                if flags & header != 0 && candidate != first {
                    if fallback == nil { fallback = candidate }
                    if !sibling || (flags & mask) <= (level & mask) {
                        target = candidate
                        fallback = nil
                        break
                    }
                    candidate = forward ? send(SCI_GETLASTCHILD, candidate, -1) + 1 : send(SCI_GETFOLDPARENT, candidate)
                } else {
                    candidate += forward ? 1 : -1
                }
            }
            if let fallback { target = fallback }
        }
        if target >= 0 && target != current {
            send(SCI_ENSUREVISIBLE, target)
            send(SCI_GOTOPOS, send(SCI_FINDCOLUMN, target, send(SCI_GETCOLUMN, caret)))
            send(SCI_SCROLLCARET)
        }
    }
}

extension Application {
    func navigation(_ menu: NSMenu) {
        let blocks = menu.group(tr("Go to Block", "转到代码块"))
        for action in BlockCommand.allCases.prefix(7) {
            blocks.add(action.title) { self.active?.editor.block(action) }
        }
        for (first, title) in [(true, tr("Selection Start", "选区开头")), (false, tr("Selection End", "选区末尾"))] {
            menu.add(title) {
                guard let e = self.active?.editor else { return }
                let r = e.selection
                e.send(SCI_SETSEL, first ? r.upperBound : r.lowerBound, first ? r.lowerBound : r.upperBound)
                e.send(SCI_SCROLLCARET)
            }
        }
        for (back, title) in [
            (false, tr("Select to Next Match", "选至下一匹配项")), (true, tr("Select to Previous Match", "选至上一匹配项")),
        ] {
            menu.add(title) {
                guard let e = self.active?.editor, let query = try? self.search.query() else { return }
                let before = e.selection
                if e.find(query, previous: back) {
                    let hit = e.selection
                    if back && hit.upperBound <= before.lowerBound {
                        e.send(SCI_SETSEL, before.upperBound, hit.lowerBound)
                    } else if !back && hit.lowerBound >= before.upperBound {
                        e.send(SCI_SETSEL, before.lowerBound, hit.upperBound)
                    } else {
                        e.select(before)
                    }
                }
            }
        }
    }

    func editorOptions(_ menu: NSMenu) {
        func list(_ title: String, _ read: Int32, _ write: Int32, _ choices: [String]) {
            let group = menu.group(title)
            for (i, label) in choices.enumerated() {
                group.add(label, check: { self.active?.editor.send(read) == i }) { self.active?.editor.send(write, i) }
            }
        }
        let caret = menu.group(tr("Caret", "光标"))
        for (name, mask) in [
            (tr("Block in Insert Mode", "插入模式使用块状光标"), 2),
            (tr("Block in Overtype Mode", "改写模式使用块状光标"), 16),
            (tr("Draw Block After Selection", "在选区末尾绘制块状光标"), 256),
        ] {
            caret.add(name, check: { (self.active?.editor.send(SCI_GETCARETSTYLE) ?? 0) & mask != 0 }) {
                guard let e = self.active?.editor else { return }
                let value = e.send(SCI_GETCARETSTYLE)
                e.send(SCI_SETCARETSTYLE, mask == 2 ? (value & ~15) | (value & 2 == 0 ? 2 : 1) : value ^ mask)
            }
        }
        for width in 1...3 {
            caret.add(
                tr("Width ", "宽度 ") + String(width), check: { self.active?.editor.send(SCI_GETCARETWIDTH) == width }
            ) {
                self.active?.editor.send(SCI_SETCARETWIDTH, width)
            }
        }
        caret.add(tr("No Blink", "不闪烁"), check: { self.active?.editor.send(SCI_GETCARETPERIOD) == 0 }) {
            if let e = self.active?.editor { e.send(SCI_SETCARETPERIOD, e.send(SCI_GETCARETPERIOD) == 0 ? 500 : 0) }
        }
        list(
            tr("Wrap Mode", "换行方式"), SCI_GETWRAPMODE, SCI_SETWRAPMODE,
            [tr("Off", "关闭"), tr("Word", "单词"), tr("Character", "字符"), tr("Whitespace", "空白")])
        list(
            tr("Wrap Indent", "换行缩进"), SCI_GETWRAPINDENTMODE, SCI_SETWRAPINDENTMODE,
            [tr("Fixed", "固定"), tr("Same", "相同"), tr("Indent", "缩进"), tr("Double", "双倍")])
        list(
            tr("Long Line Style", "长行样式"), SCI_GETEDGEMODE, SCI_SETEDGEMODE,
            [tr("Off", "关闭"), tr("Line", "竖线"), tr("Background", "背景")])
        menu.add(tr("Long Line Column…", "长行列号…")) {
            if let e = self.active?.editor, let value = prompt(tr("Column", "列"), String(e.send(SCI_GETEDGECOLUMN))),
                let n = Int(value), (1...100000).contains(n)
            {
                e.send(SCI_SETEDGECOLUMN, n)
            }
        }
        list(
            tr("Undo Selection History", "撤销时恢复选区"), SCI_GETUNDOSELECTIONHISTORY, SCI_SETUNDOSELECTIONHISTORY,
            [tr("Off", "关闭"), tr("Restore", "恢复"), tr("Scroll", "滚动"), tr("Restore and Scroll", "恢复并滚动")])
        let current = menu.group(tr("Current Line", "当前行"))
        for (i, title) in [tr("Off", "关闭"), tr("Background", "背景"), tr("Outline", "边框")].enumerated() {
            current.add(
                title,
                check: {
                    guard let e = self.active?.editor else { return false }
                    return i == (!e.highlightCurrentLine ? 0 : e.send(SCI_GETCARETLINEFRAME) == 0 ? 1 : 2)
                }
            ) {
                self.active?.editor.send(SCI_SETCARETLINEFRAME, i == 2 ? 2 : 0)
                self.active?.editor.highlightCurrentLine = i != 0
            }
        }
        current.add(
            tr("Highlight Wrapped Subline", "高亮折行子行"),
            check: { self.active?.editor.send(SCI_GETCARETLINEHIGHLIGHTSUBLINE) == 1 }
        ) {
            if let e = self.active?.editor {
                e.send(SCI_SETCARETLINEHIGHLIGHTSUBLINE, 1 - e.send(SCI_GETCARETLINEHIGHLIGHTSUBLINE))
            }
        }
        let match = menu.group(tr("Occurrence Options", "匹配项选项"))
        for (title, key) in [
            (tr("Match Case", "区分大小写"), "occurrenceCase"), (tr("Whole Word", "全字匹配"), "occurrenceWord"),
            (tr("Bookmark Matched Lines", "为匹配行添加书签"), "occurrenceBookmark"),
        ] {
            match.toggle(title, key) { self.documents.forEach { $0.editor.invalidateHighlight() } }
        }
        menu.toggle(tr("Match Braces", "括号匹配"), "disableBrace", inverse: true) {
            self.documents.forEach { $0.editor.invalidateHighlight() }
        }
        menu.add(tr("Zoom Level…", "缩放比例…")) {
            guard let e = self.active?.editor else { return }
            if let value = prompt(tr("Scale (%)", "缩放比例 (%)"), String(e.send(SCI_GETZOOM))),
                let n = Int(value), (10...500).contains(n)
            {
                e.send(SCI_SETZOOM, n)
            }
        }
    }
}
