import Foundation

extension Language {
    static func variantName(_ id: String) -> String {
        let labels = [
            "javascript.javascript": "JavaScript", "javascript.javascript_jsx": "JavaScript JSX",
            "typescript.typescript": "TypeScript", "typescript.typescript_tsx": "TypeScript TSX",
            "html.web": "HTML", "html.aspx_cs": "ASP.NET (C#)", "html.aspx_vb": "ASP.NET (VB)",
            "html.asp_vbs": "ASP (VBScript)", "html.asp_js": "ASP (JavaScript)",
            "xml.property_list": tr("Property List", "属性列表"), "markdown.markdown_github": "Markdown (GitHub)",
            "markdown.markdown_gitlab": "Markdown (GitLab)", "markdown.markdown_pandoc": "Markdown (Pandoc)",
            "matlab.octave": "Octave", "matlab.scilab": "Scilab", "bash.cshell": "C Shell",
            "bash.bash": "Bash", "visualbasic.vbnet": "VB.NET",
        ]
        return labels[id] ?? id.split(separator: ".").last?.uppercased() ?? id
    }

    mutating func restoreVariant(_ key: String?, dialect value: Int?) {
        if id == "csv", let value, (0...0xffffff).contains(value) {
            dialect = value
        } else if let variant = variants.first(where: { $0.0 == key }) ?? variants.first(where: { $0.1 == value }) {
            variantID = variant.0
            dialect = variant.1
        }
    }

    static func named(_ name: String) -> Language? {
        let key = name.lowercased()
        guard !key.isEmpty else { return nil }
        guard var match = all.first(where: {
            $0.id == key || $0.aliases.contains(key) || $0.extensions.contains(key) || $0.name.lowercased() == key
        }) else { return nil }
        match.restoreVariant(match.variants.first { $0.2.contains("." + key) }?.0, dialect: nil)
        return match
    }

    // Mirror ResolveScheme and Dialect in StyleManager.cpp. Resolve the language first,
    // then select its variant even when a user association supplied the language.
    static func detect(_ url: URL?, prefix: String, theme: Themes.Definition = Themes.definition) -> Language {
        let name = url?.lastPathComponent.lowercased() ?? ""
        let suffix = url?.pathExtension.lowercased() ?? ""
        var ext = suffix
        if let type = specialNames[name] {
            ext = type
        } else if name.hasPrefix("kbuild") || name.hasPrefix("makefile") {
            ext = "mak"
        } else if name.hasPrefix("jamfile") {
            ext = "jam"
        } else if name.hasPrefix("kconfig") || name.hasPrefix("doxyfile") {
            ext = "conf"
        } else if name.hasPrefix("readme") {
            ext = "txt"
        } else if name.hasPrefix(".bash") || name == ".profile" {
            ext = "sh"
        }
        var variant: String?
        var id: String?
        if ext == "m" {
            for line in prefix.split(whereSeparator: \.isNewline) {
                let token = line.drop(while: \.isWhitespace)
                if token.hasPrefix("#!") { continue }
                if token.hasPrefix("#") {
                    if cppKeyword(token, slot: 2) { id = "cpp" }
                    else {
                        id = "matlab"
                        variant = "matlab.octave"
                    }
                } else if token.hasPrefix("@") {
                    id = cppKeyword(token, slot: 3) ? "cpp" : "matlab"
                } else if token.hasPrefix("//") || token.hasPrefix("/*") {
                    id = "cpp"
                } else if token.hasPrefix("(*") {
                    id = "mathematica"
                } else if token.hasPrefix("%") || token.hasPrefix("function") || token.hasPrefix("classdef") {
                    id = "matlab"
                }
                if id != nil { break }
            }
        } else if ext == "r", ["rebol ", "rebol\t", "rebol["].contains(prefix.prefix(6).lowercased()) {
            id = "rebol"
        } else if name.hasPrefix("my") && ["ini", "cnf"].contains(ext) {
            id = "config"
        }
        if id == nil, !ext.isEmpty {
            if let custom = prefs.string(forKey: "ext." + ext), all.contains(where: { $0.id == custom }) {
                id = custom
            } else {
                var index = associations[ext]
                if let extra = theme.extensions[ext], let candidate = all.firstIndex(where: { $0.id == extra }) {
                    index = min(candidate, index ?? candidate)
                }
                if let index { id = all[index].id }
            }
        }
        if id == nil, let index = associations[name] { id = all[index].id }
        if id == nil || id == "config" {
            let first = prefix.prefix(510).drop(while: \.isWhitespace)
            if let interpreter = shebang(prefix) {
                id = interpreter
            } else if first.hasPrefix("<?php") {
                id = "php"
            } else if first.hasPrefix("<"), let next = first.dropFirst().first,
                      next.isLetter || "!?/".contains(next) {
                let tag = first.lowercased()
                id = tag.hasPrefix("<html") || tag.hasPrefix("<!doctype") && tag.contains("html") ? "html" : "xml"
            } else if id == nil {
                id = content(prefix, dotFile: name.hasPrefix("."))
            }
        }
        guard var match = all.first(where: { $0.id == id }) else { return all[0] }
        if match.id == "csv" {
            match.dialect = 0x2200 | (suffix == "tsv" ? 9 : delimiter(prefix))
        } else if match.id == "html" || match.id == "xml" {
            let markup = prefix.lowercased()
            if let start = markup.range(of: "<!doctype")?.upperBound {
                let type = markup[start...].drop(while: \.isWhitespace)
                if type.hasPrefix("html") { variant = "html.web" }
                if type.hasPrefix("schema") { variant = "xml.xsd" }
            }
            if variant == nil, let start = markup.range(of: "<%@")?.upperBound,
               let key = markup[start...].range(of: "language")?.upperBound {
                let value = markup[key...].drop { $0.isWhitespace || "=\"'".contains($0) }
                if value.hasPrefix("vbscript") { variant = "html.asp_vbs" }
                else if value.hasPrefix("vb") { variant = "html.aspx_vb" }
                else if value.hasPrefix("c#") { variant = "html.aspx_cs" }
                else if value.hasPrefix("jscript") || value.hasPrefix("javascript") { variant = "html.asp_js" }
                else if value.hasPrefix("java") { variant = "html.jsp" }
            }
        }
        match.restoreVariant(variant ?? match.variants.first { $0.2.contains("." + suffix) }?.0, dialect: nil)
        return match
    }

