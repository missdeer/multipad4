import AppKit

// See src/win32/EditComments.cpp and src/win32/EditExtra.cpp for the command semantics.
extension Editor {
    var lineMarker: String? {
        switch language.id {
        case "abaqus": return "**"
        case "apdl", "fortran": return "!"
        case "asm": return prefs.string(forKey: "asmComment") ?? ";"
        case "autohotkey", "autoit3", "ini", "lisp", "llvm", "rebol": return ";"
        case "bash": return language.dialect == 2 ? "dnl" : "#"
        case "avisynth", "awk", "cmake", "coffeescript", "config", "elixir", "gn", "jamfile", "julia", "makefile",
            "nim",
            "nsis", "perl", "powershell", "python", "r", "ruby", "smali", "tcl", "toml", "yaml":
            return "#"
        case "batch": return "@rem"
        case "erlang", "latex": return "%"
        case "haskell", "lua", "vhdl", "sql": return "--"
        case "texinfo": return "@c"
        case "visualbasic", "vbscript": return "'"
        case "wasm": return ";;"
        case "vim": return send(SCI_GETLINESTATE, line) & 8 == 0 ? "\"" : "#"
        case "innosetup": return send(SCI_GETLINESTATE, line) & 64 == 0 ? ";" : "//"
        case "matlab": return language.dialect == 2 ? "//" : "%"
        case "css": return language.dialect == 0 ? nil : "//"
        case "html", "xml", "markdown", "ocaml", "mathematica", "sas", "text", "text-secondary", "csv", "diff", "ansi":
            return nil
        default: return "//"
        }
    }
    var blockMarkers: (String, String)? {
        let nl = eol.bytes
        switch language.id {
        case "html", "xml", "markdown": return ("<!--", "-->")
        case "autoit3": return ("#cs" + nl, nl + "#ce")
        case "cmake": return ("#[[", "]]")
        case "coffeescript": return ("###", "###")
        case "fsharp", "mathematica", "ocaml": return ("(*", "*)")
        case "haskell": return ("{-", "-}")
        case "jamfile", "lisp": return ("#|", "|#")
        case "julia": return ("#=", "=#")
        case "latex": return ("\\begin{comment}" + nl, nl + "\\end{comment}")
        case "lua": return ("--[[", "--]]")
        case "nim": return ("#[", "]#")
        case "pascal": return ("{", "}")
        case "powershell": return ("<#", "#>")
        case "rebol": return ("comment {" + nl, nl + "}")
        case "texinfo": return ("@ignore" + nl, nl + "@end ignore")
        case "wasm": return ("(;", ";)")
        case "matlab": return language.dialect == 2 ? ("/*", "*/") : ("%{" + nl, nl + "%}")
        case "blockdiag", "graphviz": return send(SCI_GETLINESTATE, line) == 0 ? ("/*", "*/") : ("<!--", "-->")
        case "innosetup": return send(SCI_GETLINESTATE, line) & 64 != 0 ? ("{", "}") : nil
        case "actionscript", "asm", "asymptote", "autohotkey", "avisynth", "cangjie", "cil", "cpp", "csharp", "css",
            "dart",
            "d", "go", "gradle", "groovy", "haxe", "java", "javascript", "json", "kotlin", "nsis", "powerbuilder",
            "resourcescript",
            "rust", "sas", "scala", "sql", "swift", "typescript", "typst", "verilog", "vhdl", "php":
            return ("/*", "*/")
        default: return nil
        }
    }

    func toggleComment(block: Bool) {
        guard !readOnly, send(SCI_SELECTIONISRECTANGLE) == 0 else {
            NSSound.beep()
            return
        }
        if let pair = blockMarkers, block || lineMarker == nil {
            let start = selection.lowerBound
            let end = selection.upperBound
            let left = pair.0.utf8.count
            let right = pair.1.utf8.count
            if start >= left && end + right <= length,
                slice((start - left)..<start) == pair.0, slice(end..<(end + right)) == pair.1
            {
                replace((start - left)..<(end + right), with: selected)
                return
            }
            wrap(pair.0, pair.1)
        } else if let marker = lineMarker {
            comment(marker)
        }
    }

