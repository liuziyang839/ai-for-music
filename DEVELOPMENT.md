# 开发与验证

## P2-3 白盒 AI 混音与母带助手

混音台工具栏“AI 混音与母带…”与顶栏“编辑 → AI 混音与母带助手…”接入可解释白盒混音与母带求解器，通道条及总输出新增 `Ø` 180° 极性反相按钮（`track.polarity`，单步可撤销）。后台独立子进程 `--mix-worker` 离线渲染轨道插入后／推子前（post-insert / pre-fader）分轨及返回／母线残差，避免对已有插入效果重复建模；计算 ITU-R BS.1770-4 / EBU R128 积分／短期响度、LRA、4× 过采样真峰值 dBTP、低频单声道相关性、底鼓—808 事件门限低频相位对齐、方向性跨轨频谱掩蔽与全曲持续窄带共振，并以 70% 拟合段／30% 留出段泛化校验驱动受约束多目标坐标／Powell 求解，自动剔除留出段退化的微调项。

界面支持六种混音目标（均衡通透、人声突出、明亮清晰、温暖饱满、紧凑有力、宽广空间）、真峰值上限与可选目标响度、外部参考音频文件或工程音频片段对齐（编曲稀疏度差异过大时自动发出松弛提示）、分轨角色确认、固定静态响度匹配 + 15 ms 采样同步无咔哒声 A/B/参考曲与随机盲听 X/Y 对比（试听不递增工程 `revision`、不污染撤销栈）、按勾选子集 `changeIds` 单步可撤销写回原生推子／声像／极性／发送及内置 `afm_spectral_eq` / `afm_multiband` / `afm_gate` / `afm_saturator` / `afm_limiter` 参数，以及工程变更后的 `sourceFingerprint` 过期拦截。MCP 新增 `track.polarity`、`mix.analyze`、`mix.get_plan`、`mix.audition`、`mix.apply` 五项工具，类型化工具目录增至 211 项。原生 DSP 单元测试使用 `scripts/build.ps1 -MixTests` 构建 `AFMMixAssistantTest.exe`，端到端与实时安全验收运行 `python tests/test_mix_assistant.py` 及 `node ui/tests/mix-assistant.mjs`，报告位于 `.runtime/mix-assistant.json`。

## Smart Tempo

片段右键“智能速度…”支持自由音频和 MIDI 的逐拍速度曲线、拍点和第一拍修正、
跟随演奏与对齐到工程速度。原生入口和字段见 `docs/bridge-protocol.md`。
拍点检测使用原采样率起音包络和带速度变化代价的动态规划，运行于现有隔离分析子进程。
跟随演奏默认保留其他片段和 MIDI 事件的绝对时间，显式选择“跟随小节”使用宿主重映射。
设置中的“自由录音后自动分析速度”默认为关闭，完成分析后由用户显式应用。

构建使用 `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI -Jobs 5`，
再在 `ui/` 运行 `npm.cmd run build`，将生成的 `dist/` 部署到本 worktree 的 `app/ui/`。
验收命令为 `python tests/test_smart_tempo.py`（隔离桌面环境可附加 `--skip-webview` 改由 `ui_node` 回归），报告在 `.runtime/smart-tempo.json`。
素材由测试脚本使用原生合成 909 鼓机套件与钢琴类谐波合成生成，包含恒定、渐慢、渐快、
±5% rubato、90→120 BPM 和摇摆节奏。脚本对每个参考拍点计分并检查漏拍、多拍和第一拍。
实测 96 组（6 类速度形态 × 2 音色 × 4 相位 × 音频/MIDI）全部零漏拍/多拍，第一拍准确率 100%（门槛 ≥95%），音频拍点中位数误差 ≤2.67 ms（门槛 ≤10 ms）、p95 ≤2.75 ms（门槛 ≤25 ms），MIDI 误差为浮点零；一分钟音频在持续播放期间后台分析 worker 耗时 0.494 s、墙钟 0.632 s（门槛 ≤3 s），播放回调超时 `callbackOverruns=0`。
录音开关、裁剪/立体声/多采样率、旧工程量化/循环/CC 迁移、撤销重做、保存重开、实际输出和 UI/MCP（含 138 项 MCP 单测）共 10/10 专项全部通过；真实录音素材与人工听感保持待验证。
性能及播放回调检查持有主工作区的 `.runtime/locks/realtime.lock`。

## 2026-11-13 AI 演奏员阶段 B 修复与阶段 C 完成

阶段 A 以 `0cd6852` 提交，阶段 B 修复了 `AiPlayers.cpp` 中 XML 持久化属性的数值／布尔类型恢复、同拍小节音符的确定性排序与冻结片段字符串 ID 序列化，并以 `2c1f783` 提交（受保护界面文件差异为 0）。阶段 C 新增 `players.list/create/set/regenerate/convert/generate` 六项 MCP 工具（合并 Smart Tempo 三项工具后目录总计 206 项，MCP 单元测试及实机桥接全部通过），并使用真实宿主音源渲染 8 种风格 × 3 种声部共 24 段 8 小节（48 kHz 32-bit float WAV）试听示例至 `.runtime/ai-players-demos/`（峰值 `0.082357..0.393311`，共 2522 个音符）。

`python tests/test_ai_players.py --stage C --skip-webview` 全部 21 组检查通过：8 小节工作线程生成中位数／最大耗时分别为鼓手 `0.0230 / 0.0305 ms`、贝斯 `0.0240 / 0.0252 ms`、键盘 `0.0350 / 0.0428 ms`，300 次随机单次生成最大 `0.1394 ms`；播放中 60 次实时 XY 拖动 `callbackOverruns = 0`、`captureOverflows = 0` 且合并为 1 个撤销步；鼓机冻结前后采样误差为 `0.0`（`<= 2e-6`）；全部 Node UI 套件通过。在隔离 Win32 桌面（`WinSta0\exebox-*`）沙盒中，`explorer.exe`（`WinSta0\Default`）降权拉起的 `msedgewebview2.exe` 无法跨桌面挂载子窗口，默认 `production_ui` 检查保留原门槛，供交互式桌面复核。完整报告在 `.runtime/ai-players.json`。

## 分层并行回归测试基础设施

统一回归入口 `tests/run_regressions.py` 提供 `--tier quick` 与 `--tier full` 分层执行、`--only`/`--skip` 精确过滤、`--exe`/`--baseline-exe` 外部构建验证及旧入口 `tests/run_p1_regressions.py` 兼容转发。冻结自 `0cd6852` 的全部 45 个 P1 套件与默认子用例保存在 `tests/fixtures/regressions-full.json`，不缩减用例、不放宽任何数值或延迟断言。每个套件组在短路径私有工作区 `.runtime/w/<id>/` 中获得独立的受控源码副本、私有 `app/` 与 `models/` 负载、私有 `TEMP`/`settings` 及 Windows Job Object 进程树回收，规避深层 VST3/分轨路径的 Win32 `MAX_PATH` 限制并杜绝全局误杀。

调度器将混合套件自动拆分为 `parallel` 与 `realtime` 两组，在排空全部并发工作线程后才通过 `tests/realtime_lock.py` 获取跨 worktree 全局锁 `.runtime/locks/realtime.lock`（兼容其他并行通道的 `{lane, pid}` 锁格式、支持进程创建时间防 PID 复用与死锁回收、支持嵌套子进程租约继承）。实时组失败时由 `tests/regression_flakiness.py` 自动执行同构建 10 次与 `--baseline-exe` 交替 10 轮复测，按中位数差 ≤ 1 ms、p95 差 ≤ 2 ms 判定 `环境偶发`、`回归` 或 `需基线`。`scripts/build.ps1` 接入 `scripts/ui-build-cache.ps1` 内容哈希与双端产物 SHA-256 校验，热构建自 44.25 s 降至 6.73 s。

基于 `6169ebbc07a40a77614ac0d8fa33746e4bff348fde6dc3bef64194c7394aee2a` 构建实测：20 项基础设施与断点续跑单元测试全部通过；`--tier quick --skip webhost,sync_ui --jobs 3` 完成 44 套（43 通过、1 真实商业 ARA2 待验证、0 失败），墙钟耗时 **379.109 s**（6.32 分钟）；`--tier full` 全部 38 套纯无头/原生/Node P1 套件在 `--jobs 4` 下 38/38 通过，墙钟耗时 **881.750 s**（子套件累计 1411.716 s）。受代理 `WinSta0\exebox-*` 隔离桌面无法跨桌面挂载 `WinSta0\Default` 下 `msedgewebview2.exe` 子窗口限制，嵌入原生 WebView2 的套件（`quick` 中的 `webhost`、`sync_ui`，以及 `full` 中含 WebView2 子用例的 `ara`、`pitch_edit`、`analysis`、`builtin_eq_meters`、`sampler_drums` 与 P2 `stems`）保留原始门禁，待在交互式 `WinSta0\Default` 桌面补跑完整 45 套对照。详见 [回归测试基础设施说明](docs/regressions.md)。

## P2 AI 演奏员阶段 A

独立规则生成器提供鼓手、贝斯、键盘和八种风格，未添加神经网络模型。原生夹具与宿主共用生成代码。`scripts/build.ps1 -SkipUI -PlayersTests` 构建夹具，`python tests/test_ai_players.py --stage A` 验证 100 组确定性、网格、复杂度、力度、填充、和弦音、声部进行、音区和律动跟随。本次 8/8 通过，8 小节的工作线程批次平均耗时最大 0.0431 ms，随机单次最大 0.1051 ms。报告在 `.runtime/ai-players.json`，设计见 [AI 演奏员](docs/ai-players.md)。

## 2026-11-13 第七轮发布续验通过

发布验证启动器已接入 `.tools/python`，使用仓库的 Python 3.12 和 NumPy 2.5.4。
首次导入错误归为环境准备问题，原始日志保留。
新默认 Release 的 MIDI 计数、观测/MIDI guard、注入排除与短任务冒烟全部通过。
10 份宿主前后快照的实体 MIDI 输入/输出均为 0/0，托管虚拟输入/输出为 2/1。
单个实体输入或输出打开时 guard 失败的反例通过，连同既有三组合计 20 项单元测试通过。

发布三秒 DirectML 完整任务耗时 7.895392 秒，最大重建误差为 1.4901161193847656e-08，
revision、单步撤销和分离临时目录检查通过。P1 44/1/0、分离专项 10/10、四分钟 4/4
及性能数据沿用已接受结果。快速停止/播放为 36.037/36.560 s/分钟、0.742935 GiB，
高质量为 74.657/76.095 s/分钟、1.383545 GiB。
新证据位于 `.runtime/stem-final7-resumed/`，完整数据见 [第七轮发布报告](docs/stem-performance-attempt.md)。

复验可运行 `python tests/test_release_smoke.py --report .runtime/release-smoke.json`，
MIDI 反例可运行 `python -m unittest discover -s tests -p test_midi_device_guard.py -v`。

## 2026-11-13 第七轮：发布验证启动失败，已停止未提交

旧发布版在隔离托管模式下实测实体 MIDI 输入/输出 0/1，确认内部 HostedMidiOutputDevice
被误计。现按类型将内部 MIDI 与实体端口分开统计；实体输入/输出必须为零的断言不变，
disabled 实体仍计数。7 项 guard 单元回归含一个实体输入/输出打开即失败的反例。
连同指标读取、P1 续跑和资源门槛共 20 项单元测试通过，默认 Release 重建通过。

随后 release-isolation 在导入 NumPy 时退出 1；本轮启动器没有接入 `.tools/python`
搜索路径。任何发布检查或短任务均未执行。按用户要求停止，未修启动器重试，未提交。
新发布的实际 MIDI 分类、注入排除、短任务、观测与 MIDI guard 保持待验证。
HEAD 为 134ff25，两个测试开关 OFF，84 个 UI 源文件未变。完整 P1 44/1/0、
分离专项 10/10 和四分钟 4/4 沿用第六轮已接受结果，未声称本轮重跑。
新证据在 `.runtime/stem-final7/`，详细结果见 [第七轮报告](docs/stem-performance-attempt.md)。

## 2026-11-13 第六轮：P1 通过，在默认发布冒烟停止

VST2 slow 根因是测试读取指标文件与 Win32 替换竞态，读取异常被当成零帧。
134ff25 独立 Release 与候选交替各十次，原逻辑 9/10、10/10；修复后均 10/10。
只等待可读快照，不等待帧数进展，保留 >48000 帧和全部波形断言，未改产品代码。
完整 P1 44 通过、1 真实 ARA2 待验证、0 失败；默认 Release 注入排除、
完整分离专项 10/10、四分钟两档停止/播放 4/4 均通过，回调超时和捕获溢出均为零。
随后发布冒烟在硬件 MIDI 计数断言失败，按要求停止，未提交，HEAD 为 134ff25。
静态发现 HostedMidiOutputDevice 可能被算作硬件输出；原始返回值未保留，未再启动探针。
默认发布短任务和观测/MIDI guard 尚未执行。默认入口两个测试开关均 OFF。
证据及清理结果见 `.runtime/stem-final6/`，详细结果见
[第六轮报告](docs/stem-performance-attempt.md)。


## 2026-11-13 第五轮在完整 P1 的 VST2 套件停止

`Project changed` 已定位为测试时序问题。原两分钟 VCA 用例在第二轮第九组、
第 2192 次更新复现冲突，分离已成功发布，工程 revision 从 16 变为 17，
撤销顶部为 `stems.separate`。108 次短任务观测显示运行期工程 revision 固定，
自动保存和独立的同步版本变化均保持该语义。最终发布作为一次工程编辑递增 revision。
VCA 负载输入延长到四分钟，全部更新期间维持分离负载，两轮各十组、每组 120 更新
及原内部时钟门槛保留。产品的乐观并发检查继续生效。

