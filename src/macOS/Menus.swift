import AppKit
import UniformTypeIdentifiers

private final class Command: NSMenuItem, NSMenuItemValidation {
    var run: () -> Void = {}
    var check: () -> Bool = { false }
    var canRun: () -> Bool = { true }
    @objc func invoke() { run() }
    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        state = check() ? .on : .off
        return canRun()
    }
}

extension NSMenu {
    func add(
        _ title: String, _ key: String = "", _ flags: NSEvent.ModifierFlags = .command,
        check: @escaping () -> Bool = { false }, enabled: @escaping () -> Bool = { true },
        _ action: @escaping () -> Void
    ) {
        let item = Command(title: title, action: #selector(Command.invoke), keyEquivalent: key)
        item.target = item
        item.run = action
        item.check = check
        item.canRun = enabled
        item.keyEquivalentModifierMask = flags
        addItem(item)
    }
    func group(_ title: String) -> NSMenu {
        let menu = NSMenu(title: title)
        addItem(withTitle: title, action: nil, keyEquivalent: "").submenu = menu
        return menu
    }
    func separator() { addItem(.separator()) }
    func toggle(_ title: String, _ key: String, inverse: Bool = false, apply: @escaping () -> Void = {}) {
        add(title, check: { prefs.bool(forKey: key) != inverse }) {
            prefs.set(!prefs.bool(forKey: key), forKey: key)
            apply()
        }
    }
}

extension Application: NSMenuDelegate {
    func options(_ tag: Int) -> NSMenu {
        let menu = NSMenu(
            title: tag == 4
                ? tr("Language", "语言")
                : tag == 6
                    ? tr("Line Endings", "换行符")
                    : tag == 8 ? tr("Reload with Encoding", "以指定编码重新载入") : tr("Encoding", "编码"))
        if tag == 4 {
            menu.add(tr("Reload Language Configuration", "重新加载语言配置")) {
                do { try self.reloadLanguages() } catch { report(error) }
            }
            menu.add(tr("Open Language Configuration Folder", "打开语言配置目录")) {
                do {
                    try FileManager.default.createDirectory(
                        at: Configuration.directory, withIntermediateDirectories: true)
                    NSWorkspace.shared.open(Configuration.directory)
                } catch { report(error) }
            }
            menu.add(tr("Language and Style…", "语言与样式…")) { self.customizeLanguage() }
            menu.separator()
            for language in Language.all {
                if language.variants.count > 1 {
                    let group = menu.group(language.name)
                    for (id, dialect, _) in language.variants {
                        var selected = language
                        selected.dialect = dialect
                        selected.variantID = id
                        group.add(
                            Language.variantName(id),
                            check: {
                                self.active?.editor.language.id == selected.id
                                    && self.active?.editor.language.variantID == id
                            }
                        ) {
                            self.active?.editor.setLanguage(selected)
                            self.active?.refresh()
                        }
                    }
                    continue
                }
                menu.add(language.name, check: { self.active?.editor.language.id == language.id }) {
                    self.active?.editor.setLanguage(language)
                    self.active?.refresh()
                }
            }
        } else if tag == 6 {
            for eol in EOL.allCases {
                menu.add(
                    eol.rawValue, check: { self.active?.editor.eol == eol }, enabled: { self.active?.large == nil }
                ) {
                    guard let e = self.active?.editor, !e.readOnly else { return }
                    e.eol = eol
                    e.send(SCI_CONVERTEOLS, eol.mode)
                    self.active?.refresh()
                }
            }
        } else {
            for codec in Codec.all {
                menu.add(
                    codec.name, check: { self.active?.editor.codec == codec }, enabled: { self.active?.large == nil }
                ) {
                    guard let doc = self.active else { return }
                    if tag == 8 {
                        doc.reload(as: codec)
                    } else {
                        doc.editor.codec = codec
                        doc.refresh()
                    }
                }
            }
        }
        return menu
    }

