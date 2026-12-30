import AppKit

// One owner operation controls enumeration, cancellation and publication.
// Replacement is serial. Read-only workers have bounded outstanding input.
final class FolderSearch {
    let query: Query
    let replace: Bool
    let mark: Bool
    let pages: SearchPages?
    let workers: OperationQueue
    private let lock = NSLock()
    private var active = [MPStore]()
    private var stopped = false
    private var count = 0
    private var errors = 0
    private let app: Application
    private let archiveLock = NSLock()

    init(app: Application, query: Query, replace: Bool, countOnly: Bool, mark: Bool = false) throws {
        self.app = app
        self.mark = mark
        self.query = query
        self.replace = replace
        pages = replace || countOnly || mark ? nil : try SearchPages()
        workers = OperationQueue()
        workers.qualityOfService = .userInitiated
        workers.maxConcurrentOperationCount = replace ? 1 : min(8, max(1, ProcessInfo.processInfo.activeProcessorCount))
    }
    func cancel() {
        lock.lock()
        stopped = true
        for job in active { job.cancel() }
        lock.unlock()
        workers.cancelAllOperations()
    }
    private func record(_ matches: Int?, failure: Bool = false) {
        lock.lock()
        defer { lock.unlock() }
        count += matches ?? 0
        if failure { errors += 1 }
    }
    private func runLarge(
        _ file: LargeFile, work: MPStore, path: URL, doc: Document?, stamp: FileStamp?, operation: Operation
    ) throws -> Int {
        lock.lock()
        if stopped {
            lock.unlock()
            return 0
        }
        active.append(work)
        lock.unlock()
        defer {
            lock.lock()
            active.removeAll { $0 === work }
            lock.unlock()
        }
        if pages != nil || mark { work.recordHits() }
        let total: Int
        if let needle = query.literal, query.flags == SCFIND_MATCHCASE {
            total = try work.scan(
                file.encode(needle), replacement: replace ? file.encode(query.literalReplacement) : nil, hits: nil
            ).intValue
        } else {
            total = try work.search(
                query.regex.pattern, replacement: replace ? query.template : nil,
                sensitive: query.flags & Int(SCFIND_MATCHCASE) != 0, direction: 0, from: 0, limit: 0,
                ranges: NSMutableArray()
            ).intValue
        }
        guard !operation.isCancelled else { return 0 }
        if mark, let doc {
            try DispatchQueue.main.sync {
                guard !operation.isCancelled, app.documents.contains(doc), doc.large === file, !doc.editor.dirty,
                    file.store.matchesSnapshot(work)
                else { throw CocoaError(.fileReadUnknown) }
                file.setMarks(work, editor: doc.editor)
            }
            return total
        }
        guard total > 0 else { return 0 }
        if let pages {
            archiveLock.lock()
            defer { archiveLock.unlock() }
            try pages.appendLarge(work, doc: doc, url: path, stamp: stamp, total: total, operation: operation)
        } else if replace {
            if let doc {
                try DispatchQueue.main.sync {
                    guard !operation.isCancelled, app.document(at: path) === doc, doc.large === file,
                        !doc.editor.dirty, !doc.editor.readOnly, file.store.commit(work)
                    else { throw CocoaError(.fileWriteUnknown) }
                    try file.display(doc.editor, at: 0)
                    doc.refresh()
                }
            } else if let stamp {
                try publish(path, stamp: stamp, operation: operation) { try work.save($0, copy: true) }
            }
        }
        return total
    }
    // Build the new file off the UI thread. Only the version check and
    // same-directory rename need to exclude concurrent editor opens.
    private func publish(_ path: URL, stamp: FileStamp, operation: Operation, write: (URL) throws -> Void) throws {
        let manager = FileManager.default
        let attributes = try manager.attributesOfItem(atPath: path.path)
        guard let mode = attributes[.posixPermissions] as? NSNumber,
            (mode.uint16Value & 0o222) != 0, manager.isWritableFile(atPath: path.path)
        else { throw CocoaError(.fileWriteNoPermission) }
        let temp = path.deletingLastPathComponent().appendingPathComponent(".multipad4-" + UUID().uuidString)
        defer { try? manager.removeItem(at: temp) }
        try write(temp)
        try manager.setAttributes([.posixPermissions: mode.uint16Value & 0o777], ofItemAtPath: temp.path)
        try DispatchQueue.main.sync {
            guard !operation.isCancelled, app.document(at: path) == nil, FileStamp(path) == stamp,
                Darwin.rename(temp.path, path.path) == 0
            else { throw CocoaError(.fileWriteUnknown) }
        }
    }
    private func search(_ path: URL, operation: Operation, target: Document? = nil) throws -> Int {
        let open = try DispatchQueue.main.sync { () throws -> (Document, String?, Int, LargeFile?, MPStore?)? in
            guard let doc = target ?? app.document(at: path) else { return nil }
            guard app.documents.contains(doc) else { throw CocoaError(.fileReadUnknown) }
            guard !replace || !doc.editor.readOnly else { throw CocoaError(.fileWriteNoPermission) }
            if let large = doc.large {
                try large.flush(doc.editor)
                return (doc, nil, doc.editor.revision, large, large.store.branch())
            }
            return (doc, doc.editor.text, doc.editor.revision, nil, nil)
        }
        let text: String
        let stamp = path.isFileURL ? FileStamp(path) : nil
        var codec = Codec.utf8
        if let open {
            if let large = open.3, let work = open.4 {
                return try runLarge(large, work: work, path: path, doc: open.0, stamp: stamp, operation: operation)
            }
            text = open.1 ?? ""
        } else {
            guard let stamp else { throw CocoaError(.fileReadUnknown) }
            if stamp.size >= LargeFile.threshold {
                let large = try LargeFile(path)
                if large.unit == 1, (try large.store.read(NSRange(location: 0, length: 4096))).contains(0) { return 0 }
                return try runLarge(
                    large, work: large.store.branch(), path: path, doc: nil, stamp: stamp, operation: operation)
            }
            let file = try FileText(Data(contentsOf: path))
            guard !file.text.utf8.contains(0) else { return 0 }
            text = file.text
            codec = file.codec
        }
        guard !operation.isCancelled else { return 0 }
        if let pages {
            guard try query.scan(text, operation: operation, firstOnly: true) != 0 else {
                return 0
            }
            archiveLock.lock()
            defer { archiveLock.unlock() }
            let before = pages.count
            try pages.append(query, text: text, doc: open?.0, url: path.isFileURL ? path : nil, operation: operation)
            return pages.count - before
        }
        if mark, let open {
            var hits = [NSTextCheckingResult]()
            _ = try query.scan(text, operation: operation) { hits.append($0) }
            try DispatchQueue.main.sync {
                guard !operation.isCancelled, app.documents.contains(open.0), open.0.editor.revision == open.2 else {
                    throw CocoaError(.fileReadUnknown)
                }
                let e = open.0.editor
                e.send(SCI_SETINDICATORCURRENT, 8)
                e.send(SCI_INDICATORCLEARRANGE, 0, e.length)
                for range in e.byteRanges(hits) { e.send(SCI_INDICATORFILLRANGE, range.lowerBound, range.count) }
            }
            return hits.count
        }
        if replace, let open {
            var hits = [NSTextCheckingResult]()
            var edits = [String]()
            _ = try query.scan(text, operation: operation) { hit in
                hits.append(hit)
                edits.append(
                    self.query.regex.replacementString(for: hit, in: text, offset: 0, template: self.query.template))
            }
            guard !hits.isEmpty else { return 0 }
            try DispatchQueue.main.sync {
                guard !operation.isCancelled, app.documents.contains(open.0), open.0.editor.revision == open.2,
                    !open.0.editor.readOnly, open.0.large == nil
                else { throw CocoaError(.fileWriteUnknown) }
                query.apply(open.0.editor, hits: hits, edits: edits)
            }
            return hits.count
        }
        guard replace else { return try query.scan(text, operation: operation) }
        let (output, matches) = try query.rewritten(text, operation: operation)
        if matches > 0, let stamp, !operation.isCancelled {
            let data = try codec.encode(output)
            try publish(path, stamp: stamp, operation: operation) {
                try data.write(to: $0, options: .withoutOverwriting)
            }
        }
        return matches
    }