推子、VCA、宏各 200 次完整手势及 200 次普通编辑共 2000 请求全部成功。
800 个用户提交和一次发布产生对应 revision 增量，全部 648 个保留用户撤销项及
唯一发布项逐一检查通过。既有历史容量上限淘汰最早 152 个用户项，首次新回归的
容量假设误报已修正并归档。内部时钟 4800 更新全部通过，40 组最大中位数
6.05365 ms、最大 p95 9.678 ms，回调超时和捕获溢出为零。

完整 P1 运行 2227.578 秒后在 VST2 的 `slow` 故障用例退出 1。
当前为 26 通过、真实 ARA2 1 待验证、VST2 1 失败，剩余 17 组待运行。
失败断言要求持续录音帧计数超过起点 48000 帧，具体原因待定位。
按用户要求停止后续完整分离专项、四分钟专项、默认发布构建和注入排除检查。
新增提交为零，HEAD 为 `134ff25`，开发入口为两个测试开关 ON 的原候选。
两档一分钟性能、质量、50 轮资源、CPU 字节对照和回退界面沿用用户已接受结果。
本轮证据在 `.runtime/stem-final5/`。当前工作区中的前轮 `.runtime/stem-final4/`
目录缺失，前轮简报与文档副本保留。完整数据与历史见
[性能尝试记录](docs/stem-performance-attempt.md)。

## P2 音轨分离

音频片段右键“分离音轨…”以及 `stems.separate/status/cancel` 使用隔离后台进程。
快速档默认 SCNet INT8（12.9 MB），高质量档 SCNet-large INT8（45.1 MB）；两档均随
构建暂存，加载前校验 SHA-256，不使用 shift 平均。四轨/人声/去人声三种方案、残差
无损重建、源采样率与单声道、可见裁剪和淡入淡出、组织型文件夹、单步撤销共用同一
原生入口。人声专用档 `tier="vocals"` 使用 Kim Mel-Band RoFormer，需要显式下载
464,050,097 B 的模型。使用 `-StemTests` 构建下载模拟及 GPU 回退专项。模型来源、
许可证、完整门槛、性能口径与复验见
[音轨分离说明](docs/stem-separation.md)。本轮最终状态以 `.runtime/stems.json` 为准。

## 测试约定：实体设备隔离

任何不使用 `--test-inputs` 的测试宿主启动（包括 WASAPI、虚拟声卡探针及无音频的
headless 宿主）必须在创建进程前设置 `AFM_DISABLE_HARDWARE_MIDI=1`。
先以所有音频设备关闭的方式启动控制端，再通过 `audio.devices` 确认
`hardwareMidiAllowed=false`，才可用 `audio.set` 启动音频。启动后及播放结束时确认
`hardwareMidiInputs=0`、`hardwareMidiOutputs=0`；这两个计数包含未启用的实体设备，
因此零计数也证明没有实体 MIDI 端口被打开。会话输入只允许无实体来源的
`all_midi_in` 内部集合。旧二进制缺少这些字段时必须停止探针，不能继续选设备。

音频输出只允许明确选中的虚拟设备，例如 `Line 1 (Virtual Audio Cable)`；禁用音频
输入，不使用系统默认输出、UR22C 或其他实体声卡。`tests/test_v3.py` 的普通宿主入口
自动设置 MIDI 隔离环境并核验计数；托管测试父进程也设置该环境，使不带 `--test-inputs`
的渲染/分析子进程继承隔离。生产 UI 测试和完整 P1 运行器同样强制设置。
专用 WASAPI 探针在选设备前及播放后再次检查。
所有脚本启动的进程和临时工程由脚本清理，不关闭用户程序。

2026-11-12 的 P1 验收标准为 **44 通过、1 待验证、0 失败**。真实 ARA2 商业插件
保持待验证是用户已接受的策略；先前简报中的严格“45/45”要求已被本条取代。

## P2 前置：发布版消息线程与内部延迟

消息线程诊断通过 `AFM_MESSAGE_THREAD_TRACE=1` 显式启用，后台记录超过 5 ms 的任务，
覆盖全部 JUCE 定时器、监听器、WebHost、自动保存、MIDI/MCU、电平表和分析任务。
默认关闭，不创建诊断线程或文件。用法和字段见 [诊断说明](docs/message-thread-diagnostics.md)。

原托管测试设备的 100 ms 定时器同步写入/刷盘并原子替换指标文件，实测出现 78.9 ms 的
指标发布和 24.1 ms 的音频刷盘。现由独立写入线程排空既有音频队列并发布指标；消息线程
只提交不可变快照，音频回调仍为无锁、有界复制。受控文件共享冲突保留修复前失败与修复后
结果。初始发布/测试构建及 `1577ce0`、`3960906`、`82adf0b`、`c622ce8` 发布版均通过
十次原实时检查，未复现发布/测试差异，也未定位到首个变差提交。

