import Foundation

// Generated from the exact round-trip records in the Windows ICU data.
// Each little-endian record stores a code page, a byte pair and a BMP scalar.
struct CodePage {
    private var decodeMap = [UInt16: Unicode.Scalar]()
    private var encodeMap = [Unicode.Scalar: UInt16]()
    static let tables: [String: CodePage] = {
        guard let url = Bundle.main.url(forResource: "CodePages", withExtension: "bin"),
            let data = try? Data(contentsOf: url), data.count.isMultiple(of: 6)
        else { return [:] }
        var result = [String: CodePage]()
        var previous: UInt16?
        var page = CodePage()
        func word(_ offset: Int) -> UInt16 { UInt16(data[offset]) | UInt16(data[offset + 1]) << 8 }
        for i in stride(from: 0, to: data.count, by: 6) {
            let id = word(i)
            if let previous, previous != id {
                result["table:\(previous)"] = page
                page = CodePage()
            }
            previous = id
            let code = word(i + 2)
            guard let scalar = Unicode.Scalar(word(i + 4)) else { return [:] }
            page.decodeMap[code] = scalar
            page.encodeMap[scalar] = code
        }
        if let previous { result["table:\(previous)"] = page }
        return result
    }()
    func encode(_ text: String) throws -> Data {
        var bytes = Data()
        bytes.reserveCapacity(text.utf8.count)
        for scalar in text.unicodeScalars {
            guard let code = encodeMap[scalar] else { throw CocoaError(.fileWriteInapplicableStringEncoding) }
            if code > 255 { bytes.append(UInt8(code >> 8)) }
            bytes.append(UInt8(truncatingIfNeeded: code))
        }
        return bytes
    }
    func decode(_ data: Data) throws -> String {
        var iterator = data.makeIterator()
        var text = ""
        text.reserveCapacity(data.count)
        while let first = iterator.next() {
            if let scalar = decodeMap[UInt16(first)] {
                text.unicodeScalars.append(scalar)
            } else {
                guard let second = iterator.next(), let scalar = decodeMap[UInt16(first) << 8 | UInt16(second)] else {
                    throw CocoaError(.fileReadInapplicableStringEncoding)
                }
                text.unicodeScalars.append(scalar)
            }
        }
        return text
    }
}
