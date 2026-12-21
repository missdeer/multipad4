# Async改造基线与对照契约（#220）

2026-12-05。本报告测量当前 A，不实现 callback B 或 coroutine C。保留当前生产路径；
后续实验的推进范围和判定规则见下文。历史读取优化不能计为新异步方案收益。

## 身份、环境与原始样本

初始/实施源码基线 `18c71ccdc9de1c1f93a622d7323df8f470127f90`。
候选是包含本报告的 Git 提交；交付 PR/issue 回复记录实际提交 SHA。测试可执行文件、
数据集及源文件 SHA-256 单独保存，避免报告自身引用其尚未生成的提交哈希。

Windows 11 Pro 10.0.26300；AZW GTi；Intel i9-12900HK，14核/20逻辑处理器；
RAM 34,107,224,064 bytes。MSVC 19.44.35228，C++20，RelWithDebInfo
`/O2 /Ob1 /DNDEBUG`，x64 SSE4.2；未改变生产 ISA、调度或 I/O 策略。

[原始独立会话及汇总](performance/async-baseline-2026-12-05/sessions/summary.csv)
来自20个独立进程会话（每个工作负载分别启动进程），无并行构建、测试或静态分析。
每个文件/编辑器场景先预热一次再测一次；LSP 每个服务器数预热后测1秒空闲、20轮
单回复和20轮每服务器500回复，再退出。会话内请求相关，统计以**会话聚合值**为单位。
原始输出保留每轮；不报告 p95/p99。原 P108 的20/15次分位输出在本轮模式禁用。

四类固定数据由探针生成：21,000,000 bytes ASCII、11,000,000 bytes 多字节UTF-8、
UTF-16LE（解码后11,000,000 bytes）和显式Latin1（解码后7,000,000 bytes），均1,000,001行。
编码、大小、哈希见样本目录。它们不是大小匹配的编码速度对照，不能仅横比四行耗时
判断某编码更快。November 5GiB 实验在 LARGE_FILE_READ_PERFORMANCE.md 中，属于历史样本。
根目录 preliminary 中的早期探针/复核前受影响指标只供审计，不进入本轮结论。

## 复现

从仓库工作树根目录执行；构建与测量分开，使用专属 tmp，勿并行运行其它测试/分析：

```powershell
New-Item -ItemType Directory -Force cmake-msvc-build,tmp | Out-Null
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
ctest --test-dir cmake-msvc-build --output-on-failure
powershell -NoProfile -ExecutionPolicy Bypass -File tools/measure_async_baseline.ps1
python tools/summarize_async_baseline.py docs/performance/async-baseline-2026-12-05/sessions
```

runner 为每个会话单独启动文件、搜索、取消、Transport 和真实UI测试进程；失败立即退出。
`-RefreshFileMetrics` 仅重采文件/真实文件取消指标，用于本轮复核修正计时边界；保留旧样本及
两个可执行身份，详见样本 README。探针会在 runner 的专属 fixture 目录覆盖编号文件。

缓存条件为本地热/未控制OS缓存，写后预热，未清空 standby/file cache。新进程不代表冷缓存。
没有可用SMB映射或服务器，未冒充网络结果；冷缓存/SMB明确未测，不限制本机热缓存基线复核。

## LSP：事件等待、UI交付及真实插件

Transport 探针使用真实同步管道 Transport 和确定性 framed echo 子进程，通过
PostThreadMessage + MsgWaitForMultipleObjects 交付UI所有者线程，**不忙轮询**。
交付耗时包含发送排队、IPC、服务端构帧、JSON解析和UI队列交付；不等同真实语言服务计算。

| 服务器数 | 小消息会话中位RTT ms | 批量消息/s 中位数 | 退出中位 ms | 实测进程树线程数 |
|---:|---:|---:|---:|---:|
| 1 | 0.0643 | 302736 | 1.510 | 14 |
| 3 | 0.1010 | 710801 | 3.843 | 26 |
| 8 | 0.1867 | 1188508 | 9.640 | 56 |

RTT是每会话20次值的中位数，再跨会话统计，不是全请求尾分位。批量轮向所有服务器发送，
吞吐分子是20×500×服务器数；所有回复身份和数量都校验。线程数包含父/直接子进程和观测设施，
不是仅2个专用线程/服务器。后者是代码事实，不能用它替代实测资源收益。

