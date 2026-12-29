import Foundation

private let chinese = Bundle.main.preferredLocalizations.first?.hasPrefix("zh") == true
func tr(_ english: String, _ zh: String) -> String { chinese ? zh : english }

struct Failure: LocalizedError {
    let errorDescription: String?
    init(_ message: String) { errorDescription = message }
}

enum EOL: String, Codable, CaseIterable {
    case lf = "LF"
    case cr = "CR"
    case crlf = "CRLF"
    var bytes: String { self == .lf ? "\n" : self == .cr ? "\r" : "\r\n" }
    var mode: Int { self == .lf ? 2 : self == .cr ? 1 : 0 }

    static func detect(_ text: String) -> EOL {
        var iterator = text.utf8.makeIterator()
        while let c = iterator.next() {
            if c == 10 { return .lf }
            if c == 13 { return iterator.next() == 10 ? .crlf : .cr }
        }
        return .lf
    }
}

struct Codec: Codable, Equatable {
    let name: String
    let raw: UInt
    let bom: [UInt8]
    var encoding: String.Encoding { String.Encoding(rawValue: raw) }

    init(_ name: String, _ encoding: String.Encoding, _ bom: [UInt8] = []) {
        self.name = name
        raw = encoding.rawValue
        self.bom = bom
    }

    static let utf8 = Codec("UTF-8", .utf8)
    static let latin = Codec("ISO-8859-1", .isoLatin1)
    static let unicode = [
        utf8, Codec("UTF-8 BOM", .utf8, [239, 187, 191]),
        Codec("UTF-16 LE BOM", .utf16LittleEndian, [255, 254]),
        Codec("UTF-16 BE BOM", .utf16BigEndian, [254, 255]),
        Codec("UTF-16 LE", .utf16LittleEndian), Codec("UTF-16 BE", .utf16BigEndian),
    ]
    // Preserve the Foundation identifiers in existing sessions. Only
    // codecs unavailable from Foundation require an iconv converter.
    private var converter: String?
    private init(_ name: String, converter: String) {
        self.name = name
        self.converter = converter
        raw = 0
        bom = []
    }
    private static func normalized(_ name: String) -> String {
        name.lowercased().filter { $0.isLetter || $0.isNumber }
    }
    private static let catalog: ([Codec], [String: Codec]) = {
        var codecs = unicode + [latin]
        var aliases: [String: Codec] = [:]
        guard let url = Bundle.main.url(forResource: "Codecs", withExtension: "csv"),
            let text = try? String(contentsOf: url, encoding: .utf8)
        else { return (codecs, aliases) }
        for line in text.split(separator: "\n") {
            let fields = line.split(separator: ",").map(String.init)
            guard fields.count > 1, let number = UInt32(fields[0]) else { continue }
            let names = Array(fields.dropFirst()) + ["CP\(number)"]
            var found: Codec?
            let cf = CFStringConvertWindowsCodepageToEncoding(number)
            if cf != kCFStringEncodingInvalidId, CFStringIsEncodingAvailable(cf) {
                let raw = CFStringConvertEncodingToNSStringEncoding(cf)
                let name = (CFStringConvertEncodingToIANACharSetName(cf) as String?) ?? names[0]
                let codec = Codec(name.uppercased(), String.Encoding(rawValue: raw))
                if let data = try? codec.encode("Test"), (try? codec.decode(data)) == "Test" { found = codec }
            }
            let table = "table:\(number)"
            if CodePage.tables[table] != nil { found = Codec(names[0].uppercased(), converter: table) }
            if found == nil {
                let candidates = number == 38596 ? ["ISO-8859-6"] : names
                for alias in candidates {
                    let codec = Codec(names[0].uppercased(), converter: alias)
                    if let bytes = try? codec.encode("Test"), (try? codec.decode(bytes)) == "Test" {
                        found = codec
                        break
                    }
                }
            }
            guard let found else { continue }
            if !codecs.contains(found) { codecs.append(found) }
            for alias in names + [found.name] { aliases[normalized(alias)] = found }
        }
        return (codecs, aliases)
    }()
    static var all: [Codec] { catalog.0 }
    static func named(_ name: String) -> Codec? {
        let key = normalized(name)
        if ["utf8", "cp65001", "utf8mb4"].contains(key) { return .utf8 }
        return catalog.1[key] ?? all.first { normalized($0.name) == key }
    }

    func encode(_ text: String) throws -> Data {
        if let converter {
            if let table = CodePage.tables[converter] { return try table.encode(text) }
            let utf8 = Data(text.utf8)
            guard let data = MPConvert(utf8, "UTF-8", converter), MPConvert(data, converter, "UTF-8") == utf8 else {
                throw Failure(tr("Cannot save all characters in ", "无法无损保存为 ") + name)
            }
            return data
        }
        guard let data = text.data(using: encoding, allowLossyConversion: false),
            encoding == .utf8 || String(data: data, encoding: encoding)?.utf8.elementsEqual(text.utf8) == true
        else {
            throw Failure(tr("Cannot save all characters in ", "无法无损保存为 ") + name)
        }
        return bom.isEmpty ? data : Data(bom) + data
    }

    func decode(_ data: Data) throws -> String {
        if let converter {
            if let table = CodePage.tables[converter] { return try table.decode(data) }
            guard let utf8 = MPConvert(data, converter, "UTF-8"), MPConvert(utf8, "UTF-8", converter) == data,
                let text = String(data: utf8, encoding: .utf8)
            else { throw Failure(tr("Invalid input for ", "文件编码无效 ") + name) }
            return text
        }
        let body = data.starts(with: bom) ? data.dropFirst(bom.count) : data[...]
        guard let text = String(data: body, encoding: encoding),
            encoding == .utf8 || text.data(using: encoding) == body
        else {
            throw Failure(tr("Invalid input for ", "文件编码无效 ") + name)
        }
        return text
    }
}

