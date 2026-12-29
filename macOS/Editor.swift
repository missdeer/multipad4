import AppKit

final class Editor: NSObject, ScintillaNotificationProtocol {
    let view = ScintillaView(frame: NSRect(x: 0, y: 0, width: 800, height: 500))
    var language = Language.all[0]
    var localStyles = [String: LanguageOverride]()
    var codec = Codec.utf8
    var savedCodec = Codec.utf8
    var eol = EOL.lf { didSet { send(SCI_SETEOLMODE, eol.mode) } }
    var onCompletion: ((String, Int) -> Void)?
    var onAnnotationHover: ((Int, Int) -> Bool)?
    var onLeave: (() -> Void)?
    var onHover: ((Int) -> Void)?
    var onSignature: ((Int) -> Void)?
    var onTyping: ((Int32) -> Void)?
    var onChange: (() -> Void)?
    var onDrop: ((URL) -> Void)?
    var revision = 0
    var loading = false
    var dirty: Bool { codec != savedCodec || send(SCI_GETMODIFY) != 0 }
    var readOnly: Bool {
        get { send(SCI_GETREADONLY) != 0 }
        set { send(SCI_SETREADONLY, newValue ? 1 : 0) }
    }
    var highlightCurrentLine: Bool {
        get { send(SCI_GETELEMENTISSET, Int(SC_ELEMENT_CARET_LINE_BACK)) != 0 }
        set {
            send(newValue ? SCI_SETELEMENTCOLOUR : SCI_RESETELEMENTCOLOUR,
                 Int(SC_ELEMENT_CARET_LINE_BACK), (23 << 24) | 0xf0ab57)
        }
    }
    var length: Int { send(SCI_GETLENGTH) }
    var caret: Int { send(SCI_GETCURRENTPOS) }
    var line: Int { send(SCI_LINEFROMPOSITION, caret) }
    var selection: Range<Int> { send(SCI_GETSELECTIONSTART)..<send(SCI_GETSELECTIONEND) }
    var text: String { slice(0..<length) }
    var selected: String { slice(selection) }