    func shebang() -> String {
        let names = [
            "awk": "awk", "erlang": "escript", "groovy": "groovy", "javascript": "node", "lua": "lua", "perl": "perl",
            "php": "php", "python": "python3", "r": "Rscript", "ruby": "ruby", "scala": "scala", "tcl": "wish",
        ]
        var value = "#!/usr/bin/env " + (names[language.id] ?? "")
        if language.id == "bash" {
            value = language.dialect == 2 ? "#!/usr/bin/env m4" : language.dialect == 1 ? "#!/bin/csh" : "#!/bin/bash"
        }
        if caret == 0 && (names[language.id] != nil || language.id == "bash") { value += eol.bytes }
        return value
    }

    static let defaultTimestamp = #"\$Date:[^\$]+\$ | $Date: %Y/%m/%d %H:%M:%S $"#
    func updateTimestamps(_ spec: String, time: time_t = Darwin.time(nil)) throws {
        let parts = spec.split(separator: "|", maxSplits: 1, omittingEmptySubsequences: false).map {
            $0.trimmingCharacters(in: .whitespaces)
        }
        guard parts.count == 2, !parts[0].isEmpty, !parts[1].isEmpty else {
            throw Failure(tr("Expected a pattern and a date format separated by |.", "请用 | 分隔匹配模式和日期格式。"))
        }
        var seconds = time
        var local = tm()
        var bytes = [CChar](repeating: 0, count: 1024)
        guard localtime_r(&seconds, &local) != nil, strftime(&bytes, bytes.count, parts[1], &local) > 0 else {
            throw Failure(tr("Invalid or oversized date format.", "日期格式无效或过长。"))
        }
        let regex = try NSRegularExpression(pattern: parts[0], options: .anchorsMatchLines)
        let value = NSRegularExpression.escapedTemplate(for: String(cString: bytes))
        transform(selection.isEmpty ? 0..<length : selection) { input in
            regex.stringByReplacingMatches(
                in: input, range: NSRange(location: 0, length: input.utf16.count), withTemplate: value)
        }
    }
}

