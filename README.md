# MultiPad4

English | [简体中文](README_zh.md)

**MultiPad4** is a native multi-document text editor for **Windows and macOS**. Edit files side by side, search across open tabs and folders, and work with large files on demand. Each document keeps its own selection, undo history, encoding and language settings.

| Platform | Windows | macOS |
| --- | --- | --- |
| Supported systems | Windows 10 and 11, x64 | macOS 13 or later, Apple Silicon and Intel |
| Native interface | C++20 and Win32, tabbed MDI windows | Swift and AppKit, native windows and tabs |
| Tools | Bundled plugins and compatible Notepad++ DLLs | Built-in tools and dockable sidebars |
| Guides | [Using the editor](#windows) · [Build](#build-on-windows) | [Using the editor](#macos) · [Build and package](#build-on-macos) |

## Features on both platforms

- **Editing** — Use multiple selections, bookmarks, code folding, syntax highlighting and customizable themes.
- **Search** — Find and replace plain text or regular expressions in a selection, across tabs or throughout a folder. Jump from a result to the matching line.
- **Files** — Work with UTF-8, UTF-16 and legacy encodings, preserve line endings and restore unsaved drafts with session recovery enabled.
- **Large files** — By default, supported files of 300 MiB or more open in an on-demand editor. Edit a section, search the entire file and save the full document.
- **Projects and code** — Organize files into projects, inspect Git history and connect an external language server for completion, navigation and formatting.

## Screenshots

| Windows · Code completion | macOS · File browser and search results |
| --- | --- |
| [![C++ completion and signature help on Windows](screenshots/lsp-calltip.png)](screenshots/lsp-calltip.png) | [![Editor with file browser and search results on macOS](docs/screenshots/macos-editor-results.png)](docs/screenshots/macos-editor-results.png) |

[Windows Git Blame](screenshots/git.png) · [macOS editor](docs/screenshots/macos-editor.png) · [macOS search panel](docs/screenshots/macos-editor-search.png)

## macOS

Press ⌘O to open a file, ⌘N for a new tab or ⇧⌘N for a separate window. Drag a tab out to move it to its own window. Use ⌘F to find text, ⌥⌘F to replace it and ⇧⌘F to search files in a folder.

Choose Quartz or Metal under **Settings → Advanced Settings → Rendering Technology**. The change takes effect immediately across all tabs.

MultiPad4 stores preferences in UserDefaults and keeps sessions, drafts and language server settings in `~/Library/Application Support/MultiPad4/`. For portable mode, place an empty `.portable` file next to `MultiPad4.app` in a writable folder. The app then uses the adjacent `data` folder.

Project management, the language server client, Git tools and text conversions are built into the Mac app. It does not load Windows plugin DLLs. See the [macOS guide](docs/MACOS.md) for shortcuts, configuration and platform differences.

## Windows

Press Ctrl+O to open a file and Ctrl+Tab to switch documents. Tile or cascade document windows to compare files. Use Ctrl+F to find text, Ctrl+H to replace it and Ctrl+Shift+F to search files in a folder.

### Releases, updates and settings

Builds from the current source show `v0.8.1` in the About dialog and report `0.8.1.0` in Windows executable metadata.

**Before updating from MinGW**, install the [Microsoft Visual C++ x64 runtime](https://aka.ms/vc14/vc_redist.x64.exe). Both release packages require it. See [update and recovery instructions](config/UPDATE.md), also available offline in `config/UPDATE.md`.

Official release builds check for updates automatically. Use **Help → Check for Updates** to check on demand or **Help → Check for Updates Automatically** to change the preference. If you accept an update, MultiPad4 verifies the package for the installed channel against the SHA-256 published by GitHub, then closes and restarts. The installation directory must be writable.

**Recovering from a v0.6 clang-cl startup error.** If Windows reports an incorrect side-by-side configuration (error 14001), the editor cannot run its updater. Keep the original folder and back up your settings. Extract a working [release](https://github.com/missdeer/multipad4/releases) into a new writable folder, for example the v0.6 MSVC SSE4.2 package. For portable installations, copy `.portable` and `data/` before starting. Restore plugin settings from `plugins/Config/` and check disabled plugins. Keep the new package's executables and DLLs together.

Settings normally live in `%APPDATA%/MultiPad4/MultiPad4.ini`; `MULTIPAD4_SETTINGS` can select another INI path. To use portable mode, create an empty `.portable` file alongside `MultiPad4.exe` in a writable folder. On the next launch, MultiPad4 stores settings and the exit session in `data` and automatic backups of untitled drafts in `data/AutoSave`. This takes precedence over `MULTIPAD4_SETTINGS`. Close MultiPad4 before moving the entire folder.

Behavioral parity with notepad4 is still being verified. See [project scope](docs/PROJECT_SCOPE.md), [migration history](docs/MIGRATION_STATUS.md), and [acceptance checks](docs/MIGRATION_ACCEPTANCE.md).

### Windows features

- **Multiple documents and docking.** Real MDI child windows, tab switching and drag reordering, independent undo stacks, Ctrl+Tab, and cascading/tiling. Tabs have individual close buttons. Right-click a tab to close it, close tabs to one side, close other tabs, or close all tabs. Tabs backed by an existing file also offer Windows Shell commands. Search results and plugin panes can dock, float, or hide. Use **Settings → Document Tab Settings** to choose the tab title font, size, and variable or fixed width. Maximized documents show the file type icon beside the menu bar.
- **Files and encodings.** Open multiple files, drag and drop, use command-line arguments or single-instance reuse, and use Save, Save As, Save Copy, or Save All. The editor detects and converts UTF-8, UTF-16, and code pages, preserves BOMs and line endings, and supports file variables, backups, history, and favorites. If automatic decoding fails, ISO-8859-1 (Latin-1) lets the editor open the file as text and preserve the original bytes when saved without edits in that encoding. Explicitly selected UTF-8 still requires valid UTF-8. MultiPad4 watches every open file for external changes. It reloads clean documents automatically and asks before discarding unsaved edits.
- **Editing and languages.** Advanced selection and line operations, conversion, sorting, alignment, and insertion. The editor supports language detection, folding, bookmarks, occurrence highlighting, completion, auto-indent, auto-pairing, and LaTeX input. URLs and common ASCII email addresses are underlined; Ctrl+click opens them with the default application, with HTTPS used for `www.` addresses. Link detection is disabled in on-demand large-file mode and above the upstream 256 MiB highlighting threshold. **View → Change History Marker** shows unsaved edits in blue and saved edits in green. Tracking must start before editing; it is unavailable in on-demand large-file mode.
- **Find and replace.** A modeless Find/Replace/Find in Files/Mark dialog supports plain text, extended escapes, regular expressions, counting, and search/replace in the current or all open documents. Ctrl+F focuses the Find field. Ctrl+H, Ctrl+Shift+F, and Ctrl+M open the other tabs. F7 shows results with folding, match highlighting, and navigation. The search dialog has English and Simplified Chinese labels. [Search UI](docs/SEARCH_MIGRATION.md)
- **Directory search and replacement.** Windows thread pools run up to eight search workers with file filters, recursion, hidden-directory options, cancellation, and error counts. Open files are searched using their current buffers, including unsaved edits. Large decoded snapshots and dense match lists spill to temporary files, and the results pane displays matches in pages. Eligible case-sensitive literal searches stream decoded text and avoid retaining snapshots for files without matches. Directory searches use the dialog's filters and traverse independently of `.gitignore`. Replacement handles one file at a time: closed-file matching and saving run in the background with version checks before commit; ordinary open buffers use revision-checked snapshots and apply prepared edits on the UI thread as one undo action. Open mapped documents retain their owner-thread matcher. [File search](docs/FILE_SEARCH.md) · [Streaming search](docs/FILE_STREAM_PERFORMANCE.md) · [Replacement behavior and checks](docs/FILE_REPLACEMENT_PERFORMANCE.md)
- **Sessions and Windows integration.** Enable **Settings → Restore Previous Session on Startup** to reopen tabs in order after a normal exit, including unsaved drafts and edits. Restored drafts and edits remain marked as modified. The editor offers a configurable toolbar, a 13-part status bar, INI settings, autosave history, run commands, and printing. English and Simplified Chinese resources cover untitled document titles, save filters, search and style dialogs, system integration, and the Matepath and OpenDocuments panes. **Settings → File Associations** registers extensions and embedded file type icons for the current user. Select MultiPad4 as the default handler in Windows Default Apps. [File type icons](res/icons/README.md)

The system integration dialog also configures the Explorer context menu, taskbar Jump List, and optional registry-based Windows Notepad replacement. Enabling or disabling Notepad replacement requests administrator access through the bundled `multipad4-registry.exe`; an existing replacement owned by another application must be disabled there first. Disable MultiPad4's replacement before moving or deleting its installation.

### Responsiveness and DPI

Long-line and selection statistics run incrementally; unfinished status fields show `...`. Only LSP Client provides word completion. Without a connected server that supports completion, no suggestions appear. Ordinary Count, Mark, and Find All use resumable Scintilla searches; results display 64 hits per page. Canceling or closing a search retires its work in the background with bounded outstanding jobs. Shutdown may still wait for outstanding I/O.

Autosave captures text in adaptive chunks and writes complete, consistent snapshots in the background. Tab/title refresh, status presentation, settings writes, theme enumeration, session capture, editing transforms, and RTF export also avoid repeated scans or copies. Measurements and their conditions are recorded in the [performance review](docs/PERFORMANCE_REVIEW.md), [ordinary search](docs/ORDINARY_SEARCH_STORAGE.md), [search cancellation](docs/SEARCH_CANCELLATION_PERFORMANCE.md), and [autosave](docs/AUTOSAVE_CAPTURE_PERFORMANCE.md) reports.

Native controls, including Matepath and OpenDocuments panes, use system fonts for their window DPI. Editor text keeps its configured font size and zoom. Physical mixed-DPI dragging and IME behavior still require manual verification. [DPI validation](docs/DPI_FONTS.md)

### Language and style

The editor loads 90 language configurations from `config/languages/default.xml` and falls back to embedded defaults if needed. Open **Language and Style** (Ctrl+F12) to edit syntax colors, fonts, keywords, and additional extensions, preview changes in the active document, and apply them to the current document or to all documents, including new ones.

The editor ships with 24 presets in its native XML format, including light and dark palettes and 22 converted Notepad++ presets. Theme import accepts MultiPad4 XML. [Language configuration](docs/LANGUAGE_CONFIGURATION.md) · [Bundled themes](config/themes/README.md)

### On-demand large-file editing

By default, files **≥300 MiB** use an editable on-demand document. Read-only sliding mappings, a persistent piece tree, an append-only edit journal, and lazy line indexes retain the full document state, while Scintilla displays an editing window of approximately 128 KiB around the current position. Opening and ordinary typing do not require copying the entire file or building a complete line table first.

This mode supports editing at the beginning, middle, and end of a file, global undo/redo, saving to the original path, and saving a copy. Full-document search, regular expressions, replacement, counting, Find All, marking, and jumps to line starts operate directly on the document model. Expensive single-document operations can run in the background and be canceled; plain-text scans use up to eight threads.

In the existing warm-cache benchmark, the median time across five runs to open a 5 GiB file and display an editable first screen was approximately **9.7 ms**. This result applies to the specified machine and data, excludes process startup, and does not measure full-file scanning. Saving the entire file and building an exact line index for the first time still have linear costs. Editor plugins, global multi-selection, full-document Select All, printing, and some encoding/advanced operations require explicitly switching to a complete Scintilla document through `Full editor...`.

See [On-demand editable documents](docs/MAPPED_EDITING.md) and [Parallel large-file search](docs/PARALLEL_SEARCH_EXPERIMENT.md) for implementation details, benchmark conditions, raw data, and compatibility limits.

### Bundled plugins

The default build includes nine plugin DLLs. Set a plugin's CMake option to `OFF` to omit it.

| Plugin | Features | CMake option |
| --- | --- | --- |
| Matepath | **Plugins → Matepath → File Browser** opens the Windows Shell browser. Navigate folders with an address field or folder picker, use common file-type filter presets or a custom pattern, sort files, show hidden files, refresh, or locate the active document. Paths are subject to the upstream `MAX_PATH` limit, and icon loading can pause navigation in large folders. [Matepath plugin](docs/MATEPATH_MIGRATION.md) | `MULTIPAD4_BUILD_MATEPATH` |
| OpenDocuments | **Plugins → OpenDocuments → Open Documents** shows the tab order, active document, and unsaved changes in a dockable list. Double-click an entry or press Enter to switch to it. [OpenDocuments plugin](docs/OPEN_DOCUMENTS_PLUGIN.md) | `MULTIPAD4_BUILD_OPEN_DOCUMENTS` |
| Project | **Project → Edit Projects…** groups files and folders into projects. **Project → Project Pane** opens a dockable list for switching projects and opening members. Loading a folder opens its immediate files. [Project plugin](docs/PLUGINS.md#project-插件) | `MULTIPAD4_BUILD_PROJECT` |
| LSP Client | External language servers provide completion, signature help, hover, code navigation, references, workspace symbols, formatting, and diagnostics. Configured servers start automatically for matching files. [Setup and scope](docs/LSP_CLIENT.md) | `MULTIPAD4_BUILD_LSP_CLIENT` |
| Git Blame | Current-line author, date and commit summary, a commit details card, and read-only commit diffs. Requires `git.exe` on PATH. [Git Blame](docs/GIT_BLAME.md) | `MULTIPAD4_BUILD_GIT_BLAME` |
| Base64 | Encode and decode selections, including URL-safe encoding, hex output, and HTML-embedded images. | `MULTIPAD4_BUILD_BASE64` |
| Action on Selection | Open selected paths or links, evaluate expressions, search online, and run custom actions. | `MULTIPAD4_BUILD_SELECTION_ACTIONS` |
| Text Transliteration | Convert full-width and half-width text, Simplified and Traditional Chinese, Japanese kana, and other scripts. | `MULTIPAD4_BUILD_TEXT_TRANSLITERATION` |
| Web Tools | Format or minify code, evaluate JavaScript expressions, and convert HTML entities and URL escapes. | `MULTIPAD4_BUILD_WEB_TOOLS` |

Matepath and OpenDocuments restore pane visibility, dock position and size, and floating coordinates from `plugins/Config/Matepath.ini` and `plugins/Config/OpenDocuments.ini`.

### Language servers and Git history

Install language servers separately. **LSP Client → More Options → Configure Servers** creates `plugins/Config/LSPClient.json` from the bundled example. After editing and saving it, use **Restart All LSP Servers**; later launches automatically start configured servers when matching files are opened or activated. Completion lists show signature details, and hover/signature popups use code coloring, overload arrows, and active-parameter highlighting. Ctrl+Alt+Space requests completion, Ctrl+Alt+Shift+Space requests signature help, and Alt+F12 opens a definition. The LSP Client menu also exposes navigation, references, workspace symbols, and formatting, including optional format on save.

LSP attaches only to documents with a saved path, using UTF-8 Scintilla buffers up to 8 MiB; untitled and on-demand documents are skipped. Snippet insertion, rename/workspace edits, semantic tokens, and inlay hints are not implemented. [Configuration and limits](docs/LSP_CLIENT.md)

**Plugins → GitBlame** toggles inline annotations, refreshes attribution, or opens commit details. Hover over the note for details, click to keep the card open, and use **Open Commit** to open the full diff in a read-only tab. Blame includes unsaved edits without changing the saved file. Queries run in the background and require a tracked file in a Git repository with an existing HEAD. UTF-16, CR-only line endings, and snapshots above 16 MiB are excluded; external commits or checkouts may require a refresh. [Behavior and limits](docs/GIT_BLAME.md)

![Git Blame and commit details on Windows](screenshots/git.png)

### Notepad++ plugins and plugin management

Unicode x64 plugins are loaded from `plugins/<name>/<name>.dll` under the executable directory. The host provides plugin menus, shortcuts, notifications, message routing to the active document, and docking panes. Integration checks use real JsonTools, XMLTools, mimeTools, NppConverter, and NppExport DLLs.

**Plugins → Plugins Admin** supports catalogue search and batch installation, updates, removal, disabling, and enabling. After closing the editor and unloading plugin DLLs, MultiPad4 uses WinHTTP with Windows proxy settings to download packages over HTTPS, verifies them with SHA-256, and restores the session on relaunch. Plugin management requires a writable installation directory. Logs record failures and the location of any retained backups.

The compatibility layer implements only part of the Notepad++ API. **A plugin's presence in the catalogue does not establish compatibility.** The catalogue is a pinned snapshot and does not refresh automatically over the network. External lexers, dual views, and the complete dark-theme API are among the features not provided. Loading diagnostics are written to `plugins/Config/MultiPad4-plugin-load.log`. See [PLUGINS.md](docs/PLUGINS.md) for the compatibility layer; the newer [PLUGIN_ADMIN.md](docs/PLUGIN_ADMIN.md) takes precedence for plugin management.

## Build on macOS

Install Xcode, CMake 3.25+ and Ninja. Run the commands below from the repository root. The repository includes Scintilla and the Cocoa backend. The first configure downloads and verifies Google Highway 1.4.0.

### Build and test on your Mac

```sh
cmake --preset macos
cmake --build --preset macos
ctest --preset macos
open cmake-macos-build/MultiPad4.app
```

Run the window tests in a logged-in graphical session. The [macOS test guide](docs/MACOS.md#验证) covers file handling, document isolation, window behavior, printing, built-in tools and large files.

### Build a Universal Release

For a single app that runs on Apple Silicon (`arm64`) and Intel (`x86_64`) Macs running macOS 13 or later, run the following commands. You can skip the local build above.

```sh
./build-universal-release.sh
open out/universal/MultiPad4.app
```

The script builds both architectures in Release mode, combines them with `lipo` and verifies the ad hoc signature. You can run the app locally without a Developer ID certificate.

### Sign and notarize a DMG for distribution

You need a Developer ID Application signing identity. If you don't already have a Keychain profile for notarization, create one and follow the prompts.

```sh
xcrun notarytool store-credentials multipad4
```

Set `NOTARY_PROFILE` to the profile name. Set `SIGN_ID` if your signing identity differs from the default in [package-macos.sh](package-macos.sh).

```sh
NOTARY_PROFILE=multipad4 ./package-macos.sh
```

The script uses `out/universal/MultiPad4.app` by default. To package another build, pass its path as the first argument, for example `cmake-macos-build/MultiPad4.app`. If `dmg-background.tiff` is present, allow your terminal to control Finder when prompted so it can arrange the DMG window.

The script signs the app and DMG, submits each to Apple for notarization and staples both tickets. After both succeed, it writes `out/dist-macos/MultiPad4.app` and `out/dist-macos/MultiPad4.dmg`. Review the [third-party notices](THIRD_PARTY.md) before distribution.

## Build on Windows

Requires Windows 10/11, VS 2022 Desktop development with C++ (including the Windows SDK), CMake 3.25+, Ninja, and C++20. Qt and MFC are not required.

From the repository root, run the following in an x64 VS Developer Command Prompt.

```powershell
cmake --preset msvc-x64
cmake --build --preset msvc-x64
ctest --preset msvc-x64
.\cmake-msvc-build\multipad4.exe + .\src\win32\MainFrame.cpp .\src\win32\FileIO.cpp
```

The `msvc-release` preset enables link-time optimization in Release builds. The local development wrappers and their setup are documented in [AGENTS.md](AGENTS.md).

[Windows Build](.github/workflows/msvc-build.yml) normally builds x64 Release at SSE4.2 with MSVC, clang-cl, Intel oneAPI, MINGW64 GCC/Clang, UCRT64 GCC/Clang and CLANG64. The first three run CTest. The five MSYS2 jobs start the packaged editor, check all nine plugins and edit and save a file. Ordinary CI builds have no update channel. Manual dispatch with `specialized` also builds AVX2 and AVX512 for comparisons.

Starting with [v0.8](https://github.com/missdeer/multipad4/releases/tag/v0.8), choose **multipad4-x64.zip** (clang-cl) or optionally **multipad4-x64-intel.zip** (oneAPI). Both target SSE4.2. Each release keeps [24 legacy names](docs/performance/ISA_UPGRADE.md) so older clients can skip versions. The three oneAPI names deliver exact copies of the Intel package and the other 21 deliver exact copies of the standard package. Keep the bundled helper, plugins, configuration, runtimes and notices alongside the editor.

### MinGW-w64

For a MinGW-w64 x64 build, install GCC, binutils (windres), CMake, and Ninja.
The existing local wrappers select the MinGW64 toolchain by directory name:

```powershell
New-Item -ItemType Directory -Force cmake-mingw64-build
bash -lc "cmake-reconfigure cmake-mingw64-build"
bash -lc "cmake-build cmake-mingw64-build"
ctest --test-dir cmake-mingw64-build --output-on-failure
```

On other machines, the `mingw64-x64` configure/build/test presets can be used
from an MSYS2 MinGW64 terminal. Keep the selected toolchain's `bin` directory
on PATH when launching the executable, or deploy its runtime DLLs alongside it.

### SIMD build options

`CMakeLists.txt` provides the `MULTIPAD4_SIMD` cache option with three choices, defaulting to `SSE4.2`. The application, file layer, native lexers, and Scintilla use the same instruction-set setting. CMake checks the selected value and compiler support at configure time.

| CMake option | MSVC / oneAPI compiler flag |
|---|---|
| `-DMULTIPAD4_SIMD=SSE4.2` | `/arch:SSE4.2` |
| `-DMULTIPAD4_SIMD=AVX2` | `/arch:AVX2` |
| `-DMULTIPAD4_SIMD=AVX512` | `/arch:AVX512` |

For example, configure with `cmake --preset msvc-x64 -DMULTIPAD4_SIMD=AVX2` in a VS Developer Command Prompt, then build with the corresponding build preset. All three variants require an x64 toolchain. The whole executable requires CPU and OS support for that minimum. [Google Highway](docs/performance/HIGHWAY.md) selects supported vector targets for file, search, layout and image scans. All three builds use the pinned Highway 1.4.0 archive. For an offline build, pass `-DFETCHCONTENT_SOURCE_DIR_HIGHWAY=<absolute path>` with that exact revision. The license ships in `config/Highway.License.txt`.

Application-side SIMD is used for UTF-8/UTF-16/ASCII detection, line-ending statistics, indentation detection, and some graphics operations. See [SIMD_MIGRATION.md](docs/SIMD_MIGRATION.md) for boundary regression checks and scope.

## Windows testing and validation

Integration tests and QA/benchmark commands run in `multipad4-tests.exe` (built with `BUILD_TESTING=ON`). The shipped editor excludes these test entry points.

The MSVC, clang-cl and oneAPI baseline jobs build with `BUILD_TESTING=ON` and run the full CTest suite. Run `ctest --test-dir cmake-msvc-build -N` to list the tests enabled for your configuration, Python and plugins. Shipped archives exclude test hosts. The table covers the main tests.

| CTest name | Main coverage |
|---|---|
| `scintilla_line_index` | LF/CRLF/CR line counts and offsets across scalar/SIMD boundaries, with both line-index widths |
| `fileio_roundtrip` | Encodings, Chinese/emoji, line endings, lossless binary-file fallback, strict UTF-8, and failed-save protection |
| `editor_integration` | Win32/Scintilla windows, MDI isolation, tab commands, search/replace, styles, settings, autosave, restoration of unsaved tabs, and bundled plugins |
| `simd_boundaries` | Guard pages, random input, invalid/truncated encodings, line endings across blocks, and graphics tail boundaries |
| `lazy_document` | Piece tree, random edits, snapshots, transactions, undo/redo, index reuse, and failed-save protection |
| `large_file_integration` | On-demand view editing/saving, full-document search/replace, cancellation, encodings, and conversion to the full editor |
| `file_search` | Serial/parallel consistency, directory filtering, encodings, regex, open-document handoff, and cancellation |
| `reverse_search`, `file_stream`, `regex_iterator`, `hit_archive` | Reverse matching, eligible literal streaming, regex iteration, and bounded match archives |
| `file_replace`, `file_replacement_integration` | Background file replacement, encoding parity, commit conflicts, cancellation, open-buffer undo, and result navigation |
| `search_retirement`, `search_retirement_ui`, `ordinary_search_storage` | Canceled job lifetime, stale-result rejection, and resumable Count/Mark/Find All storage |
| `append_block`, `piece_read`, `directory_watch` | Packed edit storage, direct piece reads, and directory notification handling |
| `single_instance_integration` | Process startup and single-instance/window reuse; skipped if a MultiPad4 window is already open |
| `plugin_maintenance` | Enable/disable/removal in isolated temporary directories, batch rollback, failed downloads, and rejection of invalid metadata |
| `thread_pool` | Task lifetime, exception propagation, nested work, and concurrency limits |
| `lexer_configuration_baseline`, `lexer_behavior_baseline` | Language data and runtime lexer behavior against the pinned upstream baseline |
| `configuration_integration` | XML language configuration, native themes, and style configurator |
| `editor_without_plugins` | Editor and session behavior with plugin loading disabled |
| `tab_strip`, `tab_strip_layout`, `frame_refresh`, `dpi_fonts` | Tab close buttons/layout, frame refresh state, and native control fonts across DPI changes |
| `status_statistics`, `status_presentation`, `indent_read`, `modeline_preferences` | Incremental status data, presentation caching, indentation reads, and file-variable preferences |
| `edit_transforms`, `comment_commands`, `save_whitespace`, `rich_text` | Editing/undo parity, comments, save-time whitespace handling, and clipboard export |
| `autosave_capture`, `session_capture`, `settings_profile`, `theme_enumeration` | Consistent backups, relaunch state, INI persistence, and theme discovery |
| `printing_separator`, `deferred_queue`, `plugin_index`, `app_update` | Print layout, deferred work, plugin routing indexes, and application update validation |
| `configuration_data_equivalence`, `lexer_inventory_coverage`, `lexer_inventory_hashes` (Python) | XML data, lexer inventory coverage, and hashes normalized for checkout line endings |
| `bundled_pane_restart` (Matepath and OpenDocuments enabled) | Docked, floating, and hidden pane layouts across process restarts |
| `lsp_protocol_transport`, `lsp_editor_integration` (LSP Client enabled) | Protocol framing, UTF-16 positions, server lifecycle, completion/undo, navigation, formatting, popup presentation, and stale-response rejection; optional real-server checks |
| `git_blame` (Git Blame enabled) | Real temporary repositories, Unicode paths, unsaved edits, encoding restrictions, parsing, and cancellation; annotation/card/diff behavior is covered by editor integration |
| `notepadpp_plugins` (five DLLs present at configure time) | Commands, panes, exports, and document routing for five real plugins |

Generate the resource inventory, command-routing report, and rendered windows with:

```powershell
python tools/inventory_notepad4.py
.\cmake-msvc-build\multipad4-tests.exe --migration-report tmp/migration-status-check.json
python tools/check_migration.py tmp/migration-status-check.json
.\cmake-msvc-build\multipad4-tests.exe --qa-render tmp/qa-render
```

Resource counts and command routing establish entry-point coverage only. Window rendering and automated regression checks do not replace interactive acceptance testing. Behavioral parity across all languages, dialogs, and dynamic menus, mouse dragging, IME input, multi-monitor DPI, actual printing, and real system integration still require individual verification.

## Frameworks and source

Both platforms use the same Scintilla core and C++ lexers from notepad4. They also share the on-demand document model in [LazyDocument.cpp](src/LazyDocument.cpp). The Windows app uses [Win32](src/win32/). The macOS app uses [Swift and AppKit](src/macOS/) with the [Cocoa backend](src/macOS/Cocoa/).

- notepad4 application source and resource baseline: `3rdparty/notepad4`.
- notepad4's optimized Scintilla: `3rdparty/notepad4-scintilla/scintilla`.
- Matepath Shell directory list: `3rdparty/matepath`.
- Notepad++ search/plugin-management reference resources and plugin API: `3rdparty/notepad-plus-plus`, `3rdparty/notepad-plus-plus-plugin-api`.

On Windows, the main frame and document windows use the native MDI API. A Windows common control provides document tabs. The host lays out docked and floating panes with Win32 windows and restores the existing plugin layout settings.

`cmake/Matepath.cmake` generates the host-compatible Matepath source in the build directory. The notepad4 application/configuration baseline is `3fcfb70fd0d3c8802100c85f7293ccb326aa8b64`; its Scintilla fork is separately synchronized to `94f2fd3fabd9af0e02b881eeb1670bb19346297b` (2026-12-16), retaining MultiPad4's completion and calltip extensions. LSP Client and Git Blame are native Win32 implementations informed by Kate, with no Qt/KDE runtime dependency. See [THIRD_PARTY.md](THIRD_PARTY.md) for provenance, pinned revisions, and licenses.

## License

Independent documentation and selected standalone benchmark scripts have
separate terms. The editor and its build inputs keep their existing licenses.
See [NO CLAUDE Reciprocal License 1.0](NO-CLAUDE.md) for the exact scope.

MultiPad4's original editor code is licensed under GNU GPL version 3 or later (GPL-3.0-or-later). Third-party code, data and assets retain their original license terms. [GPL text](LICENSE)

The third-party license review documents redistribution terms and open questions for the bundled themes, plugin catalog, and toolbar assets. [Third-party license review](THIRD_PARTY.md#redistribution-status)