每个服务器数1秒空闲的进程树CPU中位数0，范围0–15.625 CPU ms；它受GetProcessTimes
量化影响，**不能宣称零CPU或候选改善任意小于此分辨率的差异**。原始CPU、private bytes、
working set、线程及上下文切换观测均保留。

实际 `multipad4-tests --async-ui-baseline` 加载 LSPClient DLL，使用已有P108 mock协议服务端。
文档初始大小为 672,920 字节（约 657 KiB）。归档 `plugin.txt` 中的 `_2mib` 标签有误，
其中 `bytes=672940` 是 20 次编辑后的大小。原始记录和统计结果均保留。
它测尾部真实编辑→增量同步→hover请求→插件应用Scintilla calltip，以及格式化保存（含服务端
配置请求、编辑应用、原子保存和内容校验）。会话内20次hover和15次save，各自先聚合；
20会话中位分别 **7.605 ms / 34.540 ms**。这补齐真实插件UI应用端点；它与纯Transport RTT
不是同一计时区间，不能相减声称某一单独模块的净成本。真正服务器CPU、网络服务端未测。

## 文件：阶段与可编辑/首屏端点

ReadChunks 文件层对照使用拥有字符串的消费者（真实复制成本）；计时区分 open/mapping、
ReadFile/样本复制、probe、UTF-8校验、转码、consumer。CPU端点在完整结果相等校验之前采样，
校验在计时区间之外。原始数据记录请求/交付字节、缺页数及首消费者时间。

真实编辑器使用 `MainFrame::Open(path, forcedEncoding)`，创建/激活真实MDI文档，完整路径保持
普通小文件策略。editable 为 Open 返回且非只读/非FastView；首次内容绘制是在既有Scintilla
子类WM_PAINT返回后通过**仅测试构建**的钩子记录。显式同步Redraw保证有首屏，不测显示器
扫描/合成提交时刻；不把首次消费视作首次绘制。测后校验全文、长度、行表、EOF定位、追加/撤销
和保存点。正常文档先读/解码再Load，loadMetrics.readDecode 不含该前置文件读取，不能把它
当作完整路径读取耗时；文件层分段使用独立的ReadChunks探针。

| 输入 | 完整可编辑中位 ms（范围） | 首次完成内容绘制中位 ms（范围） |
|---|---:|---:|
| ASCII | 113.295（104.844–126.132） | 122.960（113.447–133.979） |
| 多字节UTF-8 | 88.553（77.081–124.361） | 99.807（85.585–132.473） |
| UTF-16LE | 113.628（104.492–176.365） | 124.568（112.817–192.029） |
| Latin1 | 91.809（82.701–101.000） | 101.225（93.050–109.304） |

这是7–21MB热缓存普通路径；不外推5GiB、内存压力或冷盘。源文件阶段归因说明：映射缺页成本
记入实际触页操作（校验/匹配/消费可能触页），pageFaults是进程计数、含软缺页与观测/消费者内存。
不能从这些数据推断硬盘物理I/O耗时，也不能把映射触页一律叫ReadFile。

## 搜索：背压、阶段、资源与三个取消时间

128个一命中文件，消费者故意每轮Sleep(1)，不代表正常UI生产负载。原生定时粒度使实际消费
周期较1ms更长。8个生产循环、队列精确峰值64条/2496估算bytes；慢消费者场景总时间中位
2044.390 ms，工作者累计7619.755 ms，Publish队列空间等待占工作者生命周期 **99.525%**。
生命周期由worker入口/退出guard测量，分母不是墙钟；等待计时含谓词/计时开销。
此结果说明线程被背压占用，**不说明异步Push能突破消费者吞吐瓶颈**。

测试钩子分别记录walker.Next（不含外部walkMutex等待）、文件打开、ReadChunks实际read/copy、
validation/decode及consumer，保留消费者同步所有权。读取分段仅统计首次搜索扫描；命中后快照第二遍读取
仍计入worker总时间，但未单独分段，不能把这些阶段之和当作完整读取成本。该场景阶段中位：enumeration0.649 ms、
open12.798 ms、read/copy4.558 ms、validation0.039 ms、consumer0.204 ms；它们是多工作者
累计区间，可与墙钟重叠；各自中位不能直接加成总时间。错误、无结果和取消路径仍按原策略。
首结果/停止消费等候选场景须在#226补测，不由这个特意慢消费样本代表。

