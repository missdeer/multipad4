import AppKit
import PDFKit

func check(_ condition: @autoclosure () throws -> Bool, _ message: String = #function, line: Int = #line) throws {
    if try !condition() { throw Failure("\(line) \(message)") }
}

@main enum Tests {
    static func main() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: root) }
        let file = root.appendingPathComponent("测试.swift")
        if CommandLine.arguments.contains("files") {
            try files(file)
        } else {
            _ = NSApplication.shared
            if CommandLine.arguments.contains("print") {
                try printing()
            } else if CommandLine.arguments.contains("windows") {
                try windows(file)
            } else if CommandLine.arguments.contains("tools") {
                try tools(file)
            } else if CommandLine.arguments.contains("large") {
                try large(file)
            } else {
                try editor(file)
                try query()
            }
        }
    }

    static func printing() throws {
        let editor = Editor()
        let lines = (1...80).map { "let value\($0) = \"甲😀\"" }.joined(separator: "\r\n")
        editor.load(try FileText(Data(lines.utf8)), url: URL(fileURLWithPath: "test.swift"))
        editor.select(0..<3)
        let selected = PrintPages(editor: editor, title: "test.swift", selection: true, settings: PrintSettings())
        try selected.paginate(size: NSSize(width: 320, height: 180))
        try check(selected.storage.string == "let" && selected.pages == 1)
        let pages = PrintPages(editor: editor, title: "test.swift", selection: false, settings: PrintSettings())
        try pages.paginate(size: NSSize(width: 320, height: 180))
        try check(pages.pages > 1 && pages.storage.string == lines)
        let url = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString + ".pdf")
        defer { try? FileManager.default.removeItem(at: url) }
        let info = NSPrintInfo.shared.copy() as! NSPrintInfo
        info.paperSize = NSSize(width: 360, height: 220)
        info.leftMargin = 20
        info.rightMargin = 20
        info.topMargin = 20
        info.bottomMargin = 20
        info.jobDisposition = .save
        info.dictionary()[NSPrintInfo.AttributeKey.jobSavingURL] = url
        let op = NSPrintOperation(view: pages, printInfo: info)
        op.showsPrintPanel = false
        op.showsProgressPanel = false
        try check(op.run())
        let pdf = try Data(contentsOf: url)
        let document = CGPDFDocument(CGDataProvider(data: pdf as CFData)!)
        try check(
            document?.numberOfPages == pages.pages && pages.pages > 1,
            "PDF pages \(document?.numberOfPages ?? 0) / \(pages.pages)")
        let rendered = PDFDocument(data: pdf)
        try check(rendered?.page(at: 0)?.string?.contains("value1 ") == true)
        try check(rendered?.page(at: pages.pages - 1)?.string?.contains("value80 ") == true)
        try check(editor.selected == "let" && !editor.dirty)
        if let path = ProcessInfo.processInfo.environment["MULTIPAD4_SCREENSHOT"] {
            try (pdf as Data).write(to: URL(fileURLWithPath: path + "-print.pdf"))
        }
    }
    static func files(_ file: URL) throws {
        let parent = file.deletingLastPathComponent()
        let bundle = parent.appendingPathComponent("Test.app")
        let alternate = parent.appendingPathComponent("alternate.plist")
        let environment = ["MULTIPAD4_SETTINGS": alternate.path]
        let ordinary = Profile(bundle: bundle, applicationSupport: parent, environment: environment)
        try check(ordinary.file?.path == alternate.path)
        try Data().write(to: parent.appendingPathComponent(".portable"))
        let portable = Profile(bundle: bundle, applicationSupport: parent, environment: environment)
        try check(portable.directory.lastPathComponent == "data")
        let first = Preferences(portable.file)
        first.set("dark", forKey: "theme")
        first.set("quartz", forKey: "renderer")
        first.set(12, forKey: "font")
        try first.save()
        let other = Preferences(portable.file)
        try check(other.string(forKey: "theme") == "dark" && other.integer(forKey: "font") == 12)
        try check(RenderingTechnology.initial(preferences: other, environment: [:]) == .quartz)
        other.set("metal", forKey: "renderer")
        try check(RenderingTechnology.initial(preferences: other, environment: ["MULTIPAD4_RENDERER": "quartz"]) == .quartz)
        try check(other.string(forKey: "renderer") == "metal")
        other.set(20, forKey: "font")
        try other.save()
        first.set(2, forKey: "font")
        try check((try? first.save()) == nil)
        try check(Preferences(portable.file).integer(forKey: "font") == 20)

        for n in 0...130 {
            let prefix = String(repeating: "x", count: n)
            try check(EOL.detect(prefix) == .lf)
            try check(EOL.detect(prefix + "\r") == .cr)
            try check(EOL.detect(prefix + "\r\n\n\n") == .lf)
            try check(EOL.detect(prefix + "\n\r\n") == .crlf)
            try check(EOL.detect(prefix + "\r中\n") == .cr)
        }
        // Exactly one extra zero per eight bytes does not trigger UTF-16 detection.
        for n in [1, 4, 5, 512] {
            let bytes = Data(String(repeating: "a\0bcdefg", count: n).utf8)
            try check(try FileText(bytes).codec == .utf8)
        }
        for n in [2, 7, 8, 15, 16, 17, 31, 32, 33, 2047, 2048, 2049] {
            let text = String(repeating: "A", count: n) + "中😄"
            for codec in [Codec.unicode[4], Codec.unicode[5]] {
                let bytes = try codec.encode(text)
                let slice = (Data([0xcc]) + bytes).dropFirst()
                let decoded = try FileText(slice)
                try check(decoded.codec == codec && decoded.text == text, "UTF-16 sample \(n) \(codec.name)")
            }
        }
        let sample = "甲😄\r\nabc\n\0尾\r"
        for codec in Codec.unicode {
            try saveFile(sample, to: file, codec: codec)
            let data = try Data(contentsOf: file)
            let opened = try FileText(data, as: codec)
            try check(opened.text == sample && opened.codec == codec, codec.name)
            try check(try FileText(data).text == sample, "detect \(codec.name)")
            try check(EOL.detect(opened.text) == .crlf)
            try check(try codec.encode(opened.text) == data)
        }
        let candidates = try String(
            contentsOf: Bundle.main.url(forResource: "Codecs", withExtension: "csv")!, encoding: .utf8)
        let missing = candidates.split(separator: "\n").map { String($0.split(separator: ",")[0]) }.filter {
            Codec.named("CP" + $0) == nil
        }
        print("Available codecs", Codec.all.count, "unsupported code pages", missing)
        try check(missing.isEmpty, "Missing pages: " + missing.joined(separator: ","))
        for (number, input, scalar) in [
            ("720", [0x9f], "ا"), ("1140", [0x9f], "€"), ("38598", [0xe0], "א"), ("20000", [0xc4, 0xe3], "中"),
            ("38596", [0xc7], "ا"),
        ] {
            let bytes = Data(input.map { UInt8($0) })
            let codec = Codec.named("CP" + number)
            try check(try codec?.decode(bytes) == scalar, number)
            try check(try codec?.encode(scalar) == bytes, number)
        }
        for codec in Codec.all {
            let sample = "abc def 0123"
            try check(try codec.decode(codec.encode(sample)) == sample, codec.name)
        }
        try check(try Codec.named("CP936")?.decode(Data([0xd6, 0xd0, 0xce, 0xc4])) == "中文")
        try check(try Codec.named("CP932")?.decode(Data([0x82, 0xa0])) == "あ")
        let declared = Data("# coding: latin1\n".utf8) + Data([0xe9])
        try check(try FileText(declared).text.hasSuffix("é"))
        let invalid = Data([0xff, 0x80, 0, 0x41, 10])
        try check((try? FileText(invalid, as: .utf8)) == nil)
        try check((try? FileText(Data([255, 254, 1]))) == nil)
        try check((try? FileText(Data([255, 254, 0, 216]))) == nil)
        try check((try? FileText(Data([239, 187, 191, 255]))) == nil)
        let latin = try FileText(invalid)
        try check(latin.codec == .latin)
        try check(try latin.codec.encode(latin.text) == invalid)
        try invalid.write(to: file)
        try check((try? saveFile("中文", to: file, codec: .latin)) == nil)
        try check(try Data(contentsOf: file) == invalid)
        let backup = file.appendingPathExtension("bak")
        try FileManager.default.createDirectory(at: backup, withIntermediateDirectories: true)
        try check((try? saveFile("new", to: file, codec: .utf8, backup: true)) == nil)
        try check(try Data(contentsOf: file) == invalid)
        try FileManager.default.removeItem(at: backup)
        try FileManager.default.setAttributes([.posixPermissions: 0o751], ofItemAtPath: file.path)
        try saveFile("new", to: file, codec: .utf8, backup: true)
        let mode = try FileManager.default.attributesOfItem(atPath: file.path)[.posixPermissions] as? NSNumber
        try check(mode?.intValue == 0o751)
        try check(try Data(contentsOf: file.appendingPathExtension("bak")) == invalid)
    }

    static func languageStyles() throws {
        func detect(_ path: String, _ text: String = "") -> Language {
            Language.detect(URL(fileURLWithPath: path), prefix: text)
        }
        for (path, text, expected) in [
            ("GNUmakefile", "", "makefile"), ("Makefile.local", "", "makefile"), ("CMakeCache.txt", "", "cmake"),
            ("Podfile", "", "ruby"), (".bashrc", "", "bash"), ("script", "#!/usr/bin/env node", "javascript"),
            ("run", "#!/bin/zsh", "bash"), ("a.m", "#import <Foundation/Foundation.h>", "cpp"),
            ("b.m", "function result = test()", "matlab"), ("c.m", "(* test *)", "mathematica"),
            ("test.r", "REBOL []", "rebol"), ("data", "{\"a\":1}", "json"), ("page", "<!DOCTYPE html>", "html"),
            ("config", "[section]\nkey=value", "ini"), ("a.conf", "<?xml version='1.0'?>", "xml"),
        ] {
            try check(detect(path, text).id == expected, "\(path) should use \(expected)")
        }
        try check(Language.named("C++")?.id == "cpp" && Language.named("shell")?.id == "bash")
        try check(detect("x.m", "# octave").variantID == "matlab.octave")
        try check(detect("x.aspx", "<%@ Page Language=\"VB\" %>").variantID == "html.aspx_vb")
        try check(detect("a.csv", "a;b;c\r\n1;2;3\r\n").dialect == 0x223b)
        try check(detect("a.tsv").dialect == 0x2209)
        var xml = detect("a.xml")
        let plist = detect("a.plist")
        try check(xml.dialect == plist.dialect && xml.variantID != plist.variantID)
        xml.restoreVariant(plist.variantID, dialect: plist.dialect)
        try check(xml.variantID == "xml.property_list")
        let editor = Editor()
        let custom = try Themes.decode(Data("""
            <theme version="1">
              <style id="editor.default" fg="FFFFFF" bg="141414" size="16" font="Menlo"/>
              <style id="cpp.default" fg="EFEFEF" />
              <style id="cpp.comment" fg="102030" bg="334455" size="20" decorations="3"/>
              <style id="cpp.comment.line" fg="112233" clear="size,decorations"/>
              <style id="cpp.string" fg="556677"/>
              <style id="editor.selection" fg="123456" bg="789ABC"/>
              <style id="editor.caret" fg="112233"/>
              <style id="global.link" legacy="fore:#ABCDEF; underline"/>
              <style id="javascript.keyword" fg="13579B"/>
              <style id="css.property" fg="2468AC"/>
              <style id="html.htmltag" fg="112244"/>
            </theme>
            """.utf8))
        editor.setLanguage(detect("a.cpp"))
        editor.highlightCurrentLine = false
        editor.applyStyles(custom)
        try check(!editor.highlightCurrentLine && editor.send(SCI_GETELEMENTISSET, Int(SC_ELEMENT_CARET_LINE_BACK)) == 0)
        try check(editor.send(SCI_STYLEGETFORE, 0) == 0xefefef && editor.send(SCI_STYLEGETFORE, 100) == 0xefefef)
        try check(editor.send(SCI_STYLEGETFORE, Int(STYLE_LINENUMBER)) == 0xa0a0a0)
        try check(editor.send(SCI_STYLEGETSIZE, Int(STYLE_LINENUMBER)) == 14)
        try check(editor.send(SCI_STYLEGETFORE, Int(STYLE_LINK)) == 0xefcdab)
        try check(editor.send(SCI_GETELEMENTCOLOUR, Int(SC_ELEMENT_CARET)) & 0xffffff == 0x332211)
        try check(editor.send(SCI_GETELEMENTCOLOUR, Int(SC_ELEMENT_SELECTION_TEXT)) & 0xffffff == 0x563412)
        try check(editor.send(SCI_STYLEGETFORE, 8) == 0x50b000 && editor.send(SCI_STYLEGETFORE, 50) == 0x50b000)
        try check(editor.send(SCI_STYLEGETFORE, 1) == 0x302010 && editor.send(SCI_STYLEGETSIZE, 1) == 20)
        try check(editor.send(SCI_STYLEGETFORE, 2) == 0x332211 && editor.send(SCI_STYLEGETSIZE, 2) == 16)
        try check(editor.send(SCI_STYLEGETBACK, 2) == 0x554433 && editor.send(SCI_STYLEGETBOLD, 2) == 0)
        try check(editor.send(SCI_STYLEGETFORE, 17) == 0x776655)
        var edits = LanguageOverride()
        edits.styles["cpp.comment"] = StyleOverride(foreground: 0x987654)
        edits.styles["cpp.comment.line"] = StyleOverride(foreground: 0xabcdef)
        editor.localStyles["cpp"] = edits
        editor.applyStyles(custom)
        try check(editor.send(SCI_STYLEGETFORE, 1) == 0x987654 && editor.send(SCI_STYLEGETFORE, 2) == 0xabcdef)
        editor.applyStyles(Themes.Definition())
        try check(editor.send(SCI_GETELEMENTISSET, Int(SC_ELEMENT_SELECTION_TEXT)) == 0)
        try check(editor.send(SCI_STYLEGETFORE, Int(STYLE_LINENUMBER)) == 0xaf912b)
        let markup = "<script>const answer = 42;</script>\n<style>p { color: red; }</style>"
        try editor.load(FileText(Data(markup.utf8)), url: URL(fileURLWithPath: "sample.html"))
        let js = Int(MPJavaScriptOffset) + Int(SCE_JS_WORD)
        let css = Int(MPCSSOffset) + Int(SCE_CSS_PROPERTY)
        try check(editor.send(SCI_GETSTYLEINDEXAT, 8) == js)
        for ext in ["html", "xml", "php"] {
            editor.setLanguage(detect("a." + ext))
            editor.applyStyles(custom)
            try check(editor.send(SCI_STYLEGETFORE, js) == 0x9b5713, ext)
            try check(editor.send(SCI_STYLEGETFORE, css) == 0xac6824, ext)
        }
        editor.setLanguage(detect("a.md"))
        editor.applyStyles(custom)
        try check(editor.send(SCI_STYLEGETFORE, Int(SCE_H_TAG)) == 0x442211)
        try check(editor.send(SCI_STYLEGETSTRIKE, 69) == 1)
        try check(editor.text == markup && !editor.dirty)
        let longRow = String(repeating: "z", count: 4500) + "|b|c\n1|2|3"
        try editor.load(FileText(Data(longRow.utf8)), url: URL(fileURLWithPath: "sample.csv"))
        try check(editor.language.dialect == 0x227c)
        var local = LanguageOverride()
        local.styles["editor.selection"] = StyleOverride(background: 0x101112)
        local.styles["global.currentline"] = StyleOverride(background: 0x203040)
        editor.localStyles["global"] = local
        editor.highlightCurrentLine = true
        editor.applyStyles(custom)
        try check(editor.send(SCI_GETELEMENTCOLOUR, Int(SC_ELEMENT_SELECTION_BACK)) & 0xffffff == 0x101112)
        try check(editor.send(SCI_GETELEMENTCOLOUR, Int(SC_ELEMENT_CARET_LINE_BACK)) & 0xffffff == 0x203040)
        let theme = try Themes.decode(Data("""
            <theme version="1"><extensions language="cpp">mycode</extensions>
            <keywords language="cpp" slot="0" mode="append">localKeyword</keywords></theme>
            """.utf8))
        editor.localTheme = Themes.Selection(name: "local", definition: theme)
        try editor.load(FileText(Data("localKeyword".utf8)), url: URL(fileURLWithPath: "a.mycode"))
        try check(editor.language.id == "cpp" && editor.send(SCI_GETSTYLEINDEXAT, 0) == 8)
        editor.localTheme = nil
        editor.refreshTheme()
        try check(editor.send(SCI_GETSTYLEINDEXAT, 0) != 8 && !editor.dirty)
    }

    static func editor(_ file: URL) throws {
        try languageStyles()
        try check(Language.all.count == 89, "\(Language.all.count) languages")
        try check(Themes.urls.count == 24)
        for url in Themes.urls { try check(try !Themes.parse(Data(contentsOf: url)).isEmpty, url.lastPathComponent) }
        try check((try? Themes.parse(Data("<not-a-theme/>".utf8))) == nil)
        let launch = try LaunchOptions(["-g:2,3", "-e", "UTF-8", "-ro", "-s", "python", "-lf", file.path])
        try check(launch.source == .utf8 && launch.readOnly && launch.eol == .lf && launch.paths[0].path == file.path)
        let a = Editor()
        let b = Editor()
        let mode = Data("# -*- mode: python; tab-width: 8; indent-tabs-mode: nil -*-".utf8)
        b.load(try FileText(mode))
        try check(b.language.id == "python" && b.send(SCI_GETTABWIDTH) == 8 && b.send(SCI_GETUSETABS) == 0)
        try check(Language.detect(URL(fileURLWithPath: "view.tsx"), prefix: "").dialect == 3)
        let text = "let 甲 = \"😀\"\r\n\0"
        a.load(try FileText(Data(text.utf8)), url: file)
        b.load(try FileText(Data("other".utf8)))
        try check(a.language.id == "swift")
        try check(a.text == text && a.eol == .crlf)
        try check(a.send(SCI_GETSTYLEINDEXAT, 0) == 22, "Swift keyword style \(a.send(SCI_GETSTYLEINDEXAT, 0))")
        try check(a.send(SCI_GETZOOM) == 100 && b.send(SCI_GETZOOM) == 100)
        a.send(SCI_SETZOOM, 175)
        try check(a.send(SCI_GETZOOM) == 175 && b.send(SCI_GETZOOM) == 100)
        a.send(SCI_SETZOOM, 100)
        a.highlightCurrentLine = false
        try check(!a.highlightCurrentLine && b.highlightCurrentLine)
        a.highlightCurrentLine = true
        try check(a.send(SCI_GETELEMENTCOLOUR, Int(SC_ELEMENT_SELECTION_BACK)) >> 24 & 255 == 95)
        try check(a.send(SCI_STYLEGETSIZE, Int(STYLE_DEFAULT)) > 0)
        let originalColor = a.send(SCI_STYLEGETFORE, 22)
        var overrides = LanguageOverride()
        overrides.styles["swift.keyword"] = StyleOverride(foreground: 0x123456, size: 18, bold: true)
        a.preview(overrides)
        a.applyStyles()
        try check(a.send(SCI_STYLEGETFORE, 22) == 0x123456 && a.send(SCI_STYLEGETSIZE, 22) == 18)
        try check(b.send(SCI_STYLEGETFORE, 22) != 0x123456 && !a.dirty)
        a.preview(nil)
        try check(a.send(SCI_STYLEGETFORE, 22) == originalColor && a.text == text && !a.dirty)
        a.replace(4..<7, with: "乙")
        a.toggleBookmark(0)
        try check(a.selected == "乙" && a.dirty && !b.dirty)
        try check(b.send(SCI_MARKERGET, 0) == 0 && b.send(SCI_CANUNDO) == 0)
        b.replace(0..<5, with: "edited")
        a.send(SCI_UNDO)
        try check(a.text == text && !a.dirty && b.text == "edited")
        let links = "https://example.org/a name@example.org"
        b.load(try FileText(Data(links.utf8)))
        for pos in [0, 24] {
            try check(b.send(SCI_INDICATORVALUEAT, Int(INDICATOR_LINK), pos) != 0, "Link at \(pos)")
        }
        b.replace(0..<5, with: "other")
        b.send(SCI_COLOURISE, 0, -1)
        try check(a.send(SCI_INDICATORVALUEAT, Int(INDICATOR_LINK), 0) == 0)
        let columns = "MultiPad4 shared editor\n中文输入与拖选检查\n"
        b.load(try FileText(Data(columns.utf8)))
        let second = b.send(SCI_POSITIONFROMLINE, 1)
        b.select(second..<(second + 12))
        try check(b.selected == "中文输入" && b.send(SCI_GETCOLUMN, b.caret) == 4)
        try check(b.send(SCI_GETCOLUMN, b.length) == 0 && b.send(SCI_FINDCOLUMN, 1, 4) == b.caret)
        let ime = Editor()
        ime.load(try FileText(Data("😄".utf8)))
        ime.send(SCI_GOTOPOS, ime.length)
        let client = ime.view.content()!
        let unchanged = NSRange(location: NSNotFound, length: 0)
        client.setMarkedText("zh", selectedRange: NSRange(location: 2, length: 0), replacementRange: unchanged)
        try check(client.hasMarkedText() && ime.text == "😄zh" && a.text == text)
        client.setMarkedText("中", selectedRange: NSRange(location: 1, length: 0), replacementRange: unchanged)
        client.unmarkText()
        try check(!client.hasMarkedText() && ime.text == "😄中" && ime.caret == 7)
        ime.send(SCI_UNDO)
        try check(ime.text == "😄" && !ime.dirty)
        b.load(try FileText(Data("A😄B甲".utf8)))
        b.send(SCI_SETSEARCHFLAGS, Int(SCFIND_REGEXP | SCFIND_CXX11REGEX))
        b.send(SCI_SETTARGETRANGE, 0, b.length)
        try check(b.string(SCI_SEARCHINTARGET, 3, "A.B") == 0 && b.send(SCI_GETTARGETEND) == 6)
        let pair = "(" + String(repeating: "甲😄", count: 10000) + ")"
        b.load(try FileText(Data(pair.utf8)))
        try check(b.send(SCI_BRACEMATCH, 0, -1) == b.length - 1)
        try check(b.send(SCI_BRACEMATCH, b.length - 1, -1) == 0)
        try check(b.send(SCI_COUNTCODEUNITS, 0, b.length) == pair.utf16.count)
        b.load(try FileText(Data("other".utf8)))
        for language in Language.all {
            b.setLanguage(language)
            b.send(SCI_COLOURISE, 0, -1)
            try check(b.send(SCI_GETLEXER) == language.lexer, language.name)
        }
    }

    static func tools(_ file: URL) throws {
        // Like blame on an untracked file, this exits without consuming a large snapshot.
        var finished = false
        execute("/usr/bin/true", [], dir: nil, input: Data(repeating: 65, count: 1024 * 1024)) { _ in
            finished = true
        }
        let deadline = Date().addingTimeInterval(4)
        while !finished && Date() < deadline {
            RunLoop.main.run(until: Date().addingTimeInterval(0.05))
        }
        try check(finished, "Child process closed stdin early")

        let completion = Editor()
        completion.load(try FileText(Data("😄abc\nword".utf8)))
        completion.send(SCI_GOTOPOS, completion.length)
        let edit: [String: Any] = [
            "range": ["start": ["line": 0, "character": 2], "end": ["line": 0, "character": 5]], "newText": "长",
        ]
        completion.applyServerEdits([edit], primary: (8..<12, "value"))
        try check(completion.text == "😄长\nvalue" && completion.caret == completion.length)
        completion.send(SCI_UNDO)
        try check(!completion.dirty)
        completion.applyServerEdits([edit, edit])
        try check(!completion.dirty)
        let theme = """
            <theme version="1">
              <style id="cpp.keyword" fg="FF0000" size="16" decorations="3" />
              <keywords language="cpp" slot="0" mode="append">new_type</keywords>
              <extensions language="cpp">mycpp;morecpp</extensions>
            </theme>
            """
        let palette = try Themes.decode(Data(theme.utf8))
        try check(palette.styles["cpp.keyword"]?.fg == 255 && palette.extensions["mycpp"] == "cpp")
        try check(palette.words["cpp"]?[0]?.value == "new_type")
        for invalid in [
            "<style id='cpp.keyword' foreground='123456'/>", "<style id='cpp.keyword' size='-1'/>",
            "<style id='cpp.keyword' clear='bogus'/>", "<keywords language='cpp' slot='15'>bad</keywords>",
            "<style id='cpp.keyword'/><style id='cpp.keyword'/>", "<extensions language='cpp'>bad/path</extensions>",
        ] {
            let sample = "<theme version='1'>" + invalid + "</theme>"
            try check((try? Themes.decode(Data(sample.utf8))) == nil)
        }
        let overrides = file.appendingPathExtension("xml")
        let xml = """
            <language-overrides version="1">
              <language id="cpp"><extensions>hpp;custom</extensions>
                <field name="defaultTabWidth" value="2"/>
                <slot index="0" mode="append">project_keyword</slot>
              </language>
            </language-overrides>
            """
        try Data(xml.utf8).write(to: overrides)
        let merged = try Configuration.merged(Language.defaults, files: [overrides])
        let cpp = merged.first { $0.id == "cpp" }!
        try check(cpp.width == 2 && cpp.extensions == ["hpp", "custom"])
        let configured = Editor()
        configured.load(try FileText(Data("project_keyword value".utf8)))
        configured.setLanguage(cpp)
        configured.send(SCI_COLOURISE, 0, -1)
        try check(configured.send(SCI_GETSTYLEINDEXAT, 0) == 8 && configured.send(SCI_GETTABWIDTH) == 2)
        try Data(xml.replacingOccurrences(of: "defaultTabWidth", with: "iLexer").utf8).write(to: overrides)
        try check((try? Configuration.merged(merged, files: [overrides])) == nil)
        try check(configured.send(SCI_GETTABWIDTH) == 2 && !configured.dirty)
        try check((try? Configuration.root(Data("<!DOCTYPE theme><theme version='1'/>".utf8), tag: "theme")) == nil)
        let code = Editor()
        code.load(try FileText(Data("abc\r\ndef".utf8)), url: file.appendingPathExtension("py"))
        try check(code.shebang() == "#!/usr/bin/env python3\r\n")
        code.send(SCI_SELECTALL)
        code.toggleComment(block: true)
        try check(code.text == "# abc\r\n# def")
        code.toggleComment(block: false)
        try check(code.text == "abc\r\ndef")
        code.load(try FileText(Data("abc".utf8)), url: file.appendingPathExtension("lua"))
        code.toggleComment(block: true)
        try check(code.text == "--[[abc--]]")
        code.toggleComment(block: true)
        try check(code.text == "abc")
        code.load(try FileText(Data("$Date: old $\n$Date: keep $".utf8)))
        code.select(0..<12)
        try code.updateTimestamps(Editor.defaultTimestamp, time: 1_700_000_000)
        try check(code.text.hasPrefix("$Date: 2023/11/") && code.text.hasSuffix("$Date: keep $"))
        code.send(SCI_UNDO)
        try check(!code.dirty)
        let hash = "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        let asset = MacRelease.Asset(
            name: "MultiPad4-macos.zip",
            browser_download_url: "https://github.com/missdeer/multipad4/releases/download/v1.1/MultiPad4-macos.zip",
            digest: hash)
        let release = MacRelease(tag_name: "v1.1", draft: false, prerelease: false, assets: [asset])
        try check(release.package(current: "1.0.9", arch: "arm64") != nil)
        try check(release.package(current: "1.1.0", arch: "arm64") == nil)
        try check(MacRelease.version("v1.0.0-rc") == nil)
        try Data("abc".utf8).write(to: file)
        try MacRelease.verify(asset, file: file)
        try Data("bad".utf8).write(to: file)
        try check((try? MacRelease.verify(asset, file: file)) == nil)

        let e = Editor()
        for (ext, text, expected) in [
            ("js", "let foo = \"中 文\"; /* comment */ foo++;", "let foo=\"中 文\";foo++;"),
            ("css", "p { color: red; }", "p{color:red;}"),
            ("json", "{ \"a\": [1, 2] }", "{\"a\":[1,2]}"),
        ] {
            e.load(try FileText(Data(text.utf8)), url: file.appendingPathExtension(ext))
            e.formatWeb(pretty: false)
            try check(e.text == expected, "\(ext) => \(e.text)")
            e.send(SCI_UNDO)
            try check(e.text == text)
            e.formatWeb(pretty: true)
            try check(e.text.contains("\n"), e.text)
        }
        try check(Transliteration.hangul("韓國漢字") == "한국한자")
        try check(Transliteration.decompose("한é").unicodeScalars.count == 4)
        let path = SelectedPath("src/a.swift:14:6", base: URL(fileURLWithPath: "/tmp", isDirectory: true))
        try check(path?.url.lastPathComponent == "a.swift" && path?.line == 14 && path?.column == 6)
        let folder = file.deletingLastPathComponent().appendingPathComponent("sources", isDirectory: true)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let source = folder.appendingPathComponent("main.swift")
        try Data().write(to: source)
        try FileManager.default.createDirectory(
            at: folder.appendingPathComponent("nested"), withIntermediateDirectories: true)
        var value = ProjectLibrary()
        value.current.add(folder, folder: true)
        value.current.add(folder, folder: true)
        try check(value.current.members.count == 1 && value.current.contains(source))
        try check(!value.current.contains(folder.appendingPathComponent("nested/a")))
        try check(try value.current.files().map(\.lastPathComponent) == ["main.swift"])
        let swiftOnly = try DirectoryEntry.list(folder, pattern: "*.swift", sort: 0, reversed: false, hidden: false)
        try check(swiftOnly.map { $0.url.lastPathComponent } == ["nested", "main.swift"])
        let none = try DirectoryEntry.list(folder, pattern: "*.txt", sort: 0, reversed: false, hidden: false)
        try check(none.count == 1 && none.first?.folder == true)
        let tabs = TabSettings(family: "Menlo", size: 14, width: 80, fixed: true)
        let title = tabs.label("a long document name.swift")
        try check(title?.string.hasSuffix("…") == true && (title?.size().width ?? 0) <= 80)
        let library = folder.deletingLastPathComponent().appendingPathComponent("test.mp4projects")
            .resolvingSymlinksInPath()
        let data = try value.save(to: library, expected: nil)
        try check(try ProjectLibrary.decode(data, at: library) == value)
        try Data("other".utf8).write(to: library)
        try check((try? value.save(to: library, expected: data)) == nil)
        try check(try Data(contentsOf: library) == Data("other".utf8))
        value.projects.append(value.current)
        try check((try? value.validate()) == nil)
    }

    static func large(_ path: URL) throws {
        let prefix = String(repeating: "甲", count: 21845) + "\r\n"
        let text = prefix + String(repeating: "abc😀def\n", count: 44000) + "LAST"
        let original = Data([239, 187, 191]) + Data(text.utf8)
        try original.write(to: path)
        let large = try LargeFile(path)
        let e = Editor()
        try large.display(e, at: 0)
        try check(e.length <= LargeFile.window && large.store.lineStart(1) == prefix.utf8.count)
        e.send(SCI_GOTOPOS, e.length)
        try check(try large.scroll(e, forward: true, keyboard: true))
        try check(large.region.lowerBound > 0)
        e.send(SCI_GOTOPOS, 0)
        try check(try large.scroll(e, forward: false, keyboard: true))
        try large.display(e, at: 0)
        e.insert("BEGIN")
        try check(try large.find(e, needle: "LAST", previous: false))
        try check(e.selected == "LAST")
        e.insert("END")
        try large.flush(e)
        try check(large.store.modified)
        try check(large.store.moveHistory(true) >= 0)
        try check(large.store.moveHistory(false) >= 0)
        let copy = path.appendingPathExtension("copy")
        try large.store.save(copy, copy: true)
        let expected = Data([239, 187, 191]) + Data(("BEGIN" + text.dropLast(4) + "END").utf8)
        try check(try Data(contentsOf: copy) == expected)
        try check(try Data(contentsOf: path) == original)
        try large.store.save(path, copy: false)
        try check(!large.store.modified)
        try check(try Data(contentsOf: path) == expected)
        let hits = NSMutableArray()
        let total = try large.store.scan(Data("BEGIN".utf8), replacement: Data("B".utf8), hits: hits)
        try check(total.intValue == 1 && large.store.length == expected.count - 7)
        try check(large.store.moveHistory(true) >= 0 && !large.store.modified)
        let detached = try LargeFile(path)
        let protected = path.appendingPathExtension("protected")
        try Data("protected".utf8).write(to: protected)
        let stream = try FileHandle(forWritingTo: path)
        try stream.truncate(atOffset: 1)
        try stream.close()
        try check((try? detached.store.save(protected, copy: true)) == nil)
        try check(try Data(contentsOf: protected) == Data("protected".utf8))
        let edge = path.appendingPathExtension("edge")
        let boundary = Data(String(repeating: "a", count: 1_048_575).utf8) + Data("XYZXYZ".utf8)
        try boundary.write(to: edge)
        let second = try LargeFile(edge)
        try check(try second.store.scan(Data("XYZ".utf8), replacement: Data("😄".utf8), hits: nil).intValue == 2)
        try check(try second.store.read(NSRange(location: 1_048_575, length: 8)) == Data("😄😄".utf8))
        for codec in Codec.unicode.dropFirst(2) {
            let input =
                String(repeating: "a", count: 32767) + "\r\n" + String(repeating: "b", count: 32766) + "😄"
                + String(repeating: "测试\r\n", count: 60000) + "末尾"
            let encoded = try codec.encode(input)
            let source = path.appendingPathExtension("utf16")
            try encoded.write(to: source)
            let large = try LargeFile(source)
            try check(large.codec == codec, codec.name)
            try large.display(e, at: 0, initial: true)
            try check(e.text.hasSuffix("bbb"))
            try check(large.store.lineStart(1) == 65538)
            e.insert("头😀")
            try check(try large.find(e, needle: "末尾", previous: false))
            try check(e.selected == "末尾")
            e.insert("尾")
            try large.flush(e)
            try check(try large.find(e, needle: "😄", previous: true))
            try check(e.selected == "😄")
            try large.store.save(copy, copy: true)
            let final = "头😀" + input.dropLast(2) + "尾"
            try check(try Data(contentsOf: copy) == codec.encode(final))
            large.store.recordHits()
            try check(try large.store.scan(large.encode("测试"), replacement: nil, hits: nil).intValue == 60000)
            let page = large.store.page(4090, count: 64)
            try check(page.count == 64)
            let hit = large.store.page(59999, count: 64)
            try check(hit.count == 1 && hit[0].rangeValue.length == 4)
            try check(large.store.firstHit(after: hit[0].rangeValue.location) == 59999)
            try check(try large.store.read(hit[0].rangeValue) == large.encode("测试"))
        }
        let stable = second.store.branch()
        let stale = second.store.branch()
        let cancelled = second.store.branch()
        cancelled.cancel()
        try check((try? cancelled.scan(Data("a".utf8), replacement: Data(), hits: nil)) == nil)
        try check(!second.store.commit(cancelled))
        try check(try stable.scan(Data("😄".utf8), replacement: Data("XY".utf8), hits: nil).intValue == 2)
        try check(second.store.commit(stable))
        try check(!second.store.commit(stale))
        try check(try second.store.read(NSRange(location: 1_048_575, length: 4)) == Data("XYXY".utf8))
        for codec in [Codec.utf8, Codec.unicode[2], Codec.unicode[3]] {
            let start = String(repeating: "a", count: codec == .utf8 ? 65534 : 32766)
            let input = start + "Test甲😄42\nTEST乙😄18"
            try codec.encode(input).write(to: path)
            let large = try LargeFile(path)
            let branch = large.store.branch()
            let ranges = NSMutableArray()
            let pattern = "test(.)😄([0-9]+)"
            let count = try branch.search(
                pattern, replacement: "$2$1", sensitive: false, direction: 0, from: 0, limit: 10, ranges: ranges)
            try check(count.intValue == 2 && ranges.count == 2)
            try check(large.store.commit(branch))
            try large.store.save(copy, copy: true)
            try check(try Data(contentsOf: copy) == codec.encode(start + "42甲\n18乙"))
            try check(large.store.moveHistory(true) >= 0)
            let previous = NSMutableArray()
            _ = try large.store.search(
                pattern, replacement: nil, sensitive: false, direction: -1, from: large.store.length, limit: 1,
                ranges: previous)
            try check((previous.firstObject as? NSValue)?.rangeValue == (ranges.lastObject as? NSValue)?.rangeValue)
        }
        let big = path.appendingPathExtension("big")
        FileManager.default.createFile(atPath: big.path, contents: nil)
        let handle = try FileHandle(forWritingTo: big)
        try handle.seek(toOffset: 5 * 1024 * 1024 * 1024)
        try handle.write(contentsOf: Data("EOF".utf8))
        try handle.close()
        let model = try LargeFile(big)
        try model.display(e, at: model.store.length)
        try check(e.length <= LargeFile.window && e.text.hasSuffix("EOF"))
    }
    static func query() throws {
        let lines = Editor()
        lines.load(try FileText(Data("  aa b\r\n  c d e\n".utf8)))
        lines.send(SCI_SELECTALL)
        lines.transformLines { Alignment.right.apply($0, tab: 4) }
        try check(lines.text == "   aa b\r\n  c d e\n")
        lines.send(SCI_UNDO)
        lines.send(SCI_SELECTALL)
        lines.columnWrap(4)
        try check(lines.text.contains("\r\n"))
        lines.load(try FileText(Data("a\tb\n\tc".utf8)))
        lines.send(SCI_SETTABWIDTH, 4)
        lines.send(SCI_SELECTALL)
        lines.tabsToSpaces(true, indent: false)
        try check(lines.text == "a   b\n    c")
        lines.tabsToSpaces(false, indent: false)
        try check(lines.text == "a\tb\n\tc")
        let selection = Editor()
        selection.load(try FileText(Data("😀a12\r\na34".utf8)))
        selection.select(4..<7)
        var scoped = try Query("a([0-9]+)", replacement: "$1", mode: 2)
        scoped.region = NSRange(location: 2, length: 3)
        try check(scoped.replaceAll(selection) == 1)
        try check(selection.text == "😀12\r\na34" && selection.selected == "12")
        try check(try Query("12.*34", mode: 2, dotAll: true).count(selection.text) == 1)
        selection.send(SCI_GOTOPOS, selection.length)
        try check(try !selection.find(Query("a", wrap: false)))
        let sorted = Editor()
        sorted.load(try FileText(Data("z2\r\nA10\r\na1\r\nA1\r\n".utf8)))
        sorted.sortLines(LineSort(merge: true, ignoreCase: true, numeric: true))
        try check(sorted.text == "a1\r\nA10\r\nz2\r\n")
        sorted.send(SCI_UNDO)
        try check(!sorted.dirty)
        sorted.send(SCI_GOTOPOS, 1)
        sorted.sortLines(LineSort(numeric: true, column: true))
        try check(sorted.text.hasSuffix("A10\r\n"))
        sorted.load(try FileText(Data("a\n\nb\n".utf8)))
        sorted.send(SCI_SELECTALL)
        sorted.modifyLines(prefix: "$(L):", suffix: "-$(N)", skipEmpty: true)
        try check(sorted.text == "1:a-1\n\n3:b-2\n")
        sorted.send(SCI_UNDO)
        try check(!sorted.dirty)
        let typing = Editor()
        typing.load(try FileText(Data("if ready {\n}".utf8)), url: URL(fileURLWithPath: "main.swift"))
        typing.send(SCI_SETUSETABS, 0)
        typing.send(SCI_SETTABWIDTH, 4)
        typing.send(SCI_GOTOLINE, 1)
        typing.indentNewLine()
        try check(typing.text == "if ready {\n    \n}" && typing.line == 1)
        typing.load(try FileText(Data("don'".utf8)))
        typing.send(SCI_GOTOPOS, typing.length)
        typing.closePair(39)
        try check(typing.text == "don'")
        typing.insert("(")
        typing.closePair(40)
        try check(typing.text == "don'()")
        let folded = Editor()
        folded.load(
            try FileText(Data("func first() {\n    print(1)\n}\nfunc second() {\n    print(2)\n}\n".utf8)),
            url: URL(fileURLWithPath: "example.swift"))
        folded.send(SCI_GOTOLINE, 1)
        folded.block(.start)
        try check(folded.line == 0)
        folded.block(.nextSibling)
        try check(folded.line == 3, "sibling \(folded.line)")
        folded.block(.select)
        try check(folded.selected.hasPrefix("func second()"))
        try check(!folded.dirty)
        let operation = BlockOperation()
        let cancellable = try Query("value(\\d+)", replacement: "item$1", mode: 2)
        let input = "value1😀value2\r\nvalue3"
        let (rewritten, count) = try cancellable.rewritten(input, operation: operation)
        try check(count == 3 && rewritten == "item1😀item2\r\nitem3")
        let partial = try? cancellable.scan(input, operation: operation) { _ in operation.cancel() }
        try check(partial == nil)
        try check((try? cancellable.rewritten(input, operation: operation)) == nil)
        let multi = Editor()
        multi.load(try FileText(Data("aß 中文 bb".utf8)))
        multi.select(0..<3)
        multi.send(SCI_ADDSELECTION, multi.length, multi.length - 2)
        multi.transformSelections { $0.uppercased() }
        try check(multi.text == "ASS 中文 BB" && multi.send(SCI_GETSELECTIONS) == 2)
        multi.send(SCI_UNDO)
        try check(multi.text == "aß 中文 bb" && !multi.dirty)
        let latex = Editor()
        latex.load(try FileText(Data()))
        latex.insert("\\sum")
        try check(latex.completeLaTeX() && latex.text == "∑")
        latex.insert("\\:smile:")
        try check(latex.completeLaTeX() && latex.text == "∑😄")
        latex.insert("\\notASymbol")
        try check(!latex.completeLaTeX())

        let editor = Editor()
        editor.load(try FileText(Data("😀x 甲12\r\n甲34 甲".utf8)))
        let q = try Query("甲(\\d+)", replacement: "$1乙", mode: 2)
        try check(editor.find(q))
        try check(editor.selected == "甲12")
        try check(editor.find(q, previous: true) && editor.selected == "甲34")
        try check(q.replaceAll(editor) == 2)
        try check(editor.text == "😀x 12乙\r\n34乙 甲")
        editor.send(SCI_UNDO)
        try check(editor.text == "😀x 甲12\r\n甲34 甲")
        try check(try Query("\\r\\n", mode: 1).hits(editor.text).count == 1)
        try check(try Query("甲", word: true).hits(editor.text).count == 1)
        editor.readOnly = true
        try check(q.replaceAll(editor) == 0)
        let change = LanguageServer.change(from: "a\r\n😄foo\r\n", to: "a\r\n😅foo\r\n", incremental: true)
        let span = change["range"] as? [String: [String: Int]]
        try check(change["text"] as? String == "😅")
        try check(span?["start"] == ["line": 1, "character": 0] && span?["end"] == ["line": 1, "character": 2])
        var framer = Framer()
        let packet = Data("Content-Length: 3\r\n\r\n中".utf8)
        var messages = [Data]()
        for byte in packet + packet { messages += try framer.read(Data([byte])) }
        try check(messages == [Data("中".utf8), Data("中".utf8)])
    }

    static func windows(_ file: URL) throws {
        let app = Application()
        NSApp.setActivationPolicy(.regular)
        NSApp.delegate = app
        let launch = NotificationCenter.default.addObserver(
            forName: NSApplication.didFinishLaunchingNotification, object: NSApp, queue: .main
        ) { _ in
            Timer.scheduledTimer(withTimeInterval: 0.01, repeats: false) { _ in
                do { try exercise(app, file) } catch { fatalError(String(describing: error)) }
                NSApp.stop(nil)
            }
        }
        NSApp.run()
        NotificationCenter.default.removeObserver(launch)
    }

    static func recentMenu(_ app: Application, _ file: URL) throws {
        guard let menu = NSApp.mainMenu?.item(withTitle: tr("File", "文件"))?.submenu?
            .item(withTitle: tr("Open Recent", "最近打开"))?.submenu
        else { throw Failure("Missing recent files menu") }
        let saved = prefs.object(forKey: "recent")
        let invalid = file.appendingPathExtension("invalid")
        try Data([0xef, 0xbb, 0xbf, 0xff]).write(to: invalid)
        let other = file.appendingPathExtension("other")
        let paths = [invalid.path, file.path, other.path]
        let denied = CocoaError(.fileReadNoPermission) as NSError
        try check(MPRecentFilesAfterOpen(paths, file.path, true, denied) == nil)
        try check(MPRecentFilesAfterOpen(paths, file.path, true, nil) == [file.path, invalid.path, other.path])
        let full = (0..<30).map { file.appendingPathExtension(String($0)).path }
        try check(MPRecentFilesAfterOpen(full, file.path, false, nil) == [file.path] + full.dropLast())
        prefs.set(paths, forKey: "recent")
        let dismiss = Timer(timeInterval: 0.1, repeats: true) { _ in
            if NSApp.modalWindow != nil { NSApp.abortModal() }
        }
        RunLoop.main.add(dismiss, forMode: .modalPanel)
        defer {
            dismiss.invalidate()
            prefs.set(saved, forKey: "recent")
        }
        let blank = app.active
        try check(app.open(file) == nil && prefs.stringArray(forKey: "recent") == paths)
        app.menuNeedsUpdate(menu)
        try check(menu.item(at: 1)?.title == (file.path as NSString).abbreviatingWithTildeInPath)
        menu.performActionForItem(at: 0)
        try check(prefs.stringArray(forKey: "recent") == paths)
        menu.performActionForItem(at: 1)
        try check(prefs.stringArray(forKey: "recent") == [invalid.path, other.path])
        app.menuNeedsUpdate(menu)
        try check(menu.item(at: 1)?.title == (other.path as NSString).abbreviatingWithTildeInPath)
        try check(app.documents.count == 1 && app.active === blank)
    }

    static func startupBlank(_ app: Application, _ file: URL) throws {
        guard let blank = app.active else { throw Failure("Missing startup document") }
        try check(app.documents == [blank] && blank.url == nil && !blank.dirty)
        try recentMenu(app, file)

        try saveFile("let greeting = \"你好，MultiPad4\"\n", to: file, codec: .utf8)
        func checkPreserved(separate: Bool = false) throws {
            guard let opened = app.open(file, separate: separate) else { throw Failure("File open failed") }
            try check(app.documents.contains(blank) && opened.editor.text.contains("你好，MultiPad4"))
            opened.window.close()
            blank.focus()
        }
        try checkPreserved(separate: true)
        let extra = app.new()
        try checkPreserved()
        extra.window.close()
        let original = blank.editor.codec
        blank.editor.codec = original == .utf8 ? .latin : .utf8
        try checkPreserved()
        blank.editor.codec = original
        blank.editor.insert("draft")
        try checkPreserved()
        try check(blank.editor.text == "draft")
        blank.editor.send(SCI_UNDO)
        try check(!blank.dirty && blank.editor.length == 0)
        blank.editor.load(try FileText(Data("clean content".utf8)))
        try checkPreserved()
        blank.editor.load(try FileText(Data()))
        blank.url = file.appendingPathExtension("empty")
        try checkPreserved()
        blank.url = nil

        let settings = app.tabSettings
        for fixed in [false, true] {
            app.setTabs(TabSettings(fixed: fixed))
            app.createStartupDocumentIfNeeded()
            guard let initial = app.active, let opened = app.open(file) else { throw Failure("Missing document") }
            try check(opened !== initial && app.documents == [opened] && opened.tabs == [opened])
            try check(app.active === opened && opened.window.isVisible && !initial.window.isVisible)
            try check(app.open(file) === opened && app.documents == [opened])
            if let path = ProcessInfo.processInfo.environment["MULTIPAD4_SCREENSHOT"] {
                RunLoop.main.run(until: Date().addingTimeInterval(0.2))
                try capture(opened.window, path + (fixed ? "-startup-fixed" : "-startup"))
            }
            opened.window.close()
        }
        app.setTabs(settings)
        let manual = app.new()
        guard let opened = app.open(file) else { throw Failure("Missing file tab") }
        try check(app.documents == [manual, opened])
        opened.window.close()
        manual.focus()
    }

    static func stylePanel(_ app: Application, _ editor: Editor, neighbor: Editor) throws {
        let markup = """
            <!DOCTYPE html>
            <html lang="en">
              <style>
                body { color: #235789; background: white; }
              </style>
              <script>
                const greeting = "你好，MultiPad4";
                document.title = greeting;
              </script>
            </html>
            """
        try editor.load(FileText(Data(markup.utf8)), url: URL(fileURLWithPath: "preview.html"))
        let background = editor.send(SCI_STYLEGETBACK, 0)
        let other = neighbor.send(SCI_STYLEGETBACK, 0)
        let verified = NSMutableSet()
        let timer = Timer(timeInterval: 0.15, repeats: false) { _ in
            defer { NSApp.stopModal(withCode: .alertSecondButtonReturn) }
            guard let panel = NSApp.modalWindow, let content = panel.contentView else { return }
            func controls(_ view: NSView) -> [NSControl] {
                if let control = view as? NSControl { return [control] }
                return view.subviews.flatMap(controls)
            }
            let items = controls(content)
            let lists = items.compactMap { $0 as? NSPopUpButton }
            func select(_ list: NSPopUpButton, _ title: String) {
                list.selectItem(withTitle: title)
                list.sendAction(list.action, to: list.target)
            }
            guard let theme = lists.first(where: { $0.itemTitles.contains("Monokai") }),
                  let languages = lists.first(where: { $0.numberOfItems == 90 }),
                  let details = items.compactMap({ $0 as? NSButton }).first(where: {
                      $0.title == tr("Show detailed styles", "显示详细样式")
                  }) else { return }
            select(theme, "Monokai")
            select(languages, "C/C++ Source")
            details.performClick(nil)
            guard let styles = lists.first(where: { $0.itemTitles.contains("Comment › Line") }) else { return }
            select(styles, "Comment › Line")
            if let bold = items.compactMap({ $0 as? NSButton }).first(where: { $0.title == tr("Bold", "粗体") }) {
                bold.performClick(nil)
            }
            precondition(editor.language.id == "html" && editor.send(SCI_STYLEGETBACK, 0) == 0x222827)
            precondition(neighbor.send(SCI_STYLEGETBACK, 0) == other && neighbor.localTheme == nil)
            precondition(editor.localStyles["cpp"]?.styles["cpp.comment.line"]?.bold == true)
            if let path = ProcessInfo.processInfo.environment["MULTIPAD4_SCREENSHOT"] {
                panel.displayIfNeeded()
                try! capture(panel, path + "-styles")
                if let window = editor.view.window { try! capture(window, path + "-embedded") }
            }
            verified.add("styles")
        }
        RunLoop.main.add(timer, forMode: .modalPanel)
        let panel = StyleEditor(editor)
        panel.run(app)
        try check(verified.contains("styles"), "Language and Style controls")
        try check(editor.language.id == "html" && editor.text == markup && !editor.dirty)
        try check(editor.localTheme == nil && editor.localStyles.isEmpty && editor.send(SCI_STYLEGETBACK, 0) == background)
    }

    static func rendererMenu(_ app: Application, _ document: Document) throws {
        guard let settings = NSApp.mainMenu?.item(withTitle: tr("Settings", "设置"))?.submenu,
              let advanced = settings.item(withTitle: tr("Advanced Settings", "高级设置"))?.submenu,
              let menu = advanced.item(withTitle: tr("Rendering Technology", "渲染技术"))?.submenu,
              let quartz = menu.item(withTitle: "Quartz"), let metal = menu.item(withTitle: "Metal")
        else { throw Failure("Missing renderer menu") }
        let initial = app.renderer
        let saved = prefs.object(forKey: "renderer")
        defer {
            app.setRenderer(initial)
            prefs.set(saved, forKey: "renderer")
            document.focus()
        }
        let editor = document.editor
        let view = editor.view.content()!
        let original = editor.text
        editor.insert("test")
        editor.select(0..<4)
        editor.send(SCI_SETZOOM, 125)
        menu.update()
        try check(metal.isEnabled == SCIContentView.supportsMetal())
        try check(view.metalEnabled == (initial == .metal))
        menu.performActionForItem(at: menu.index(of: quartz))
        menu.update()
        try check(quartz.state == .on && metal.state == .off && prefs.string(forKey: "renderer") == "quartz")
        try check(app.documents.allSatisfy { !$0.editor.view.content().metalEnabled })
        let tab = app.new()
        try check(!tab.editor.view.content().metalEnabled)
        if metal.isEnabled {
            menu.performActionForItem(at: menu.index(of: metal))
            menu.update()
            try check(metal.state == .on && quartz.state == .off && prefs.string(forKey: "renderer") == "metal")
            try check(app.documents.allSatisfy { $0.editor.view.content().metalEnabled })
            try check(tab.editor.text.isEmpty && !tab.dirty && tab.editor.send(SCI_GETZOOM) == 100)
        }
        tab.window.close()
        document.focus()
        try check(editor.view.content() === view && editor.selected == "test" && editor.dirty)
        try check(editor.send(SCI_GETZOOM) == 125 && editor.send(SCI_CANUNDO) != 0)
        editor.send(SCI_UNDO)
        editor.send(SCI_SETZOOM, 100)
        try check(editor.text == original && !editor.dirty)
        if let path = ProcessInfo.processInfo.environment["MULTIPAD4_SCREENSHOT"] {
            let visible = Set(NSApp.windows.filter(\.isVisible))
            let dismiss = Timer(timeInterval: 0.3, repeats: false) { _ in
                // AppKit can add a separate, larger window for the menu backdrop.
                let opened = NSApp.windows.filter { $0.isVisible && !visible.contains($0) }
                if let popup = opened.min(by: { $0.frame.width < $1.frame.width }), popup.contentView?.superview != nil {
                    try? capture(popup, path + "-renderer")
                }
                menu.cancelTracking()
            }
            RunLoop.main.add(dismiss, forMode: .eventTracking)
            menu.popUp(positioning: nil, at: NSPoint(x: 100, y: 100), in: editor.view)
            dismiss.invalidate()
        }
    }

    static func exercise(_ app: Application, _ file: URL) throws {
        RunLoop.main.run(until: Date().addingTimeInterval(0.2))
        try startupBlank(app, file)
        guard let a = app.active else { throw Failure("Missing window count \(app.documents.count)") }
        let separate = app.new(separate: true)
        try check(separate.window.tabbedWindows?.count ?? 1 == 1)
        let wrapping = separate.editor
        try stylePanel(app, wrapping, neighbor: a.editor)
        try rendererMenu(app, separate)
        wrapping.load(try FileText(Data("abc 中文".utf8)))
        separate.window.displayIfNeeded()
        let content = wrapping.view.content()!
        func mouse(_ type: NSEvent.EventType, _ position: Int) throws -> NSEvent {
            let x = wrapping.send(SCI_POINTXFROMPOSITION, 0, position)
            let y = wrapping.send(SCI_POINTYFROMPOSITION, 0, position) + wrapping.send(SCI_TEXTHEIGHT, 0) / 2
            // SCI_POINTXFROMPOSITION includes the ruler outside the content view.
            let point = content.enclosingScrollView!.convert(NSPoint(x: x, y: y), to: nil)
            guard let event = NSEvent.mouseEvent(
                with: type, location: point, modifierFlags: [], timestamp: ProcessInfo.processInfo.systemUptime,
                windowNumber: separate.window.windowNumber, context: nil, eventNumber: 1, clickCount: 1, pressure: 1
            ) else { throw Failure("Mouse event") }
            return event
        }
        content.mouseDown(with: try mouse(.leftMouseDown, 0))
        content.mouseDragged(with: try mouse(.leftMouseDragged, 3))
        content.mouseUp(with: try mouse(.leftMouseUp, 3))
        try check(wrapping.selected == "abc", "Cocoa drag selection \(wrapping.selection)")
        wrapping.send(SCI_GOTOPOS, 0)
        wrapping.send(SCI_AUTOCSETSEPARATOR, 10)
        wrapping.send(SCI_AUTOCSETTYPESEPARATOR, 0)
        wrapping.string(SCI_AUTOCSHOW, 0, "alpha\nbeta")
        try check(wrapping.send(SCI_AUTOCACTIVE) == 1)
        wrapping.string(SCI_AUTOCSELECT, 0, "bet")
        try check(wrapping.send(SCI_AUTOCGETCURRENT) == 1)
        wrapping.send(SCI_AUTOCCANCEL)
        wrapping.string(SCI_CALLTIPSHOW, 0, "call(中文)")
        try check(wrapping.send(SCI_CALLTIPACTIVE) == 1)
        wrapping.send(SCI_CALLTIPCANCEL)
        let rows = String(repeating: String(repeating: "中文 abc ", count: 32) + "\r\n", count: 1024)
        wrapping.send(SCI_SETWRAPMODE, Int(SC_WRAP_WORD))
        wrapping.load(try FileText(Data(rows.utf8)))
        separate.window.displayIfNeeded()
        RunLoop.main.run(until: Date().addingTimeInterval(0.15))
        try check(wrapping.send(SCI_GETLINECOUNT) == 1025 && wrapping.send(SCI_WRAPCOUNT, 0) > 1)
        wrapping.send(SCI_SETZOOM, 125)
        wrapping.replace(0..<6, with: "a")
        wrapping.send(SCI_UNDO)
        try check(wrapping.text == rows && a.editor.send(SCI_GETZOOM) == 100)
        wrapping.send(SCI_SETWRAPMODE, Int(SC_WRAP_NONE))
        wrapping.load(try FileText(Data(String(repeating: "a", count: 131073).utf8)))
        separate.window.displayIfNeeded()
        try check(wrapping.send(SCI_POSITIONAFTER, 131071) == 131072)
        separate.window.close()
        a.focus()
        a.editor.insert("abc\r\n😀甲x")
        try LaunchOptions(["-g", "2,3", "-s", "swift", "-lf"]).apply(a)
        try check(a.editor.language.id == "swift" && a.editor.caret == 11 && a.editor.eol == .lf)
        a.editor.load(try FileText(Data()))
        a.editor.insert("first")
        try saveFile("let 颜色 = 123\n", to: file, codec: .utf8)
        guard let b = app.open(file) else { throw Failure("Missing tab") }
        try check(a.window.tabbedWindows?.count == 2)
        let toolbar = a.window.toolbar!
        let tools = a.toolbarAllowedItemIdentifiers(toolbar)
        let icons = tools.dropLast(2).filter {
            a.toolbar(toolbar, itemForItemIdentifier: $0, willBeInsertedIntoToolbar: false)?.image == nil
        }
        try check(icons.isEmpty, "Missing icons \(icons)")
        let systemTabs = app.tabSettings
        app.setTabs(TabSettings(family: "Menlo", size: 14, width: 124, fixed: true))
        try check(b.tabBar.tabWidths == [124, 124])
        try check(b.window.tabGroup?.isTabBarVisible != true, "fixed tabs hide system strip")
        try check(b.tabs == [a, b] && app.ordered == [a, b])
        b.cycleTab(1)
        try check(a.window.isVisible && !b.window.isVisible)
        let third = app.new()
        try check(third.tabs == [a, third, b])
        third.fixedGroup?.move(third, to: 0)
        try check(app.ordered == [third, a, b])
        third.detachTab()
        try check(third.tabs == [third] && a.tabs == [a, b])
        third.window.close()
        b.focus()
        app.setTabs(systemTabs)
        try check(b.window.tabGroup?.isTabBarVisible == true, "native tabs visible")
        try check(b.tabs == [a, b] && a.dirty && !b.dirty, "system tabs restored")

        try check(app.open(file) === b)
        do {
            defer { try? b.setFileLock(false) }
            try b.setFileLock(true)
            try check(b.fileLocked && b.editor.readOnly)
            try b.setFileLock(false)
            try check(!b.fileLocked && !b.editor.readOnly)
        }
        let isolated = NSPasteboard.withUniqueName()
        app.setPasteTarget(a, board: isolated)
        isolated.clearContents()
        isolated.setString("clipboard test", forType: .string)
        app.recordClipboard(isolated)
        app.recordClipboard(isolated)
        try check(a.editor.text == "first\nclipboard test" && !b.dirty)
        a.editor.send(SCI_UNDO)
        try check(a.editor.text == "first")
        app.setPasteTarget(nil, board: isolated)
        isolated.releaseGlobally()
        let key = NSEvent.keyEvent(
            with: .keyDown, location: .zero, modifierFlags: [.control, .function], timestamp: 0,
            windowNumber: b.window.windowNumber, context: nil, characters: "\u{f705}",
            charactersIgnoringModifiers: "\u{f705}", isARepeat: false, keyCode: 120)!
        try check(app.editorKey(key) && b.editor.send(SCI_MARKERGET, 0) & 1 == 1)
        b.editor.send(SCI_MARKERDELETEALL, 0)
        b.editor.insert("// hello\n")
        try check(b.save())
        try check(a.dirty && !b.dirty && a.editor.text == "first")
        try saveFile("let text = 345\n", to: file, codec: .utf8)
        b.checkDisk()
        try check(b.editor.text == "let text = 345\n")
        b.editor.toggleBookmark(0)
        b.editor.send(SCI_GOTOPOS, 0)
        b.editor.insert("// draft\n")
        b.editor.select(3..<8)
        b.editor.send(SCI_SETTABWIDTH, 7)
        b.showDocuments()
        let session = file.deletingLastPathComponent().appendingPathComponent("session.json")
        try check(app.saveSession(session))
        for doc in app.documents { doc.window.close() }
        try check(app.documents.isEmpty)
        app.restore(session)
        try check(app.documents.count == 2)
        try check(app.documents[0].editor.text == "first")
        try check(app.documents[1].editor.text == "// draft\nlet text = 345\n")
        try check(app.documents.allSatisfy(\.dirty))
        try check(app.documents[1].paneLayout?.kind == "documents")
        try check(app.documents[1].editor.selected == "draft")
        try check(app.documents[1].editor.send(SCI_GETTABWIDTH) == 7)
        app.search.show()
        app.search.find.stringValue = "text"
        app.search.step()
        try check(app.documents[1].editor.selected == "text")
        app.search.panel.orderOut(nil)
        let directory = file.deletingLastPathComponent()
        try saveFile("draft draft", to: directory.appendingPathComponent("other.txt"), codec: .utf8)
        try saveFile("draft draft", to: directory.appendingPathComponent("closed.swift"), codec: .utf8)
        app.search.folder.stringValue = directory.path
        app.search.filter.stringValue = "*.swift"
        let pages = try SearchPages()
        let dense = String(repeating: "😀draft\r\n", count: 8193)
        let query = try Query("draft")
        try pages.append(query, text: dense, doc: a, url: nil)
        try pages.append(query, text: app.documents[1].editor.text, doc: app.documents[1], url: file)
        try check(pages.count == 8194)
        let page = try pages.rows(app, first: 4090)
        try check(page.count == 64 && page[0].title.contains("4091"))
        let end = try pages.rows(app, first: 8192)
        try check(end.count == 2 && end[0].title.contains("8193"))
        pages.show(app.documents[1], first: 8192)
        let dock = app.documents[1].resultDock!
        try check(dock.visible && app.documents[1].paneLayout?.kind == "documents")
        dock.detach()
        try check(dock.floating)
        dock.dock(.bottom)
        try check(!dock.floating && dock.visible)
        let sidebar = dock.results
        let beforeCollapse = sidebar.rows.count
        sidebar.rows[1].action()
        try check(sidebar.rows.count == beforeCollapse - 1)
        sidebar.rows[1].action()
        try check(sidebar.rows.count == beforeCollapse)
        end[1].action()
        try check(app.documents[1].editor.selected == "draft")
        try app.search.directory(query, replace: false, countOnly: true)
        let until = Date().addingTimeInterval(3)
        while Date() < until && !app.search.status.stringValue.hasPrefix("3 ") {
            RunLoop.main.run(until: Date().addingTimeInterval(0.05))
        }
        try check(app.search.status.stringValue.hasPrefix("3 "), app.search.status.stringValue)
        try app.search.directory(query, replace: false, countOnly: true)
        app.search.stop()
        RunLoop.main.run(until: Date().addingTimeInterval(0.1))
        try check(app.search.status.stringValue == tr("Stopped", "已停止"))
        let owner = app.documents[1]
        let history = directory.appendingPathComponent("Recovery")
        for _ in 0..<3 { try Recovery(owner).write(to: history, id: "test", limit: 2) }
        let drafts = try FileManager.default.contentsOfDirectory(at: history, includingPropertiesForKeys: nil)
        try check(drafts.count == 2)
        let snapshot = try Recovery.read(drafts[0])
        snapshot.restore(app)
        let recovered = app.documents.last!
        try check(recovered.url == nil && recovered.editor.text == owner.editor.text && recovered.dirty)
        recovered.window.close()
        owner.focus()
        let before = try Data(contentsOf: file)
        let closed = directory.appendingPathComponent("closed.swift")
        let wide = Codec.unicode[2]
        try saveFile("draft draft\r\n", to: closed, codec: wide)
        let replacement = try Query("draft", replacement: "修改")
        try app.search.searchFolder(directory, query: replacement, replace: true, countOnly: false)
        let timeout = Date().addingTimeInterval(4)
        while Date() < timeout && !app.search.status.stringValue.hasPrefix("3 ") {
            RunLoop.main.run(until: Date().addingTimeInterval(0.05))
        }
        try check(owner.editor.text.hasPrefix("// 修改"))
        try check(try Data(contentsOf: file) == before)
        try check(try Data(contentsOf: closed) == wide.encode("修改 修改\r\n"))
        owner.editor.send(SCI_UNDO)
        try check(owner.editor.text.hasPrefix("// draft"))
        let sample = directory.appendingPathComponent("region.txt")
        try saveFile("abc123\nxyz456", to: sample, codec: Codec.unicode[3])
        let mapped = app.new()
        let model = try LargeFile(sample)
        try model.display(mapped.editor, at: 0, initial: true)
        mapped.large = model
        mapped.url = sample.resolvingSymlinksInPath()
        mapped.stamp = FileStamp(sample)
        let regex = try Query("([a-z]+)([0-9]+)", replacement: "$2-$1", mode: 2)
        func waitForScan() {
            let end = Date().addingTimeInterval(4)
            while Date() < end && app.search.status.stringValue == tr("Searching…", "正在搜索…") {
                RunLoop.main.run(until: Date().addingTimeInterval(0.03))
            }
        }
        try app.search.scan(mapped, large: model, query: regex, action: 3)
        mapped.editor.insert("!")
        waitForScan()
        try check(mapped.editor.text == "!abc123\nxyz456" && !model.store.modified)
        mapped.editor.send(SCI_UNDO)
        try app.search.scan(mapped, large: model, query: regex, action: 7)
        waitForScan()
        try check(mapped.editor.send(SCI_INDICATORVALUEAT, 8, 1) != 0)
        try app.search.scan(mapped, large: model, query: regex, action: 3)
        owner.focus()
        waitForScan()
        try check(mapped.editor.text == "123-abc\n456-xyz" && mapped.dirty)
        try check(owner.editor.text.hasPrefix("// draft"))
        let mixed = directory.appendingPathComponent("mixed", isDirectory: true)
        try FileManager.default.createDirectory(at: mixed, withIntermediateDirectories: true)
        for i in 0..<24 {
            try saveFile("123-abc", to: mixed.appendingPathComponent("f\(i).txt"), codec: .utf8)
        }
        let change = try Query("123-abc", replacement: "ok", sensitive: true)
        app.search.filter.stringValue = "*.txt"
        try app.search.searchFolder(directory, query: change, replace: false, countOnly: false)
        waitForScan()
        try check(app.search.status.stringValue.hasPrefix("25 "), app.search.status.stringValue)
        try app.search.searchFolder(directory, query: change, replace: true, countOnly: false)
        waitForScan()
        try check(app.search.status.stringValue.hasPrefix("25 "), app.search.status.stringValue)
        try check(mapped.editor.text == "ok\n456-xyz")
        try check(try FileText(Data(contentsOf: sample)).text == "abc123\nxyz456")
        try check(try FileText(Data(contentsOf: mixed.appendingPathComponent("f12.txt"))).text == "ok")
        let tabs = [owner, mapped]
        try app.search.searchTabs(tabs, owner: owner, query: Query("ok|draft", mode: 2), action: 6)
        waitForScan()
        try check(app.search.status.stringValue.hasPrefix("2 "), app.search.status.stringValue)
        mapped.window.close()
        owner.showRows("results", [Row("file") {}])
        owner.dragPane(NSPoint(x: owner.window.frame.midX, y: owner.window.frame.midY), ending: false)
        try check(owner.floating)
        app.documents[0].focus()
        owner.dragPane(NSPoint(x: owner.window.frame.minX + 25, y: owner.window.frame.midY), ending: true)
        try check(!owner.floating)
        for edge in [DockEdge.bottom, .top, .right, .left] {
            owner.setEdge(edge)
            try check(owner.dockEdge == edge && !owner.floating)
        }
        owner.focus()
        app.fileWindow.show(app)
        try check(app.fileWindow.selected.first === app.documents[1])
        app.fileWindow.selected.first?.focus()
        if ProcessInfo.processInfo.environment["MULTIPAD4_TEST_CLANGD"] != nil {
            let source = file.deletingLastPathComponent().appendingPathComponent("test.cpp")
            try saveFile("int answer = 42;\nint value = answer;\n", to: source, codec: .utf8)
            let doc = app.open(source)!
            let config = Bundle.main.url(forResource: "servers.example", withExtension: "json")!
            doc.editor.send(SCI_GOTOPOS, 31)
            doc.lsp = try LanguageServer(doc, url: source, configuration: config)
            let sibling = directory.appendingPathComponent("second.cpp")
            try saveFile("int sibling = 1;", to: sibling, codec: .utf8)
            let neighbor = app.open(sibling)!
            neighbor.lsp = try LanguageServer(neighbor, url: sibling, configuration: config)
            try check(doc.lsp!.sharesServer(with: neighbor.lsp!))
            neighbor.window.close()
            doc.focus()
            doc.lsp?.perform("definition")
            let deadline = Date().addingTimeInterval(10)
            while Date() < deadline && doc.editor.line > 0 {
                RunLoop.main.run(until: Date().addingTimeInterval(0.05))
            }
            try check(doc.editor.caret == 4, "clangd go to definition")
            doc.editor.replace(0..<doc.editor.length, with: "int main(){return 1;}\n")
            doc.lsp?.formatBeforeSave()
            try check(doc.editor.text.contains("int main() {"), "clangd formatting: " + doc.editor.text)
            doc.window.close()
        }
        if ProcessInfo.processInfo.environment["MULTIPAD4_TEST_GIT"] != nil {
            let repo = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
                .deletingLastPathComponent()
            let git = app.open(repo.appendingPathComponent("src/FileIO.h"), separate: true)!
            func annotation(_ line: Int) -> String {
                let deadline = Date().addingTimeInterval(6)
                while Date() < deadline && git.editor.send(SCI_EOLANNOTATIONGETTEXT, line) == 0 {
                    RunLoop.main.run(until: Date().addingTimeInterval(0.05))
                }
                let count = git.editor.send(SCI_EOLANNOTATIONGETTEXT, line)
                var bytes = [CChar](repeating: 0, count: count + 1)
                bytes.withUnsafeMutableBufferPointer { buffer in
                    _ = git.editor.send(SCI_EOLANNOTATIONGETTEXT, line, Int(bitPattern: buffer.baseAddress))
                }
                return String(cString: bytes)
            }
            let fields = annotation(0).components(separatedBy: " · ")
            try check(fields.count >= 3 && !fields[2].isEmpty, "Missing inline Git summary on open")
            try check(git.editor.send(SCI_EOLANNOTATIONGETVISIBLE) != 0 && !git.dirty)
            if let path = ProcessInfo.processInfo.environment["MULTIPAD4_SCREENSHOT"] {
                git.window.displayIfNeeded()
                try capture(git.window, path + "-git")
            }
            let blame = git.attribution
            let content = git.editor.view.content()!
            guard let note = blame.frame(git.editor), let scroll = content.enclosingScrollView else {
                throw Failure("Missing blame annotation frame")
            }
            try check(blame.hover(git, x: Int(note.midX), y: Int(note.midY)))
            let untilCard = Date().addingTimeInterval(4)
            while !blame.cardVisible && Date() < untilCard {
                RunLoop.main.run(until: Date().addingTimeInterval(0.05))
            }
            try check(blame.cardVisible, "Git commit popover")
            func tracksBlame(_ view: NSView) -> Bool {
                view.trackingAreas.contains { $0.owner === blame && !$0.rect.isEmpty }
            }
            func containsCard(_ view: NSView) -> Bool {
                tracksBlame(view) || view.subviews.contains(where: containsCard)
            }
            guard tracksBlame(content), let card = NSApp.windows.first(where: {
                $0 !== git.window && $0.isVisible && $0.contentView.map(containsCard) == true
            }) else { throw Failure("Missing tracking area for Git annotation or card") }
            func crossing(_ type: NSEvent.EventType, _ window: NSWindow) -> NSEvent {
                NSEvent.enterExitEvent(
                    with: type, location: .zero, modifierFlags: [], timestamp: ProcessInfo.processInfo.systemUptime,
                    windowNumber: window.windowNumber, context: nil, eventNumber: 1, trackingNumber: 0, userData: nil)!
            }
            blame.mouseExited(with: crossing(.mouseExited, git.window))
            RunLoop.main.run(until: Date().addingTimeInterval(0.2))
            try check(blame.cardVisible, "Popover closed while crossing the gap")
            blame.mouseEntered(with: crossing(.mouseEntered, card))
            RunLoop.main.run(until: Date().addingTimeInterval(0.75))
            try check(blame.cardVisible, "Popover closed while hovering over details")
            if let path = ProcessInfo.processInfo.environment["MULTIPAD4_SCREENSHOT"] {
                try capture(card, path + "-git-details")
            }
            blame.mouseExited(with: crossing(.mouseExited, card))
            blame.mouseEntered(with: crossing(.mouseEntered, git.window))
            RunLoop.main.run(until: Date().addingTimeInterval(0.75))
            try check(blame.cardVisible, "Popover closed on returning to the annotation")
            blame.mouseExited(with: crossing(.mouseExited, git.window))
            RunLoop.main.run(until: Date().addingTimeInterval(0.75))
            try check(!blame.cardVisible && !tracksBlame(content), "Popover stayed open after leaving")
            let click = NSEvent.mouseEvent(
                with: .leftMouseDown, location: scroll.convert(NSPoint(x: note.minX + 2, y: note.midY), to: nil),
                modifierFlags: [], timestamp: ProcessInfo.processInfo.systemUptime,
                windowNumber: git.window.windowNumber, context: nil, eventNumber: 1, clickCount: 1, pressure: 1)!
            try check(blame.click(git, event: click))
            try check(blame.cardVisible && !tracksBlame(content), "Click should pin the Git popover")
            git.editor.send(SCI_GOTOLINE, 1)
            git.refresh()
            try check(!git.attribution.cardVisible)
            try check(git.editor.send(SCI_EOLANNOTATIONGETTEXT, 0) == 0)
            try check(!annotation(1).isEmpty && !git.dirty)
            git.editor.insert("// draft")
            git.refresh()
            try check(annotation(1).hasSuffix(tr("Uncommitted changes", "尚未提交的更改")))
            git.editor.send(SCI_UNDO)
            git.refresh()
            try check(annotation(1).contains(" · ") && !git.dirty)
            git.attribution.stop(git)
            try check(git.editor.send(SCI_EOLANNOTATIONGETTEXT, 1) == 0)
            git.window.close()
        }
        if let path = ProcessInfo.processInfo.environment["MULTIPAD4_SCREENSHOT"] {
            let src = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
                .deletingLastPathComponent().appendingPathComponent("src/macOS")
            for doc in app.documents { doc.window.close() }
            app.open(src.appendingPathComponent("Editor.swift"))
            guard let doc = app.open(src.appendingPathComponent("Application.swift")) else { throw Failure("UI") }
            doc.browse(src)
            doc.editor.toggleBookmark(13)
            doc.editor.send(SCI_GOTOLINE, 13)
            doc.focus()
            RunLoop.main.run(until: Date().addingTimeInterval(0.7))
            try capture(doc.window, path)
            app.setTabs(TabSettings(family: "Menlo", size: 13, width: 175, fixed: true))
            RunLoop.main.run(until: Date().addingTimeInterval(0.25))
            try capture(doc.window, path + "-fixed")
            app.setTabs(systemTabs)
            let afterSwitch = doc.tabs.count
            app.search.filter.stringValue = "*.swift"
            app.search.folder.stringValue = "src/macOS"
            app.search.find.stringValue = "Application"
            app.search.show()
            RunLoop.main.run(until: Date().addingTimeInterval(0.3))
            try capture(app.search.panel, path + "-search")
            app.search.panel.orderOut(nil)
            let sample = try SearchPages()
            try sample.append(Query("Application"), text: doc.editor.text, doc: doc, url: doc.url)
            sample.show(doc)
            RunLoop.main.run(until: Date().addingTimeInterval(0.4))
            try check(
                doc.window.tabGroup?.isTabBarVisible == true && doc.tabs.count == 2,
                "tabs after results \(afterSwitch) -> \(doc.tabs.count) / \(app.documents.count) - \(String(describing:doc.window.tabGroup?.isTabBarVisible))"
            )
            try capture(doc.window, path + "-results")
        }
        for doc in app.documents { doc.window.close() }
        app.timer?.invalidate()
        NSApp.delegate = nil
    }

    static func capture(_ window: NSWindow, _ path: String) throws {
        let view = window.contentView!.superview!
        let image = view.bitmapImageRepForCachingDisplay(in: view.bounds)!
        view.cacheDisplay(in: view.bounds, to: image)
        try image.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: path + ".png"))
    }
}
