# 开发与工程规范

本文档汇总 **AI for Music** 的本地构建流程、原生宿主架构、工程容器规范、核心 DSP 与智能子系统设计以及自动化回归测试约定。

---

## 构建

已有完整本地开发环境时，在仓库根目录运行：

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1
```

### 1. 首次环境初始化（Bootstrap）
新环境先运行 `scripts/bootstrap.ps1` 准备依赖（需预先安装 Git、Python 3.12+ 与 Node.js）：
- 自动拉取 `dependencies.lock.json` 中锁定版本的 Tracktion Engine 与 JUCE 子模块至 `.deps/`；
- 幂等下载并解压 `Microsoft.Web.WebView2 1.0.3485.44` 至 `.deps/webview2/`（CMake 通过 `JUCE_WEBVIEW2_PACKAGE_LOCATION` 静态链接 WebView2 loader）；
- 在 `.tools/python` 安装本地 CMake、Ninja 及 MCP Python 依赖；
- 若本机尚未配置便携 MSVC 编译工具链，可在审阅微软编译器条款后显式传入 `-AcceptCompilerLicense`，脚本将校验哈希并部署 MSVC 14.44 与 Windows SDK 至 `.tools/msvc`。

### 2. 编译与前端资源打包
- `scripts/build.ps1` 会先通过 `fetch-inference.ps1`、`fetch-pitch.ps1`、`fetch-ara.ps1` 拉取并校验所需的推理运行库（ONNX Runtime / DirectML）、模型权重与第三方源码，随后编译原生目标 `AIForMusic`，并在 `ui/` 执行前端构建后将 `ui/dist` 同步至 `app/ui`（启用内容哈希缓存，未变更时跳过重复构建）。
- CMake 构建期间会自动为锁定版 JUCE/Tracktion 应用 `cmake/*.patch` 补丁（包括 WebView2 大消息线性转义、MIDI 合并配对、琶音旁路与 VCA dB 控制范围扩展）。
- 仅构建前端界面时，可在 `ui/` 中执行 `npm ci && npm run build`。

### 3. 启动与调试参数
构建产物位于 `app/AIForMusic.exe`。可双击根目录 `Start Music.vbs` 启动，或通过命令行运行：

```powershell
.\app\AIForMusic.exe --workspace "E:\Workplace\AI for music"
```

- **前端热更新联调**：`.\app\AIForMusic.exe --workspace "E:\Workplace\AI for music" --dev-ui http://localhost:5173`
- **无头模式（自动化测试）**：`--headless`（不创建 WebView2 窗口；`--scan`、`--render`、`--mix-worker` 等均运行于独立子进程模式）
- **崩溃诊断**：传入 `--crash-dump-dir <目录>` 可为当前进程开启本地 `dbghelp` minidump 与源码行号调用栈记录（不上传任何外部数据）。

### 4. 音频驱动（WASAPI 与 ASIO）
- 构建启用 `JUCE_ASIO=1`（使用锁定版 JUCE 内置的 ASIO 头定义，无需额外安装外部 SDK）。
- 打开或恢复 ASIO 设备前，宿主先通过 `--probe-asio` 独立子进程执行 8 秒超时预检；若驱动被独占或初始化失败，自动回退至先前设备或 WASAPI 共享模式，避免主进程卡死或崩溃。
- 录音轨支持独立单声道输入 1、输入 2 及立体声 1+2；`audio.control_panel` 可唤起声卡原厂控制面板（录音期间禁止切换设备或打开面板）。

---

## 原生架构与桥接

- **进程与桥接入口**：`src/Main.cpp` 负责进程模式分发、原生主窗口与退出保存；`WebHost.*` 承载 WebView2、原生文件对话框与增量事件推送。React 前端的 `afm_request` 与本地回环 `ControlServer` 统一进入 `Session::request`。UI 来源请求可省略 `expectedRevision`，外部 AI 请求强制校验工程 `revision` 并携带幂等请求 ID，所有修改在边界统一发布带 `ui`/`ai` 来源标记的活动事件。完整字段定义见 [原生桥接协议](docs/bridge-protocol.md)。
- **命令与状态同步**：`Commands*.cpp` 实现工程、轨道、片段、路由与插件命令；常规编曲与混音编辑作为单步操作进入原生撤销历史。`Snapshot.cpp` 以四分音符拍为单位输出工程快照；`WebHost` 记录发生变动的轨道与片段并以增量补丁（`session.sync`）推送给前端，播放头与电平表以 30 Hz 推送。
- **异步后台作业**：`Jobs.cpp` 在消息线程管理后台子进程作业（每个 VST3/VST2 插件以独立子进程顺序扫描，单个崩溃或超时不影响整体进度；分轨导出、音频分析、音轨分离与白盒混音求解均在隔离工作进程中执行）。
- **VST3 与原生 VST2 托管**：Windows x64 下同时支持 VST3 与 64 位原生 VST2（基于带本地 ABI 修正的 GPL-3.0 兼容头 `third_party/fst`，非 Steinberg 私有 SDK；32 位插件不予加载并明确提示）。默认优先展示 VST3，VST2 实例默认启用逐实例进程隔离（`per_instance`），并支持将旧工程中的 Ildaeil 包装状态单步可撤销地迁移为原生 VST2。详见 [VST2 接入说明](docs/vst2-hosting.md)。

---

## 工程格式与自动恢复

- **工程目录结构**：`project.aimusic` 为带版本号的 JSON 清单，同目录 `session.tracktionedit` 保存引擎状态；导入音频归档于 `Assets/`，渲染输出位于 `Exports/`。移动工程时需整体移动工程文件夹。
- **跨工程预设库**：工作区 `Presets/` 保存 `.afmpreset` 二进制预设（`AFMPRST1` 魔数 + UTF-8 JSON 元数据 + JUCE ValueTree 状态），列表检索仅解析头部元数据。
- **结构化编曲子树**：`session.tracktionedit` 内通过扩展子树持久化段落标记（`AFM_MARKERS`）、全曲和弦与调号（`AFM_HARMONY`）、联动声部（`AFM_HARMONY_PART`）、共享鼓组节奏与采样垫配置（`AFM_DRUM_PATTERNS` / `AFM_DRUM_PAD`），并统一纳入单步撤销事务。
- **路由、侧链与多输出**：混音路由保存稳定目标轨道 ID（最多 32 条返回总线，支持推子前/推子后发送）；外部侧链在音频图中分离主输入与检测输入并执行回授环路校验；多输出 VST3 音源通过共享 Rack 映射主/副输出通道，保持原厂界面与自动化一致。
- **自动保存与崩溃恢复**：`Autosave.cpp` 与 `ProjectRecovery.*` 默认每 120 秒（仅存在未保存修改时）在后台线程将状态原子写入 `.autosave/`，绝不覆盖正式工程文件，且播放/录音期间不阻塞音频与传输。通过进程锁与 `.autosave/active` 识别异常退出；重开工程时若恢复快照更新，先提示选择“恢复自动保存”或“打开上次保存版本”，确认保存或正常关闭前保留双方副本。

---

## MIDI 与音频文件交换

- **标准 MIDI 导入导出**：`MidiExchange.*`（`midi.import` / `midi.export`）支持 Type 0/1 标准 MIDI 文件（最高 9600 PPQ 导出分辨率），支持菜单操作与编曲区拖放。多轨/多通道自动拆分并保留音符、离键力度、CC 与弯音，可选采用或忽略文件中的速度/拍号图，整次导入为单步可撤销事务。
- **多格式与目标响度导出**：混音与分轨导出统一支持 WAV（16-bit 带抖动 / 24-bit PCM / 32-bit float）、FLAC（24-bit）、AIFF、OGG 与 MP3（内置 LGPL LAME 3.100 编码），支持 44.1 / 48 / 96 kHz 采样率及流媒体目标响度（如 −14 LUFS）归一化导出。

---

## 连接 AI（MCP 服务）

`ai/mcp_server.py` 基于官方 MCP Python SDK 通过标准输入输出（`stdio`）向 AI 客户端提供结构化工程控制接口。本地客户端通过读取工作区 `.runtime/session.json`（仅绑定 `127.0.0.1` 的随机端口与临时会话令牌）连接运行中的桌面宿主，不开放任意代码执行接口，也不内置第三方模型密钥。

在仓库根目录运行 `scripts/mcp-config.ps1` 可生成适配当前路径的 `ai/mcp-config.local.json`，也可手动启动调试：

```powershell
$env:PYTHONPATH = "$PWD\.tools\python"
python ai/mcp_server.py
```

工具分类、参数单位约定与调用示例见 [MCP 工具说明](ai/README.md)。

---

## 核心子系统说明

### 1. 内置音源、动态与频谱仪表
- **采样器与鼓机**（`SamplerDSP.*` / `SyntheticDrums.*`）：`afm_sampler` 与 `afm_drum_machine` 提供 64 复音声部、经典/单次/切片模式、交叉淡化循环、双通道 TPT 滤波器及合成 808/909 套鼓，支持单垫独立混音台输出与概率步进。
- **动态与染色设备**（`BuiltinDynamicsDSP.*`）：包含前瞻真峰值限制器（`afm_limiter`）、带侧链检测的噪声门（`afm_gate`）、基于一阶 ADAA 与线性相位 FIR 2×/4× 过采样的五曲线饱和器（`afm_saturator`）以及零延迟全通相位补偿 LR4 多段动态（`afm_multiband`）。
- **频谱均衡与响度测量**（`BuiltinAnalysisDSP.*`）：`afm_spectral_eq` 提供零延迟 8 段最小相位均衡（支持 Stereo / Mid / Side / L / R）；`afm_lufs` 符合 ITU-R BS.1770-4 / EBU Tech 3341（瞬时/短期/积分 LUFS、LRA 与 4× Kaiser-sinc 真峰值）；`afm_spectrum` 通过无锁 SPSC 环缓按订阅计算实时 FFT。

### 2. MIDI 工具、MIDI Learn 与控制器
- **MIDI 变换与逻辑编辑器**（`MidiTools.*` / `Arpeggiator.*`）：支持保留原始时值基线的反复量化、律动提取与应用、调式折叠与音阶量化、人性化、连奏、扫弦、零延迟前置琶音器（支持实时演奏与离线打印成轨）以及跨片段条件筛选变换的 Logical Editor。
- **MIDI Learn 与 MCU**（`MidiMapping.*`）：在音频/MIDI 入口侧原子更新实时参数，并通过有界队列回放带播放头时间戳的自动化与撤销事件；支持 CC / CC14 / NRPN、拾取（Pickup）与缩放模式、工程/全局双层作用域以及 MCU 控制器与 8 旋钮/8 推子模板。

### 3. 混音自动化、文件夹轨与 VCA
- **五种自动化模式**：支持 Off、Read、Touch（松手默认 50 ms 平滑回归）、Latch、Write，覆盖推子、声像、发送、内置/外部插件参数（含隔离插件子进程带播放头时间戳的手势回传）、宏旋钮与并联机架。
- **文件夹轨与 VCA**：`TrackFolders.cpp` 支持嵌套组织型文件夹与带总线推子/插件的汇总型文件夹；`VcaControls.cpp` 在成员音量后插入零延迟平滑 dB 求和级（支持嵌套与多归属叠加、上限保护及停止状态下的“合并包络到成员”）。

### 4. 插件进程隔离与全路径延迟补偿（PDC）
- **插件隔离**（`PluginHost.cpp`）：支持主进程、逐实例、逐轨等五种运行策略；隔离子进程采用 MMCSS 实时音频工作线程与共享内存/事件同步，超时自动旁路保底，不在主音频线程阻塞或回收进程，崩溃后支持保留状态与自动化一键重载。详见 [插件隔离设计](docs/plugin-isolation.md)。
- **延迟补偿**：覆盖串联插入、分组、推子前后发送、外部侧链、多输出音源、并联机架、录音落点与离线分轨导出。详见 [延迟补偿说明](docs/latency-compensation.md)。

### 5. 采样编辑、人声处理、总谱与 AI 辅助模块
- **非破坏性采样编辑器**：维护片段级编辑链（增益、LUFS 标准化、淡变、裁剪静音、变调变速及轨道插件离线选区渲染），原始音频文件始终只读保留。详见 [采样编辑器](docs/sample-editor.md)。
- **音频分析、Smart Tempo 与整曲识别**：独立后台分析进程集成 Basic Pitch 音频转 MIDI（含短音召回与泛音抑制优化）、动态规划自由演奏速度曲线检测（Smart Tempo），以及 `Beat This!` 拍点与原生 `Chordino` 和弦/调性识别。详见 [原生音频分析](docs/audio-analysis.md)。
- **人声音高校正与 ARA2**：内置低延迟实时音高校正器 **Pitch Tune**（详见 [Pitch Tune 说明](docs/pitch-tune.md)），并提供基于自研 TD-PSOLA / Rubber Band R3 的离线人声音高编辑及 Celemony ARA 2.3.0 宿主接口（详见 [人声音高编辑与 ARA](docs/vocal-pitch-editing.md)）。
- **整工程总谱与分谱**：支持多轨移调乐器、谱号分组、DirectWrite 中文字形提取、单双页实时重排以及矢量 PDF 与 MusicXML 4.0 导出。详见 [总谱与分谱](docs/score-pages.md)。
- **AI 演奏员、音轨分离与白盒混音助手**：包含鼓/贝斯/键盘规则伴奏引擎（[AI 演奏员](docs/ai-players.md)）、SCNet / Kim Mel-Band RoFormer 后台分轨（[音轨分离](docs/stem-separation.md)）以及支持静态响度匹配 A/B 与 X/Y 盲听的可解释多目标混音母带求解器。

---

## 自动化测试与回归约定

### 1. 分层回归入口
统一回归调度器 `tests/run_regressions.py` 支持 `--tier quick` 与 `--tier full` 分层执行，以及 `--only` / `--skip` 过滤：

```powershell
# 快速回归套件
python tests/run_regressions.py --tier quick

# MCP 服务端单元测试与协议握手校验
python -m unittest ai.test_mcp_tools -v

# 前端类型检查与逻辑回归
npm --prefix ui run typecheck
```

每个测试套件在短路径私有沙盒目录（`.runtime/w/<id>/`）与独立设置目录中运行，通过 Windows Job Object 确保子进程完整回收；涉及实时计时的套件通过跨进程锁串行执行，以消除并发 CPU 抢占干扰。详见 [回归测试说明](docs/regressions.md)。

### 2. 实体音频与 MIDI 设备保护约定
自动化测试默认使用内存托管测试声卡（`--test-inputs`）或显式开启 `AFM_DISABLE_HARDWARE_MIDI=1`，严禁在自动化回归中擅自打开系统默认实体声卡、硬件 MIDI 端口或关闭用户正在运行的其他音频软件。

### 3. 常用专项验收脚本
```powershell
python tests/integration.py                  # 原生启动、版本冲突校验、WAV 渲染与 MCP 联调
python tests/test_commands_v2.py             # 核心编辑命令、参数校验与单步撤销往返
python tests/test_routing.py                 # 嵌套分组、推子前后发送与回授环路拦截
python tests/test_stems.py                   # 分轨导出帧对齐与混音残差校验
python tests/test_autosave_p0.py             # 强制终止进程后的自动保存与双版本恢复
python tests/test_file_exchange.py           # 多轨变拍 MIDI 往返与多采样率无损导出对比
python tests/test_isolation_phase1.py        # 故障插件崩溃隔离、原地重载与状态一致性
python tests/test_sample_editor.py           # 非破坏性采样编辑链与离线插件选区渲染
python tests/test_mix_assistant.py           # 白盒混音求解、无咔哒盲听切换与单步撤销写回
```

---

## 当前边界与许可说明

- 本项目处于早期原型与持续迭代阶段，离线人声音高编辑器的深度交互重做、商业 ARA2 插件（Melodyne / Auto-Tune 实机副本）联调以及更多真实实录大工程下的交互打磨仍在推进中（见 [开发路线图](docs/roadmap-2026-11-personal.md)）。
- 项目依赖 JUCE、Tracktion Engine 及若干开源音频分析与编码组件，各组件许可证、模型权重来源与数据条款详见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。在未来若涉及公开二进制分发或商业化发行前，需按目标发行形态单独核准上游许可证与数据授权。
