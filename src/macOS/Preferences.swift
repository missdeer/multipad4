import AppKit

struct Profile {
    let directory: URL
    let file: URL?
    init(bundle: URL, applicationSupport: URL, environment: [String: String]) {
        let parent = bundle.deletingLastPathComponent()
        if FileManager.default.fileExists(atPath: parent.appendingPathComponent(".portable").path) {
            directory = parent.appendingPathComponent("data", isDirectory: true)
            file = directory.appendingPathComponent("MultiPad4.plist")
        } else if let raw = environment["MULTIPAD4_SETTINGS"], !raw.isEmpty {
            let path = URL(fileURLWithPath: (raw as NSString).expandingTildeInPath)
            file = path
            directory = path.deletingLastPathComponent()
        } else {
            directory = applicationSupport.appendingPathComponent("MultiPad4", isDirectory: true)
            file = nil
        }
    }
}

// Keep application preferences separate from AppKit's own window and
// toolbar defaults. A portable profile never writes into the app bundle.
final class Preferences {
    private let lock = NSLock()
    let file: URL?
    private var values: [String: Any] = [:]
    private var changed = Set<String>()
    private var disk: Data?
    private(set) var failure: Error?
    init(_ file: URL?) {
        self.file = file
        guard let file else { return }
        do {
            guard FileManager.default.fileExists(atPath: file.path) else { return }
            let data = try Data(contentsOf: file)
            guard let dictionary = try PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any]
            else { throw CocoaError(.fileReadCorruptFile) }
            values = dictionary
            disk = data
        } catch { failure = error }
    }
    func object(forKey key: String) -> Any? {
        lock.lock()
        defer { lock.unlock() }
        if file != nil || changed.contains(key) { return values[key] }
        return UserDefaults.standard.object(forKey: key)
    }
    func bool(forKey key: String) -> Bool { (object(forKey: key) as? NSNumber)?.boolValue ?? false }
    func integer(forKey key: String) -> Int { (object(forKey: key) as? NSNumber)?.intValue ?? 0 }
    func string(forKey key: String) -> String? { object(forKey: key) as? String }
    func stringArray(forKey key: String) -> [String]? { object(forKey: key) as? [String] }
    func dictionary(forKey key: String) -> [String: Any]? { object(forKey: key) as? [String: Any] }
    func set(_ value: Any?, forKey key: String) {
        lock.lock()
        defer { lock.unlock() }
        values[key] = value
        changed.insert(key)
    }
    func removeObject(forKey key: String) { set(nil, forKey: key) }
    func save() throws {
        lock.lock()
        defer { lock.unlock() }
        if let failure { throw failure }
        if let file {
            let existing = FileManager.default.fileExists(atPath: file.path) ? try Data(contentsOf: file) : nil
            guard existing == disk else { throw Failure(tr("Settings changed on disk.", "设置文件已被其他程序修改。")) }
            let data = try PropertyListSerialization.data(fromPropertyList: values, format: .xml, options: 0)
            try FileManager.default.createDirectory(
                at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
            try data.write(to: file, options: .atomic)
            disk = data
        } else {
            for key in changed { UserDefaults.standard.set(values[key], forKey: key) }
        }
        changed.removeAll()
    }
}

let profile = Profile(
    bundle: Bundle.main.bundleURL,
    applicationSupport: FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0],
    environment: ProcessInfo.processInfo.environment)
let prefs = Preferences(profile.file)
let support = profile.directory

extension Application {
    func savePreferences() -> Bool {
        do {
            try prefs.save()
            return true
        } catch {
            report(error)
            return false
        }
    }
}