    override init() {
        super.init()
        view.delegate = self
        send(SCI_SETCODEPAGE, 65001)
        send(SCI_SETMOUSEDWELLTIME, 550)
        send(SCI_SETMULTIPLESELECTION, 1)
        send(SCI_SETADDITIONALSELECTIONTYPING, 1)
        send(SCI_SETMULTIPASTE, 1)
        send(SCI_SETEDGECOLUMN, 100)
        send(SCI_SETTABINDENTS, 1)
        send(SCI_SETBACKSPACEUNINDENTS, 1)
        send(SCI_SETMARGINWIDTHN, 0, 56)
        send(SCI_SETMARGINWIDTHN, 1, 16)
        send(SCI_SETMARGINMASKN, 1, 1 | (15 << 21))
        send(SCI_SETMARGINSENSITIVEN, 1, 1)
        send(SCI_MARKERDEFINE, 0, Int(SC_MARK_BOOKMARK))
        send(SCI_MARKERSETBACKTRANSLUCENT, 0, 0xffeb8425)
        send(SCI_MARKERSETBACKTRANSLUCENT, Int(SC_MARKNUM_HISTORY_MODIFIED), 0xffee8420)
        send(SCI_MARKERSETBACKTRANSLUCENT, Int(SC_MARKNUM_HISTORY_SAVED), 0xff40aa30)
        send(SCI_SETMARGINWIDTHN, 2, 16)
        send(SCI_SETMARGINMASKN, 2, Int(SC_MASK_FOLDERS))
        send(SCI_SETMARGINSENSITIVEN, 2, 1)
        for (offset, shape) in [
            SC_MARK_BOXPLUSCONNECTED, SC_MARK_BOXMINUSCONNECTED, SC_MARK_TCORNER,
            SC_MARK_LCORNER, SC_MARK_VLINE, SC_MARK_BOXPLUS, SC_MARK_BOXMINUS,
        ].enumerated() {
            send(SCI_MARKERDEFINE, 25 + offset, Int(shape))
            send(SCI_MARKERSETFORETRANSLUCENT, 25 + offset, 0xffffffff)
            send(SCI_MARKERSETBACKTRANSLUCENT, 25 + offset, 0xff9a8a77)
        }
        send(SCI_SETAUTOMATICFOLD, Int(SC_AUTOMATICFOLD_SHOW | SC_AUTOMATICFOLD_CHANGE))
        send(SCI_SETSCROLLWIDTHTRACKING, 1)
        send(SCI_SETSCROLLWIDTH, 1)
        send(SCI_INDICSETSTYLE, 8, Int(INDIC_ROUNDBOX))
        send(SCI_INDICSETFORE, 8, 0x00adff)
        send(SCI_INDICSETSTYLE, 9, Int(INDIC_STRAIGHTBOX))
        send(SCI_INDICSETFORE, 9, 0x55bc56)
        send(SCI_INDICSETALPHA, 9, 30)
        send(SCI_SETMODEVENTMASK, Int(SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
    }
    deinit { view.delegate = nil }

    @discardableResult func send(_ command: Int32, _ w: Int = 0, _ l: Int = 0) -> Int {
        // Match EditorDocument::Send. The fork treats 0 as a hint to use the first line.
        let parameter = command == SCI_GETCOLUMN && l == 0 ? -1 : l
        return view.message(UInt32(command), wParam: UInt(bitPattern: w), lParam: parameter)
    }
    @discardableResult func string(_ command: Int32, _ w: Int, _ value: String) -> Int {
        value.withCString { send(command, w, Int(bitPattern: $0)) }
    }
    func slice(_ range: Range<Int>) -> String {
        String(decoding: MPBytes(view, range.lowerBound, range.upperBound), as: UTF8.self)
    }
    func load(_ contents: FileText, url: URL? = nil) {
        loading = true
        revision &+= 1
        lastHighlight = ""
        let locked = readOnly
        readOnly = false
        send(SCI_SETUNDOCOLLECTION, 0)
        send(SCI_CLEARALL)
        codec = contents.codec
        let endings = EOL.analyze(contents.text)
        eol = endings.mode
        send(SCI_ALLOCATELINES, endings.lines)
        string(SCI_ADDTEXT, contents.text.utf8.count, contents.text)
        send(SCI_SETUNDOCOLLECTION, 1)
        send(SCI_EMPTYUNDOBUFFER)
        send(SCI_GOTOPOS, 0)
        setLanguage(.detect(url, prefix: String(contents.text.prefix(256))))
        let prefix = Data(contents.text.utf8.prefix(512))
        let suffix = contents.text.utf8.count > 512 ? Data(contents.text.utf8.suffix(512)) : Data()
        FileVariables(prefix + suffix).apply(self)
        saved()
        readOnly = locked
        loading = false
    }
    func saved() {
        savedCodec = codec
        send(SCI_SETSAVEPOINT)
    }
    func select(_ range: Range<Int>) {
        send(SCI_SETSEL, range.lowerBound, range.upperBound)
        send(SCI_SCROLLCARET)
    }
    func replace(_ range: Range<Int>, with value: String, selectResult: Bool = true) {
        guard !readOnly, range.upperBound <= length else {
            NSSound.beep()
            return
        }
        send(SCI_SETTARGETRANGE, range.lowerBound, range.upperBound)
        let count = string(SCI_REPLACETARGET, value.utf8.count, value)
        guard count >= 0 else { return }
        let end = range.lowerBound + count
        if selectResult { select(range.lowerBound..<end) } else { send(SCI_GOTOPOS, end) }
    }
    func toggleBookmark(_ line: Int) {
        send(send(SCI_MARKERGET, line) & 1 == 0 ? SCI_MARKERADD : SCI_MARKERDELETE, line, 0)
    }
    func bookmark(next: Bool) {
        let last = send(SCI_GETLINECOUNT) - 1
        let cmd = next ? SCI_MARKERNEXT : SCI_MARKERPREVIOUS
        let from = next ? line + 1 : line - 1
        var found = (0...last).contains(from) ? send(cmd, from, 1) : -1
        if found < 0 { found = send(cmd, next ? 0 : last, 1) }
        if found >= 0 { send(SCI_GOTOLINE, found) }
    }

    func notification(_ pointer: UnsafeMutablePointer<SCNotification>!) {
        guard !loading, let event = pointer?.pointee else { return }
        switch Int32(event.nmhdr.code) {
        case SCN_MODIFIED:
            if event.modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT) != 0 { revision &+= 1 }
        case SCN_UPDATEUI, SCN_ZOOM, SCN_SAVEPOINTLEFT, SCN_SAVEPOINTREACHED:
            onChange?()
        case SCN_MARGINCLICK:
            let row = send(SCI_LINEFROMPOSITION, event.position)
            if event.margin == 2 { send(SCI_TOGGLEFOLD, row) } else { toggleBookmark(row) }
        case SCN_AUTOCSELECTION:
            if let text = event.text { onCompletion?(String(cString: text), event.position) }
        case SCN_DWELLEND: onLeave?()
        case SCN_DWELLSTART:
            if onAnnotationHover?(Int(event.x), Int(event.y)) == true { return }
            if event.position >= 0 && event.position < length { onHover?(event.position) }
        case SCN_CALLTIPCLICK:
            if event.position == 1 || event.position == 2 { onSignature?(event.position == 1 ? -1 : 1) }
        case SCN_CHARADDED:
            typed(event.ch)
            onTyping?(event.ch)
        case SCN_URIDROPPED:
            if let path = event.text { onDrop?(URL(fileURLWithPath: String(cString: path))) }
        case SCN_INDICATORCLICK:
            if event.modifiers & Int32(SCMOD_CTRL | SCMOD_META) != 0 { openLink(event.position) }
        default: break
        }
    }

    private func typed(_ char: Int32) {
        if char == (eol == .cr ? 13 : 10), line > 0, !prefs.bool(forKey: "noIndent") {
            indentNewLine()
        } else if prefs.bool(forKey: "pairs") {
            closePair(char)
        }
    }

    private var lastHighlight = ""
    func invalidateHighlight() {
        lastHighlight = ""
        highlight()
    }
    func highlight() {
        guard length <= 256 * 1024 * 1024 else { return }
        let top = send(SCI_GETFIRSTVISIBLELINE)
        let start = send(SCI_POSITIONFROMLINE, send(SCI_DOCLINEFROMVISIBLE, top))
        let last = send(SCI_DOCLINEFROMVISIBLE, top + send(SCI_LINESONSCREEN) + 1)
        let end = min(length, send(SCI_GETLINEENDPOSITION, last))
        let key = "\(revision)/\(caret)/\(selection)/\(start)/\(end)"
        guard key != lastHighlight, start >= 0, end > start, end - start <= 2_000_000 else { return }
        lastHighlight = key
        let visible = slice(start..<end)
        let range = NSRange(location: 0, length: visible.utf16.count)
        func markOccurrences(_ regex: NSRegularExpression?) {
            let id = 9
            send(SCI_SETINDICATORCURRENT, id)
            send(SCI_INDICATORCLEARRANGE, 0, length)
            let bookmark = prefs.bool(forKey: "occurrenceBookmark")
            var pos = start
            var offset = 0
            regex?.enumerateMatches(in: visible, range: range) { result, _, _ in
                guard let hit = result?.range else { return }
                pos = self.send(SCI_POSITIONRELATIVECODEUNITS, pos, hit.location - offset)
                let next = self.send(SCI_POSITIONRELATIVECODEUNITS, pos, hit.length)
                self.send(SCI_INDICATORFILLRANGE, pos, next - pos)
                if bookmark {
                    let line = self.send(SCI_LINEFROMPOSITION, pos)
                    if self.send(SCI_MARKERGET, line) & 1 == 0 { self.send(SCI_MARKERADD, line, 0) }
                }
                pos = next
                offset = NSMaxRange(hit)
            }
        }
        let word =
            selection.isEmpty ? send(SCI_WORDSTARTPOSITION, caret, 1)..<send(SCI_WORDENDPOSITION, caret, 1) : selection
        let enabled = !prefs.bool(forKey: "noOccurrences") && (1...256).contains(word.count)
        let pattern = enabled ? NSRegularExpression.escapedPattern(for: slice(word)) : ""
        let exact = selection.isEmpty || prefs.bool(forKey: "occurrenceWord")
        let options: NSRegularExpression.Options = prefs.bool(forKey: "occurrenceCase") ? [] : .caseInsensitive
        markOccurrences(
            enabled ? try? NSRegularExpression(pattern: exact ? "\\b\(pattern)\\b" : pattern, options: options) : nil
        )
        let brace = caret - 1
        if !prefs.bool(forKey: "disableBrace"), brace >= 0,
            [40, 41, 91, 93, 123, 125].contains(send(SCI_GETCHARAT, brace))
        {
            let other = send(SCI_BRACEMATCH, brace, -1)
            if other >= 0 { send(SCI_BRACEHIGHLIGHT, brace, other) } else { send(SCI_BRACEBADLIGHT, brace) }
        } else {
            send(SCI_BRACEHIGHLIGHT, -1, -1)
        }
    }
    private func openLink(_ pos: Int) {
        let indicator = Int(INDICATOR_LINK)
        guard pos >= 0, pos < length, send(SCI_INDICATORVALUEAT, indicator, pos) != 0 else { return }
        let link = slice(send(SCI_INDICATORSTART, indicator, pos)..<send(SCI_INDICATOREND, indicator, pos))
        let prefix = link.lowercased().hasPrefix("www.") ? "https://" : link.contains("://") ? "" : "mailto:"
        if let url = URL(string: prefix + link), ["https", "http", "mailto"].contains(url.scheme?.lowercased()) {
            NSWorkspace.shared.open(url)
        }
    }
}
