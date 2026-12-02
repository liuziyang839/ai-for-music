# AI for Music

**AI for Music** 是一款面向人机协同编曲、制作与混音的 Windows 桌面数字音频工作站（DAW）。

项目以 C++20、JUCE 与 Tracktion Engine 构建原生实时音频与插件引擎，使用 React + TypeScript（WebView2）构建桌面编辑器，并通过官方 MCP（Model Context Protocol）Python SDK 暴露 **251 个类型化工具**。宿主不绑定特定的内置模型或订阅服务，而是让用户接入自己常用的 AI 客户端——桌面界面与外部 AI 共用同一套带版本校验与原生撤销栈的工程命令层，使 AI 能够直接读取多轨工程的段落、轨道、MIDI、路由与响度特征，并执行受控、可试听、可单步撤销的局部编辑。

> **当前状态（早期原型）**：本项目于 2026 年 11 月启动，目前处于**初期开发与快速迭代阶段**（现阶段定位为个人制作与音乐 AI 研究原型）。底层音频引擎、插件进程隔离、核心编曲混音链路与 MCP 接口已具备自动化回归覆盖，但部分编辑交互细节、真实录音素材下的听感调优以及更多构想中的创作辅助模块仍在持续建设中。

![AI for Music 工作区概览（多轨时间线、钢琴卷帘、插件浏览器与双通道混音检查器）](docs/screenshots/workspace-overview.png)

---

## 架构概览

```text
React 桌面界面 (WebView2) ──────────┐
                                    ├─▶ 统一工程命令层 (Session::request / revision 校验 / 原生撤销栈)
AI 客户端 ─▶ Python MCP 服务 (stdio) ┘           │
                                                 ├─▶ 实时音频引擎 (ASIO / WASAPI · 进程外插件隔离 · 动态 PDC)
                                                 ├─▶ 工程持久化 (工程中心 · 历史版本 · 后台自动保存恢复)
                                                 └─▶ 隔离工作子进程 (插件扫描 · 音频分析 · 分轨分离 · 离线导出)
```

- **UI 与 AI 同源命令层**：前端交互与 MCP 工具调用均走同一套原生命令实现与状态快照，避免界面与自动化接口出现行为分叉。
- **乐观并发与可逆编辑**：所有修改命令均基于稳定对象 ID 并校验工程 `revision`，防止过期上下文改错轨道或小节；常规编曲、MIDI、插件参数与混音修改均纳入宿主撤销/重做历史。
- **实时音频线程安全**：音频回调线程严格隔离网络请求、模型推理、磁盘读写与插件扫描；高耗时分析、音轨分离、白盒混音求解及多轨导出均在受控后台子进程中完成。

---

## 已实现功能

### 编排、录音与 MIDI 编辑
- **工程中心与多轨时间线**：支持工程卡片管理、模板新建、多份历史版本与归档导出；时间线支持音频轨、乐器轨、鼓组轨、嵌套文件夹轨（组织型／汇总总线）、范围编辑工具、段落标记（Markers）及全曲速度与变拍号编排。
- **钢琴卷帘与 MIDI 工具**：支持音符绘制与裁剪、CC 控制器车道与 MPE 逐音表情、音阶折叠与吸附、多网格/摇摆/律动提取（Groove）量化、原始时值恢复、人性化、连奏、扫弦与琶音器。
- **录音与硬件控制**：支持 WASAPI 与 ASIO 低延迟驱动（含独立子进程 ASIO 预检与异常自动回退）、三态输入监听、录音预备拍、单声道/立体声独立输入选择、MIDI Learn 硬件映射与 MCU 控制器支持。

### 音频处理、人声与总谱
- **非破坏性采样编辑器**：支持样本级缩放与过零点吸附、选区裁剪、淡入淡出、片段增益包络、LUFS 响度标准化、变调变速，以及将轨道插件效果离线渲染至选区。
- **Smart Tempo 与整曲分析**：支持自由演奏音频/MIDI 的逐拍速度曲线检测与速度对齐；集成 `Beat This!` 拍点检测与原生 `Chordino` 和弦/调性识别，可一键将速度图、调性与候选和弦写入工程。
- **人声修音与 ARA2**：内置低延迟实时人声音高校正设备 **Pitch Tune**，并提供基础离线音高团块编辑与 ARA2 插件扩展框架。
- **总谱与分谱排版**：支持从多轨工程实时生成总谱与分谱页面（含移调乐器与中文字形排版），可导出矢量 **PDF** 或 **MusicXML 4.0**。