默认发布版支持私有、无硬件的 `--headless --test-inputs --test-latency` 观测，
不启用 MIDI 注入。推子与 VCA 均使用宿主 QPC 记录命令入口到处理器首次使用新增益；
`python tests/test_fader_internal.py` 连续两次、每次每条路径十轮，每轮 120 次更新。
逐轮及集合要求中位数 ≤ 设备块长 + 1 ms、nearest-rank p95 ≤ 两个块；缺失、合并、丢弃
记录均失败。`test_fader_live.py`、`test_vca.py` 的 `realtime` 同时保留原 60 Hz、40 ms、
严格 `<1600` 帧及全部输出检查，并各采集十轮内部延迟。`realtime_output` 只运行原输出层，
供历史二进制复验。各轮原始结果、失败、哈希和周期任务统计见
[实时观测记录](docs/realtime-output-observation.md#p2-前置发布版诊断与绝对延迟)。

## 人声音高编辑与 ARA

短音遗漏已独立提交 `6c8954a`。续做采用倒谱平滑包络并校准已知 +10% 控制，测得
9.835%–10.395%，相同音频误差为 0%。十二个原用例全部保留，增加三个可测等效用例。
PSOLA 在十五项上全部达到音高 ≤5 音分、共振峰变化 <5%，最大分别为 .004810 音分和
3.862304%。R3 最大共振峰变化 8.474915%，Signalsmith 最大音高误差 21.988469 音分。
默认单音分支采用本项目 TD-PSOLA，复音/较强噪声回退 R3，并显示质量提示。

音频片段右键“编辑人声音高”提供音符块、曲线、半音/Alt 自由拖动、调式量化、漂移、
颤音、共振峰、切开/粘合、时间编辑、重置和固化。参数先保存，独立后台进程生成相对
Assets 缓存，播放增加 0 样本延迟。后台期间保存、缺失缓存重建、并发撤销、另存工程、
取消重试和源变化失效均进入专项。完整专项 10/10，完整 P1 42/42、MCP 129/129。
PDC 仅保留原有两项动态例外。阶段 A 提交为 `81fe9c9`、`c12da18`。
阶段 B 已接入 JUCE/Tracktion ARA 2 宿主、主进程提示、片段启停/区域同步和双层状态保存，
六组宿主自动化通过，宿主与界面/MCP 提交为 `4a7a9f1`、`cd6f7a7`。独立 Win32 factory 探测确认
Pro 9.1.0.5 提供 ARA 1.0，旧 JUCE 类名匹配漏报已修复。修复后的扫描报告 ara=true、
ara2=false、API generation 2–2。Artist、Access、EFX 的探测均未发现 ARA 接口。
本机没有暴露 ARA 2 扩展的 Auto-Tune 或 Melodyne 商业插件，真实插件检查记录为待验证。

| 插件 | 源分析 | 处理后播放 | 移动/裁剪/复制 | 保存重开 |
|---|---|---|---|---|
| Auto-Tune | 待验证 | 待验证 | 待验证 | 待验证 |
| Melodyne | 待验证 | 待验证 | 待验证 | 待验证 |

完整 P1 用例复验为 43 项通过、1 项待验证，使用 passed/pending/failed 三态和显式原因。
初次完整重放的 39 通过、1 待验证、4 失败及后续完整套件重放均保留。
自动化夹具的持续触发复位缺陷已通过先失败再通过的回归修复，提交为 `c3f8934`。
动态处理器捕获等待及旧鼓机基准依赖已修复，冻结 PCM 哈希为 e8cd43c9 开头。
VCA 和频谱面板追加对照满足十次及基线比较规则。推子最后当前/HEAD 各 10/10，
中位数差 −1.177083 ms、p95 差 −0.041667 ms。绝对差 ≤1 ms 的原始失败保留。
按 2026-11-12 用户转达的 Claude 决定，约 1 ms / 11 ms 双峰作为“已知测量方法局限”
记录并完成本轮 ARA 收尾，门槛不变。各轮数据见 [实时观测记录](docs/realtime-output-observation.md#ara-收尾的已知测量方法局限)，
完整验收为 `.runtime/p1-ara-host-reviewed-verification.json`。推子、VCA 的内部时钟测量见上方 P2 前置记录。
有 ARA2 副本后，运行 factory 探测、带 --plugin 的专项，再按面板完成明确校音、播放、区域
同步和保存重开。原始探测、版本/格式/Graph Mode 依据和补测步骤见下文链接。
详见 [人声音高编辑](docs/vocal-pitch-editing.md)。

构建使用 `scripts/build.ps1 -SkipUI -TestMidi -AnalysisTests -PitchTests`，UI 用已有依赖运行
`npm.cmd run build`。原生应用和控制台比较共用实现。Rubber Band 固定官方源码、完整许可
证和哈希在 `third_party/pitch/`，构建复制到开发应用并在“关于”展示。ARA 构建另加 `-AraTests`，
官方 SDK 2.3.0 的完整提交、归档哈希和 Apache-2.0 许可在 `third_party/ara/`。
`python tests/probe_ara_factory.py --components` 使用独立原生探测器，记录全部 class/category、
factory/组件接口和 moduleinfo.json。`python tests/test_ara.py` 包含 Auto-Tune 与 Melodyne
四项检查，当前结果为 6 项通过、1 项待验证、0 项失败，退出码 0，顶层 passed=null。
`--plugin` 可指定已安装副本，`--host-only` 运行六组宿主检查。真实录音和人耳听感待验。

## 原生音频分析

快速短音补验使用独立调参／留出进行、种子及原生采样器生成的十六分音符、三连音、
60–80 ms 装饰音和密集重叠声部。旧默认的短音召回仅约 23%／21%。189 组参数仅在调参集
扫描，冻结后留出四种音色的 F1 为 .844444–.887151、短音召回为 .993243–.996622；原长音
各进行仍满足 .80。新默认 onset/frame 为 .5/.3，时长截断 4 帧，独立原始 onset 为 .65。
截断使用严格大于，因此最短保留时长约 58 ms。原 15 帧／完美精确率属于下面的历史构建，
不可套用到新默认；装饰音误检仍多，其单类 F1 为 .725898。见 [分析说明](docs/audio-analysis.md)。

`tests/test_polyphony_short.py` 使用当前原生进程重新推理，并逐事件对比冻结设置解码，
不复用旧 notes 结果。`tests/test_polyphony_short_metrics.py` 有六个独立评分反例。
完整 P1 运行器现在包含上述两项、原生解码回归及全部分析专项。冻结、生产与完整回归证据
分别为 `.runtime/polyphony-short-selected.json`、`.runtime/polyphony-short-production.json`、
`.runtime/p1-polyphony-short-regressions.json`。新参数只作用于新请求的复音分析，既有工程播放不变。

该补验的最终构建 SHA-256 为 `25d6f2a2ffdd9d8cbbbf5d6a1c8381680a717e4c5c0585ab6859e0d7e037eb67`。
32 个生产留出用例与冻结设置逐事件一致，分析专项 11/11、完整 P1 39/39、MCP 126/126 和
全部 UI 套件达到门槛。PDC 完成 46 项，44 项对齐，仅原有两项动态例外；原始退出码 1 保留。
本轮没有实时断言失败，未使用偶发放行或基线对照。尚未验证真实录音及人耳听感。

实现、固定模型来源及失败数据见 [分析说明](docs/audio-analysis.md)。原生后台子进程不创建
音频设备，专用线程执行 DSP/CPU ONNX 推理。Jobs 管理进度和取消；显式应用使用单步撤销。
加载前校验模型、DLL 的大小、SHA-256 和运行库版本。构建脚本只获取官方固定资产，暂存
到开发版 `app/`；本任务不更新便携版。

续做固定构建的 A 专项验收为 8/8，见 `.runtime/analysis-A-final.json`：旋律 F1 1.0，
鼓最低起点 F1 0.954545，原有匹配分类保持 100%，新增密集用例最低分类为 98.36%；
BPM 首选 30/32、首选或备选 32/32，未改动原 32 个节奏用例；调式 top1 46/48、top3
48/48。伸缩后的完整输出为 16 击、最大网格误差 6 ms，无额外攻击；旧观察器的 208 ms
来自低频尾音周期误报，新的观察器能检出人为插入的额外攻击。

60 秒音频的实际 37 个 ORT 窗口耗时 1.361349 秒，完整流水线耗时 2.750074 秒。
模型篡改拒绝、恢复后推理、五次运行中取消与子进程退出、宿主句柄保持 338、播放中
回调零超时及生产 UI 工作流均已验证。完整 P1 在同一 SHA-256 构建上达到 35/35 接受条件，
PDC 完成 46 项，只有原有两项动态例外；UI 全套和 125 项 MCP 通过。首轮为 34/35，仅
MCP 目录的旧 171 工具断言失败；新增八个分析工具后更新为 179，并检查八个明确名称，
完整 MCP 重跑 125/125。原始失败、修正与复测分别保留在 `.runtime/p1-analysis-A-initial-regressions.json`、
`.runtime/analysis-A-mcp-final.log` 和 `.runtime/p1-analysis-A-regressions.json`。没有实时偶发失败，
未触发基线重跑规则。A 提交为 `ce93f97`、`fa70fd8`、`4d4aab3`。

阶段 B 在官方默认解码下曾为 F1 0.857143/0.750000；原始失败保留于
`.runtime/analysis-B-first.json`。续做采用原始 onset 支撑的泛音抑制，并仅在调参集
扫描 81 组参数，锁定 onset .5、frame .4、最短 15 帧（约 174 ms）。原始起音峰值 ≥ .5
保护独立音符；弱高音须与更强低音重叠至少 70%、激活小于其 80%，且相隔
12/19/24/28/31/34/36 半音才会去除。UI 灵敏度默认 50%，MCP/桥接参数为 `sensitivity:0..1`。

两套调参进行（种子 734105/194812）与两套留出进行（918273/582901）不同；留出另加未见
电钢琴与拨弦吉他。各音色每集 72 个参考音符，调参两音色及留出四音色的 F1、精确率、
召回率均为 1.000；每个单独进行也通过原 0.80 门槛。选择在读取留出结果前冻结，证据
`.runtime/analysis-B-tuning.json`、`.runtime/analysis-B-selected.json`、`.runtime/analysis-B-holdout.json`。

重新生成的原始 PCM 与已归档官方 Python 输入 SHA-256 完全一致。当前原生激活经关闭
泛音过滤、恢复官方 .5/.3/11 设置后，与该归档事件比较。上一轮张量逐元素相同仍是历史
证据，本轮没有重新调用 Python 模型，也没有安装依赖。详见 [分析说明](docs/audio-analysis.md)。

构建使用已有依赖，避免重新安装 UI 包：

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI -TestMidi -AnalysisTests
& build/AFMBasicPitchTest_artefacts/Release/AFMBasicPitchTest.exe
# 在 ui/ 内运行 npm.cmd run build，再把 dist/ 当前资源复制到 app/ui/。
python tests/tune_polyphony.py --phase tune
python tests/tune_polyphony.py --phase holdout
python tests/test_analysis.py --stage all --require-reference --report .runtime/analysis-B-final.json
python tests/run_p1_regressions.py --stage analysis-B
```

调参脚本会拒绝覆盖已有冻结选择。复验应使用固定默认值，不再次依据留出结果选择参数。
最终构建专项与完整 P1 结果分别写 `.runtime/analysis-B-final.json`、
`.runtime/p1-analysis-B-regressions.json`；当前构建不能套用阶段 A 的旧构建证据。

最终 B 构建 SHA-256 为 `ed3e2534218bde209e2154d3ba0a9de2f5ba706d4f41f78da8a952d09d2fb67b`。
专项 11/11、完整 P1 最终 35/35 接受，MCP 126/126、UI 全套通过，PDC 46 项仅有上述两项
动态例外。首轮 P1 为 34/35，推子性能用例在任何测量前遇到一次连接拒绝；原始退出码 1
和报告保留。随后固定 20 次宿主启动及 3 次完整推子套件均通过；没有实时断言失败，未使用
实时偶发放行。该次连接拒绝的根因仍未定位。自动化归档路径已由旧混音汇总改为真正的
`automation-modes.json`，保留同构建 20 个通过用例。详见 `.runtime/analysis-B-fader-rechecks.json`。

60 秒复音输入的 37 个 ORT 窗口耗时 1.424051 秒，完整流水线 1.888865 秒；五次推理中取消
均释放子进程，句柄保持 338，播放中回调超时为 0。真实录音、快速短音和密集编配、人耳听感、
人工视觉布局与实体设备未验证。本轮未重新运行官方 Python 张量比较。

## 开发基线

### 实时比较内部测量与 P1 复验

`b37b1aa` 将 MIDI／推子 1 ms 级比较改为同一宿主高精度时钟：记录实时设置／MIDI 回调入口，以及音频处理器实际开始使用该增益的块和采样偏移。只在测试构建的显式 `--test-midi` 观测中启用。连续两次十对比较通过，每次每条路径 1200 条完整应用记录；中位数差为 +0.1995／−0.0546 ms，p95 差为 +0.0059／+0.0462 ms，原 +1／+2 ms 边界不变。独立 `c622ce8` 接入相同诊断也通过。原 60 Hz 输出跟随、40 ms 上限、1600 帧往返、残差、跳变、超时与溢出门槛保留，输出时钟改用回调内的 QPC／采样位置成对记录。

完整 P1 首轮 34/35；生产界面闭频谱的首次推子请求出现 3110 帧往返尖峰。按规则同构建复测 10/10、与独立基线交替各 10/10，中位数差 0 ms、p95 差 −1.125 ms；再完成完整生产开／关 20 轮与共享宿主十对。最终 35/35 门槛达到，原始失败保持归档。C 功能 20/20，自带动态与 EQ／表复验通过；PDC 46 项仅保留原有两项动态例外。最终证据 `.runtime/p1-realtime-internal-final-regressions.json`、`.runtime/builtin-C-accepted-with-internal-timing.json`，方法与所有尝试见 [实时观测](docs/realtime-output-observation.md)。

### P1 采样器与鼓机

阶段 C 的波形问题根因为浏览器动画帧函数被当作传输对象的方法调用，产生 `TypeError: Illegal invocation`。采用绑定正确接收者的包装函数后，起点、终点、循环起止点与交叉淡化均完成 `begin/update/end`，单步撤销、重做与取消通过。实际指针使用捕获，窗口监听持续跟踪拖动，切换采样槽或卸载面板会取消手势。Alt 拖动循环点，新增 Shift 拖动交叉淡化。DSP 每块读取控制值，活动声部的采样起点会跟随新裁剪边界。

`afm_sampler` 与 `afm_drum_machine` 继承现有 DrumRack 的资源加载和 Assets 管理。新增 `SamplerDSP.*` 预分配 64 个声部及双通道 JUCE TPT 滤波器，提供经典／单次／切片、根音检测及覆盖、线性插值、交叉淡化循环、音量和滤波 ADSR、力度、复音和单音滑奏。32 个槽的稳定参数 ID 为 `p1.*` 至 `p32.*`，全局为 `polyphony`、`mono`、`glide`。采样器有 867 个参数，鼓机有 899 个参数。现代状态快照版本为 2。旧 `drum_rack` 工程副本按 B 的同一 24 位导出入口测得逐样本差 0。

多采样选择使用 RackZones。切片使用 TransientAnalysis 和 SlicePads，SlicePads 的浮点 WAV 写入范围扩展到 8–192 kHz。浏览器 File 经有序 256 KiB 块上传，原生按标准 Base64 解码，验证重复块并在完成或取消时清理临时文件。源音频和切片写入工程 Assets。乐器轨拖入音频会在同一撤销事务内替换该轨音源。波形和鼓垫界面使用现有 React 设备链及浮动面板。

鼓机默认 16 垫、上限 32 垫。每垫的立体声输出复用现有 managed rack 和混音台通道，单垫发送复用该输出通道的发送。`SyntheticDrums.*` 以确定性振荡器、噪声和包络生成 808／909 风格各 16 个 WAV。DrumPattern 新增步骤概率和显式种子，固定整数散列决定命中。三个采样器出厂预设和三个鼓机出厂预设通过现有 Presets 保存参数及内嵌采样资源。

统一 C 原生构建 SHA-256 为 `cba642d51a409c84c8b64a2cc9331fccfa794c3e431e77e0d5efcacd4972849b`，功能验收 20/20。A、B 功能复验分别为 13/13、14/14。C 的五种自动化模式和两个新乐器的 MIDI Learn、撤销与重开通过。原完整 P1 共 29 组，28 组通过。通用 MIDI 端到端比较首次测得 MIDI／推子中位数 13.25／11.75 ms，超过 +1 ms 门槛。同构建十次复测为 5/10，独立 HEAD 交替对照为当前 7/10、基线 5/10，可用样本中位数差 +0.75 ms、p95 差 0 ms。阶段 C 已获明确审阅接受，拆分为 `28ed4c2`、`1f272c3`、`261d583`。原始失败保留；端到端测试不能可靠判断 1 ms 差异，精细比较改用宿主共同高精度时钟，端到端层保留原 40 ms 门槛，见 [两层观测](docs/realtime-output-observation.md)。

本轮运行 `scripts/build.ps1 -BuiltinTests -TestMidi` 重新构建 `app/ui`，生产资产与 `ui/dist` 的逐文件哈希一致，生产 App 的采样器、鼓机与播放中拖动通过。新增 PDC 两项均零样本偏差，完整 PDC 为 44/46，例外为 `dynamic`、`isolated_dynamic`。16 采样声部加 16 鼓垫、16 输出的实时压力回调超时为 0，最大处理时间约 1.144 ms。48 kHz／128 帧完整封装 CPU 中位数为采样器 2.8 μs、鼓机 2.9 μs，16 声部压力为 56.9／48.3 μs。最终表、所有尝试与停止原因见 `.runtime/builtin-plugins.json` 和 `.runtime/codex-briefs/builtin-C-final.result.md`。

消息线程原先 16.789 ms 是 WebHost 表推送回调的墙钟占用。优化使用 `std::to_chars` 编码数值，在 WebView 构造最终 JSON 字符串。持续收到表事件时界面续订频谱租约，间隔 1500 ms 没有事件时读取完整遥测。生产 UI 十轮频谱开启累计 783 帧，回调占用中位数 1.892 ms、p95 2.327 ms、最大 3.002 ms，WebView 约 59.95 fps。整消息线程 CPU 记账空闲约 99.24%，观测 26.679 s，CPU 时间 203.125 ms。该环境 CPU 记账以 15.625 ms 跳变。推送回调之外的墙钟时间占 94.28%，独立分析定时器与请求处理使用其中一部分。频谱开关各十轮推子断言通过，共享时钟十对的跟随延迟中位数为关闭 12.5 ms、开启 12.0 ms，p95 差 +0.5 ms。

### P1 频谱均衡器与响度表

阶段 B 增加 `afm_spectral_eq`、`afm_lufs`、`afm_spectrum`，原生注册和封装在 `BuiltinAnalysis.*`，DSP 与无锁数据通道在 `BuiltinAnalysisDSP.*`。参数、自动化、MIDI Learn、撤销、保存、出厂预设和应用内浮动面板沿用阶段 A 的入口。每种新增设备有三个中文出厂预设，响度目标为流媒体 −14、Apple −16、广播 −23 LUFS。阶段门槛、构建哈希和原始测量记录在 `.runtime/builtin-plugins.json` 的 `stageB`。

阶段 B 功能验收 14/14、完整 P1 回归 28/28 组达到门槛，包含阶段 A 功能复验 13/13、十套 UI 和 119 项 MCP 单元测试。PDC 完成 44 项，42 项对齐，失败项为允许的 `dynamic`、`isolated_dynamic`。上一轮 0.293603 dB 的低估和原始报告均保留在 `.runtime/builtin-B-before-repair.json`。

首轮脚本为 10/12，另一个失败来自本轮复用的 MIDI 撤销测试。频谱斜率的默认归一化值为 0.75，CC 96/127 后为 0.755905449，撤销精确恢复 0.75，旧断言要求变化幅度大于 0.01 而误报。测试已改为精确对比操作前值，七种 A/B 设备的 MIDI 学习、重开和撤销复验全部通过，首轮失败和诊断记录均保留。

已通过项目包括 496 组 EQ 响应、三种采样率的全关闭逐样本直通、五种通道模式、11 组 Tech 3341 响度信号、四组 LRA、27 组真峰值信号、15 组 FFT 校准与 M/S、状态／预设、五种自动化模式、MCP 和数据通道。最大解析响应误差为 0.000000149 dB，实际脉冲响应误差为 0.004164 dB，响度最大误差为 0.039557 LU。FFT 开／关的音频回调超时与数据丢弃均为 0。新增分组手势用例检查无效更新原子性、取消、一次撤销／重做和两条自动化轨迹的整次播放撤销。

消息线程计时覆盖原生分析定时器的设置更新、响应计算、队列排空、FFT 与响度统计。`afm_analysis_stats` 原生诊断函数保留最近 300 个表事件的逐帧采集、JUCE JSON 编码／转义／WebView 提交和整个 WebHost 定时器耗时，单位为 μs。生产 React/WebView 验证还测量动画帧间隔与实际 canvas 回调耗时。EQ 节点的频率和增益使用一个 `parameter.live` 多目标手势，释放产生一个撤销步骤，取消恢复两个原值。五种自动化模式沿用整次播放写入的撤销规则。

EQ 有八段，每段可选钟形、低架、高架、低切、高切、带阻、带通与倾斜。最小相位处理延迟为 0，关闭全部段时逐采样直通。频率有效值限制在 `0.49 * sampleRate`，保留所存参数以支持更换采样率。低切／高切用一阶和二阶节串联组成 6–96 dB/oct，默认 Q 为 `sqrt(0.5)`，得到 Butterworth 响应。Q 调整作用于最高 Q 的二阶节，其余节保留 Butterworth 系数。一阶切除的 Q 无效。倾斜由同频率的低架 `−gain/2` 和高架 `+gain/2` 串联。各段可以选择立体声、Mid、Side、只左或只右，M/S 分解使用 `(L+R)/2` 与 `(L−R)/2`。响应曲线和音频处理共用系数设计，前端通过遥测读取左、右、Mid、Side 的解析响应。线性相位未实现。公式依据保存在官方 Audio EQ Cookbook，所有实现代码由本项目编写。[W3C Audio EQ Cookbook](https://www.w3.org/TR/audio-eq-cookbook/)

界面支持双击曲线添加段、拖动频率和增益、滚轮调整 Q、Alt 按住试听。试听使用可取消的实时手势，松开后恢复原值。八段独奏使用该段中心频率和 Q 的带通响应。曲线背景可以选择输入前、输出后或两者。参数的宏控归属继续限制直接编辑，节点调节使用现有 `parameter.live`。面板支持纵向滚动和现有底部区域缩放。

LUFS 使用双精度 K 加权，400 ms 矩形窗的瞬时响度和 3 s 矩形窗的短期响度每 10 ms 更新。积分响度用 400 ms、75% 重叠的能量块，绝对门限 −70 LUFS，之后相对门限 −10 LU。LRA 使用每 100 ms 的 3 s 能量窗，绝对门限 −70 LUFS、相对门限 −20 LU，取第 95 与第 10 百分位的差。响度表真峰值使用 4 倍网格、每相 64 抽头的 Kaiser 窗 sinc 插值，beta 为 8.6，原始采样提供零相。系数在消息线程准备，检测状态预分配。27 个信号的有符号误差为 −0.130262 到 +0.001530 dB，逐项列于 JSON。容差采用用户确认的 +0.2/−0.4 dB，与 EBU Tech 3341（2023）第 2.9 节表 1 第 15–23 项、印刷页 9 对齐。ITU-R BS.1770-4 Annex 2 允许等效或更优方法。积分暂停时保留已累计值，瞬时、短期与真峰值继续更新，继续测量后等窗口完整再加入积分统计。重置同时清除积分、LRA、最大值和历史。主输出在最终设备节点只读观察同一信号，主电平表显示积分 LUFS。[ITU-R BS.1770-4](https://www.itu.int/dms_pubrec/itu-r/rec/bs/R-REC-BS.1770-4-201510-S!!PDF-E.pdf) [EBU Tech 3341](https://tech.ebu.ch/docs/tech/tech3341.pdf) [EBU Tech 3342](https://tech.ebu.ch/docs/tech/tech3342.pdf)

音频线程写入预分配的 SPSC 环形缓冲，能量包每 10 ms 一份，频谱原始样本只在订阅活动且未冻结时写入。FFT、文件操作和内存准备均在消息线程执行。FFT 资源在首次订阅时准备，消息线程以 30 Hz 排空数据并计算门限、历史和 FFT，界面通过现有 `afm_meters` 事件接收数据。绘图频谱聚合为 256 个对数频率点，区间取最大值，电平取到 0.1 dB，附带 `frequenciesHz`。直接遥测和 MCP 返回完整等间隔 FFT bin。FFT 可选 1024–16384，Hann 窗、75% 重叠，显示功率平均和峰值保持，默认斜率为 4.5 dB/oct，以 1 kHz 为基准。峰值读数经对数抛物线频率插值和 Hann 幅度校正。FFT 序列的 0 dBFS 对应峰值幅度 1。冻结和无订阅时停止 FFT。界面关闭会释放订阅，异常关闭的租约在 2500 ms 到期。队列丢弃数和消息线程平均／最大耗时随遥测返回。

使用 `scripts/build.ps1 -BuiltinTests -TestMidi` 构建，再串行运行 `python tests/test_builtin_eq_meters.py --regressions`。测试由脚本生成 Tech 3341 的立体声合成信号和 Tech 3342 的四组阶跃信号，覆盖窗长、绝对／相对门限、LRA 和真峰值。EQ 同时检查独立 RBJ／解析系数响应与实际脉冲渲染，渲染相对 dB 检查覆盖高于 −60 dB 的响应，深阻带由独立系数响应检查。带阻的理论零点检查绝对残留。各响应的有限值误差门槛保持 0.1 dB，响度为 0.1 LU，LRA 为 1 LU，真峰值采用 +0.2/−0.4 dB 的有符号误差门槛。PDC 增加三项零延迟路径。标准中的原始节目素材和环绕声测试尚未覆盖，项目生成的测试声音全部留在私有 `.runtime` 目录。

实际 WebView 测量同时显示 EQ 前后频谱、频谱仪和 LUFS 表。频谱关闭／打开时，事件频率为 30.00／27.74 Hz，WebView 均为 59.95 fps。打开时每帧消息线程采集平均 0.778 ms，JUCE 序列化与提交平均 15.887 ms，整个表事件定时器平均 16.789 ms、最大 21.538 ms，canvas 回调平均 0.124 ms。回调超时为 0。此前全量 bin 推送平均序列化耗时 83.834 ms、约 10 Hz 的证据保存在开发探测报告。

MIDI 回归曾在测量结束后的 `transport.stop` 遇到手势空闲提交造成的版本竞争。夹具记录停止请求，并对精确的版本冲突重试最多三次。延迟采样与断言先于该收尾步骤完成。完整 MIDI 复跑通过，十组配对的 MIDI／推子拟合延迟中位数为 11.0／15.25 ms。原失败与修正复跑分别保存在 `builtin-B-midi-first-failure.json` 和 `builtin-B-midi-corrected-full.json`。

### P1 自带动态与音色插件

阶段 A 的开发实现增加 `afm_limiter`（限制器）、`afm_gate`（门限）、`afm_saturator`（饱和）和 `afm_multiband`（多段压缩）。验收状态以 `.runtime/builtin-plugins.json` 为准，阶段 B、C 依赖 A 的完整门槛通过。DSP 在 `BuiltinDynamicsDSP.*`，原生类型注册、参数和遥测在 `BuiltinDynamics.*`。测试夹具编译并调用相同 DSP。现有 Tracktion 插件类型与 DrumRack 的渲染代码保持兼容。

上一轮草稿因磁带混叠改善 19.467 dB 而停止，原报告保留为 `.runtime/builtin-A-previous-round.json`。本轮修复后的 A 功能验收 13/13 组通过：30 个混叠组合最低改善 31.857 dB；音乐类信号的真峰值模式平均额外衰减最大 0.232 dB；干湿相消最大约 0.0000021 dB。播放中切换的四组捕获无崩溃、无回调超时，最大采样跳变 0.01452，200 ms 窗口后恢复对齐。完整回归仍须全部满足门槛，最终阶段状态与原始日志以 `.runtime/builtin-plugins.json` 为准。

原完整回归在 `test_fader_live.py` 的 `realtime` 命令往返断言失败，门槛为 1600 帧（33.333 ms），原报告未保留实测最大值。续做保留原报告至 `.runtime/builtin-A-before-realtime-policy.json`，补齐实际值、分位数、最慢更新与失败诊断。相同构建连续复跑 10/10 通过，最大往返 784 帧。独立 worktree 构建 HEAD `82adf0b` 后，基线与当前交替各跑十次，双方均 10/10 通过。当前／基线的往返中位数为 1.354／1.104 ms，p95 为 11.521／11.417 ms，最大值为 16.375／16.625 ms。中位数差 0.250 ms、p95 差 0.104 ms，满足用户制定的环境偶发判定。原失败及全部复测均保留，门槛沿用原值。

后续推子、VCA、MIDI 的实时往返或延迟断言失败时，先记录实测最大值、分位数和对应更新，用同一构建复跑该用例十次，再在独立 worktree 构建当时的 HEAD，与当前构建交替各跑十次。当前须 10/10 通过，失败指标的中位数差须不超过 1 ms，当前 p95 须不超过基线 p95 加 2 ms。满足时记录环境偶发证据，当前明显更差时按回归修复。`tests/test_realtime_comparison.py --case fader|vca|midi --report <path>` 执行连续复跑，增加 `--baseline-exe <path>` 执行交替对照。测试期间保持构建与其他重负载任务停止。记录见 `.runtime/builtin-A-fader-repeat.json`、`.runtime/builtin-A-fader-comparison.json` 和 `.runtime/builtin-A-baseline-build.json`。

续做的完整回归原始运行有 25/27 组通过。推子记录到 2453 帧往返失败，MIDI 配对中的推子记录到窗口外首次匹配 124.396 ms，随后完整推子复跑还记录到拟合延迟 50 ms。各次失败均保留。每次新增失败后，相同构建连续十次、当前与独立基线交替各十次均通过，分别检查对应的往返、逐更新跟随和拟合延迟分布。最后一组拟合延迟中位数两版均为 14.5 ms，p95 当前／基线为 18／16 ms，逐更新跟随中位数相同、p95 差 −0.313 ms，满足原判定条件。MIDI 实时配对再次通过，中位数为 MIDI 13／推子 14.75 ms。按用户的环境偶发规则，27 组回归均达到阶段门槛。报告保留完整运行的退出码 1 和环境偶发接受标记。

九套 UI 和 117 项 MCP 通过。PDC 41 项中 39 项对齐，失败仅为允许的 `dynamic`、`isolated_dynamic`，十项新增自带插件用例全部对齐。四项确定性音频观测回归和 UI 构建通过。全部复测复用 SHA-256 为 `08bd3a6bccc290e014b747435030bbd2edcfa0ee1fb39d6de9f7178b69b47205` 的阶段 A 原生构建。整插件默认 CPU 中位数在 48 kHz／128 帧立体声下为限制器 16.3、门限 2.8、饱和 50.3、多段压缩 20.3 μs／块，封装较成对纯 DSP 增加约 0.2–0.3 μs。压力配置和分位数见报告。

所有新增设置通过 `ParameterWithStateValue` 连接 `AutomatableParameter`，共用自动化五种模式、`parameter.live`、MIDI Learn、撤销和工程保存入口。设备链默认使用 React 参数面板。面板的“弹出”在应用内部创建可拖动、缩放的 React 浮动面板，以共用现有桥接和 MIDI 学习入口。主输出和并联支路可以插入这些效果器。自带插件在主进程运行，隔离模式只适用于外部插件。

限制器的前瞻为 0.5–5 ms。真峰值检测在前瞻路径使用 BS.1770-4 Annex 2 的四相、每相 12 抽头 FIR，取实际四倍插值峰值。将峰值约束分配到对应窗口的全部采样，经快速启动与平滑释放的增益包络执行；真峰值模式另留 0.04 dB 余量。延迟为取整后的前瞻采样数，真峰值模式至少保留 11 个采样的未来数据。立体声联动只增加另一声道所需的衰减。新增合成多音加噪声与带瞬态鼓循环检查，在两种采样率、三个驱动和三个前瞻值下要求平均额外衰减不超过 0.5 dB、独立真峰值不超过天花板 +0.1 dB。

门限默认零延迟，前瞻为 0–5 ms。阈值打开门限，关闭阈值为阈值减回差。检测值低于关闭阈值后计满保持时间，再线性释放。启动、保持和释放按取整后的采样数执行。高通 20 Hz 和低通 20 kHz 的默认端点作为检测滤波旁路，便于默认时序精确。监听侧链与主信号具有相同的前瞻延迟。外部侧链使用已有四通道布线，前两路为主输入，后两路为检测输入。

饱和的输入变量为 `x = input * 10^(drive/20) + bias`，静态曲线为 `f(x) - f(bias)`。软削波为 `tanh(x)`，硬削波为 `clamp(x,-1,1)`，磁带为 `(3u-u^3)/2`，其中 `u=clamp(x,-1,1)`。电子管正半轴为 `tanh(x)`，负半轴为 `0.5*tanh(2x)`。折叠为 `1-abs(mod(x+1,4)-2)`，mod 的结果为非负。关闭过采样时保持原公式和 0 延迟。默认 2 倍，可切到 4 倍。两种过采样模式的五条曲线都使用一阶 ADAA：`(F(x[n])-F(x[n-1]))/(x[n]-x[n-1])`，其中 `F'=f`，接近相等时取中点极限，以 double 计算原函数差。该算法自行实现，数学依据为 [Parker 等，DAFx-2016](https://dafx.de/paper-archive/2016/dafxpapers/20-DAFx-16_paper_41-PN.pdf)，没有引入第三方代码。

ADAA 的半个过采样帧群延迟用对称平均和整数移位补齐为一个基准采样。JUCE 默认 4 倍 FIR 的分数延迟全通补偿会让高频湿信号与纯整数延迟的干信号相位不齐，因此改用两对 −100 dB FIR：第一层升／降采样阶数 130／110，第二层 66／54，基准群延迟分别为 60 和 15 个采样。连同 ADAA，2 倍／4 倍模式向 PDC 报告 61／76 个采样，干路径也延迟同样的采样数。自动增益用 100 ms 输入／混合输出能量估计和 10 ms 增益平滑，输出增益另行应用。

混叠测试覆盖五条曲线、44.1／48 kHz 和 +12／+24／+36 dB 驱动，输入均为精确 8000 Hz。44.1 kHz 延续一秒相干 FFT。48 kHz 时，高阶折返谐波与基频／合法谐波重叠；对 256 个输入相位分别测稳态六采样周期，再沿相位轴做 DFT，按谐波的 `k*phase` 旋转分开重叠分量。仅移除原始 0–3 次带内谐波，统计其余能量，门槛仍为改善至少 20 dB。以已知 5 次谐波的 −20 dB 注入校准测量器。湿路径另外用脉冲响应验证 50% 干湿混合到 20 kHz 的额外相消小于 0.1 dB。

`tests/BuiltinHostBenchmark.*` 通过私有 `--headless --builtin-wrapper-benchmark` 入口调用真正的 `te::Plugin::applyToBufferWithAutomation`，测量 48 kHz／128 帧立体声插件的参数派发、缓冲复制、DSP 和原子遥测总成本。与相同输入的纯 DSP 成对测量，并检查输出逐采样一致；播放图调度成本不在单个插件封装测量范围内。基准进程不启动音频／MIDI 设备。

多段压缩默认 3 段，可设为 4 段。LR4 分频使用 JUCE TPT 实现，较早分出的频段补齐后续分频器的全通相位。中性设置的总响应为各分频点的二阶全通响应相乘，处理延迟为 0。每段上下压缩同时生效，向上增益最高 24 dB，低于 −90 dBFS 的检测信号关闭向上提升。分频频率按顺序约束，间隔至少 1 Hz，上限为采样率的 0.49 倍。

出厂预设通过原有 `.afmpreset` 格式生成于工作目录的 `Presets/Factory`。`preset.list {includeFactory:true}` 包含 13 个中文预设，默认查询维持原有用户预设列表。界面预设浏览器包含出厂预设，保存、应用、收藏、重命名沿用 `Presets.cpp`。其中多段压缩提供“OTT 风格”。原有 EQ、压缩、混响、延迟、合唱在按功能分组时进入“经典”。

使用 `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -BuiltinTests -TestMidi` 构建原生 DSP 夹具与受保护的 MIDI 测试版本，再串行执行 `python tests/test_builtin_dynamics.py --regressions`。该脚本生成测试音频，记录精确延迟、独立真峰值、门限时序、传输函数、混叠、自动增益、LR4 幅相、每实例 48 kHz／128 帧处理耗时、状态往返和全部指定回归。报告包含二进制哈希、命令和日志。构建期间不运行实时延迟测试。

参考算法来自 [ITU-R BS.1770-4](https://www.itu.int/dms_pubrec/itu-r/rec/bs/R-REC-BS.1770-4-201510-S!!PDF-E.pdf)，过采样与 LR4 实现使用仓库锁定的 JUCE，许可证沿用现有依赖记录。阶段 B 已提交，阶段 C 在实际 WebView 波形手势失败后停止。

### MIDI 编辑与 MIDI 工具

`src/MidiTools.*` 在原生音符 ValueTree 上执行量化、恢复、音阶量化、人性化、连奏／固定长度、力度和扫弦。第一次量化保存每音符原始起点、长度和稳定 ID，后续量化沿用该基线。`midi.set_notes` 通过快照中的 `noteId` 保留音符属性和原始时值。MCP 省略新增量化参数时沿用原网格／强度／长度算法。高级 UI 初始使用原始时值重新计算。捕获范围按起点到目标网格的距离选择整音符，随机偏移使用 960 tick/四分音符和显式种子。时间、长度与同音高相邻边界约束共同处理人性化，已有重叠组保留原时值。

工程 `AFM_MIDI_EDITOR` 保存调式、折叠／吸附和参考轨道，片段 `AFM_SCALE` 可独立覆盖。缺省 A、无音阶、关闭折叠／吸附。快照的继承调式由 UI 按当前工程设置解析。钢琴卷帘的参考层按绝对时间投影，只读命中检测沿用当前片段的音符；循环参考使用源音符与循环范围展开。多片段编辑沿用所选片段列表，选择器只切换当前可编辑片段。步进输入同时使用音阶吸附。

MIDI 合并展开循环、保留空白、静音、CC、弯音、通道和片段增益。逐流事件配对避免重叠同音高在合并后产生额外离键。`cmake/tracktion-midi-consolidation.patch` 让原生 MidiNode 接受宿主已完成的音符配对，并为合并片段恢复全部通道的控制状态。切分来源 ID 用于重接跨边界音符和去重控制事件，显式片段复制生成独立来源。播放头和范围切分均支持单事务批量操作。

`src/Arpeggiator.*` 注册乐器前的内置 MIDI 处理器，设置保存在插件 `AFM_ARP`。音频线程使用固定容量音符／候选数组和原子设置快照，整数采样调度器同时供实时与 `arp.render` 使用。未配置的轨道没有琶音处理器。已配置但禁用时派生原生旁路状态，`tracktion-arpeggiator-bypass.patch` 在构图时省去其节点，启停、撤销和重开同步恢复该状态。无额外延迟，PDC 为 0。停止试听从当前播放头采样位置锚定合成时钟，寻址、停止或重置后重新锚定，持续试听沿速度图前进。打印操作创建关闭琶音器的音源副本轨道及 MIDI 片段，并静音源片段，全部可一次撤销。该打印方案已经 Claude 确认。打印保存当前音频采样率下的事件落点，播放时补偿原生 0.1 ms 离键提前量。

入口位于钢琴卷帘工具栏／右键菜单、编排片段右键菜单及 MCP。Ctrl+右键可对当前音符打开工具菜单。新增快捷键使用 Ctrl+Alt 组合，Q、S 和 Ctrl+M 等保留现有用途。参数、范围与快照字段见 [桥接协议](docs/bridge-protocol.md)，MCP 用法见 [工具说明](ai/README.md)。

构建后运行 `python tests/test_midi_tools.py`、`node ui/tests/midi-tools.mjs` 和 `python -m unittest discover -s ai -p test_*.py`。完整回归使用 `python tests/test_midi_tools.py --regressions`，包含全部既有 UI 套件及用户要求的 P1 回归。MIDI Learn／MCU 回归使用 `scripts/build.ps1 -TestMidi` 构建。报告 `.runtime/midi-tools.json` 保留二进制 SHA-256、门槛、命令、日志和 PDC 明细。

实时对照使用独立 worktree 构建的 `3960906`，两个版本交替各跑十轮 VCA 与 MIDI／推子配对，期间串行执行测试。首轮 VCA 均为 10/10，基线／当前最大往返为 976／767 帧，原失败尖峰未重现。原生处理耗时中位数为 49.8／50.4 μs。首轮 MIDI 中位数均为 14 ms，分别超过各自推子 +1 ms，基线也复现失败。安静负载第二轮 VCA 仍均为 10/10，最大 751／781 帧，MIDI 为 10.75／14 ms，推子为 15／14.25 ms，两个版本都满足原来的推子 +1 ms 判定。系统平均繁忙率约 1.9%。证据支持环境调度与测量相位波动，原 VCA 尖峰的具体来源未捕获。全部轮次及原始时间戳保留在 `.runtime/midi-realtime-comparison*.json`，测试门槛沿用原值。

本轮功能验收在默认与测试构建中均为 6/6。完整回归 29/29 组通过，其中 MIDI 首次整轮配对失败后独立连续复跑两次通过，MIDI 中位数为 12／10.5 ms，对应推子为 12.75／13.5 ms，判定仍为推子 +1 ms。最终 VCA 完整九项通过，实时最大往返 629 帧，小于 1600 帧。停止试听在速度变化后第 24、32 拍的全部音符开关时间与手算采样点一致，间隔为 12000 样本，完整门长为 6000 样本。八套 UI 与 117 项 MCP 测试通过。PDC 完成 31 项，仅 `dynamic`、`isolated_dynamic` 按指定例外保留失败。默认构建的注入保护通过。实体设备、更多实时采样率／块大小、商业音源打印一致性及人工视听复核尚未验证。完整失败与复测记录在 `.runtime/midi-tools.json`。

### MIDI Learn 实时路径与验证

`src/MidiMapping.*` 在 Tracktion MIDI 基类入口、键盘状态及聚合/监听/录音之前过滤控制消息。钩子只接受已启用端口，不为映射打开音频设备。MIDI 回调维护每端口/通道的 CC14、NRPN 状态，遍历最多 1024 条映射，通过缓存目标的 `setRealtimeLiveParameter` 原子发布 DSP 值，不等待消息线程。8192 槽有界队列供 1 ms 消息线程定时器回放带输入播放时钟的 `parameter.live` 自动化/撤销事件；回放不会覆盖较新的实时值。每次更新不枚举工程参数、不重建音频图。首次接受变化开始手势，默认 500 ms 无变化结束，每映射可调 50–5000 ms。自动化和撤销沿用 `AutomationModes`。队列溢出暴露为 `midi_map.list.droppedEvents`。

工程映射保存在 `AFM_MIDI_MAPS/MAP`，全局映射保存在当前设置目录的 `AFM_MIDI_GLOBAL_MAPS`。目标使用稳定 ID，解析失败保留“目标缺失”状态，删除/撤销和焦点切换重新解析。项目来源优先，禁用后可由全局接管；同源冲突在列表标记。学习在 250 ms 空闲后判断编码，绝对与相对值存在不可辨识的序列，因此保留手动选择。音量默认按 dB 线性映射。

默认构建 `AFM_ENABLE_MIDI_TESTS=OFF`。测试时执行 `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -TestMidi`，再运行 `python tests/test_midi_learn.py` 和 `python tests/run_midi_regressions.py`。测试宿主必须同时带 `--headless --test-inputs --test-midi`；普通构建和正常启动均拒绝注入。独立测试 MIDI 线程解析注入消息，未吃掉的消息进入真实托管输入/录音。`test:1`–`test:4` 是内存端口，不打开系统 MIDI 设备。测试入口不导出到 MCP。

延迟门槛交替配对测 10 轮，每轮各跑一次 MIDI 和推子，保留每次更新的宿主入口到音频增益应用时刻：MIDI 内部中位数必须 ≤ 推子中位数 + 1 ms，p95 必须 ≤ 推子 p95 + 2 ms，正式接受须连续两次通过。端到端拟合仅检查原 40 ms 输出跟随。`test.midi.block_message` 仅测试模式可用，阻塞消息线程 250 ms 时也必须在捕获音频中跟随 CC。`tests/test_midi_timing.py` 对 `1577ce0`、旧草稿与修复构建各跑 10 次原 `targets`；`tests/test_write_same_value.py` 固定覆盖 Write 同值首输入，保持 480 样本时点门槛。抽稀保留每段首个输入时点。Ctrl+M 保持添加标记，Ctrl+Shift+M 切换映射模式。阶段状态、逐轮数据、回归和限制见 `.runtime/midi-learn.json`。

用户已确定开发独立桌面音乐宿主，有自己的界面和工程格式。优先兼容 Kontakt、Serum、Omnisphere、FabFilter，以及常用 Cubase 编曲、录音和混音流程。各插件仍需按具体版本实测，不能将目标清单视为已兼容清单。

### 控制器模板与 MCU

阶段 B 功能验收 10/10、最终构建的阶段 A 复验 10/10、完整回归 23/23 组达到门槛（含新增观测回归；PDC 31 项仅保留允许的 `dynamic`、`isolated_dynamic` 两项失败）。MCP 112 项与七套 UI 测试均通过；默认 OFF 构建、普通启动和无效开关的注入保护均通过。阶段 A 原验收 10/10、完整回归 21/21 已通过并提交。

此前 VCA `realtime` 失败来自块 RMS 观测漏值：保留的原失败音频在 12.646 ms 内已匹配目标。独立 worktree 的 A 与 B 自然重复各 10/10 通过；受控发送停顿复现 A 已有的漏值。逐次截止时间检查改读同一音频的逐样本增益，40 ms、0.3 dB、独立 RMS 延迟拟合/残差、爆音和回调超时门槛不变。修正后最终构建自然和受控重复各 10/10 通过；没有为此修改程序实时路径。反例、分布和证据见 [实时音频观测诊断](docs/realtime-output-observation.md) 与 `.runtime/midi-learn.json`。

`src/MidiControllers.*` 管理全局控制器设置 `AFM_MIDI_CONTROLLERS`，最多 8 台、64 通道。输入只接收已启用的端口；仅在允许实体设备的正常宿主中、用户保存输入/输出配置后打开指定 MIDI 输出，不为控制器打开音频设备。headless 测试只用内存端口。MCU 绑定是临时运行时映射，不写入工程、不挤占 1024 条用户映射；连续参数沿用阶段 A 的回调原子发布。推子使用原生推子曲线的 14 位位置，V-Pot 控制声像。配置变化、换组和删除目标时释放旧手势。

模板创建可编辑的全局映射：“通用 8 旋钮 + 走带”使用 CC 0–7 控制选中轨宏 1–8，CC 80–85 对应播放、停止、录音、循环、节拍器、回到开头；“通用 8 推子”使用 CC 0–7 对应 `bank.gain {index:0..7}`。默认 Pickup。循环开关使用工程已有的有效循环区间。

MCU 按配置顺序分配 8 通道；bank ± 移动所有已启用设备的通道宽度（两台为 16），channel ± 移动 1。换组后的消息排队保持源顺序，避免同批后续推子误改旧轨。通道 1–8 弯音为推子，CC 16–23 为 V-Pot，音符 0–31 为录音准备/独奏/静音/选择，104–112 为触摸。触摸有独立 begin/end，保持超过 500 ms 不松手；V-Pot 仍使用普通旋钮超时。主控另有主推子。

回传在消息线程以 20 Hz 限速、按值去重；触摸时抑制对应电动推子。LCD 使用 112 个 ASCII 字符（两行各 56），每轨 6 字符加空格，第二行显示音量 dB，非 ASCII 名称替换为 `?`。LED 为 Note On，电平表为通道压力 0–13；主控/扩展器 SysEx 型号分别为 0x14/0x15。设备 ready 通知及输出重连触发完整状态重发。物理热插拔尚待实测。协议字节参照锁定 Tracktion 的 `control_surfaces/types/tracktion_MackieMCU.cpp`；设备模式和连接方式见 [Mackie 官方手册](https://mackie.com/img/file_resources/MCU_Pro-XT_Pro_OM.pdf)。HUI 未实现。

`python tests/test_mcu.py` 验证模板、控制/逐字节回传、触摸自动化、两台 16 通道及同批换组、重开/配置拒绝/触摸时移除、设备 ready、电平表及录音时导航拒绝。控制派发捕获宿主拒绝并暴露错误，录音继续，停止后可接受下一次导航。阶段 B 还重跑阶段 A 验收及 `python tests/run_midi_regressions.py --stage B`。测试用完整 SysEx 注入限 256 字节，输出捕获限 8192 条，溢出计数可读；默认构建与启动保护同阶段 A。

退出时先注销实体输入回调，再停止并 join 测试注入线程、清空待派发控制事件，最后销毁控制器与映射。`test.midi.quiesce {}` 只在测试模式中停止输入，之后拒绝继续注入；验收会安排 60 秒后的消息，确认停机立即返回且不再投递。切换工程的普通 `detach()` 保持注入线程可用。

当前原生代码使用 C++20、Tracktion Engine 3.5.0 和其锁定的 JUCE 9.0.5。确切提交保存在 `dependencies.lock.json`。编译与 Python 依赖在项目目录内准备，不要求完整安装 Visual Studio IDE。

CMake 配置时给锁定的 Tracktion 源码应用 `cmake/tracktion-quarter-note-meter.patch`。补丁校正固定四分音符坐标下的节拍器、拍位和插件 PPQ，并保留相距不足一拍的拍号事件。重复配置会识别已应用的补丁。

原生引擎通过 WebView2 与 `ui/` 中的 React 界面通信。当前实现按拍编辑轨道、片段和 MIDI，支持音频与 MIDI 录制、自动化、轨道复制、VST3、分组、发送返回、外部侧链、混音电平、撤销、工程保存、MIDI 文件交换、离线 WAV/FLAC 渲染和 MCP 控制。

## 构建

已有开发环境时运行：

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1
```

新环境使用 `scripts/bootstrap.ps1` 准备依赖。该脚本需要 Git 与 Python。需要下载微软工具链时，先阅读其条款，再显式提供 `-AcceptCompilerLicense`；工具链下载来自微软，下载辅助脚本来自 mmozeiko 的公开 Gist，并校验内容哈希。脚本和构建输出在 `.tools` 与 `.deps` 内。

Bootstrap 还会幂等下载并解压 Microsoft.Web.WebView2 **1.0.3485.44** 到 `.deps/webview2/Microsoft.Web.WebView2.1.0.3485.44`。CMake 通过 `JUCE_WEBVIEW2_PACKAGE_LOCATION` 使用 SDK，静态链接 WebView2 loader。`scripts/build.ps1` 在原生编译后尝试在 `ui/` 运行 `npm ci`（没有 lockfile 时用 `npm install`）和 `npm run build`，将 `ui/dist` 复制到 `app/ui`；UI 尚未就绪或构建失败时只给出警告，原生构建仍成功。

CMake 会为锁定版本的 JUCE 应用 `cmake/juce-webview-linear-escaping.patch`。工程状态和命令结果共用这条 WebView 桥接路径，补丁将大消息的转义改为顺序写入。

只构建界面时，在 `ui/` 中执行 `npm ci` 和 `npm run build`。生成的 `ui/dist` 可与同一原生接口版本的便携程序配合使用。更新便携版时先备份 `app/ui/index.html`，复制新资源，再替换入口文件并重启。

成功构建的程序放在 `app/AIForMusic.exe`。双击项目根目录的 `Start Music.vbs` 启动，或运行：

```powershell
.\app\AIForMusic.exe --workspace "D:\Workplace\AI for Music"
```

默认设备使用 JUCE 提供的设备类型，包括 WASAPI 与 ASIO。构建启用 `JUCE_ASIO=1`，使用锁定 JUCE 内的 `native/asio` SDK，不额外安装 SDK。音频设置可选择驱动、采样率和缓冲，显示输入/输出及驱动报告往返延迟。ASIO 输入和输出必须来自同一驱动；录音轨支持独立输入 1、2 与立体声 1+2。

ASIO 打开前用 `--probe-asio` 独立子进程预检，8 秒超时会结束该测试子进程并报告错误；保存的 ASIO 配置在引擎初始化前也会预检。打开失败先恢复先前设备，恢复失败尝试 WASAPI 共享模式，界面始终可切回 Windows 音频。录音期间禁止切换设备。预检降低驱动初始化崩溃或阻塞的风险，但实际实时驱动仍载入主进程；拔线、驱动运行期故障和长时间低延迟监听仍需实体验收。

本机 UR22C 的 Yamaha ASIO 验证：48 kHz、512 样本，输入 15.17 ms、输出 18.15 ms，驱动报告往返 33.31 ms。测试音启动、工程播放推进、输入 1/2 与立体声录音及 WASAPI 回退通过；未做人耳听音、物理回环和拔线测试。该驱动只公开当前 512 样本，需在 **驱动控制面板** 调整固定缓冲；`audio.control_panel` 打开原厂面板，完成后刷新设备。此命令不改变工程版本或撤销历史，录音时拒绝打开面板。

`python tests/test_asio.py` 使用私有设置枚举本机驱动，尝试 Yamaha ASIO 测试音、工程播放、三种输入录音与 WASAPI 回退，报告写到 `.runtime/asio-verification.json`。驱动占用时如实记录未能实测的部分，不关闭其他程序。驱动报告的输入与输出延迟之和不等于模拟回环实测；后者需要确认的回环连接。`python tests/test_audio_devices.py` 回归设置隔离与失败回滚，`python tests/test_input_channels_and_colors.py` 用托管双路信号验证通道分离。

开发 React UI 时可运行 `.\app\AIForMusic.exe --workspace "D:\Workplace\AI for Music" --dev-ui http://localhost:5173`。不带该参数时，浏览器资源由原生 resource provider 从可执行文件旁的 `ui/` 提供；WebView 用户数据在工作目录的 `.runtime/webview`。`--headless` 不创建浏览器，`--scan`、`--render` 保留独立进程工作模式。

## 原生架构与桥接

原生 VST2 开发接入仅支持 Windows AMD64，兼容头文件为带本地 ABI 补正的 FST
0.177.0（GPL-3.0-or-later），不是 Steinberg VST2 SDK。主端与隔离子端均启用 VST2。
VST2 默认 `per_instance`，VST3 缺省仍为 `in_process`，显式工程设置优先。
扫描、原生参数快照与预设库接受 VST2，32 位 DLL 只记录“32 位插件不受支持”。
设置可增删四个默认 VST2/VST3 路径，提供格式偏好及显式 Ildaeil 迁移。
阶段 A、B 的验收以具体插件、状态和输入为准，不能把“已接入”视为“全部兼容”。见 [VST2 接入](docs/vst2-hosting.md)。

`src/Main.cpp` 负责进程模式、原生主窗口和退出保存；`WebHost.*` 承载 WebView2、异步文件选择器和桥接事件。React 的 `afm_request` 与 `ControlServer` 均调用 `Session::request`，只有 UI 来源可以省略 `expectedRevision`。所有修改请求（包括失败）在该边界发布带 `ui`/`ai` 来源的活动事件。协议见 `docs/bridge-protocol.md`。

`Commands*.cpp` 实现工程、轨道、片段和插件命令；音乐编辑以单一事务撤销，播放/定位也可撤销。工程切换、保存、编辑器窗口与异步扫描/渲染作业不纳入音乐撤销历史。`Snapshot.cpp` 输出四分音符拍为单位的会话；`WebHost` 监听脏实体并缓存轨道和片段，UI 命令完成后立即推送增量，其他来源最多以 5 Hz 合并推送；空闲不重建快照或序列化。`session.get` 保留完整快照，`session.sync` 提供带独立 revision 的增量和完整兜底。传输和播放中的电平以 30 Hz 推送。`Meters.*` 为轨道 LevelMeterPlugin 与播放上下文的 masterLevels 注册独立客户端，轨道或上下文变化时重建；插件编辑器保持原生窗口。

`Jobs.cpp` 在消息线程轮询作业，每个 VST3 用一个子进程顺序扫描，单个失败或超时后继续；会话保留最近 10 个作业。`StemExport.cpp` 从同一工程快照用独立进程逐份渲染 WAV/FLAC，校验格式和帧数后一次发布整套文件。`AudioPeaks.cpp` 按文件路径、大小与修改时间缓存源波形，并按片段可见范围返回合并为单声道的 min/max 对。CPU 字段可选，目前未发送。

引擎边界：Tracktion 的 split 操作不接受距片段边缘约 1 ms 内的切点；音频片段也不能通过负 offset 扩展到源文件开头之前，此时命令明确报错。另存为要求目标文件夹为空，避免覆盖其他工程。

## 工程格式

`project.aimusic` 是带格式标记和版本号的 JSON 清单，引用同目录的 `session.tracktionedit` 引擎数据；导入音频复制进 `Assets`，导出在 `Exports`。移动工程时需要移动整个工程文件夹。

外部插件同时保存自身状态块及可自动化、非元参数的原生 ID / 数值快照，以保留停止播放时尚未进入处理块的参数修改。数值快照只在插件版本匹配时恢复，其他版本的兼容性仍需单独测试。

工作目录的 `Presets/` 是跨工程音色库。每个 `.afmpreset` 按 UUID 命名，由 8 字节 `AFMPRST1`、4 字节小端 JSON 长度、UTF-8 元数据和 JUCE ValueTree 数据组成。列表只读取元数据，重命名和收藏保留声音数据。载入检查 VST3 类、厂商、插件名和版本；同类的其他版本可尝试载入厂商状态块，并报告版本差异。自动化、素材和工程路由由目标工程管理。

歌曲结构保存在 `session.tracktionedit`。`AFM_MARKERS` 子树保存段落名称、颜色、稳定 ID、起点和可选终点，坐标为四分音符拍。拍号由引擎的 `TEMPOSEQUENCE` 按位置保存。换拍处开始新小节，之前的小节可以缩短。每个拍号的最小间隔为 1/960 四分音符。范围标记导出时把当时的范围和名称写入作业，分轨清单带上同一份标记。

同一文件中的 `AFM_HARMONY` 保存全曲和弦和调号。MIDI 片段的 `AFM_HARMONY_PART` 保存联动声部设置，音符存于引擎原生序列。段落切分会保留和弦内的节奏相位。和弦更新和片段音符更新共用一个撤销事务，保存后由原生 MIDI 播放和渲染。

`AFM_DRUM_PATTERNS` 保存共享鼓组节奏。各处 MIDI 用 `AFM_DRUM_PATTERN_ID` 引用节奏，并保存编译好的原生音符。改节奏与刷新引用在一个撤销事务内，显式裁剪会保留原来的源偏移。捕捉场景会把演奏落成独立 MIDI。鼓组采样器的 `AFM_DRUM_PAD` 保存相对工程的素材路径和鼓垫设置。导入的采样在 `Assets/Drums`。采样在音频处理线程之外解码，播放按块内的 MIDI 时间切换声部。

混音输出保存目标轨道 ID。Tracktion 的位置索引从该 ID 派生，在移动、撤销、保存重开时同步。发送和返回使用引擎的 Aux 节点。返回输入在插入链之前，推子前发送在插入链和推子之间，推子后发送在音量和声像之后。工程最多使用 32 条返回总线，发送与效果共享原生通道插槽容量。

侧链保存在目标插件的原生状态中，分别记录来源轨 ID 和输入通道映射。效果器的主输入和检测输入在音频图中分开。输出、发送与侧链的依赖在修改时一同检查。直接来源的侧链取样位于来源轨的推子和声像之后、轨道静音之前。

多输出使用 Tracktion 的共享 Rack 承载同一个 VST3 实例。音源轨和各副输出分别读取主输出或指定输出针脚。单声道映射到立体声通道的两侧。副输出通过引擎的轨道依赖保留源 MIDI，独奏时仍可发声。工程保存输出配置和接收轨的混音状态，保留原厂界面、原插件 ID 和自动化。

这是一版基于 Tracktion 数据的工程容器，还不是单文件打包格式。主工程文件与清单分别以临时文件替换保存；这不等于整个目录具备跨文件的事务原子性。迁移和跨版本兼容需要后续完善。

`Autosave.cpp` 与 `ProjectRecovery.*` 提供自动保存与崩溃恢复。默认每 120 秒仅在工程有未保存修改时复制引擎状态，由后台线程序列化并原子替换 `.autosave/recovery.tracktionedit`，绝不写正式的两个工程文件。播放、录音期间不请求插件状态、不停止传输；完整插件状态刷新只在停止时执行，因此播放期间插件内部未同步到引擎的状态可能仍是上次快照。

工程级进程锁防止同时打开；`.autosave/active` 标识异常退出。恢复文件比两个正式文件都新时，打开工程先选择恢复自动保存或上次保存版本。选择前阻止编辑、保存和切换工程；选择后保留恢复副本 `offered.tracktionedit`，直到明确保存或正常关闭才清理。设置中可关闭自动保存或调整 1–3600 秒间隔，偏好保存在隔离的引擎设置目录，恢复选择和定时写入不进入音乐撤销历史。MCP 提供 `get_recovery_status`、`set_autosave`、`choose_recovery_version`。

运行 `python tests/test_autosave_p0.py` 验证真实进程强制结束与重启、正式文件 SHA-256、两种选择、恢复 MIDI、请求重试、录音继续和设置持久化；报告在 `.runtime/autosave-verification.json`。

## MIDI 与音频文件交换

`MidiExchange.*` 通过统一 `midi.import` / `midi.export` 命令读写标准 MIDI。导入支持 PPQ 时间的 type 0/1、最多 1 MiB / 128 个文件轨道 / 200000 个事件。每个含通道事件的文件轨道创建一条带内置音源的乐器轨，同轨不同通道拆成片段；音符、力度、离键力度、CC、音高弯音等进入引擎 MIDI 序列。菜单和编曲区文件拖放共用同一命令，拖放发送受大小限制的 Base64 文件数据。全部轨道、片段以及可选速度/拍号图在一个撤销事务内发布。

速度与拍号默认沿用工程；勾选采用时从插入拍起替换对应图，之前的点保留，使用现有重映射逻辑保留其他内容的拍位置。BPM 支持 20–300，拍号分子 1–32、分母 1/2/4/8/16，最多各 512 个点。导出可选片段、单轨或全工程，保留绝对拍位置，带全曲速度/拍号，循环与裁剪展开。导出分辨率 9600 PPQ；速度渐变每 1/16 拍采样成 SMF 离散事件。导出不改变工程版本或撤销历史，使用新文件名并原子发布，不覆盖已有 MIDI。

`ExportFormat.h` 统一混音与分轨参数：`format: wav|flac`、44100/48000/96000 Hz；WAV 支持 24 位 PCM / 32 位浮点，FLAC 支持 24 位 PCM。混音默认 WAV 24 位，分轨默认 WAV 32 位；FLAC 默认 24 位。渲染仍由独立进程执行，分轨清单新增 `audioFormat`，全部分轨及参考混音扩展名随格式变化。菜单、段落与播放顺序导出均有格式选项。没有增加 MP3：当前 JUCE 的 LAME 编码适配需要外部 LAME 可执行文件，不满足本批约束。

验证：先 `python -m pip install --target .tools/python -r tests/requirements-exchange.txt`，再运行 `python tests/test_file_exchange.py`。测试生成多轨/多通道 MIDI，逐音符比较含离键力度的往返，覆盖速度与拍号、单步撤销重做、保存重开、拖放数据路径、循环/裁剪、渐变、MCP，以及三种采样率的 WAV/FLAC 解码逐采样一致和浮点 WAV。报告为 `.runtime/file-exchange-verification.json`。

## 连接 AI

`ai/mcp_server.py` 使用官方 MCP Python SDK，通过标准输入输出提供工具；本地客户端读取 `.runtime/session.json`，用仅绑定回环地址的随机端口和会话令牌访问桌面程序。服务端只执行明确的工程命令，没有任意代码执行接口。

运行 `scripts/mcp-config.ps1` 会生成适合本机的 `ai/mcp-config.local.json`，供使用 `mcpServers` 配置结构的客户端参考。此配置对应 `Start Music.vbs` 指定的工作目录。通用启动命令为：

```powershell
$env:PYTHONPATH = "$PWD\.tools\python"
python ai/mcp_server.py
```

MCP 客户端需要单独配置此服务；程序不会自行改写客户端的全局设置，也没有内置模型账号或 API 密钥。

MCP 提供面向工程、轨道、音符、插件、音色库、混音路由、自动化、录音和渲染的结构化工具。修改命令在本地桥接层携带工程版本和请求 ID。连接中断时应以相同 ID 和内容重试。请求缓存覆盖当前进程最近 256 次成功请求。工具列表和配置见 [MCP 使用说明](ai/README.md)。

## 集成测试

```powershell
python tests/integration.py
python tests/test_commands_v2.py
python tests/test_v3.py
python tests/test_webhost.py
python tests/test_routing.py
python tests/test_stems.py
python tests/test_track_render.py --instrument "C:\Program Files\Common Files\VST3\Serum.vst3"
python tests/test_takes.py
python tests/test_punch.py
python tests/test_song_map.py
python tests/test_warp.py
python tests/test_scenes.py --instrument "C:\Program Files\Common Files\VST3\Serum.vst3" --effect "C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3"
python tests/test_chains.py --instrument "C:\Program Files\Common Files\VST3\Serum.vst3" --effect "C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3"
python tests/test_presets.py --instrument "C:\Program Files\Common Files\VST3\Serum.vst3" --effect "C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3"
python tests/test_sidechain.py --plugin "C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3"
python tests/integration.py --plugin "C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3"
python tests/integration.py --plugin "C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3" --instrument "C:\Program Files\Common Files\VST3\Serum.vst3"
```

测试启动真实原生进程，验证请求重试、版本冲突、音频导入、真实 WAV 渲染及 6 dB 音量变化、撤销、工程重开、MIDI 音源发声和官方 MCP SDK 连接。测试可以额外扫描并加载一个本机 VST3 效果器，再实际渲染。报告写入 `.runtime/verification.json`，验证工程和音频保留在 `.runtime/verification-*` 中。

`test_commands_v2.py` 在 headless 进程验证 v2 命令、参数校验、单步撤销/重做、波形可见范围、扫描隔离与另存为；报告为 `.runtime/commands-v2.json`。`test_webhost.py` 用本地测试页启动真实 WebView2，验证 UI 原生调用、两种来源的活动、推送频率、原生插件编辑器、实际轨道/主输出电平及关闭保存；无需改动 `ui/`，报告为 `.runtime/webhost-verification.json`。

开发构建保留 `app/AIForMusic.pdb`。排查宿主崩溃时显式传入 `--crash-dump-dir <目录>`，仅该进程启用 Windows dbghelp，在真实未处理异常时写本地 minidump 和带源码行号的异常线程调用栈，不上传数据。`test_commands_v2.py` 接受同名选项；`python tests/test_isolation_native_history.py --crash-dump-dir .runtime/crash-diagnostics` 验证 dump、符号及强制终止不生成崩溃记录。

`python tests/test_project_switch.py` 使用私有工程和托管测试音频设备，在原生 Pro-Q 3、隔离 Pro-Q 3 与隔离 VST2 OTT 同时存在、播放及多个手势活动期间，快速执行 `project.save_as`、`project.open`、`project.new` 各 20 次，包含已释放 Touch 手势的撤销记录与 1 秒自动保存。报告为 `.runtime/project-switch.json`。工程替换统一先停止播放上下文、释放手势/监听器与旧 Edit，并清空 Tracktion 延迟处理器删除队列，再创建新 Edit；见 [工程切换崩溃分析](docs/project-switch-crash.md)。

可选 `python tests/test_commands_v2.py --plugin "C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3"` 会额外验证成功的文件夹扫描、master 外部插件链、原生参数撤销/重做与带 master 插件的渲染。

`test_v3.py` 验证自动化对导出音频的影响、内置音源参数、轨道复制以及使用测试设备录制音频和 MIDI。传入 `--plugin` 可检查外部插件参数在轨道复制和重做时的恢复。报告在 `.runtime/v3-verification.json`。

`test_routing.py` 使用不同频率的音轨测量导出结果，覆盖嵌套分组、发送位置、静音独奏、返回插件与发送自动化。也检查路由回授、重做分支、删除和重开工程。报告在 `.runtime/routing-verification.json`。

`test_stems.py` 比较各份分轨的实际格式、帧数及采样值，并检查循环范围、全曲尾音、组与返回的信号、工程快照、取消和重复请求。报告在 `.runtime/stems-verification.json`。

`test_sidechain.py` 测量内置压缩器对检测信号的响应，覆盖静音来源、独奏、分组和返回、主输出、回授校验、轨道移动与删除、重做和重开工程。传入 Pro‑Q 3 可额外测量 VST3 外部检测输入在主混音和两种分轨中的处理效果。报告在 `.runtime/sidechain-verification.json`。

在已配置 Ninja 的构建目录和已加载 x64 编译工具的终端中，可构建独立的多输出 VST3 测试音源。

```powershell
$cmake = ".\.tools\python\cmake\data\bin\cmake.exe"
& $cmake -S . -B build -DAFM_BUILD_MULTI_OUT_TEST=ON
& $cmake --build build --target AFMMultiOutTest_VST3
python tests/test_multiout.py
```

多输出测试扫描实际 VST3 文件，测量主立体声、独立立体声和单声道输出，检查 MIDI 通道、音源实例、撤销重做、独奏、分组及分轨。测试插件留在构建目录。报告在 `.runtime/multiout-verification.json`。

`test_track_render.py` 比较冻结、解冻和转音频前后的实际采样，覆盖推子、声像、发送自动化、分组、侧链、另存为、冻结副本和撤销。传入 Serum 可测试 VST3 状态与缓存缺失恢复。报告在 `.runtime/track-render-verification.json`。

`test_takes.py` 使用真实引擎的托管测试声卡录制两条音频轨，测量不同录次的频率、交叉淡化、变速、冻结、工程复制和单遍试听。可传入 `--legacy-exe` 录制旧工程，再验证打开时保留原混音。报告在 `.runtime/takes-verification.json`。启动桌面时显式传入 `--test-inputs` 也可使用该设备进行验收。

`test_punch.py` 用两条托管音频输入测试 0.25 秒的区间补录。它测量导出 WAV 中区间内的频率和区间外的采样差，并覆盖录前停止、录后继续播放、部分录次、6/8 节拍提示、跨片段补录、撤销重做和工程另存为。报告在 `.runtime/punch-verification.json`。补录设置保存在工程，当前录制状态和录后停止点只存在于运行中。

`test_presets.py` 验证重试、收藏、缺失插件、损坏状态校验和设备链的撤销、重做及跨工程载入。同时传入 Serum 和 Pro-Q 3 可逐采样比较原轨、当前实例恢复、新轨和工程重开后的 WAV。自动化报告在 `.runtime/presets-verification.json`，桌面验收在 `.runtime/presets-desktop.json`。

`test_song_map.py` 检查标记、拍号、四分音符位置与插件用的 PPQ。它在测试声卡测量 4/4、7/8、3/4 和截短小节后的节拍器脉冲，实际录制一次跨拍号的补录，并比较段落与指定范围导出的 WAV。报告在 `.runtime/song-map-verification.json`，桌面验收在 `.runtime/song-map-desktop.json`。

`test_scenes.py` 在 48 kHz 托管测试声卡验证整行和单元触发、7/8 拍、循环与单次、恢复编曲、可编辑的捕捉片段、保存重开以及实际 WAV。传入 Serum 和 Pro-Q 3 可测同一场景中实际 MIDI 和音频的起音。原生验收在 `.runtime/scene-verification.json`，桌面验收在 `.runtime/scene-desktop.json`。

`test_harmony.py` 检查和弦及调号校验、转位与斜线低音、预览、联动、解除联动、印章、片段几何编辑、场景复制、段落重排及重开。传入 `--instrument` 和 `--effect` 可用本机 Serum 和 Pro-Q 3 检查实时试听及改和弦前后的 WAV 频率。发布验证在 `.runtime/harmony-verification.json` 和 `.runtime/harmony-desktop.json`。

`test_drums.py` 测量闭镲触发与开镲截断的时点、底鼓移调与连打、实时试听和实际分轨。它也验证共享引用、过期预览、独立变奏、场景写回、另存与缺失文件恢复、冻结和解冻。可用 `--effect` 给鼓轨插入 Pro-Q 3。发布验证在 `.runtime/drums-verification.json` 和 `.runtime/drums-desktop.json`。

`test_clip_fades.py` 用两路独立的音频测量等增益和等功率曲线，核对接缝两端、拆分曲线、源文件、撤销和保存重开。它也验证 Warp 片段在速度渐变中的重叠，以及余量不足和过期预览。发布验证在 `.runtime/fades-verification.json` 和 `.runtime/fades-desktop.json`。

`test_transients.py` 覆盖后台起音检测、反相立体声、44.1 kHz 裁剪音频、灵敏度、最小间隔和原素材版本。它测量对齐后导出的音头和音高，并比较带淡变素材切片前后的样本。测试还覆盖固定锚点、冲突、过期预览、撤销和重开。发布报告在 `.runtime/transients-verification.json` 和 `.runtime/transients-desktop.json`。

《Neon Rain 霓虹雨》由 `scripts/make_demo.py` 通过宿主命令生成。脚本需要 NumPy、SciPy 和已构建的宿主。执行 `python -X utf8 scripts/make_demo.py` 会先保存并验证渲染，再写入 `Examples/Neon Rain 霓虹雨`。重新生成时应先移出已有示例目录。

## 插件隔离的开发与验证

产品代理在 `src/PluginHost.cpp`，原门槛夹具保留在 `src/RemotePluginInstance.cpp`。父端控制与回收在 supervisor，子端一个 MMCSS 音频工作线程，控制由子端消息循环处理。实时图共享半块截止，先自旋 5 μs、事件等待，截止前 150 μs 自旋；离线处理明确使用独立看门狗。超时代次立即作废，父端保留输入，不在音频线程终止或回收子进程。状态刷新先隔离处理，再经实际处理屏障，联合原生参数形成恢复点；录音期间不取新状态。

模式切换进入工程撤销历史，因为它是持久的工程设置，用户需要能撤销一次误操作；处理实例原地重建，保留插件 ID、参数 ID 和自动化。重载属于恢复动作，不改变工程版本或音乐撤销栈。原生插件加载或 DSP 调用中的实际未处理异常通过预先分配的线程上下文写入本机崩溃记录；无法归属的插件自建线程异常不猜测归属，强制结束进程也不当作插件崩溃。

复现顺序：

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-crash-test.ps1
python tests/test_isolation_phase1.py
python tests/test_isolation_first_block_restore.py
python tests/test_isolation_editor.py
python tests/test_isolation_native_history.py
python tests/test_isolation_real_plugins.py --compare-ildaeil-native --compare-omnisphere-native
python tests/run_isolation_regressions.py
```

故障插件目标为 `AFMCrashTest_VST3`，只留在 `build/AFMCrashTest_artefacts/Release/VST3/AFM Crash Test.vst3`，不复制到系统插件目录或便携版。所有原生隔离测试使用私有 workspace、settings 和托管测试声卡；窗口验证只对测试进程使用 HWND API，不点击桌面。五个旧回归套件在同一个最终可执行文件上运行，预设套件带 Serum 与 Pro-Q 3。报告和未验收范围见 [阶段 1 验证报告](docs/plugin-isolation-phase1-verification.md)。

直接恢复 `AFM_NATIVE_PARAMETERS` 后同步调用 Tracktion 的 `refreshParameterValues()`，使原生处理器和自动化缓存先取得一致值，再恢复宏映射。首块回归在私有副本中保留原生 chunk、改变停止值，两种模式各渲染 10 次并逐采样比较。`test_isolation_phase1.py` 的 `automation-repeat` 组另在延迟 0、64、256 下各执行两种模式 10 次导出。

子端音源沿用 Tracktion 的总线启用顺序，原生辅助输出写入预分配暂存区，IPC 只传主立体声。版本限定的主进程建议由 `plugins.list.mainProcessReason` 传给加载界面，当前 Kontakt 6.6.0 的发声与恢复尚待验收。故障卡显示加载错误、运行故障原因及主进程建议。

最终构建 `a66dd281…` 完成连续 5 次 basic、功能全组 8 组、首块恢复 20 次、自动化重复 60 次、窗口／历史／控制器映射、五个既有回归和 UI 测试。六款隔离验收五款通过、Kontakt 一款未验证，真实插件脚本因此退出 1。Omnisphere 原生诊断的公开参数集合在重开后变化，状态连续性保留为未验证。八组 600 秒门槛沿用 `12f3760`，本轮验证对应产品构建。

## 目前的产品边界

- 这是早期开发版本，尚未达到 Cubase 或 FL Studio 的功能量与稳定性。
- 实时插件默认在主进程；单个 VST3 可选择每实例一个子进程（`--plugin-host --remote`）。阶段 1 覆盖主立体声效果器/音源、MIDI 输入、播放头、双向参数、状态、延迟及 owned 顶层编辑器。外部侧链、额外输出、MIDI 输出及分组隔离不在当前隔离范围。未选择隔离的工程走原有工厂；保存描述符仍是原始 VST3，旧版忽略 `AFM_ISOLATION_MODE`。门槛测量入口仍仅在显式 `--headless --test-inputs --isolation-gate <config>` 启用，见 [门槛报告](docs/plugin-isolation-phase1-gate.md) 及 [功能验证](docs/plugin-isolation-phase1-verification.md)。
- 后续验收包括实体录音设备、MIDI 补录与录次、侧链推子前与多来源、商业多输出音源、多轨同时冻结及更完整的监听流程。
- 延迟补偿已用确定性脉冲验收 48 kHz 托管实时主输出及离线路径，覆盖插入、串联/旁路、嵌套分组、前后推子发送、侧链、共享多输出、并联机架、MIDI/自动化、录音落点、分轨、转音频、冻结和阶段 1 可隔离路径，稳定路径偏差为 0 样本。播放中 0→256→0 的过渡在原生和隔离模式均有 ±256 样本错位及丢脉冲，严格测试仍失败，P0 尚未全绿。上游延迟后的自动化控制率相位已修复，会改变受影响工程的自动化处理采样值。实体驱动、其他采样率/块大小、商业插件延迟报告及连续有声切换听感仍需单独验收，规则和限制见 [延迟补偿验收](docs/latency-compensation.md)。
- 钢琴卷帘、时间线滚动/缩放与快捷键由 React 界面实现；原生侧通过统一命令层接收编辑。
- 音频分析当前提供样本峰值和 RMS；不能把它们称为 LUFS、真峰值或完整音质评价。
- 关闭程序会保存已选择的当前工程；异常退出可选择较新的自动保存。自动保存不是素材备份，也不保证尚未结束的录音文件或插件内部未同步状态可恢复；安装升级流程尚未完成。
- 文件交换支持 PPQ type-0/1 MIDI 与 WAV/FLAC；SMPTE、type-2 MIDI、完整 MPE 逐音表达及其他宿主工程格式不在本批范围。速度渐变导出为离散近似，MP3 未加入。随机插件的独立渲染不能保证两次波形相同；逐采样一致测试使用确定性音频源。

依赖保留各自许可，JUCE 与 Tracktion 分别授权。当前是本地开发验证；在对外分发前，需要按拟采用的开源或商业发行方式确认依赖许可。[JUCE 9 条款](https://juce.com/legal/juce-9-licence/)、[Tracktion 许可](https://github.com/Tracktion/tracktion_engine/blob/develop/LICENSE.md)

增量同步验证：`node tests/test_sync_store.mjs` 检查生产补丁 reducer 的引用、排序、删除和断档；`python tests/test_sync_native.py` 检查原生缓存与独立完整快照；`python tests/test_sync_ui.py` 在 Project-4-01 副本中加载实际 React 界面。`python tests/sync_benchmark.py --label after` 在真实 WebView2 测试 34/100/200 轨，报告 `.runtime/sync-benchmark.json`。修改前同一脚本使用仅增加计时观测的基线可执行文件：`python tests/sync_benchmark.py --label before --exe .runtime/sync-baseline.exe`。


VST2 目录默认优先 VST3：兼容 CID 优先，再按规范化厂家及名称匹配。
设置提供“显示全部格式”，已保存的 VST2 实例仍按原格式加载。
插件菜单和 MCP 的“转为原生 VST2”显式转换单个 Ildaeil/Carla 插件，可撤销。
AGML2 工程副本的转换、撤销与重开波形逐采样一致；大型原工程完整混音尚未验收。
当前安装的 Room 二进制入口异常及 Omnisphere 状态边界见 [VST2 验收](docs/vst2-hosting.md)。



## P1 自动化模式（阶段 A）

轨道保存 `AFM_AUTOMATION_MODE`，旧工程默认为 `read`。关闭（Off）忽略曲线，使用静态值；读取（Read）保留现有不写入的实时 Touch 覆盖。触碰（Touch）从按下写到松手，然后在默认 50 ms 内回到原曲线；锁存（Latch）从首次触碰写到停止，松手后保持最后值；写入（Write）从播放开始覆盖，持续到停止。Latch、Write 停止后保留模式，下一次播放仍按该模式工作。

音量、声像、发送、插件参数、宏和并行支路共用策略。宏控制的参数请操作对应宏；冻结宏须先解冻。冻结音频仍保留混音推子、声像和发送的编辑及自动化。播放期间须先停止再切换模式。模式和全局衔接时间随工程保存。循环处按循环边界拆分写入范围。

手势采样以直线连接，同一时刻保留最新值。RDP 抽稀使用不超过一个设备块（且不超过 10 ms）的时间预算和 0.0005 归一化数值预算，归一化重建误差另有 0.0035 硬上限。定时器的临时保持终点不成为输入采样点。Touch 范围结束点为松手位置；Latch/Write 为停止位置，之后附加衔接段。整次播放的写入在停止时形成一个曲线撤销动作。`automation.set` 保留显式替换整条曲线的语义。

隔离原生编辑器的 begin/value/end 通过有界队列按顺序回传，附带子进程当前音频块的播放头位置。子进程的播放头保持采样延长按住区间，记录器按输入事件抽稀。参数通知与插件状态刷新分别处理，带时间戳的原生手势以源端事件作为写入输入。队列容量为 8192 个事件，溢出计数通过隔离状态的 `audioDiagnostics.parameterEventsDropped` 提供。

进程内插件在消息线程的原生参数回调中同步采样插件播放头并交给记录器，按住期间继续采样同一播放头。原生手势回调和批量参数状态刷新分别标记，记录器据此识别写入输入。

停止播放在提交曲线撤销快照前排空已发出的隔离手势。循环边界继续保持实时覆盖和录制状态。`test_automation_modes.py` 还在 250 ms 队列延迟下，于源端结束但回传仍待处理时跨圈停播，检查末点时间及单步撤销重做。

Touch 终点验收使用 `parameter.live` 的 end 回复中的 `automationTimeSeconds`，精度为一个设备块。`session.get` 的 `positionSeconds`/`positionBeats` 使用引擎 50 Hz 传输显示缓存。`test_automation_modes.py` 还用 `AFM_GESTURE_DISPATCH_DELAY_MS=75` 延后主进程消费手势队列，核对源端与写入时间的 10 ms 门槛、完整事件顺序和零溢出。`AFM_GESTURE_DELIVERY_TRACE` 可指定消息线程的诊断记录文件。

音频门槛等待测试设备帧计数的发布边沿，再检查连续 7200 帧的电平和相邻采样差。两次读取同一份 100 ms 指标缓存会形成空测量区间，按帧计数取窗可准确检查原定的 150 ms 音频。

轨道头、混音台有中文选择器（读取绿、触碰黄、锁存橙、写入红），写入时有红色边框和自动化线。混音台提供全部读取与全部关闭。运行 `python tests/test_automation_modes.py` 和 `node ui/tests/automation-modes.mjs` 验证，实际门槛及未验证项见 `.runtime/p1-mixing.json`。

## 文件夹轨

`TrackFolders.cpp` 保存 `AFM_FOLDER_PARENT/TYPE/COLLAPSED`，编排区和混音台共用层级。组织型保留成员原输出，汇总型将成员输出接入最近的汇总祖先，退出时恢复原输出。汇总型支持推子、自动化和插件，转换回组织型前须移除插件。静音、独奏按祖先和自身状态合并，解除祖先开关保留成员自身开关。录音预备批量作用于可录音成员，冻结成员需先解冻。颜色递归应用。

文件夹插在首个成员前。相邻成员收纳及折叠、展开、颜色、重命名操作须逐采样一致。不相邻成员整理会改变浮点求和次序，验收要求最大差低于 −120 dBFS，并与单独 `track.move` 执行同样重排的结果逐采样一致。

移动与复制文件夹包含完整子树，复制重映射内部父级和输出，保留外部输出。删除菜单明确选择保留轨道或删除完整子树，操作均为一个撤销事务。冻结和弹出作用于具体成员，文件夹头不可冻结。`tracks` 分轨跳过文件夹头，显式选择组织型文件夹展开为符合模式的后代。`mix_stems` 将顶层汇总型作为总线分轨。保存重开保留层级、类型和折叠状态，旧工程缺省无父级。

运行 `python tests/test_folders.py` 和 `node ui/tests/folders.mjs`，核验音频、继承、层级、撤销、复制、分轨和折叠/拖放事件。报告在 `.runtime/folders.json`。

## VCA

`VcaControls.cpp` 用 `AFM_KIND=vca` 的空轨保存控制推子和 `AFM_VCA_MEMBERS`。VCA 成员可以是普通轨、文件夹或其他 VCA，拒绝循环。一条轨可有多个 VCA，同一祖先沿多条路径到达时计一次。组织型文件夹展开到实际成员，汇总型文件夹在总线推子处应用偏移。VCA 的静音、独奏递归到成员，保留成员自身开关。

采用隐藏内部插件 `afm_vca_gain` 作为独立增益级。Tracktion 原生 VCA 使用推子位置偏移，隐藏插件可明确实现 dB 求和、统一裁剪和合并包络。它紧接成员音量/声像处理器，位于全部推子后发送之前。推子前发送不受 VCA 电平或自动化影响，推子后发送跟随 VCA。成员推子最大 +6 dB，其静态值和主音量曲线保持原位。VCA 控制推子范围为 −∞ 到 +12 dB，协议以 −100 表示静音。

所有不同 VCA、祖先及合并包络先在 dB 域相加，再统一裁剪到 +24 dB，最后用独立的 15 ms 线性增益平滑器处理各声道。成员 +6 dB 与 VCA +24 dB 可得到 +30 dB。静音推子仍输出零。插件无延迟和缓冲，实时手势只改参数的原子值，增益级及其成员解析在结构编辑时建立。用户插件列表、插槽和插件链隐藏该处理器及包络存储插件。既有工程无需增益级。

`tracktion-vca-db.patch` 增加按时间读取控制源的接口，并用持久化 `AFM_VCA_CONTROL` 标记扩展 VCA 控制推子的参数范围。原有曲线继续在原生推子坐标域插值。实时 Touch、模式策略及离线导出共享控制源读取路径。VCA 头禁止片段、插入插件、发送和音频输出路由，分轨导出跳过控制头。达到 +24 dB 时，`vcaGainLimited` 和传输状态驱动中文提示“已达 VCA 增益上限”。

VCA 音量复用 `automation.set` 的 `volume` 目标、阶段 A 的全部模式和 `parameter.live`。`vca.gain` 与 `track.gain` 两种实时目标共用参数，一次手势一个撤销动作。Write/Latch/Touch 的写入范围、循环和停止规则沿用阶段 A。混音台提供 VCA 条、成员菜单、归属标记和 30 Hz 传输数据驱动的有效电平。

停止播放后可“合并到成员”。操作计算移除该控制器后真正丢失的控制来源，将其静态值和原始曲线复制为各实际成员上的附加增益包络，并移除 VCA。其余路径仍可到达的控制来源继续实时工作。包络继续在原来的推子坐标域插值，再换算成 dB 求和，支持超出单个推子范围的合计增益。成员的主推子和主曲线仍可单独编辑。附加曲线通过 `automation.params` 的 `vca:<包络插件 ID>` 显示在成员自动化列表中。

合并时保留来源当时的 Read/Off 策略，保证成员与 VCA 模式不同的工程也能保持声音。重新选择成员的自动化模式后，附加包络跟随所选模式。显式编辑附加曲线时，该曲线采用成员模式。合并还保留当前继承的静音、独奏状态。删除 VCA 则解除控制。两种操作均可单步撤销重做。

`python tests/test_vca.py` 检查正负嵌套和多归属 dB 和、+24 dB 上限、成员曲线、推子前后发送、实时跟随、五种模式、合并采样差、复杂祖先路径、冻结、包络模式撤销与重开。测试设备指标 `vcaGainInitialisations` 检查实时拖动过程中处理器初始化次数保持不变，并验证图延迟为零。`node ui/tests/vca.mjs` 检查中文组件事件、上限反馈及实时目标，`node ui/tests/fader-live.mjs` 检查成员和 VCA 的拖动、滚轮范围。报告在 `.runtime/vca.json`，合并前后通过浮点导出逐采样比较。