1ms请求采样器记录private/working-set观测峰值（受OS Sleep粒度影响），包括在途/退役payload；
队列字节是实现估算，不含全部快照/归档/匹配器。报告样本次数及worker/queue精确峰值，不声称
采样是内存上限。慢消费搜索private峰值中位12,105,728 bytes；全样本和working set见CSV。

受控不可中断50ms操作用于验证生命周期，绝不冒充SMB：UI Reset返回0.01485 ms，底层操作完成
47.752 ms，许可/状态退役观测79.117 ms（各20会话聚合中位）。真实文件搜索另测regex搜索四类
文件的取消，刷新后中位UI0.02555 ms、工作者完成4.5896 ms、许可释放观测31.6619 ms；分别输出UI返回、最后工作者退出和许可最终释放，包含采样内存。取消前必须观测
有工作者进入，时间戳非零；若调度使操作已在取消前完成，输出operation_already_complete标记
并将剩余完成时间记0，不能报告负取消耗时。许可释放轮询是有粒度的观测，不是精确析构时间。

open、enumeration、read及映射触页是不同路径；OVERLAPPED ReadFile/CancelIoEx只针对已打开
句柄的请求，不让CreateFile或目录枚举自动可取消。当前CancelSynchronousIo后台重试不保证中断
这些全部等待；本地取消不能证明SMB NtCreateFile/oplock行为，相关验证留给#224的对应环境。

## 观测开销、上下文切换与边界

Resources使用GetProcessTimes/GetProcessMemoryInfo/Toolhelp测父+直接子进程；持有子进程句柄
以保留已退出进程CPU。确定性fixture不产生孙进程，因此此处树覆盖完整；其它fixture必须扩展。
进程树working-set求和会重复计共享页，private bytes更适合比较提交内存。线程是端点快照。

PDH的Thread(*) ID Process/ID Thread/Context Switches/sec使用**原始计数差值**，仅在工作负载
边界采样。CSV `context_switches_observed`是两次都观察到的线程的累计变化：缺失短命线程、
包含观测自身上下文切换，不能当作完整调度事件总数。每阶段未采样的字段明确为-1，不是0。
`observer_cpu_ms`单列记录查询成本；CPU差值扣除结束采样自身CPU，阶段墙钟/UI区间不含查询。
整个workload资源CSV包含中间观测成本，仅作上下文；不能拿它当纯算法CPU。纯计数改善不单独
决定采用；候选必须在相同观测策略下比较，而且低CPU差值需延长采样。

本token是medium integrity、无SeSystemProfilePrivilege。WPR GeneralProfile启动失败
0xc5585011（无法启用系统性能分析策略），未更改安全策略。这里采用可复核API分段及PDH，
**不要求ETL作为#220完成前置**。未区分硬/软缺页或内核等待调用栈；涉及物理I/O主张的后续
实验必须补足该证据，不能借本报告宣称SMB/冷盘取消或磁盘吞吐优势。

## A/B/C/D与行为契约

A当前实现；B原生异步callback；C相同原生操作的coroutine。保持执行器/恢复线程、线程上限、
I/O flags/backend、缓冲、串行读写、并发/批量、队列64条/16MiB及单条超限进展、JSON执行位置、
取消重试/退役策略相同。流水线额外加入D同步读取生产者，在同等缓冲/消费者下分开流水线、
异步I/O和协程贡献。禁止用旧映射算法或November收益当B；先每项预热，再交错A/B/C、交换次序，
新建文档，验证完整结果，失败/取消与资源保护均不能删。

文档/窗口稳定身份、generation/revision和迟到结果拒绝；异常传播；失败保存/事务加载保留原文档；
后台退役；UI不join不可控I/O。同步ReadChunks string_view在回调返回即失效，跨挂起须拥有/固定
存储且消费完才复用。线程绑定ReadCancellation、thread_local CancelScope和Compute标记不跨挂起。
完成不等于回调退出，onDone通知不能在UI重新join或从回调销毁自身Task。

