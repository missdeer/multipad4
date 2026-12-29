import AppKit

extension Application {
    // Supplement AppKit equivalents only while the Scintilla content view
    // has focus. Leave text fields, modal panels, and IME composition alone.
    func editorKey(_ event: NSEvent) -> Bool {
        guard let doc = active, event.window === doc.window, doc.window.firstResponder === doc.editor.view.content(),
            !doc.editor.view.content().hasMarkedText(), NSApp.modalWindow == nil
        else { return false }
        let e = doc.editor
        let flags = event.modifierFlags.intersection([.command, .option, .control, .shift])
        let key = event.charactersIgnoringModifiers?.lowercased() ?? ""
        let shift = flags.contains(.shift)
        let control = flags.contains(.control)
        let option = flags.contains(.option)
        if flags.contains(.command) { return false }
        switch event.keyCode {
        case 120:
            if control && option {
                let prior = e.selection
                guard let query = try? search.query(), e.find(query, previous: shift) else { return true }
                let match = e.selection
                e.send(
                    SCI_SETSEL, shift ? prior.upperBound : prior.lowerBound, shift ? match.lowerBound : match.upperBound
                )
            } else if option {
                e.send(SCI_MARKERDELETEALL, 0)
            } else if control {
                e.toggleBookmark(e.line)
            } else {
                e.bookmark(next: !shift)
            }
        case 99:
            if control || option { search.find.stringValue = e.actionText() }
            if !option { search.step(previous: shift) }
        case 118:
            if control { doc.window.performClose(nil) } else { search.step(replace: true) }
        case 96:
            if control {
                e.insert(Date().formatted(date: shift ? .long : .numeric, time: .shortened))
            } else if shift {
                do { try e.updateTimestamps(prefs.string(forKey: "timestamp") ?? Editor.defaultTimestamp) } catch {
                    report(error)
                }
            } else {
                doc.reload()
            }
        case 97: _ = doc.save(as: !control, copy: control)
        case 98: search.showHistory()
        case 100, 101, 111:
            if control && event.keyCode == 111 {
                customizeLanguage()
            } else if shift && event.keyCode == 100 {
                doc.reload(as: .utf8)
            } else if control && event.keyCode == 100 {
                e.insert(e.codec.name)
            } else if control && event.keyCode == 101 {
                e.insert(doc.name)
            } else if shift && event.keyCode == 101 {
                clipboard(option ? doc.url?.path ?? doc.name : doc.name)
            } else {
                let menu = options(event.keyCode == 100 ? 8 : event.keyCode == 101 ? 7 : 4)
                menu.popUp(positioning: nil, at: NSPoint(x: 40, y: e.view.bounds.maxY - 12), in: e.view)
            }
        case 103:
            if control {
                doc.window.toggleToolbarShown(nil)
            } else if shift {
                prefs.set(doc.showsStatus, forKey: "hideStatus")
                documents.forEach { $0.showsStatus = !prefs.bool(forKey: "hideStatus") }
            } else {
                doc.window.toggleFullScreen(nil)
            }
        default:
            guard prefs.bool(forKey: "windowsKeys") else { return false }
            if control && !option {
                if shift {
                    switch key {
                    case "f": search.show(files: true)
                    case "s": doc.save(as: true)
                    case "c": e.send(SCI_LINECOPY)
                    case "d": e.send(SCI_LINEDELETE)
                    case "x": e.send(SCI_LINECUT)
                    case "w": e.send(SCI_SETWRAPMODE, e.send(SCI_GETWRAPMODE) == 0 ? 1 : 0)
                    case "n": e.send(SCI_SETMARGINWIDTHN, 0, e.send(SCI_GETMARGINWIDTHN, 0) == 0 ? 56 : 0)
                    case "z": e.send(SCI_REDO)
                    case "y": e.send(SCI_UNDO)
                    case "k": clipboard(NSStringFromRect(doc.window.frame))
                    default: return false
                    }
                } else {
                    switch key {
                    case "n": new()
                    case "o": chooseFiles()
                    case "s": doc.save()
                    case "a": e.send(SCI_SELECTALL)
                    case "c": e.send(SCI_COPY)
                    case "x": e.send(SCI_CUT)
                    case "v": e.send(SCI_PASTE)
                    case "p": doc.printText()
                    case "z": e.send(SCI_UNDO)
                    case "y": e.send(SCI_REDO)
                    case "f", "m": search.show()
                    case "h": search.show(replace: true)
                    case "g": doc.goToLine()
                    case "d": e.send(SCI_LINEDUPLICATE)
                    case "q": e.toggleComment(block: true)
                    case "/": e.toggleComment(block: false)
                    case "=", "+": e.send(SCI_ZOOMIN)
                    case "-": e.send(SCI_ZOOMOUT)
                    case "\\": e.send(SCI_SETZOOM, 100)
                    case "3", "6", "9":
                        let delimiter = String(repeating: key == "3" ? "'" : key == "6" ? "\"" : "\u{60}", count: 3)
                        e.wrap(delimiter, delimiter)
                    default: return false
                    }
                }
            } else if option {
                switch event.keyCode {
                case 126: e.send(SCI_MOVESELECTEDLINESUP)
                case 125: e.send(SCI_MOVESELECTEDLINESDOWN)
                case 33: e.block(.start)
                case 30: e.block(shift ? .select : .end)
                case 43: e.block(control ? .previousSibling : .previous)
                case 47: e.block(control ? .nextSibling : .next)
                case 8: e.block(.toggle)
                case 31:
                    if let value = LineSort.choose(rectangular: e.send(SCI_SELECTIONISRECTANGLE) != 0) {
                        e.sortLines(value)
                    }
                case 46: e.modifyDialog()
                case 45: new(separate: true)
                default: return false
                }
            } else {
                return false
            }
        }
        return true
    }
}