    func menuNeedsUpdate(_ menu: NSMenu) {
        menu.removeAllItems()
        let key = menu.identifier!.rawValue
        if key == "themes" {
            populateThemes(menu)
            return
        }
        let paths = prefs.stringArray(forKey: key) ?? []
        if key == "favorites" {
            menu.add(
                tr("Toggle Favorite", "切换收藏"), check: { self.active?.url.map { paths.contains($0.path) } ?? false }
            ) {
                guard let path = self.active?.url?.path else { return }
                prefs.set(paths.contains(path) ? paths.filter { $0 != path } : paths + [path], forKey: key)
            }
            menu.separator()
        }
        for path in paths {
            menu.add((path as NSString).abbreviatingWithTildeInPath) {
                self.open(URL(fileURLWithPath: path), fromRecent: key == "recent")
            }
        }
        if key == "recent" {
            menu.separator()
            menu.add(tr("Clear Menu", "清除菜单")) {
                prefs.removeObject(forKey: key)
                NSDocumentController.shared.clearRecentDocuments(nil)
            }
        }
    }

    func installMenus() {
        let bar = NSMenu()
        NSApp.mainMenu = bar
        let app = bar.group("MultiPad4")
        app.add(tr("About MultiPad4", "关于 MultiPad4")) { NSApp.orderFrontStandardAboutPanel(nil) }
        app.separator()
        app.add(tr("Hide MultiPad4", "隐藏 MultiPad4"), "h") { NSApp.hide(nil) }
        app.add(tr("Hide Others", "隐藏其他"), "h", [.option, .command]) { NSApp.hideOtherApplications(nil) }
        app.add(tr("Show All", "全部显示")) { NSApp.unhideAllApplications(nil) }
        app.separator()
        app.add(tr("Restart MultiPad4", "重新启动 MultiPad4")) { self.restart() }
        app.add(tr("Quit MultiPad4", "退出 MultiPad4"), "q") { NSApp.terminate(nil) }

        let file = bar.group(tr("File", "文件"))
        file.add(tr("New", "新建"), "n") { self.new() }
        file.add(tr("New Window", "新建窗口"), "n", [.command, .shift]) { self.new(separate: true) }
        file.add(tr("Open…", "打开…"), "o") { self.chooseFiles() }
        file.add(tr("Open Folder…", "打开文件夹…")) {
            let picker = NSOpenPanel()
            picker.canChooseFiles = false
            picker.canChooseDirectories = true
            if picker.runModal() == .OK, let path = picker.url { (self.active ?? self.new()).browse(path) }
        }
        for (key, title) in [("recent", tr("Open Recent", "最近打开")), ("favorites", tr("Favorites", "收藏夹"))] {
            let menu = file.group(title)
            menu.identifier = .init(key)
            menu.delegate = self
        }
        file.separator()
        file.add(tr("Close", "关闭"), "w") { NSApp.keyWindow?.performClose(nil) }
        file.add(tr("Close All", "全部关闭"), "w", [.command, .option]) { self.close(self.ordered) }
        file.add(tr("Save", "保存"), "s") { self.active?.save() }
        file.add(tr("Save As…", "另存为…"), "s", [.command, .shift]) { self.active?.save(as: true) }
        file.add(tr("Save Copy…", "保存副本…")) { self.active?.save(copy: true) }
        file.add(tr("Save All", "全部保存"), "s", [.command, .option]) {
            for doc in self.ordered where doc.dirty { if !doc.save() { break } }
        }
        file.add(tr("Save with Original Time", "保存并保留原时间")) {
            if let doc = self.active, let url = doc.url, let date = doc.stamp?.date, doc.save() {
                do {
                    try FileManager.default.setAttributes([.modificationDate: date], ofItemAtPath: url.path)
                    doc.stamp = FileStamp(url)
                } catch { report(error) }
            }
        }
        file.add(tr("Save Backup", "保存备份"), enabled: { self.active?.url != nil }) {
            guard let doc = self.active, let url = doc.url else { return }
            let backup = url.appendingPathExtension("bak")
            guard self.document(at: backup) == nil else {
                report(Failure(tr("The backup is open.", "备份文件已打开。")))
                return
            }
            if FileManager.default.fileExists(atPath: backup.path)
                && !confirm(backup.lastPathComponent, tr("Overwrite", "覆盖"))
            {
                return
            }
            do {
                if let large = doc.large {
                    try large.flush(doc.editor)
                    try large.store.save(backup, copy: true)
                } else {
                    try saveFile(doc.editor.text, to: backup, codec: doc.editor.codec)
                }
            } catch { report(error) }
        }
        file.add(tr("Update File Time", "更新文件时间"), enabled: { self.active?.url != nil }) {
            guard let doc = self.active, let url = doc.url, doc.stamp == FileStamp(url), doc.large == nil else {
                NSSound.beep()
                return
            }
            do {
                try FileManager.default.setAttributes([.modificationDate: Date()], ofItemAtPath: url.path)
                doc.stamp = FileStamp(url)
            } catch { report(error) }
        }
        file.add(tr("Revert to Saved", "恢复上次保存的版本")) { self.active?.reload() }
        largeMenu(file.group(tr("Large File", "大文件")))
        for tag in [8, 7, 6] {
            let menu = options(tag)
            file.addItem(withTitle: menu.title, action: nil, keyEquivalent: "").submenu = menu
        }
        file.add(
            tr("Lock File on Disk", "锁定磁盘文件"), check: { self.active?.fileLocked == true },
            enabled: { self.active?.url != nil }
        ) {
            guard let doc = self.active else { return }
            do { try doc.setFileLock(!doc.fileLocked) } catch { report(error) }
        }
        file.add(tr("Read Only", "只读模式"), check: { self.active?.editor.readOnly == true }) {
            self.active?.editor.readOnly.toggle()
            self.active?.refresh()
        }
        file.add(tr("File Properties…", "文件属性…"), enabled: { self.active?.url != nil }) {
            guard let doc = self.active, let url = doc.url, let info = FileStamp(url) else { return }
            let alert = NSAlert()
            alert.messageText = doc.name
            alert.informativeText = [
                url.path, doc.editor.codec.name, doc.editor.language.name, String(info.size) + " B",
                info.date.formatted(),
            ].joined(separator: "\n")
            alert.icon = NSWorkspace.shared.icon(forFile: url.path)
            alert.runModal()
        }
        file.add(tr("Open With…", "打开方式…"), enabled: { self.active?.url != nil }) {
            guard let url = self.active?.url else { return }
            let picker = NSOpenPanel()
            picker.directoryURL = URL(fileURLWithPath: "/Applications")
            picker.allowedContentTypes = [.applicationBundle]
            if picker.runModal() == .OK, let chosen = picker.url {
                NSWorkspace.shared.open([url], withApplicationAt: chosen, configuration: .init()) { _, error in
                    if let error { DispatchQueue.main.async { report(error) } }
                }
            }
        }
        file.add(tr("Create Desktop Alias", "创建桌面替身"), enabled: { self.active?.url != nil }) {
            self.active?.desktopAlias()
        }
        file.add(tr("Reveal in Finder", "在访达中显示")) {
            if let url = self.active?.url { NSWorkspace.shared.activateFileViewerSelecting([url]) }
        }
        file.separator()
        file.add(tr("Save Session…", "保存会话…")) {
            let panel = NSSavePanel()
            panel.nameFieldStringValue = "MultiPad4.json"
            if panel.runModal() == .OK, let path = panel.url { _ = self.saveSession(path) }
        }
        file.add(tr("Open Session…", "打开会话…")) {
            let panel = NSOpenPanel()
            if panel.runModal() == .OK, let path = panel.url { self.restore(path) }
        }
        file.add(tr("Page Setup…", "页面设置…")) { NSPageLayout().runModal() }
        file.add(tr("Print Options…", "打印选项…")) { PrintSettings().configure() }
        file.add(tr("Print Selection…", "打印选区…"), enabled: { self.active?.editor.selection.isEmpty == false }) {
            self.active?.printText(selection: true)
        }
        file.add(tr("Print…", "打印…"), "p") { self.active?.printText() }
        let edit = bar.group(tr("Edit", "编辑"))
        for (title, key, selector) in [
            (tr("Undo", "撤销"), "z", "undo:"), (tr("Redo", "重做"), "Z", "redo:"),
            (tr("Cut", "剪切"), "x", "cut:"), (tr("Copy", "复制"), "c", "copy:"),
            (tr("Paste", "粘贴"), "v", "paste:"), (tr("Select All", "全选"), "a", "selectAll:"),
        ] {
            edit.addItem(withTitle: title, action: NSSelectorFromString(selector), keyEquivalent: key)
        }
        editingMenus(edit)
        edit.add(tr("Capture Clipboard Text", "收集剪贴板文本"), check: { self.pasteTarget != nil }) {
            if self.pasteTarget != nil {
                self.setPasteTarget(nil)
            } else {
                let doc = self.new()
                self.setPasteTarget(doc)
                doc.editor.send(SCI_PASTE)
            }
        }
        let find = bar.group(tr("Search", "搜索"))
        find.add(tr("Find…", "查找…"), "f") { self.search.show() }
        find.add(tr("Replace…", "替换…"), "f", [.command, .option]) { self.search.show(replace: true) }
        find.add(tr("Find in Files…", "在文件中查找…"), "f", [.command, .shift]) { self.search.show(files: true) }
        find.add(tr("Find Next", "查找下一个"), "g") { self.search.step() }
        find.add(tr("Find Previous", "查找上一个"), "g", [.command, .shift]) { self.search.step(previous: true) }
        find.add(tr("Replace Next", "替换下一个")) { self.search.step(replace: true) }
        find.add(tr("Use Selection for Find", "以选区为查找内容"), "e") {
            self.search.find.stringValue = self.active?.editor.selected ?? ""
        }
        find.add(tr("Mark…", "标记…"), "m", .control) { self.search.show() }
        find.add(tr("Search Results", "搜索结果"), "\u{f70a}", []) { self.search.showHistory() }
        navigation(find)
        find.add(tr("Go to Line…", "转到行…"), "l") { self.active?.goToLine() }
        find.separator()
        find.add(tr("Toggle Bookmark", "切换书签"), "b") {
            if let e = self.active?.editor { e.toggleBookmark(e.line) }
        }
        find.add(tr("Next Bookmark", "下一个书签"), "b", [.command, .option]) { self.active?.editor.bookmark(next: true) }
        find.add(tr("Previous Bookmark", "上一个书签"), "b", [.command, .shift]) {
            self.active?.editor.bookmark(next: false)
        }
        find.add(tr("Clear Bookmarks", "清除书签")) { self.active?.editor.send(SCI_MARKERDELETEALL, 0) }
        viewMenus(bar.group(tr("View", "查看")))
        let language = options(4)
        let languageMenu = bar.addItem(withTitle: language.title, action: nil, keyEquivalent: "")
        languageMenu.identifier = .init("languages")
        languageMenu.submenu = language
        let settings = bar.group(tr("Settings", "设置"))
        let defaults = settings.group(tr("New Document Defaults", "新建文档默认值"))
        let encoding = defaults.group(tr("Encoding", "编码"))
        let ending = defaults.group(tr("Line Endings", "换行符"))
        let fallback = settings.group(tr("Fallback Encoding", "备用编码"))
        for codec in Codec.all {
            encoding.add(codec.name, check: { (prefs.string(forKey: "newEncoding") ?? "UTF-8") == codec.name }) {
                prefs.set(codec.name, forKey: "newEncoding")
            }
            if !Codec.unicode.contains(codec) {
                fallback.add(
                    codec.name, check: { (prefs.string(forKey: "fallbackEncoding") ?? Codec.latin.name) == codec.name }
                ) {
                    prefs.set(codec.name, forKey: "fallbackEncoding")
                }
            }
        }
        for eol in EOL.allCases {
            ending.add(eol.rawValue, check: { (prefs.string(forKey: "newEnding") ?? "LF") == eol.rawValue }) {
                prefs.set(eol.rawValue, forKey: "newEnding")
            }
        }
        settings.toggle(tr("Detect UTF-16 Without BOM", "检测无 BOM 的 UTF-16 文件"), "skipUnicodeDetection", inverse: true)
        settings.add(tr("File Associations…", "文件关联…")) { self.associateFiles() }
        settings.toggle(tr("Restore Previous Session", "启动时恢复会话"), "restore")
        settings.toggle(tr("Watch Files for Changes", "监视外部文件更改"), "noWatch", inverse: true)
        settings.add(tr("Autosave Settings…", "自动保存设置…")) { self.configureAutosave() }
        settings.add(
            tr("Save Draft Now", "立即备份草稿"), enabled: { self.active?.dirty == true && self.active?.large == nil }
        ) { self.active?.autosave(force: true) }
        settings.add(tr("Autosave History", "自动保存历史")) { self.recoveryHistory() }
        settings.toggle(tr("Save Settings on Exit", "退出时保存设置"), "noSaveOnExit", inverse: true) {
            if prefs.bool(forKey: "noSaveOnExit") { _ = self.savePreferences() }
        }
        settings.add(tr("Save Settings Now", "立即保存设置")) { _ = self.savePreferences() }
        settings.add(tr("Open Autosave Folder", "打开自动保存目录")) {
            let folder = support.appendingPathComponent("AutoSave")
            do {
                try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
                NSWorkspace.shared.open(folder)
            } catch { report(error) }
        }
        settings.toggle(tr("Backup Before Saving", "保存前备份"), "backup")
        settings.toggle(tr("Read File Variables", "读取文件变量"), "noVariables", inverse: true)
        settings.toggle(tr("Remember Search Options", "记住搜索选项"), "noSearchMemory", inverse: true)
        settings.toggle(tr("Use Windows Editor Shortcuts", "启用 Windows 编辑快捷键"), "windowsKeys")
        settings.toggle(tr("Automatic Indentation", "自动缩进"), "noIndent", inverse: true)
        settings.toggle(tr("LaTeX Input with Tab", "使用 Tab 输入 LaTeX 符号"), "latex")
        settings.toggle(tr("Auto-close Pairs", "自动配对"), "pairs")
        pairingOptions(settings.group(tr("Indent and Pair Settings", "缩进与配对设置")))
        settings.toggle(tr("Show Hidden Files", "显示隐藏文件"), "hidden")
        settings.add(tr("Document Tab Settings…", "文档标签设置…")) {
            let panel = TabSettingsPanel()
            if let value = withExtendedLifetime(panel, { panel.run() }) {
                value.save()
                self.setTabs(value)
            }
        }
        settings.add(tr("Tab Width…", "制表符宽度…")) {
            if let e = self.active?.editor, let raw = prompt(tr("Tab Width", "制表符宽度"), String(e.send(SCI_GETTABWIDTH))),
                let width = Int(raw), (1...64).contains(width)
            {
                e.send(SCI_SETTABWIDTH, width)
                self.active?.refresh()
            }
        }
        settings.add(tr("Insert Tabs as Spaces", "以空格代替制表符"), check: { self.active?.editor.send(SCI_GETUSETABS) == 0 })
        {
            if let e = self.active?.editor {
                e.send(SCI_SETUSETABS, 1 - e.send(SCI_GETUSETABS))
                self.active?.refresh()
            }
        }
        let advanced = settings.group(tr("Advanced Settings", "高级设置"))
        let rendering = advanced.group(tr("Rendering Technology", "渲染技术"))
        rendering.add("Quartz", check: { self.renderer == .quartz }) { self.setRenderer(.quartz) }
        rendering.add("Metal", check: { self.renderer == .metal }, enabled: { SCIContentView.supportsMetal() }) {
            self.setRenderer(.metal)
        }
        settings.add(tr("Editor Font…", "编辑器字体…"), ",") {
            let manager = NSFontManager.shared
            manager.target = self
            manager.action = #selector(self.chooseFont)
            manager.setSelectedFont(
                NSFont(
                    name: prefs.string(forKey: "font") ?? "Menlo",
                    size: CGFloat(prefs.object(forKey: "size") as? Int ?? 14)) ?? .systemFont(ofSize: 14),
                isMultiple: false)
            manager.orderFrontFontPanel(nil)
        }
        projects.menu(bar.group(tr("Project", "项目")))
        toolsMenu(bar.group(tr("Tools", "工具")))
        let win = bar.group(tr("Window", "窗口"))
        win.add(tr("Minimize", "最小化"), "m") { self.active?.window.miniaturize(nil) }
        win.add(tr("Zoom", "缩放")) { self.active?.window.zoom(nil) }
        win.add(tr("Next Tab", "下一个标签"), "\t", .control) { self.active?.cycleTab(1) }
        win.add(tr("Previous Tab", "上一个标签"), "\t", [.control, .shift]) { self.active?.cycleTab(-1) }
        win.add(tr("Move Tab to New Window", "将标签移到新窗口")) { self.active?.detachTab() }
        win.add(tr("Merge All Windows", "合并所有窗口")) { self.mergeTabs() }
        for (index, title) in [
            tr("Close Other Tabs", "关闭其他标签"), tr("Close Tabs to Left", "关闭左侧标签"), tr("Close Tabs to Right", "关闭右侧标签"),
        ].enumerated() {
            win.add(title) {
                self.active?.closeRelative(index)
            }
        }
        for (i, title) in [tr("Cascade", "层叠"), tr("Tile Horizontally", "水平平铺"), tr("Tile Vertically", "垂直平铺")]
            .enumerated()
        {
            win.add(title) { self.arrangeWindows(i) }
        }
        win.add(tr("Open Documents", "打开的文档")) { self.listDocuments() }
        win.add(tr("File Windows…", "文件窗口…")) { self.fileWindow.show(self) }
        win.separator()
        NSApp.windowsMenu = win
        let help = bar.group(tr("Help", "帮助"))
        help.add(tr("Check for Updates…", "检查更新…"), enabled: { !self.checkingUpdates }) { self.checkUpdates() }
        help.toggle(tr("Check for Updates Automatically", "自动检查更新"), "automaticUpdates")
        help.separator()
        for (name, path) in [
            (tr("Project Home", "项目主页"), ""), (tr("Releases", "版本发布"), "/releases"),
            (tr("Report Issue", "报告问题"), "/issues/new"), (tr("Wiki", "维基"), "/wiki"),
        ] {
            help.add(name) { NSWorkspace.shared.open(URL(string: "https://github.com/missdeer/multipad4" + path)!) }
        }
        help.add(tr("Command Line Help", "命令行帮助")) { self.commandHelp() }
        NSApp.helpMenu = help
    }