struct FileText {
    let text: String
    let codec: Codec

    init(_ data: Data, as requested: Codec? = nil) throws {
        if let explicit = requested ?? Codec.unicode.first(where: { !$0.bom.isEmpty && data.starts(with: $0.bom) }) {
            codec = explicit
            text = try explicit.decode(data)
            return
        }
        if !prefs.bool(forKey: "skipUnicodeDetection"), data.count >= 4, data.count.isMultiple(of: 2) {
            var even = 0
            var odd = 0
            let limit = min(4096, data.count)
            for i in stride(from: 0, to: limit, by: 2) {
                if data[data.startIndex + i] == 0 { even += 1 }
                if data[data.startIndex + i + 1] == 0 { odd += 1 }
            }
            if abs(even - odd) > limit / 8 {
                let guess = Codec.unicode[odd > even ? 4 : 5]
                if let decoded = try? guess.decode(data) {
                    text = decoded
                    codec = guess
                    return
                }
            }
        }
        if let declared = FileVariables(data).codec, let decoded = try? declared.decode(data) {
            codec = declared
            text = decoded
        } else if let decoded = try? Codec.utf8.decode(data) {
            codec = .utf8
            text = decoded
        } else if let name = prefs.string(forKey: "fallbackEncoding"), let fallback = Codec.named(name),
            let decoded = try? fallback.decode(data)
        {
            codec = fallback
            text = decoded
        } else {
            codec = .latin
            text = try codec.decode(data)
        }
    }
}

struct FileStamp: Codable, Equatable {
    let id: UInt64
    let size: UInt64
    let date: Date
    init?(_ url: URL) {
        guard let attrs = try? FileManager.default.attributesOfItem(atPath: url.path),
            let id = attrs[.systemFileNumber] as? NSNumber, let size = attrs[.size] as? NSNumber,
            let date = attrs[.modificationDate] as? Date
        else { return nil }
        self.id = id.uint64Value
        self.size = size.uint64Value
        self.date = date
    }
}

func saveFile(_ text: String, to url: URL, codec: Codec, backup: Bool = false) throws {
    let before = FileStamp(url)
    let data = try codec.encode(text)
    if backup && before != nil {
        try Data(contentsOf: url).write(to: url.appendingPathExtension("bak"), options: .atomic)
    }
    guard before == FileStamp(url) else { throw Failure(tr("File changed during save.", "保存期间文件发生更改。")) }
    try data.write(to: url, options: .atomic)
}

// Search the leading 512 bytes first, as in FileVariables.h. A recognized
// leading setting suppresses the trailing modeline.
struct FileVariables {
    private static let pattern = try! NSRegularExpression(
        pattern:
            #"(?<![\w.-])(enable-local-variables|tab-width|(?:\w+-)?basic-(?:offset|indent)|indent-tabs-mode|truncate-lines|fill-column|mode|encoding|charset|coding|fileencoding)[ \t]*[:=][ \t"']*([a-zA-Z0-9+_#/-]+)"#
    )
    private var settings: [String: String] = [:]
    init(_ bytes: Data) {
        guard !prefs.bool(forKey: "noVariables") else { return }
        for part in [bytes.prefix(512), bytes.suffix(512)] {
            let text = String(decoding: part, as: UTF8.self) as NSString
            for match in Self.pattern.matches(in: text as String, range: NSRange(location: 0, length: text.length)) {
                let name = text.substring(with: match.range(at: 1))
                let value = text.substring(with: match.range(at: 2))
                if settings[name] == nil { settings[name] = value.lowercased() }
            }
            if !settings.isEmpty { break }
        }
        if boolean("enable-local-variables") == false { settings.removeAll() }
    }
    private func boolean(_ key: String) -> Bool? {
        guard let token = settings[key] else { return nil }
        if let n = Int(token) { return n != 0 }
        if token.first == "t" || token.first == "y" { return true }
        if token.first == "f" || token.first == "n" { return false }
        return nil
    }
    var codec: Codec? {
        for key in ["coding", "encoding", "charset", "fileencoding"] {
            guard let name = settings[key] else { continue }
            let normalized = name.replacingOccurrences(of: "_", with: "-")
            if ["utf-8", "utf8"].contains(normalized) { return .utf8 }
            if let codec = Codec.named(normalized) { return codec }
            let cf = CFStringConvertIANACharSetNameToEncoding(normalized as CFString)
            if cf != kCFStringEncodingInvalidId,
                let codec = Codec.all.first(where: { $0.raw == CFStringConvertEncodingToNSStringEncoding(cf) })
            {
                return codec
            }
        }
        return nil
    }
    func apply(_ editor: Editor) {
        if let mode = settings["mode"],
            let language = Language.all.first(where: { $0.id == mode || $0.extensions.contains(mode) })
        {
            editor.setLanguage(language)
        }
        if let tabs = boolean("indent-tabs-mode") { editor.send(SCI_SETUSETABS, tabs ? 1 : 0) }
        if let truncate = boolean("truncate-lines") { editor.send(SCI_SETWRAPMODE, truncate ? 0 : 1) }
        for (key, value) in settings {
            guard let n = Int(value), n > 0 else { continue }
            if key == "fill-column" && n <= 10000 { editor.send(SCI_SETEDGECOLUMN, n) }
            if key == "tab-width" && n <= 64 { editor.send(SCI_SETTABWIDTH, n) }
            if (key.hasSuffix("basic-indent") || key.hasSuffix("basic-offset")) && n <= 64 {
                editor.send(SCI_SETINDENT, n)
            }
        }
    }
}