extension Editor {
    private func closingKeyword(_ text: String) -> String? {
        let word = String(text.prefix { $0.isLetter }).lowercased()
        switch language.id {
        case "bash":
            return language.dialect == 1
                ? ["if": "endif", "switch": "endsw", "foreach": "end", "while": "end"][word]
                : ["if": "fi", "case": "esac", "do": "done"][word]
        case "cmake": return ["if", "function", "macro", "while", "foreach"].contains(word) ? "end\(word)()" : nil
        case "lua": return ["function", "if", "do"].contains(word) ? "end" : nil
        case "ruby": return ["if", "do", "while", "for", "def", "class", "module"].contains(word) ? "end" : nil
        case "julia", "matlab":
            return ["if", "while", "for", "function", "switch", "try", "begin", "struct", "module", "let"].contains(
                word) ? "end" : nil
        case "makefile": return ["if": "endif", "define": "endef", "for": "endfor"][word]
        case "sql":
            if ["begin", "start"].contains(word), text.lowercased().contains("transaction") { return "COMMIT;" }
            return [
                "begin": "END", "if": "END IF;", "while": "END WHILE;", "repeat": "END REPEAT;", "loop": "END LOOP;",
                "for": "END LOOP;", "case": "END CASE;",
            ][word]
        default: return nil
        }
    }
    func indentNewLine() {
        let row = line
        guard row > 0, !readOnly, send(SCI_GETSELECTIONS) == 1 else { return }
        let prev = send(SCI_POSITIONFROMLINE, row - 1)
        let end = send(SCI_GETLINEENDPOSITION, row - 1)
        let first = send(SCI_GETLINEINDENTPOSITION, row - 1)
        let base = slice(prev..<first)
        let trailing = slice(max(first, end - 4)..<end)
        let previous = slice(first..<min(end, first + 256))
        let closing = closingKeyword(previous)
        let brace = trailing.last.flatMap { ["{": "}", "[": "]", "(": ")"][$0] }
        let step = send(SCI_GETUSETABS) != 0 ? "\t" : String(repeating: " ", count: max(1, send(SCI_GETTABWIDTH)))
        var indent = base
        if trailing.hasSuffix("/*") || trailing.hasSuffix("/**") || trailing.hasSuffix("/*!") {
            indent += " * "
        } else if brace != nil || trailing.last == ":" || closing != nil {
            indent += step
        }
        var output = indent
        let start = send(SCI_POSITIONFROMLINE, row)
        let next = send(SCI_GETLINEENDPOSITION, row)
        if let brace, start < next && slice(start..<(start + 1)) == brace {
            output += eol.bytes + base
        } else if let closing, start == next, !prefs.bool(forKey: "noKeywordClose") {
            let nextRow = row + 1
            let hasClosing =
                nextRow < send(SCI_GETLINECOUNT)
                && slice(send(SCI_GETLINEINDENTPOSITION, nextRow)..<send(SCI_GETLINEENDPOSITION, nextRow)).hasPrefix(
                    closing)
            if !hasClosing { output += eol.bytes + base + closing }
        }
        if !output.isEmpty {
            string(SCI_INSERTTEXT, start, output)
            send(SCI_GOTOPOS, start + indent.utf8.count)
        }
    }
    func closePair(_ char: Int32) {
        guard !readOnly, send(SCI_GETSELECTIONS) == 1, caret > 0, !view.content().hasMarkedText() else { return }
        let position = caret
        let next = send(SCI_GETCHARAT, position)
        let prev = position > 1 ? send(SCI_GETCHARAT, position - 2) : 0
        if char == 44 && prefs.bool(forKey: "commaSpace") {
            if next != 32 && next != 9 && next != 10 && next != 13 { insert(" ") }
            return
        }
        if char == 39
            && (prev >= 128 || prev == 95 || (48...57).contains(prev) || (65...90).contains(prev)
                || (97...122).contains(prev) || ["visualbasic", "vbscript"].contains(language.id))
        {
            return
        }
        var pairs: [Int: String] = [40: ")", 91: "]", 123: "}", 34: "\"", 39: "'", 96: "\u{60}"]
        if prefs.bool(forKey: "anglePair") { pairs[60] = ">" }
        guard prev != 92, let end = pairs[Int(char)], !prefs.bool(forKey: "excludePair.\(char)") else { return }
        if [34, 39, 96].contains(char), next == Int(char) { return }
        if next == 95 || (48...57).contains(next) || (65...90).contains(next) || (97...122).contains(next) { return }
        string(SCI_INSERTTEXT, position, end)
    }
}

extension Application {
    func pairingOptions(_ menu: NSMenu) {
        menu.toggle(tr("Close Keyword Blocks", "自动结束关键字块"), "noKeywordClose", inverse: true)
        menu.toggle(tr("Space after Comma", "逗号后添加空格"), "commaSpace")
        menu.toggle(tr("Angle Brackets", "尖括号"), "anglePair")
        for (value, title) in [
            (40, "( )"), (91, "[ ]"), (123, "{ }"), (34, "\" \""), (39, "' '"), (96, "\u{60} \u{60}"),
        ] {
            menu.toggle(title, "excludePair.\(value)", inverse: true)
        }
        let assembly = menu.group(tr("Assembly Line Comment", "汇编行注释"))
        for marker in [";", "#", "//", "@"] {
            assembly.add(marker, check: { (prefs.string(forKey: "asmComment") ?? ";") == marker }) {
                prefs.set(marker, forKey: "asmComment")
            }
        }
    }
}
