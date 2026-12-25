# MultiPad4 SIMD 迁移

基线：本地 `tmp/notepad4/src`，共享 SIMD 辅助头仍使用
`3rdparty/notepad4-scintilla/scintilla/include`。本次不修改第三方源码。

| 上游实现 | MultiPad4 实现及实际入口 |
|---|---|
| EditDetectEOLMode | simd::AnalyzeLineEndings；EditorDocument::Load、混合换行警告 |
| EditDetectIndentation | simd::DetectIndentation；DetectDocumentIndentation |
| DetectUTF16LatinExt | simd::DetectUtf16；files::Read |
| IsUTF8 / z_validate | simd::IsValidUtf8；files::Decode、保存前校验、重载检测 |
| CheckUTF7 高位扫描 | simd::IsAscii；打开与重载时 ASCII 编码策略 |
| BitmapMergeAlpha | simd::BitmapMergeAlpha；保留可复用接口，上游本身没有调用点，测试覆盖 |
| BitmapAlphaBlend | simd::BitmapAlphaBlend；工具栏禁用图像生成 |
| VerifyContrast | simd::VerifyContrast；光标颜色与背景对比 |
| HTML 标签 _mm_packus_epi16 | simd::NarrowAsciiTag；插入标签对话框的 void 元素判定 |
| stlCPP.cpp 中 SIMD 指令关键词 | 原 lexer 配置已参与编译，无需复制 |
| Scintilla 内部 SIMD | 继续直接编译原优化版 Scintilla，包括行索引等实现 |

上游 `#if 0` 中未启用的替代算法（例如 DetectUTF16Latin1）不作为新的
行为启用。UTF-8 校验使用上游有效的 AVX2 或 SSE 路径；AVX512 配置下，
UTF-8 校验和部分图形操作仍按上游设计复用较窄向量。

加载现在按 CRLF/CR/LF 的最大计数选择换行模式；并列时优先保留当前模式，
再按上游顺序选择。加载前调用 SCI_ALLOCATELINES，按实际总行数预分配。
缩进检测使用上游最多 1 MiB 的扫描及 1..8 空格/Tab 规则。混合换行警告
与缩进检测直接读取 Scintilla 字符缓冲，避免额外复制整个文档。

安全适配包括 UTF-8 下一向量的读取边界、AVX512 换行扫描尾部局部缓冲、
缩进检测末尾空格的边界、UTF-16/ASCII 扫描的局部填充，以及非整向量像素数。
确定性 UTF-16 零字节检测也改为 SIMD，并保持原有跳过统计检测选项的语义。

构建指令集由 MULTIPAD4_SIMD 选择 SSE4.2、AVX2 或 AVX512，是编译期
最低 CPU 要求，不是运行时自动分派。

### 通用包验证进度（#310）

当前 UTF-8 校验在 CPU 和 Windows 向量状态允许时，对至少 128 字节的块使用
[独立 AVX2 内核](performance/ISA_UTF8_DISPATCH.md)。clang-cl 和 ICX 的 SSE4.2
构建还会在连续或带间隙的文档上，为长距离括号匹配选择 AVX2 路径。
分段存储仍按每个可读片段的长度扫描，不跨片段加载。可选的
`MULTIPAD4_TEST_HIGHWAY=ON` 只给 `simd_tests` 添加 [ASCII 对照实验](performance/ISA_HIGHWAY_ASCII.md)。
现有 ASCII 实现继续用于编辑器。详见[应用与构建对照](performance/ISA_CHANNELS.md)、
[Scintilla 存储边界](performance/ISA_STORAGE.md)和[升级演练](performance/ISA_UPGRADE.md)。

开发和常规 CI 构建的 `MULTIPAD4_RELEASE_TOOLCHAIN` 留空，禁用更新。
旧工具链 ID 仍生成原有专用包名。候选通用包使用 `x64`（clang-cl），
Intel 包使用 `x64-intel`（ICX），两者均强制 SSE4.2 基线。
在硬件和线上升级验证完成前保留原发布流程。兼容期每个新版本均附
两份新名和 24 份旧名，oneAPI 三档对应 Intel，其余 21 档对应通用版。

[#311 的 CI](https://github.com/missdeer/multipad4/actions/runs/51719923998)
中 24 个构建均通过。SSE4.2 测试程序在 AMD EPYC 9V74 上由 clang-cl 选择
`AVX3_ZEN4`，在 Intel Xeon Platinum 8573C 上由 ICX 选择 `AVX3_DL`，
在 AMD EPYC 9V45 上由原生 MSVC 选择 `AVX2`。这些记录覆盖 ASCII 内核，
完整应用仍需单独验证启动、打开、编辑和保存。

**验证旧版升级时必须检查重启。** v0.6 和 #311 的 clang-cl SSE4.2 包中，
清单合并将 `requestedExecutionLevel` 的 `level` 属性改成了带命名空间的属性。
Windows 报错 14001，旧更新器虽已替换文件，仍无法启动新程序。现在通过
`RT_MANIFEST` 直接嵌入清单，打包前用 Windows `CreateActCtxW` 检查编辑器和
注册表助手。无法启动的旧客户端需[手动恢复](../README_zh.md)。

在 Windows 11 的独立桌面和临时便携目录中，先按 GitHub 摘要校验 v0.6
压缩包，再用原版 `--apply-update` 工作进程安装已解压的本地 v0.7 SSE4.2
构建。MinGW64 → clang-cl 和 oneAPI → oneAPI 均成功重启，暂存目录已清理，
自定义 INI 值、第三方插件目录中的标记文件和已禁用的 Base64 均保留，
其他八个随附插件均记录了加载成功。MinGW64 遗留运行库仍在原目录。
此演练从安装阶段开始，尚未覆盖新版渠道的在线查询、下载和下一次更新。

v0.6 更新器的根目录白名单只接受两个 EXE、`Miniz.License.txt` 和 DLL。
未来若正式链接 Highway，许可可放在 `config/` 下，并需在旧版更新演练中验证。
兼容期如果每次发布继续提供全部 24 个旧名，另加两个新名，则共需 26 个 ZIP。
这些旧名都要保留到兼容期结束，以便跳过中间版本的用户仍能找到更新。

### 初期迁移验证

`simd_boundaries` 使用两端不可访问的保护页、随机输入、CRLF 跨块、各种
UTF-8 截断/非法序列及 16 MiB 分块边界，对比标量换行统计、Windows 严格
UTF-8 验证和像素混合结果。编辑器集成检查多数换行、并列偏好与行数。

验证记录：SSE4.2、AVX2 构建及全部 5 项 CTest 通过；AVX512 完整编译通过，
本机 IsProcessorFeaturePresent(PF_AVX512F_INSTRUCTIONS_AVAILABLE) 为 false，
因此不运行 AVX512 二进制。最终构建恢复 SSE4.2。图形检查截图由应用
`--qa-render` 导出至 `tmp/simd-qa/toolbar.png`。