### 插件托管、内置设备与混音
- **插件隔离与延迟补偿**：支持 64 位 VST3 与 VST2 插件扫描与托管，提供五种实例进程隔离策略（主进程、逐插件、逐轨等）及全路径动态插件延迟补偿（PDC）。
- **内置音源与效果器**：内置采样器（`afm_sampler`）与本地采样库索引、808/909 鼓机（`afm_drum_machine`）、8 段频谱均衡器、多段动态、限制器、噪声门、过采样饱和器，以及符合 EBU Tech 3341 标准的 LUFS 响度表与实时频谱仪。
- **混音台与自动化**：支持发送/返回总线、外部侧链、多输出音源、极性反相、VCA 推子组，以及支持曲线曲率调节的五种自动化模式（Off / Read / Touch / Latch / Write）。

![AI for Music 混音台、VCA 编组与白盒 AI 混音入口](docs/screenshots/mixer-overview.png)

### AI 协同与智能工具
- **MCP 结构化控制（251 项工具）**：覆盖工程概览、段落与轨道管理、MIDI 音符级编辑、插件加载与参数读写、音色预设管理、混音路由、自动化读写、录音控制与渲染分析。
- **AI 演奏员与和弦板**：内置鼓手、贝斯、键盘规则伴奏引擎（8 种曲风，可一键转为 MIDI），以及支持进行推荐与试听的和弦助手。
- **音轨分离**：集成快速（SCNet）、高质量（SCNet-large）与人声专用（Kim Mel-Band RoFormer 按需加载）三档后台分离方案。
- **白盒 AI 混音与母带助手**：基于分轨响度、真峰值、低频相关性与跨轨频谱掩蔽的可解释受约束求解器，支持静态响度匹配的无咔哒声 A/B 及 X/Y 盲听对比，可按勾选项单步撤销写回混音台。

### 文件交换与崩溃恢复
- **导入与导出**：支持标准 MIDI 文件（Type 0/1，含速度与拍号图）往返导入导出；支持 WAV（16-bit 带抖动 / 24-bit / 32-bit float）、FLAC、AIFF、OGG、MP3 导出及按目标响度（如 −14 LUFS）导出。
- **自动保存与恢复**：后台定时将未保存修改写入独立的 `.autosave/` 轮换快照，绝不覆盖正式工程文件；异常退出后重开工程时提供恢复选项。

---

## 后续规划与待完善项（Roadmap）

项目设计目标是融合主流专业宿主（Cubase、FL Studio、Logic Pro、Ableton Live、Bitwig）的高效工作流，并持续探索可控音乐 AI 与真实编曲流程的结合。接下来的重点方向包括：

1. **离线人声音高编辑器重做（下一批排期）**
   对标 Melodyne / VariAudio，补齐自由缩放与音名调式标尺、点音试听、直接在音符上拖拽的多工具交互（音高、颤音/漂移、共振峰、单音音量与齿音、时间对齐）、手绘音高曲线、跟随和弦轨及导出 MIDI，并引入真实人声录音实测验收。
2. **作曲与和声辅助深化**
   采用“乐理规则约束 + 曲库统计／轻量模型重排序”路线，支持**为选中旋律自动配多套和弦方案**（结合强拍、长音与经过音分析）、跟随工程速度原位循环试听与局部锁定重做、段落级张力/意外感控制，以及更细分的曲风和声库（摇滚、爵士子风格等）。详见 [和弦助手规划](docs/chord-assistant-roadmap.md)。
3. **更多音乐理解与音频模型接入**
   规划评估并接入指定乐器目标分离（FasTUSS）、低码率音频修复（Apollo）、自动段落结构识别与采样库“以声搜声”语义检索（SongFormer / MuQ / CLAP）、哼唱转 MIDI 与高精度钢琴扒谱等能力。
4. **结构化 AI 编曲计划与人机共创研究**
   验证“先生成显式结构化编辑计划（明确目标段落、轨道、允许改动与受保护片段）再调用 MCP 执行”能否降低大模型在复杂多轨工程中的越界误改率。
5. **专业工作流打磨与实机验证**
   推进跨轨批量编辑细节、全链路延迟视图、专辑多曲母带、频谱框选修复、多工程标签页，以及商业 ARA2 插件（Melodyne / Auto-Tune）与更多复杂实录工程的桌面端交互打磨。完整排期见 [开发路线图](docs/roadmap-2026-11-personal.md)。

---

