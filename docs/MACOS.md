# MultiPad4 for macOS

MultiPad4 是支持 Windows 和 macOS 的原生多文档文本编辑器。macOS 版使用 Swift 和 AppKit，支持 Apple Silicon 和 Intel Mac。两个平台共用编辑核心，窗口、菜单和系统集成分别采用各自的原生框架。

macOS 版将 Windows 版随附的九个插件所提供的功能作为内置工具的验收范围，第三方插件和依赖 Windows 独有能力的功能除外。已实现的功能和仍需验证的差异见[实现与差异](#实现与差异)。

## 构建与启动

需要安装 Xcode、CMake 3.25 或更高版本和 Ninja。在仓库根目录运行以下命令。

```sh
cmake --preset macos
cmake --build --preset macos
ctest --preset macos
cmake --install cmake-macos-build --prefix "$PWD/out/macos"
open out/macos/MultiPad4.app
open -a "$PWD/out/macos/MultiPad4.app" README.md src/macOS/Editor.swift
```

预设使用 Release、当前机器架构和 macOS 13 部署目标。首次配置下载 Google Highway 1.4.0 并校验 SHA-256。离线环境可在配置命令后加 `-DFETCHCONTENT_SOURCE_DIR_HIGHWAY=/path/to/highway`，指向对应版本的源码根目录。本机开发构建未做发行签名和公证。发布前还需核对 [第三方说明](../THIRD_PARTY.md) 中有关主题等资源的分发条件。

应用包中的 `Contents/Resources/default.xml` 对应 `config/languages/default.xml`，`Contents/Resources/themes/` 包含 `config/themes/` 的全部 24 个主题 XML。安装时和 `package-macos.sh` 签名前会逐个比对源文件。缺少文件或内容不一致时会停止并显示文件路径。

### 共享编辑核心

两端从 `3rdparty/notepad4-scintilla/scintilla` 编译同一套文档、撤销、折叠、布局和词法分析代码。`cmake/ScintillaInstrumentation.cmake` 在构建目录生成适配副本，复用 Highway 的行扫描、括号匹配、链接识别和等宽字体排版。`cmake/macOS/Scintilla.cmake` 处理内存分配、并行排版、计时和字符转换差异，同时从修改版消息头生成 Swift 和 Objective-C 使用的 C 接口。

`src/macOS/Cocoa` 保留 Scintilla 5.5.7 的原生视图及平台后端，负责窗口、输入法、拖放、剪贴板和 CoreText 绘制。每个标签拥有独立文档和撤销栈。缩放值为百分比，恢复旧会话时会换算原字号偏移量。混合换行按出现次数选择新增行的换行符，保留已有行尾。无换行符时沿用 macOS 的 LF 默认值。

### 编辑器渲染

在 **设置 → 高级设置 → 渲染技术** 中选择 **Quartz** 或 **Metal**。切换立即应用到所有窗口的编辑器，新标签和恢复的文档也会沿用该选择。使用“立即保存设置”或启用“退出时保存设置”可让下次启动沿用选择。

![渲染技术菜单，已选择 Metal](screenshots/macos-renderer.png)

正文默认通过 Metal 和 CAMetalLayer 显示。Core Text 负责排版和字形绘制，Quartz 把文字与复杂图形栅格化到临时纹理图集，Metal 按顺序绘制矩形并合成图集。每个编辑视图独立保存可见区域的纹理，局部更新时保留其他区域。行号栏、打印和位图快照仍使用原有绘制路径。

Metal 不可用时会回退到 Quartz，无法创建 Metal 渲染管线时菜单中的 Metal 项会禁用。排查显示问题时，可设置环境变量 `MULTIPAD4_RENDERER=quartz` 或 `MULTIPAD4_RENDERER=metal` 临时指定启动后端。该变量优先于已保存的偏好，启动后仍可从菜单切换。

```sh
MULTIPAD4_RENDERER=quartz cmake-macos-build/MultiPad4.app/Contents/MacOS/MultiPad4
```

`macos_metal` 测试在有 Metal 设备的 Mac 上读回 GPU 纹理，与同一视图的 Quartz 输出比较。在仓库根目录运行 `MULTIPAD4_SCREENSHOT="$PWD/tmp/render" ctest --preset macos -R macos_metal` 可在已有的 `tmp/` 目录中保存两组图片。

![Metal 纹理读回，含中文预编辑、标记和 Emoji](screenshots/macos-metal.png)

等宽 ASCII 排版保留 Core Text 测得的小数字宽，避免长标识符后的括号与前一字符重叠。`macos_metal` 在 100%、125%、150% 缩放下比较 CMake 命令的实测宽度与左括号位置，并核对两种渲染结果。使用 14 磅 Menlo 和 100% 缩放时，`target_include_directories` 宽 219 点，左括号相对行首的位置从 [208 点](screenshots/macos-cmake-spacing-before.png) 修正为 [219 点](screenshots/macos-cmake-spacing.png)。

### SIMD 优化

Highway 静态链接到应用。普通文件还使用 Highway 统计换行和无 BOM UTF-16 样本中奇偶位置的零字节，大文件按需建立 UTF-8 和 UTF-16 行索引。词法分析器用 Highway 将 ASCII 关键字转为小写。关键字计数在 Apple Silicon 上使用手写 NEON，在 Intel Mac 上由 Highway 选择指令集。许可证随应用放在 `Contents/Resources/Highway.License.txt`。

### Universal 本地构建

`build-universal-release.sh` 调用 `cmake -P cmake/macOS/Universal.cmake`，使用 Release 预设分别编译 arm64 和 x86_64，再用 `lipo` 合并。脚本仅进行本机 ad hoc 签名和校验。

```sh
./build-universal-release.sh
open out/universal/MultiPad4.app
```

### 发行打包

准备好 Developer ID Application 证书，并用 `xcrun notarytool store-credentials` 保存公证凭据。将 `NOTARY_PROFILE` 设为钥匙串中的凭据名称，可通过 `SIGN_ID` 指定签名身份。运行 `./package-macos.sh` 会将应用和 DMG 分别提交给 Apple 公证，通过后输出到 `out/dist-macos/MultiPad4.app` 和 `out/dist-macos/MultiPad4.dmg`。

默认输入为上一步的 `out/universal/MultiPad4.app`。若需打包其他构建，可显式传入路径，例如 `./package-macos.sh cmake-macos-build/MultiPad4.app`。

## 使用

- 通过访达、命令行、拖放或 ⌘O 打开文件。⌘N 新建标签，⇧⌘N 新建独立窗口。使用 Control-Tab 切换标签。在“窗口 → 文件窗口”中多选保存、关闭或按列排序，再应用标签顺序。
- 默认使用系统标签。“设置 → 文档标签设置”可改用固定宽度标签，每个标签宽 40–1000 点。拖动可排序，拖出标签栏可分离窗口，右键可关闭一侧、复制路径或在访达中定位。“设置 → 启用 Windows 编辑快捷键”可启用一组兼容快捷键。
- ⌘F 查找，⌥⌘F 替换，⇧⌘F 在文件中查找。选择当前标签、所有标签或文件夹。文件过滤器接受分号分隔的通配符。目录替换会直接写回未打开的文件，已打开文件只修改缓冲区，可撤销。搜索结果、文件浏览器可以同时打开，标题均可拖动。F7 显示结果历史。
- “语言 → 语言与样式”可选择主题、全局样式或任一语言。勾选“显示详细样式”可分别设置行注释、块注释等类别。浏览其他语言时当前文档的语言保持不变。可以预览颜色、字体、字号、粗斜体和下划线，按关键词集合选择继承、追加或替换。勾选“仅当前文档”可单独保存标签的主题和样式，取消会恢复预览前的设置。附加扩展名作用于所有文档。通过“查看 → 主题”导入 MultiPad4 版本 1 的 XML 主题。“设置”开启 LaTeX 输入后，在 `\sum` 或 `\:smile:` 后按 Tab。
- “语言 → 打开语言配置目录”定位到用户配置下的 `config/languages`。可以放入[增量配置示例](LANGUAGE_CONFIGURATION.md)所示的版本 1 `language-overrides` XML，然后选择“重新加载语言配置”。文件按名称合并，加载失败保留原有配置。“查看 → 主题”提供重新加载和主题报告。
- 在“工具 → 语言服务器 → 配置服务器”中打开配置，确认命令和路径，安装相应服务器。可开启自动启动或手动调用补全、签名、悬停信息、跳转、引用、工作区符号和格式化。仅为有路径且缓冲区不超过 8 MiB 的普通文件启动服务。配置和运行命令均以当前用户身份执行。
- 打开 Git 已跟踪的文件后，光标停留约 600 毫秒，当前行末尾会自动显示作者、日期和[提交摘要](screenshots/macos-git-blame.png)。修改过的行显示“尚未提交的更改”。通过“工具 → Git → 行内提交信息”单独切换当前标签的显示状态。外部提交或切换分支后可选择“刷新提交信息”。需要本机 Git，支持不超过 16 MiB、使用 LF 或 CRLF 换行的 UTF-8 文件。
- 将鼠标悬停在行尾摘要上查看提交详情。鼠标移入卡片后可滚动阅读、复制哈希值或打开提交。离开摘要和卡片约 600 毫秒后，卡片自动关闭。单击摘要可以固定卡片，按 Esc 关闭。
- 偏好存于 UserDefaults。启用会话恢复后正常退出会将标签和未保存内容写入 `~/Library/Application Support/MultiPad4/Session.json`。可配置备份间隔和单文档份数，草稿保存在同一目录下的 `AutoSave`，语言服务器配置为 `LSPClient.json`。会话和草稿均未加密。通过“设置 → 自动保存历史”恢复时会新建未保存标签。拖动侧栏标题可浮动面板，拖回任一窗口边缘可重新停靠。
- “文件 → 打印选项”控制页眉、页脚、颜色、缩放和四边边距。“打印选区”只排印当前选中的文字，可以通过系统打印面板保存为 PDF。
- “编辑 → 收集剪贴板文本”或命令行 `-b` 新建收集标签，并将后续复制的文本追加到该标签。再次选择菜单命令或关闭标签会停止收集。启用会话恢复或自动保存时，收集的内容也可能写入本地草稿。
- 在应用包旁放置 `.portable` 文件后，应用偏好、会话、项目库、语言服务配置和备份使用同级 `data` 目录。也可设置环境变量 `MULTIPAD4_SETTINGS` 指向 macOS 的 plist 文件，便携模式优先。不要指定 Windows INI 文件。AppKit 自身的窗口和工具栏偏好仍由系统管理。
- “项目”菜单可建立或切换版本 1 的 `.mp4projects` 项目库，选择、编辑、加载和关闭项目。目录成员只加载直接包含的文件。跨平台共用库时请用相对路径，Windows 盘符和 UNC 路径需先转换。
- “工具 → 选区操作”使用 `%s` 代表经过 URL 编码的选区文字。支持可配置的网页搜索和两项自定义操作。命令以当前用户身份执行。韩语汉字转写使用 Unicode 16.0 的首个 kHangul 读音，不能根据语境判断多音字。
- 使用“设置 → 文件关联”选择示例文件，并逐类型确认更改。系统会按 UTType 设置默认应用，同类型可能包含多个扩展名。自动更新检查默认关闭。启用后在启动时检查，间隔至少一天。只接受对应架构且有 SHA-256 摘要的 GitHub Release 安装包，确认下载后校验再交给用户安装。
- 命令行示例为 `out/macos/MultiPad4.app/Contents/MacOS/MultiPad4 -ro -g:12,3 -s swift src/macOS/Editor.swift`。支持输入编码、目标编码、换行、行列定位、方案、查找、只读、剪贴板、会话、打印等参数。使用 `--` 分隔选项和有歧义的文件名。
- 300 MiB 及以上文件默认按需编辑，支持 UTF-8 和 UTF-16。滚轮和方向键到达当前区段边缘时会重新定位，跨区段前请先结束输入法组合输入及选区。使用“文件 → 大文件”切换区段、跳转到字节、撤销或重做已提交的区段编辑。⌘L 跳转到全局行号。普通撤销针对当前区域。保存和保存副本写出完整文档。文件很大时，切换到完整编辑器前需确认内存充足。

![原生标签、工具栏、目录、折叠和书签](screenshots/macos-editor.png)

![固定宽度标签](screenshots/macos-editor-fixed.png)

![文件浏览和搜索结果](screenshots/macos-editor-results.png)

![非模态查找和替换](screenshots/macos-editor-search.png)

## 实现与差异

| 范围 | 已接入 | 仍需对齐或验证 |
| --- | --- | --- |
| 文档与窗口 | 每个文档独立的 Cocoa Scintilla 视图、撤销栈、选择、编码、语言和文件状态，AppKit 标签、分离、合并、平铺和层叠，可定制工具栏、标签字体及固定宽度、状态栏、侧栏拖出和四边停靠、文件浏览和文档面板布局恢复 | 默认系统标签和固定宽度标签的右键菜单存在差异。多显示器拖动、状态栏及工具栏交互待逐项验收 |
| 文件 | UTF-8、UTF-16、BOM、Windows 目录中的 84 个代码页和别名、Latin-1 回退、混合换行、原子保存、备份、收藏夹、文件变量、定时检查外部修改、会话、打印、草稿历史和便携模式 | 各代码页完整字符集和异常字节、无 BOM 探测规则、文件变量、实体打印、原版命令行各参数待对照 |
| 编辑 | 多选、书签、折叠和代码块导航、缩放、矩形排序、行编号模板、按语言选择注释、脚本首行、时间戳、大小写、进制、控制字符、链接、括号匹配、修改标记、RTF、LaTeX | 嵌入语言注释、完整缩进规则、所有快捷键与对话框的边界行为待对照 |
| 语言与外观 | 共享 89 个文档语言配置和 24 个主题，支持增量语言 XML、主题报告、[跨语言样式预览](screenshots/macos-language-style.png)、[嵌入脚本与样式表着色](screenshots/macos-embedded.png)和会话方言恢复 | 尚未逐一对照所有语言与主题组合。缺少主题指定字体时使用本机可用字体 |
| 搜索 | 普通、转义和正则模式，标记、计数、选区、跨标签及目录搜索替换，结果快照和索引临时存储、每页 64 条、侧栏跳转、最近 10 组普通结果历史、按文件折叠、命中高亮、最多 8 个目录搜索任务及取消、按需文件参与目录查找和替换 | 重复零宽匹配、ICU 与 Windows 正则差异、极端密集匹配性能待对照 |
| 大文件 | 共用 `src/LazyDocument.cpp` 的分段树、编辑日志接口和行索引。macOS 用定位读取和临时日志，显示约 128 KiB。支持 UTF-8 和 UTF-16、跨区段滚动、字面量和正则查找、标记、计数、分页、异步替换及取消 | 按需模式使用 Boost.Regex，普通模式使用 ICU，正则语法、单词边界及捕获替换细节仍需对照。超长匹配只选中当前窗口可见部分。会话恢复前须保存大文件修改 |
| 内置工具 | 文件浏览、打开文档、项目库管理、LSP 共享服务器、增量同步、诊断、补全、代码导航、格式化、Git 行内归属、提交详情和提交差异、Base64、选区操作、文字转换、可配置选区操作、共享 CSS/JS/JSON 格式化与压缩 | 侧栏联动、LSP 提示窗口细节、Git 卡片鼠标命中与转写多音字、各命令的边界与取消流程 |
| 系统 | AppKit 打开与保存面板、访达定位、文件关联、NSWorkspace、命令执行、重启、更新检查与下载校验 | 完整的更新安装与回滚。发行签名和公证脚本仍需用正式凭据验证。Windows 记事本注册表替换和 Win32 渲染后端仅适用于 Windows |

## 验证

`tests/macOS/Tests.swift` 单独编入 `multipad4-tests.app`。窗口测试需要登录的图形会话。安装 clangd 后可用下列命令额外验证真实的 Git 归属和 C++ 定义跳转并生成窗口截图。

```sh
mkdir -p tmp
MULTIPAD4_TEST_GIT=1 MULTIPAD4_TEST_CLANGD=1 MULTIPAD4_SCREENSHOT="$PWD/tmp/macos-editor" ctest --preset macos
```

- `simd_boundaries` 对照标量结果检查本机支持的 Highway 目标、关键字计数和转换、UTF-8 与两种字节序的 UTF-16 行索引，覆盖跨向量 CRLF 和短尾部。
- `fileio_roundtrip` 检查编码、混合换行、无效输入、无损保存失败和备份。
- `editor_integration` 检查词法分析器加载、语言和方言识别、主题分层、嵌入语言、Swift 关键字样式、链接和括号扫描、中文组合输入、缩放隔离、多字节选择、查找替换、撤销隔离、文件变量、LaTeX 和分包的 LSP 消息。
- `macos_print` 使用系统打印任务保存 PDF，核对分页、首尾页内容、选区和修改状态。
- `macos_windows` 检查渲染技术菜单切换、主题预览取消、跨语言样式编辑与标签隔离、鼠标拖选、自动补全、调用提示、长行排版、自动换行、原生窗口和固定宽度标签、工具栏图标、独立剪贴板、重复打开、侧栏浮动和停靠、保存与外部重载、带草稿的会话恢复、非模态查找、目录过滤、未保存缓冲区、跨标签版本冲突、分页、替换和取消。
- `macos_tools` 检查项目库读写与冲突、文件过滤、Web 格式化、韩文转换、时间戳、语言注释、更新元数据和摘要校验。
- `macos_large_file` 用 5 GiB 稀疏文件检查尾部访问，用较小的有内容文件检查跨区段编辑、UTF-16 代理对和 CRLF 边界、6 万处匹配的分页、跨块正则替换、撤销和保存的字节一致性。

在 Apple Silicon 上构建并运行了八项 CTest。两个架构的 Mach-O 最低版本字段均为 13.0，Universal 包通过本地签名验证。尚未完成 Windows 全量行为对照、真实鼠标拖放、输入法组合输入、混合 DPI 多显示器、Intel 真机和最低部署版本验收。模拟停靠坐标的测试仅检查布局状态。文件关联和更新测试未改动系统默认应用或安装更新。
