import AppKit

// Write sequentially on the search queue, then read one page at a time
// from the UI thread. Unlink both temporary files as soon as they are open.
final class SearchPages {
    private struct Source {
        weak var document: Document?
        let url: URL?
        let offset: UInt64
        let size: Int
        var native = false
        var snapshot: MPStore?
        var stamp: FileStamp?
    }
    private struct Hit {
        let source: Int
        let line: Int
        let range: NSRange
        let preview: NSRange
    }
    private var sources = [Source]()
    private var collapsed = Set<Int>()
    private let index: FileHandle
    private let snapshots: FileHandle
    private(set) var count = 0

    init() throws {
        func temporary() throws -> FileHandle {
            let path = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
            let fd = Darwin.open(path.path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0o600)
            guard fd >= 0 else { throw CocoaError(.fileWriteUnknown) }
            let stream = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
            try FileManager.default.removeItem(at: path)
            return stream
        }
        index = try temporary()
        snapshots = try temporary()
    }
    func append(_ query: Query, text: String, doc: Document?, url: URL?, operation: Operation? = nil) throws {
        let string = text as NSString
        let source = sources.count
        var line = 1
        var start = 0
        var end = 0
        let first = count
        var pending = [Hit]()
        var failure: Error?
        do {
            query.regex.enumerateMatches(
                in: text, options: [.reportProgress, .reportCompletion],
                range: query.region ?? NSRange(location: 0, length: string.length)
            ) {
                result, flags, stop in
                if flags.contains(.internalError) {
                    failure = CocoaError(.fileReadUnknown)
                    stop.pointee = true
                    return
                }
                if operation?.isCancelled == true {
                    stop.pointee = true
                    return
                }
                guard let range = result?.range else { return }
                if range.location >= end {
                    let bounds = string.lineRange(for: NSRange(location: range.location, length: 0))
                    while start < bounds.location {
                        start = NSMaxRange(string.lineRange(for: NSRange(location: start, length: 0)))
                        line += 1
                    }
                    end = NSMaxRange(bounds)
                }
                let left = max(start, range.location - 50)
                let preview = NSRange(location: left, length: min(160, end - left))
                pending.append(Hit(source: source, line: line, range: range, preview: preview))
                if pending.count == 4096 {
                    do {
                        try pending.withUnsafeBytes { try self.index.write(contentsOf: $0) }
                        self.count += pending.count
                        pending.removeAll(keepingCapacity: true)
                    } catch {
                        failure = error
                        stop.pointee = true
                    }
                }
            }
            if operation?.isCancelled == true { throw CancellationError() }
            if let failure { throw failure }
            guard count > first || !pending.isEmpty else { return }
            if !pending.isEmpty {
                try pending.withUnsafeBytes { try index.write(contentsOf: $0) }
                count += pending.count
            }
            let position = try snapshots.offset()
            let size = string.length
            var units = [unichar](repeating: 0, count: min(65536, size))
            for i in stride(from: 0, to: size, by: 65536) {
                if operation?.isCancelled == true { throw CancellationError() }
                let n = min(units.count, size - i)
                string.getCharacters(&units, range: NSRange(location: i, length: n))
                try units.withUnsafeBytes { try snapshots.write(contentsOf: $0.prefix(n * 2)) }
            }
            sources.append(Source(document: doc, url: url, offset: position, size: size))
        } catch {
            count = first
            try index.seek(toOffset: UInt64(count * MemoryLayout<Hit>.stride))
            throw error
        }
    }
    func appendLarge(_ archive: MPStore, doc: Document?, url: URL, stamp: FileStamp?, total: Int, operation: Operation)
        throws
    {
        let source = sources.count
        let first = count
        do {
            var cursor = 0
            while cursor < total && !operation.isCancelled {
                let page = archive.page(cursor, count: 4096)
                guard !page.isEmpty else { throw CocoaError(.fileReadUnknown) }
                let entries = page.map {
                    Hit(source: source, line: 0, range: $0.rangeValue, preview: NSRange(location: 0, length: 0))
                }
                try entries.withUnsafeBytes { try index.write(contentsOf: $0) }
                cursor += entries.count
            }
            sources.append(
                Source(
                    document: doc, url: url, offset: 0, size: 0, native: true, snapshot: doc == nil ? nil : archive,
                    stamp: stamp))
            count += cursor
        } catch {
            try index.seek(toOffset: UInt64(first * MemoryLayout<Hit>.stride))
            throw error
        }
    }
    private func string(_ source: Source, _ range: NSRange) throws -> String {
        guard range.length > 0 else { return "" }
        guard range.location >= 0 && NSMaxRange(range) <= source.size else { throw CocoaError(.fileReadCorruptFile) }
        try snapshots.seek(toOffset: source.offset + UInt64(2 * range.location))
        guard let data = try snapshots.read(upToCount: range.length * 2), data.count == range.length * 2
        else { throw CocoaError(.fileReadUnknown) }
        return data.withUnsafeBytes { String(decoding: $0.bindMemory(to: UInt16.self), as: UTF16.self) }
    }
    func rows(_ app: Application, first: Int) throws -> [Row] {
        guard first >= 0 && first < count else { return [] }
        let stride = MemoryLayout<Hit>.stride
        let limit = min(count - first, 64)
        try index.seek(toOffset: UInt64(first * stride))
        guard let data = try index.read(upToCount: limit * stride), data.count == limit * stride else {
            throw CocoaError(.fileReadUnknown)
        }
        return try (0..<limit).map { n in
            let hit = data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: n * stride, as: Hit.self) }
            let source = sources[hit.source]
            let name = source.document?.name ?? source.url?.lastPathComponent ?? ""
            func entry(_ title: String, detail: String, highlight: NSRange? = nil, action: @escaping () -> Void) -> Row
            {
                var row = Row(title, detail: detail, action: action)
                row.group = hit.source
                row.groupTitle = name
                row.highlight = highlight
                return row
            }
            if source.native, let url = source.url {
                let label = url.lastPathComponent + " · " + tr("Byte ", "字节 ") + String(hit.range.location)
                return entry(label, detail: url.path) { [weak app] in
                    guard let app else { return }
                    let target: Document?
                    if let doc = source.document, app.documents.contains(doc), let snapshot = source.snapshot,
                        doc.large?.store.matchesSnapshot(snapshot) == true
                    {
                        target = doc
                    } else if source.snapshot == nil, FileStamp(url) == source.stamp {
                        target = app.open(url)
                    } else {
                        NSSound.beep()
                        return
                    }
                    guard let doc = target, let large = doc.large, !doc.editor.dirty else {
                        NSSound.beep()
                        return
                    }
                    do {
                        try large.display(doc.editor, at: hit.range.location, match: hit.range.length)
                        doc.focus()
                        doc.refresh()
                    } catch { report(error) }
                }
            }
            let prefix = "\(hit.line)    "
            let preview = try string(source, hit.preview)
            let title = prefix + preview.trimmingCharacters(in: .newlines)
            let highlight = NSRange(
                location: prefix.utf16.count + hit.range.location - hit.preview.location,
                length: min(hit.range.length, max(0, NSMaxRange(hit.preview) - hit.range.location)))
            return entry(title, detail: name + "  " + title, highlight: highlight) { [weak app] in
                guard let app else { return }
                let doc =
                    source.document.flatMap { app.documents.contains($0) ? $0 : nil }
                    ?? source.url.flatMap { app.open($0) }
                guard let doc, doc.large == nil else { return }
                let editor = doc.editor
                guard NSMaxRange(hit.range) <= editor.send(SCI_COUNTCODEUNITS, 0, editor.length)
                else {
                    NSSound.beep()
                    return
                }
                let range = editor.byteRange(hit.range)
                guard let expected = try? self.string(source, hit.range),
                    editor.slice(range).utf8.elementsEqual(expected.utf8)
                else {
                    NSSound.beep()
                    return
                }
                doc.focus()
                editor.select(range)
            }
        }
    }
    func show(_ doc: Document, first: Int = 0) {
        do {
            var page: [Row] = []
            var group: Int?
            for row in try rows(doc.app, first: first) {
                if let id = row.group {
                    if group != id {
                        let title = (collapsed.contains(id) ? "▸  " : "▾  ") + (row.groupTitle ?? "")
                        page.append(
                            Row(title) { [weak doc] in
                                if !self.collapsed.insert(id).inserted { self.collapsed.remove(id) }
                                if let doc { self.show(doc, first: first) }
                            })
                        group = id
                    }
                    if collapsed.contains(id) { continue }
                }
                page.append(row)
            }
            if first > 0 {
                page.insert(
                    Row(tr("Previous Page", "上一页")) { [weak doc] in
                        if let doc { self.show(doc, first: max(0, first - 64)) }
                    }, at: 0)
            }
            if first + 64 < count {
                page.append(
                    Row(tr("Next Page", "下一页")) { [weak doc] in
                        if let doc { self.show(doc, first: first + 64) }
                    })
            }
            doc.showResults("\(count) " + tr("matches", "处匹配") + " · \(first/64+1)/\(max(1,(count+63)/64))", page)
        } catch { report(error) }
    }
}