    @objc func chooseFont(_ manager: NSFontManager) {
        guard let source = manager.selectedFont else { return }
        let font = manager.convert(source)
        prefs.set(font.fontName, forKey: "font")
        prefs.set(Int(font.pointSize), forKey: "size")
        for doc in documents { doc.editor.applyStyles() }
    }

    func viewMenus(_ menu: NSMenu) {
        for (title, get, set, on) in [
            (tr("Word Wrap", "自动换行"), SCI_GETWRAPMODE, SCI_SETWRAPMODE, 1),
            (tr("Whitespace", "显示空白字符"), SCI_GETVIEWWS, SCI_SETVIEWWS, 1),
            (tr("Line Endings", "显示换行符"), SCI_GETVIEWEOL, SCI_SETVIEWEOL, 1),
            (tr("Indentation Guides", "缩进参考线"), SCI_GETINDENTATIONGUIDES, SCI_SETINDENTATIONGUIDES, 3),
            (tr("Wrap Symbols", "换行标记"), SCI_GETWRAPVISUALFLAGS, SCI_SETWRAPVISUALFLAGS, 1),
            (tr("Long Line Marker", "长行标记"), SCI_GETEDGEMODE, SCI_SETEDGEMODE, 1),
            (tr("Multiple Selection", "多重选区"), SCI_GETMULTIPLESELECTION, SCI_SETMULTIPLESELECTION, 1),
        ] {
            menu.add(title, check: { self.active?.editor.send(get) == on }) {
                if let e = self.active?.editor { e.send(set, e.send(get) == 0 ? on : 0) }
            }
        }
        menu.add(tr("Highlight Current Line", "高亮当前行"), check: { self.active?.editor.highlightCurrentLine == true }) {
            self.active?.editor.highlightCurrentLine.toggle()
        }
        menu.toggle(tr("Highlight Occurrences", "标记匹配项"), "noOccurrences", inverse: true) {
            self.documents.forEach { $0.editor.invalidateHighlight() }
        }
        for (i, name) in [tr("Line Numbers", "行号"), tr("Bookmark Margin", "书签栏"), tr("Folding Margin", "折叠栏")]
            .enumerated()
        {
            menu.add(name, check: { (self.active?.editor.send(SCI_GETMARGINWIDTHN, i) ?? 0) > 0 }) {
                if let e = self.active?.editor {
                    e.send(SCI_SETMARGINWIDTHN, i, e.send(SCI_GETMARGINWIDTHN, i) == 0 ? (i == 0 ? 56 : 16) : 0)
                }
            }
        }
        menu.add(
            tr("Change History Marker", "修改历史标记"), check: { self.active?.editor.send(SCI_GETCHANGEHISTORY) == 3 },
            enabled: {
                self.active.map { $0.editor.send(SCI_GETCHANGEHISTORY) != 0 || $0.editor.send(SCI_GETUNDOCURRENT) == 0 }
                    ?? false
            }
        ) {
            if let e = self.active?.editor { e.send(SCI_SETCHANGEHISTORY, e.send(SCI_GETCHANGEHISTORY) == 3 ? 1 : 3) }
        }
        editorOptions(menu)
        let fold = menu.group(tr("Folding", "代码折叠"))
        fold.add(tr("Toggle Current Block", "切换当前块")) {
            self.active?.editor.block(.toggle)
        }
        fold.add(BlockCommand.level.title) { self.active?.editor.block(.level) }
        fold.add(tr("Default Levels", "默认折叠级别")) {
            guard let e = self.active?.editor else { return }
            e.send(SCI_COLOURISE, 0, -1)
            var row = 0
            while row < e.send(SCI_GETLINECOUNT) {
                let level = e.send(SCI_GETFOLDLEVEL, row)
                let depth = (level & 0xfff) - 0x400
                if level & 0x2000 != 0 && (0..<16).contains(depth) && e.language.foldMask & (1 << depth) != 0 {
                    e.send(SCI_TOGGLEFOLD, row)
                    if e.language.ignoreInner { row = max(row, e.send(SCI_GETLASTCHILD, row, -1)) }
                }
                row += 1
            }
        }
        fold.add(tr("Collapse All", "全部折叠")) { self.active?.editor.send(SCI_FOLDALL, 0) }
        fold.add(tr("Expand All", "全部展开")) { self.active?.editor.send(SCI_FOLDALL, 1) }
        for level in 1...10 {
            fold.add(tr("Level ", "级别 ") + String(level)) {
                guard let e = self.active?.editor else { return }
                e.send(SCI_COLOURISE, 0, -1)
                for line in 0..<e.send(SCI_GETLINECOUNT) {
                    let flags = e.send(SCI_GETFOLDLEVEL, line)
                    if flags & 0x2000 != 0 && flags & 0xfff == 0x400 + level - 1 { e.send(SCI_TOGGLEFOLD, line) }
                }
            }
        }
        let themes = menu.group(tr("Theme", "主题"))
        themes.identifier = .init("themes")
        themes.delegate = self
        menu.separator()
        menu.add(tr("Zoom In", "放大"), "=") { self.active?.editor.send(SCI_ZOOMIN) }
        menu.add(tr("Zoom Out", "缩小"), "-") { self.active?.editor.send(SCI_ZOOMOUT) }
        menu.add(tr("Actual Size", "实际大小"), "0") { self.active?.editor.send(SCI_SETZOOM, 100) }
        menu.add(tr("Show Search Results", "显示搜索结果"), check: { self.active?.resultDock.visible == true }) {
            guard let doc = self.active else { return }
            if doc.resultDock.results.rows.isEmpty { self.search.showHistory() } else { doc.resultDock.toggle() }
        }
        menu.add(tr("Float Search Results", "浮动搜索结果"), check: { self.active?.resultDock.floating == true }) {
            if let dock = self.active?.resultDock {
                if dock.floating { dock.dock(dock.edge) } else { dock.detach() }
            }
        }
        menu.add(tr("Float Sidebar", "浮动侧边栏"), check: { self.active?.floating == true }) {
            guard let doc = self.active else { return }
            if doc.floating { doc.dockSidebar() } else { doc.floatSidebar() }
        }
        let dock = menu.group(tr("Dock Sidebar", "侧栏停靠位置"))
        for edge in DockEdge.allCases {
            dock.add(edge.label, check: { self.active?.dockEdge == edge && self.active?.floating == false }) {
                self.active?.setEdge(edge)
            }
        }
        menu.add(tr("Dock All Sidebars", "停靠所有侧边栏")) { self.documents.forEach { $0.dockSidebar() } }
        menu.add(tr("Toggle Sidebar", "切换侧边栏"), "s", [.control, .command]) { self.active?.toggleSidebar() }
        menu.toggle(tr("Status Bar", "状态栏"), "hideStatus", inverse: true) {
            self.documents.forEach { $0.showsStatus = !prefs.bool(forKey: "hideStatus") }
        }
        menu.add(tr("Toggle Toolbar", "切换工具栏")) { self.active?.window.toggleToolbarShown(nil) }
        menu.add(tr("Customize Toolbar…", "自定义工具栏…")) { self.active?.window.runToolbarCustomizationPalette(nil) }
        menu.toggle(tr("Large Toolbar Icons", "大工具栏图标"), "largeIcons") {
            for doc in self.documents {
                doc.window.toolbar?.sizeMode = prefs.bool(forKey: "largeIcons") ? .regular : .small
            }
        }
        menu.add(tr("Transparent Window", "半透明窗口"), check: { (self.active?.window.alphaValue ?? 1) < 1 }) {
            if let w = self.active?.window { w.alphaValue = w.alphaValue == 1 ? 0.82 : 1 }
        }
        menu.add(tr("Always on Top", "总在最前"), check: { self.active?.window.level == .floating }) {
            if let w = self.active?.window { w.level = w.level == .floating ? .normal : .floating }
        }
        menu.add(tr("Full Screen", "全屏"), "f", [.control, .command]) { self.active?.window.toggleFullScreen(nil) }
    }
}

extension Application {
    func arrangeWindows(_ mode: Int) {
        guard let frame = active?.window.screen?.visibleFrame else { return }
        let docs = ordered
        for doc in docs where doc.tabs.count > 1 { doc.detachTab() }
        let count = CGFloat(docs.count)
        for (i, doc) in docs.enumerated() {
            var rect = frame
            switch mode {
            case 1:
                rect.size.height /= count
                rect.origin.y = frame.maxY - CGFloat(i + 1) * rect.height
            case 2:
                rect.size.width /= count
                rect.origin.x += CGFloat(i) * rect.width
            default:
                let spacing = CGFloat(24 * (i % 9))
                rect.size = NSSize(width: min(1040, frame.width * 0.8), height: min(700, frame.height * 0.8))
                rect.origin.x += spacing
                rect.origin.y = frame.maxY - rect.height - spacing
            }
            doc.window.setFrame(rect, display: true)
            doc.focus()
        }
    }
}
