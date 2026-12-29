import AppKit
import CryptoKit
import UniformTypeIdentifiers

struct MacRelease: Decodable {
    struct Asset: Decodable {
        let name: String
        let browser_download_url: String
        let digest: String?
    }
    let tag_name: String
    let draft: Bool
    let prerelease: Bool
    let assets: [Asset]

    static func version(_ tag: String) -> [UInt16]? {
        guard tag.first == "v" else { return nil }
        let numbers = tag.dropFirst().split(separator: ".", omittingEmptySubsequences: false)
        guard (2...3).contains(numbers.count) else { return nil }
        var parts = [UInt16]()
        for number in numbers {
            guard number.allSatisfy({ $0.isASCII && $0.isNumber }), let part = UInt16(number) else { return nil }
            parts.append(part)
        }
        if parts.count == 2 { parts.append(0) }
        return parts
    }
    func package(current: String, arch: String) -> Asset? {
        guard !draft, !prerelease, let release = Self.version(tag_name),
            let installed = Self.version("v" + current), installed.lexicographicallyPrecedes(release)
        else { return nil }
        for suffix in [arch, "universal", ""] {
            for ext in ["dmg", "zip"] {
                let preferred = "multipad4-macos" + (suffix.isEmpty ? "" : "-" + suffix) + "." + ext
                if let asset = assets.first(where: { $0.name.lowercased() == preferred }),
                    asset.browser_download_url
                        == "https://github.com/missdeer/multipad4/releases/download/\(tag_name)/\(asset.name)",
                    let hash = asset.digest, hash.hasPrefix("sha256:"), hash.count == 71,
                    hash.dropFirst(7).allSatisfy(\.isHexDigit)
                {
                    return asset
                }
            }
        }
        return nil
    }
    static func verify(_ package: Asset, file: URL) throws {
        let stream = try FileHandle(forReadingFrom: file)
        defer { try? stream.close() }
        var digest = SHA256()
        while let data = try stream.read(upToCount: 1024 * 1024), !data.isEmpty { digest.update(data: data) }
        let actual = digest.finalize().map { String(format: "%02x", $0) }.joined()
        guard "sha256:" + actual == package.digest?.lowercased() else {
            throw Failure(tr("The downloaded package failed verification.", "下载的安装包校验失败。"))
        }
    }
}

extension Application {
    func checkUpdates(automatic: Bool = false) {
        guard !checkingUpdates else { return }
        let now = Date().timeIntervalSince1970
        if automatic, now - (prefs.object(forKey: "lastCheck") as? Double ?? 0) < 86400 { return }
        checkingUpdates = true
        Task { @MainActor in
            defer { checkingUpdates = false }
            do {
                let api = URL(string: "https://api.github.com/repos/missdeer/multipad4/releases/latest")!
                var request = URLRequest(url: api, timeoutInterval: 30)
                request.setValue("MultiPad4", forHTTPHeaderField: "User-Agent")
                let (data, response) = try await URLSession.shared.data(for: request)
                guard (response as? HTTPURLResponse)?.statusCode == 200, data.count < 1024 * 1024 else {
                    throw URLError(.badServerResponse)
                }
                let release = try JSONDecoder().decode(MacRelease.self, from: data)
                prefs.set(now, forKey: "lastCheck")
                let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""
                #if arch(arm64)
                    let arch = "arm64"
                #else
                    let arch = "x86_64"
                #endif
                guard let package = release.package(current: version, arch: arch),
                    let url = URL(string: package.browser_download_url)
                else {
                    if !automatic {
                        let alert = NSAlert()
                        alert.messageText = tr("No newer verified macOS package is available.", "没有可供校验的 macOS 新版本安装包。")
                        alert.informativeText = "MultiPad4 " + version
                        alert.runModal()
                    }
                    return
                }
                guard confirm("MultiPad4 " + release.tag_name, tr("Download", "下载"), details: package.name) else {
                    return
                }
                let (temp, reply) = try await URLSession.shared.download(from: url)
                guard (reply as? HTTPURLResponse)?.statusCode == 200, reply.url?.scheme == "https" else {
                    throw URLError(.badServerResponse)
                }
                try await Task.detached { try MacRelease.verify(package, file: temp) }.value
                let destination = NSSavePanel()
                destination.nameFieldStringValue = package.name
                guard destination.runModal() == .OK, let path = destination.url, document(at: path) == nil else {
                    return
                }
                try Data(contentsOf: temp, options: .mappedIfSafe).write(to: path, options: .atomic)
                NSWorkspace.shared.activateFileViewerSelecting([path])
            } catch { if !automatic { report(error) } }
        }
    }

    func associateFiles() {
        let picker = NSOpenPanel()
        picker.allowsMultipleSelection = true
        picker.prompt = tr("Choose", "选择")
        picker.message = tr("Choose a file for each type to open with MultiPad4.", "为每种需要用 MultiPad4 打开的文件类型选择一个示例文件。")
        guard picker.runModal() == .OK else { return }
        var types = Set<UTType>()
        for url in picker.urls {
            if let type = try? url.resourceValues(forKeys: [.contentTypeKey]).contentType { types.insert(type) }
        }
        for type in types.sorted(by: { $0.identifier < $1.identifier }) {
            let label = type.localizedDescription ?? type.identifier
            let current = NSWorkspace.shared.urlForApplication(toOpen: type)?.lastPathComponent ?? "—"
            guard
                confirm(
                    tr("Make MultiPad4 the default for ", "将 MultiPad4 设为默认打开方式 ") + label + "?",
                    tr("Set Default", "设为默认"), details: type.identifier + "\n" + tr("Current app: ", "当前应用：") + current)
            else { return }
            NSWorkspace.shared.setDefaultApplication(at: Bundle.main.bundleURL, toOpen: type) { error in
                if let error { DispatchQueue.main.async { report(error) } }
            }
        }
    }

    func restart() {
        let token = UUID().uuidString
        let path = support.appendingPathComponent("Restart-\(token).json")
        guard saveSession(path), savePreferences(), let executable = Bundle.main.executableURL else { return }
        do {
            let process = Process()
            process.executableURL = executable
            var environment = ProcessInfo.processInfo.environment
            environment["MULTIPAD4_RESTART"] = token
            process.environment = environment
            try process.run()
            quitting = true
            NSApp.terminate(nil)
        } catch { report(error) }
    }
}

extension Document {
    var fileLocked: Bool {
        guard let url else { return false }
        return (try? url.resourceValues(forKeys: [.isUserImmutableKey]).isUserImmutable) == true
    }
    func setFileLock(_ locked: Bool) throws {
        guard var path = url else { return }
        var attrs = URLResourceValues()
        attrs.isUserImmutable = locked
        try path.setResourceValues(attrs)
        editor.readOnly = locked
        refresh()
    }
}