    func run(tabs: [Document], operation: Operation) -> String {
        for doc in tabs {
            if operation.isCancelled { break }
            let path = DispatchQueue.main.sync { doc.url ?? URL(string: "untitled:")! }
            do { record(try search(path, operation: operation, target: doc)) } catch { record(nil, failure: true) }
        }
        return summary
    }
    private var summary: String { "\(count) " + tr("matches", "处匹配") + " · \(errors) " + tr("errors", "个错误") }
    func run(root: URL, patterns: [String], options: FileManager.DirectoryEnumerationOptions, operation: Operation)
        -> String
    {
        let keys: Set<URLResourceKey> = [.isRegularFileKey, .isSymbolicLinkKey, .fileSizeKey]
        let files = FileManager.default.enumerator(
            at: root, includingPropertiesForKeys: Array(keys), options: options,
            errorHandler: { [weak self] _, _ in
                self?.record(nil, failure: true)
                return true
            })
        let slots = DispatchSemaphore(value: workers.maxConcurrentOperationCount)
        while !operation.isCancelled, let path = files?.nextObject() as? URL {
            guard
                patterns.isEmpty
                    || patterns.contains(where: { fnmatch($0, path.lastPathComponent.lowercased(), 0) == 0 }),
                let info = try? path.resourceValues(forKeys: keys), info.isRegularFile == true,
                info.isSymbolicLink != true
            else { continue }
            // Serialize unusually large whole-buffer decodes.
            let exclusive = (info.fileSize ?? 0) > 16 * 1024 * 1024 && (info.fileSize ?? 0) < LargeFile.threshold
            if exclusive { workers.waitUntilAllOperationsAreFinished() }
            slots.wait()
            guard !operation.isCancelled else { break }
            let task = BlockOperation { [self] in
                autoreleasepool {
                    guard !operation.isCancelled else { return }
                    do { record(try search(path, operation: operation)) } catch { record(nil, failure: true) }
                }
            }
            task.completionBlock = { slots.signal() }
            workers.addOperation(task)
            if exclusive { workers.waitUntilAllOperationsAreFinished() }
        }
        workers.waitUntilAllOperationsAreFinished()
        return "\(count) " + tr("matches", "处匹配") + " · \(errors) " + tr("errors", "个错误")
    }
}
extension Query {
    /// ICU reports progress even while trying a pattern that never matches.
    /// A stopped scan cannot return a partial result for a caller to publish.
    func scan(
        _ text: String, operation: Operation, firstOnly: Bool = false,
        visit: @escaping (NSTextCheckingResult) -> Void = { _ in }
    ) throws -> Int {
        if operation.isCancelled { throw CancellationError() }
        var count = 0
        var failed = false
        regex.enumerateMatches(
            in: text, options: [.reportProgress, .reportCompletion],
            range: region ?? NSRange(location: 0, length: text.utf16.count)
        ) { hit, flags, stop in
            if flags.contains(.internalError) { failed = true }
            if operation.isCancelled || failed {
                stop.pointee = true
                return
            }
            if let hit {
                count += 1
                visit(hit)
                if firstOnly { stop.pointee = true }
            }
        }
        if operation.isCancelled { throw CancellationError() }
        if failed { throw Failure(tr("Search engine error.", "搜索引擎错误。")) }
        return count
    }
    func rewritten(_ text: String, operation: Operation) throws -> (String, Int) {
        let source = text as NSString
        var cursor = 0
        let result = NSMutableString()
        let n = try scan(text, operation: operation) { hit in
            let range = hit.range
            if range.location > cursor {
                result.append(source.substring(with: NSRange(location: cursor, length: range.location - cursor)))
            }
            result.append(self.regex.replacementString(for: hit, in: text, offset: 0, template: self.template))
            cursor = NSMaxRange(range)
        }
        if n == 0 { return (text, 0) }
        if cursor < source.length { result.append(source.substring(from: cursor)) }
        return (result as String, n)
    }
}