## 预先冻结的回归规则与后续任务

`summary.csv`对每指标保存20个独立会话的median、范围、MAD、固定种子2000次bootstrap的
median95%CI。基线范围为 `[min(observed min, median−3×1.4826×MAD),
max(observed max, median+3×1.4826×MAD)]`；不看单次最好结果。
B/C尚未测，先冻结本轮范围再做候选。延迟/资源更小好、吞吐更大好；若候选median CI完全超出
基线范围的坏方向，判回归。重叠而结论不清时增加独立会话，不能改阈值追求通过。
目标收益要求候选主指标CI优于基线median CI，且相对效应至少`max(5%,3×1.4826×MAD/median)`；
分母0或量化主导的CPU等指标改用更长窗口/绝对计数，不算百分比。次指标不落出冻结范围。
这些是实验选择规则，不是CTest耗时assert；正确性测试只检查状态、内容和资源生命周期。

文件搜索和替换的唤醒测试保留 CTest 总超时。200 个磁盘文件的用例要求收到当前任务的通知，
仅允许为输入、绘制让路或等待工作许可时使用回退定时器。可用以下命令在相同用例上单独记录耗时。

```powershell
.\cmake-msvc-build\multipad4-tests.exe --file-search-wakeup-benchmark search-wakeup.csv
.\cmake-msvc-build\multipad4-tests.exe --file-replace-wakeup-benchmark replace-wakeup.csv
```

CSV 的 `below_target` 记录单次耗时是否低于原目标。搜索及零命中替换为 1500 ms，全部命中的替换为
10000 ms，两种操作中销毁窗口为 100 ms。超过目标不改变退出状态。替换耗时包含自动确认，
销毁窗口只测 `DestroyWindow` 调用，后续后台任务退役另行检查。

| 后续任务 | 推进/暂缓 | 预先约定的主目标与限制 |
|---|---|---|
| #221 LSP callback | 推进有界实验，生产采用待对照 | 1/3/8实测总资源改善；RTT、批量、退出和真实插件端点不退化；不能仅数专用线程 |
| #222 awaitable/coroutine | 暂缓，等待#221 B完成 | 相同策略B/C、生命周期barrier测试先过，再测帧/分配/恢复及端到端净收益；不先造通用runtime |
| #223 buffered流水线 | 推进A/D/B局部实验 | 完整editable/首屏是主指标；保留小文件路径；本轮小热文件不证明大文件/SMB改善，需补其数据及物理I/O证据 |
| #224 请求级取消 | 推进本地已打开read状态/正确性实验；SMB范围待环境 | 三里程碑与采样资源改善、UI返回不退化；open/枚举/触页分别保留边界，不把pipe替代SMB |
| #225 完成通知 | 推进callback通知实验，生产采用待测 | completion→UI延迟、实际timer/通知数、UI CPU/输入绘制；本轮未测这些timer净成本，须先补局部A，不删除采集/准入职责 |
| #226 异步背压 | 只推进慢/停消费的资源实验 | 99.5%等待表明可评估归还线程；不预设提高吞吐。正常/无命中/超限/取消及包含挂起payload的内存必须补测；若Channel用coroutine须先#222 |

结论仅支持建立上述局部对照，不支持全面协程改造、任意总体倍数、冷盘/SMB或更低CPU的性能承诺。


## 最终验证

扩展候选完整 CTest **65/65通过（331.19秒）**，另有Unicode路径运行检查通过。
最终wrapper构建成功；一次post-link文件占用已在测量结束后重试排除。
clang-format、clang-tidy及四组C++ Core Guidelines审查和修复复核均无未解决项。
测量程序集计时边界改动只重采受影响的文件/文件取消20会话，未重做无关样本；来源身份见README。
截图未新增：仅测试钩子与计时/文档，没有产品视觉改动。没有测SMB、控制冷缓存或真实语言服务器负载。

GitHub复核修正：搜索wall端点现位于消费循环结束后、采样器Stop和资源census之前。
20个搜索会话已单独重采，旧值保留在pre-review-search-metrics且不进汇总；更新后的中位2044.390ms
不能与旧2074.815ms当作产品加速对照。该改动不改变生产搜索路径。受影响5项CTest再次通过。