## 快速开始

### 环境要求
- **操作系统**：Windows 10 / 11 x64
- **基础工具**：Git、Python 3.12+、Node.js（含 `npm`）、Microsoft Edge WebView2 Runtime

### 1. 初始化依赖
首次克隆仓库后，在仓库根目录运行初始化脚本以拉取锁定版本的 Tracktion Engine / JUCE、WebView2 SDK 以及本地 CMake / Ninja 与 Python 依赖。若本机未配置便携 MSVC 编译工具链，可在审阅微软编译器许可条款后附加 `-AcceptCompilerLicense` 自动部署到 `.tools/msvc`：

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\bootstrap.ps1 -AcceptCompilerLicense
```

### 2. 编译构建
原生宿主与前端界面可通过构建脚本一键编译（产物位于 `app/AIForMusic.exe` 与 `app/ui/`）：

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1
```

> 更多构建参数（如 `-SkipUI`、`-Jobs` 及各专项 DSP 测试目标）见 [DEVELOPMENT.md](DEVELOPMENT.md#构建)。

### 3. 启动宿主
双击仓库根目录的 `Start Music.vbs`，或在命令行启动并指定工作区目录：

```powershell
.\app\AIForMusic.exe --workspace "E:\Workplace\AI for music"
```

---

## 连接 MCP 客户端

AI 助手通过本地回环端口与运行中的桌面宿主通信（每次启动自动在工作区 `.runtime/session.json` 写入随机端口与会话令牌，无远程端口暴露或任意代码执行接口）。

1. 启动 **AI for Music** 桌面程序并打开或新建一个工程。
2. 在仓库根目录生成本机 MCP 客户端配置：
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\scripts\mcp-config.ps1
   ```
3. 将生成的 `ai/mcp-config.local.json` 中的 `ai-for-music` 配置添加到 Claude Code、Codex、Cursor 或其他兼容 MCP 的客户端中：
   ```json
   {
     "mcpServers": {
       "ai-for-music": {
         "command": "python",
         "args": ["<仓库路径>\\ai\\mcp_server.py"],
         "env": {
           "AI_FOR_MUSIC_ENDPOINT": "<工作区路径>\\.runtime\\session.json"
         }
       }
     }
   }
   ```
4. 连接成功后，可让助手先调用 `get_project` 读取当前工程的段落、轨道与片段结构，再针对具体片段下达编曲或混音指令。完整工具目录与参数约定见 [ai/README.md](ai/README.md) 与 [docs/bridge-protocol.md](docs/bridge-protocol.md)。

---

## 目录结构

```text
AIForMusic-Dev/
├── src/            # C++20 原生宿主、实时音频引擎、内置 DSP 设备、命令层与本地控制服务
├── ui/             # React + TypeScript 桌面界面源码（通过 WebView2 挂载）
├── ai/             # 官方 MCP Python SDK 服务端与类型化工具定义
├── scripts/        # 依赖初始化、增量构建、模型拉取与 MCP 配置脚本
├── tests/          # 原生/无头/MCP/实时音频分层回归测试套件
├── docs/           # 桥接协议、子系统设计文档、路线图与验收记录
├── DEVELOPMENT.md  # 构建细节、工程格式规范与各阶段开发说明
└── Start Music.vbs # 桌面端快捷启动入口
```

---

## 测试与文档索引

运行快速分层回归测试：

```powershell
python tests/run_regressions.py --tier quick
```

### 延伸文档
- **架构与协议**：[开发与工程规范](DEVELOPMENT.md) · [原生桥接协议](docs/bridge-protocol.md) · [MCP 工具参考](ai/README.md) · [回归测试说明](docs/regressions.md)
- **路线图**：[自用版开发路线图](docs/roadmap-2026-11-personal.md) · [和弦助手规划](docs/chord-assistant-roadmap.md)
- **核心子系统**：[插件进程隔离](docs/plugin-isolation.md) · [动态延迟补偿](docs/latency-compensation.md) · [采样编辑器](docs/sample-editor.md) · [总谱与分谱](docs/score-pages.md) · [实时音高校正](docs/pitch-tune.md) · [人声音高编辑与 ARA](docs/vocal-pitch-editing.md)
- **智能模块**：[AI 演奏员](docs/ai-players.md) · [音轨分离](docs/stem-separation.md) · [原生音频分析](docs/audio-analysis.md)
- **许可与第三方声明**：依赖包含 JUCE、Tracktion Engine 等组件，具体条款与归属见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