    private static let specialNames = [
        "gnumakefile": "mak", "cmakelists.txt": "cmake", "cmakecache.txt": "cmake", "cakefile": "coffee",
        "rakefile": "rb", "podfile": "rb", "steepfile": "rb", "mozconfig": "sh", "apkbuild": "sh",
        "pkgbuild": "sh", "jamroot": "jam", "emakefile": "erl",
    ]
    private static let interpreters = [
        "python": "python", "py": "python", "ipy": "python", "groovy": "groovy", "scala": "scala",
        "rscript": "r", "escript": "erlang", "bash": "bash", "sh": "bash", "dash": "bash", "tcsh": "bash",
        "csh": "bash", "ash": "bash", "zsh": "bash", "ksh": "bash", "perl": "perl", "ruby": "ruby",
        "gawk": "awk", "nawk": "awk", "awk": "awk", "node": "javascript", "nodejs": "javascript",
        "wish": "tcl", "tcl": "tcl", "tclsh": "tcl", "wlua": "lua", "lua": "lua", "php": "php", "swift": "swift",
    ]
    private static func shebang(_ text: String) -> String? {
        guard text.hasPrefix("#!") else { return nil }
        let line = text.dropFirst(2).prefix { !$0.isNewline }
        for part in line.split(whereSeparator: \.isWhitespace) where !part.hasPrefix("-") {
            let exe = part.split(whereSeparator: { $0 == "/" || $0 == "\\" }).last ?? part
            if exe == "env" || exe == "winpty" { continue }
            return interpreters[exe.prefix(while: \.isLetter).lowercased()]
        }
        return nil
    }

    private static func cppKeyword(_ line: Substring, slot: Int) -> Bool {
        let word = line.dropFirst().drop(while: \.isWhitespace).prefix { $0.isLetter || $0 == "_" }
        guard !word.isEmpty, let cpp = all.first(where: { $0.id == "cpp" }),
              let list = cpp.keywords.first(where: { $0.0 & 255 == slot }) else { return false }
        return list.1.split(separator: " ").contains(word)
    }

    private static func content(_ text: String, dotFile: Bool) -> String? {
        var cpp = 0, comments = 0
        var ini = false, json = false, other = false, begin = false, end = false
        let script = text.hasPrefix("#!")
        for line in text.split(whereSeparator: \.isNewline) {
            if line.hasPrefix("[") { ini = true; continue }
            if line.hasPrefix("---") && line.dropFirst(3).first?.isWhitespace != false { return "yaml" }
            let token = line.drop(while: \.isWhitespace)
            switch token.first {
            case "#":
                if token.hasPrefix("#!") && script { continue }
                if cppKeyword(token, slot: 2) { cpp += 1 } else { comments += 1 }
            case "/":
                if token.hasPrefix("//") || token.hasPrefix("/*") {
                    if comments == 0 { return "cpp" }
                    cpp += 1
                }
            case "{", "}", "[": json = true
            case "\"": json = json || ini
            case nil: continue
            default:
                other = true
                let word = token.prefix { !$0.isWhitespace }
                if word == "if" || word == "do" { begin = true }
                if word == "fi" || word == "done" { end = true }
            }
        }
        if cpp > comments && !script && !dotFile { return "cpp" }
        if comments > 0 { return script || begin && end ? "bash" : "config" }
        if json && !other { return "json" }
        if ini { return "ini" }
        if dotFile { return "config" }
        return json ? "cpp" : nil
    }

    static func delimiter(_ text: String) -> Int {
        var rows = [[Int](repeating: 0, count: 128), [Int](repeating: 0, count: 128)]
        var row = 0, cr = false
        for byte in text.utf8 {
            if byte == 10 || byte == 13 {
                if !(cr && byte == 10) { row += 1 }
                if row == 2 { break }
            } else if byte < 128 { rows[row][Int(byte)] += 1 }
            cr = byte == 13
        }
        var best = 44, score = 0, fallback = 44, total = 0
        for value in [59, 124, 9, 44] {
            let a = rows[0][value], b = rows[1][value]
            if min(a, b) > score && min(a, b) >= 4 * abs(a - b) { best = value; score = min(a, b) }
            if a + b > total { fallback = value; total = a + b }
        }
        return score > 0 ? best : fallback
    }
}


extension Editor {
    func detectLanguage(_ url: URL?) -> Language {
        // Match the Windows 4000-byte sniff buffer, including its spare terminators.
        let prefix = slice(0..<min(3998, length))
        var result = Language.detect(url, prefix: prefix, theme: localTheme?.definition ?? Themes.definition)
        if result.id == "csv", url?.pathExtension.lowercased() != "tsv", length > 3998 {
            let end = send(SCI_GETLINECOUNT) > 2 ? send(SCI_POSITIONFROMLINE, 2) : length
            if end > 3998 { result.dialect = 0x2200 | Language.delimiter(slice(0..<end)) }
        }
        return result
    }
}
