<p align="center">
  <img src="docs/assets/hero-banner.svg" alt="AI for Music — 面向人机协同创作的 Windows 原生数字音频工作站" width="100%" />
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Platform-Windows%20x64-4f8fb8?style=flat-square&labelColor=2d2822" alt="Windows x64" />
  <img src="https://img.shields.io/badge/Engine-C%2B%2B20%20%C2%B7%20JUCE%20%C2%B7%20Tracktion-4f9c86?style=flat-square&labelColor=2d2822" alt="C++20 JUCE Tracktion" />
  <img src="https://img.shields.io/badge/MCP-251%20Typed%20Tools-bf5f3a?style=flat-square&labelColor=2d2822" alt="251 Typed MCP Tools" />
  <img src="https://img.shields.io/badge/Status-Research%20Prototype-c97b4f?style=flat-square&labelColor=2d2822" alt="Research Prototype" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0%20%2B%20Research%20Notice-7fa35a?style=flat-square&labelColor=2d2822" alt="License" /></a>
</p>

<p align="center">
  <a href="README.md">English</a> · <strong>简体中文</strong> · <a href="#受控局部编曲闭环演示">实机演示</a> · <a href="#系统架构">系统架构</a> · <a href="ai/README.md">MCP 工具目录</a> · <a href="docs/README.md">文档索引</a>
</p>

---

**AI for Music** 是一款面向**可控、可逆人机协同编曲与混音**的 Windows 原生数字音频工作站（DAW）。

不同于“输入提示词生成整首音频黑盒”或绑定专属订阅服务的工具，本项目以 C++20、JUCE 与 Tracktion Engine 构建实时音频与插件宿主，结合 React + TypeScript（WebView2）桌面界面，并通过官方 MCP（Model Context Protocol）Python SDK 暴露 **251 项类型化工具**。桌面界面与用户自选的外部 AI 助手共用同一套带版本校验与原生撤销栈的工程命令层，使 AI 能读取真实多轨工程的段落、轨道、MIDI、路由与响度指标，并执行受控、可原位试听、可单步撤销的局部编辑。

> [!NOTE]
> **当前状态（早期研究原型）** — 本项目于 2026 年 11 月启动，目前处于**初期开发与高频迭代阶段**（现阶段定位为个人音乐制作与音乐 AI 研究实验平台）。底层实时音频链路、插件进程隔离、全路径延迟补偿与 251 项 MCP 工具已具备自动化回归覆盖，部分交互细节、真实录音素材下的听感调优及更多作曲辅助模型仍在持续推进中（见 [研究切入点与后续路线图](#研究切入点与后续路线图)）。

---

## 受控局部编曲闭环演示

<p align="center">
  <img src="docs/screenshots/mcp-section-edit-demo.gif" alt="通过 MCP 仅修改第二遍副歌贝斯节奏、保护其余片段并支持一步原生撤销" width="100%" />
</p>

上图展示了在本机 Release 版本上验证通过的典型协同闭环：面对包含 `Chorus 1` 与 `Chorus 2` 的多轨工程，AI 助手先调用 `get_project` 与 `get_clip_notes` 定位 `Chorus 2` 的贝斯片段，通过 `write_notes` 仅将该段的四个反拍音符改为切分节奏（`[0, 1, 2, 3, 4, 5, 6, 7]` → `[0, 1.5, 2, 3.5, 4, 5.5, 6, 7.5]`），而 `Chorus 1` 与全部和声片段保持 **100% 零改动**；在时间线上试听后，仅需一次原生撤销（`undo`）即可完整恢复原始音符。

---

## 核心工作台预览

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/workspace-overview.png"><img src="docs/screenshots/workspace-overview.png" alt="多轨编排时间线与钢琴卷帘" width="100%" /></a>
      <p align="center"><sub><strong>多轨编排与钢琴卷帘</strong> — 段落标记、大地色系多轨时间线、MIDI 力度/几率/控制器车道与右侧双通道检查器。</sub></p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/mixer-overview.png"><img src="docs/screenshots/mixer-overview.png" alt="多轨混音台、VCA 与白盒 AI 混音入口" width="100%" /></a>
      <p align="center"><sub><strong>混音台与总线路由</strong> — 插件插入链、外部侧链标识、VCA 推子组、EBU Tech 3341 LUFS 响度表与白盒 AI 混音入口。</sub></p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/song-analysis.png"><img src="docs/screenshots/song-analysis.png" alt="Beat This! 与 Chordino 整曲拍点和弦分析" width="100%" /></a>
      <p align="center"><sub><strong>整曲拍点与和弦识别</strong> — 隔离进程运行 <code>Beat This!</code> 变速拍点跟踪与原生 <code>Chordino</code> 罗马级数候选和弦替换。</sub></p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/score-engraving.png"><img src="docs/screenshots/score-engraving.png" alt="整工程总谱双页排版" width="100%" /></a>
      <p align="center"><sub><strong>整工程总谱与分谱排版</strong> — 多轨谱表实时排版、移调乐器转换、中文字形渲染及矢量 PDF / MusicXML 4.0 导出。</sub></p>
    </td>
  </tr>
</table>

---

## 系统架构

<p align="center">
  <img src="docs/assets/architecture.zh-CN.svg" alt="AI for Music 系统架构图" width="100%" />
</p>

- **UI 与 AI 同源命令层（`Session::request`）**：桌面端交互与外部 MCP 工具调用汇入同一套 C++20 原生命令实现与状态快照模型，避免手工操作与自动化接口出现逻辑分叉。
- **乐观并发校验与原子撤销**：所有 AI 修改命令均携带稳定对象 ID、幂等 `requestId` 与工程 `expectedRevision`，防止过期上下文改错轨道或小节；常规编曲、MIDI 与混音修改均作为单步事务进入原生撤销/重做栈。
- **实时音频线程严格隔离**：音频回调线程不执行任何网络请求、模型推理、磁盘读写或插件扫描；插件扫描、拍点/和弦/转谱分析、音轨分离、白盒混音求解与多格式导出全部运行于受控后台隔离子进程。

---

## 已实现功能

### 编排、录音与 MIDI 制作
- **工程中心与多轨时间线**：支持全窗口工程中心、分类模板、多份轮换历史版本与带校验归档 `.zip` 导出；支持音频轨、乐器轨、鼓组轨、嵌套文件夹轨（组织型／汇总总线）、范围编辑工具、段落标记与全曲变速/变拍编排。
- **钢琴卷帘与 MIDI 工具**：支持音阶折叠与吸附、CC 控制器车道与 MPE 逐音表情、保留原始时值基线的律动（Groove）/摇摆量化、人性化、连奏、扫弦、零延迟前置琶音器、多通道 Pattern 及跨片段 MIDI 逻辑编辑器。
- **低延迟录音与硬件控制**：支持 WASAPI 与 ASIO 驱动（含 8 秒独立子进程 ASIO 预检与故障自动回退）、三态输入监听、录音预备拍、循环/区间补录（Takes 选段合成）、MIDI Learn（`CC` / `CC14` / `NRPN`）与 MCU 控台协议。

### 音频处理、人声与总谱排版
- **非破坏性采样编辑器**：支持样本级缩放与过零吸附、选区裁剪、淡入淡出、片段多点增益包络、LUFS 响度标准化、变调变速，以及将轨道实时设备链离线渲染至波形选区。
- **Smart Tempo 与整曲分析**：支持自由演奏音频/MIDI 的逐拍速度曲线检测与对齐；集成 `Beat This! small0` 拍点跟踪与原生 `Chordino` 和弦/调性识别，支持候选和弦切换并一键单步可撤销写入工程。
- **人声修音与整工程乐谱**：内置低延迟实时人声音高校正设备 **Pitch Tune**，提供基于自研 TD-PSOLA / Rubber Band 的离线音高团块编辑与 Celemony ARA 2.3.0 宿主扩展，并支持整工程总谱/分谱实时排版与矢量 **PDF / MusicXML 4.0** 导出。

### 插件隔离、内置 DSP 与 AI 协同工具链
- **插件沙盒与动态延迟补偿**：支持 64 位 VST3 与原生 VST2 插件托管，提供五种进程隔离策略（崩溃后支持保留状态与自动化一键重载）及覆盖发送、总线、外部侧链与多输出音源的全路径动态延迟补偿（PDC）。
- **内置音源、效果与精密仪表**：内置 64 复音采样器（`afm_sampler`）、合成 808/909 鼓机（`afm_drum_machine`）、零延迟 8 段 M/S 频谱均衡器、LR4 多段动态、真峰值限制器、侧链噪声门、ADAA 过采样饱和器及符合 EBU Tech 3341 标准的 LUFS 响度表与实时 FFT 频谱仪。
- **AI 协同模块**：**251 项类型化 MCP 工具**（[完整目录](ai/README.md)）、8 种曲风规则 **AI 演奏员**（鼓/贝斯/键盘）、三档后台 **音轨分离**（`SCNet`、`SCNet-large` 与按需加载的 `Kim Mel-Band RoFormer`）、**和弦助手**，以及支持静态响度匹配无咔哒 A/B 与 X/Y 盲听对比的 **白盒 AI 混音与母带求解器**。

---

## 研究切入点与后续路线图

1. **显式结构化编曲计划的对照实验研究**
   受多轨结构化人机共创工作（如 [TOMI, ISMIR 2025](https://tomi-2025.github.io/)）启发，本宿主被设计为可复现实验平台，重点验证：*面对「只改第二遍副歌的贝斯节奏，保留原有和声」等局部编曲指令，让大模型在调用 MCP 工具前先显式生成结构化编辑计划（声明目标段落、轨道、允许改动与受保护片段），相比直接调用工具能否显著降低越界误改率？*
2. **离线人声音高编辑器重做（下一批优先排期）**
   对标 Melodyne / VariAudio，补齐自由二维缩放、音名与调内音标尺、点音即时试听、音符块上直接拖拽的分工具交互（音高中心、漂移/颤音、共振峰、单音增益与齿音、时间对齐）、手绘音高曲线、跟随和弦轨及真实清唱录音基准验收。
3. **旋律配和弦与序列重排序深化**
   沿着“乐理规则约束 + 曲库统计／轻量模型重排序”路线，推进为选中旋律自动生成多套和声方案（结合强拍、长音与经过音权重）、跟随工程速度原位循环试听与局部锁定重做，以及张力/意外感解耦控制（详见 [和弦助手规划](docs/chord-assistant-roadmap.md)）。
4. **目标声源分离、修复与语义采样检索**
   评估并接入指定乐器目标分离（`FasTUSS`）、低码率音频修复（`Apollo`）、自动段落识别（`SongFormer` / `MuQ`）与采样库“以声搜声”语义检索（`CLAP` / `MuQ`）。完整里程碑见 [开发路线图](docs/roadmap-2026-11-personal.md)。

---

## 快速开始

### 环境要求
- **操作系统**：Windows 10 / 11 x64
- **基础工具**：Git、Python 3.12+、Node.js（含 `npm`）、Microsoft Edge WebView2 Runtime

### 1. 初始化依赖
首次克隆仓库后，在根目录运行初始化脚本以拉取锁定版本的 Tracktion Engine / JUCE、WebView2 SDK 及本地 CMake / Ninja 与 Python 依赖。若本机未安装便携 MSVC 编译工具链，可在审阅微软编译器条款后附加 `-AcceptCompilerLicense` 自动部署至 `.tools/msvc`：

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\bootstrap.ps1 -AcceptCompilerLicense
```

### 2. 编译构建
一键编译原生 C++20 宿主、推理运行库与前端资源（产物位于 `app/AIForMusic.exe` 与 `app/ui/`）：

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1
```

### 3. 启动工作站
双击根目录的 `Start Music.vbs`，或通过命令行指定工作区启动：

```powershell
.\app\AIForMusic.exe --workspace "E:\Workplace\AI for music"
```

---

## 接入 MCP 客户端

桌面宿主启动后会在工作区 `.runtime/session.json` 自动写入仅绑定 `127.0.0.1` 的随机回环端口与一次性会话令牌。

1. 启动 **AI for Music** 并打开或新建工程。
2. 在仓库根目录生成本机 MCP 配置文件：
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\scripts\mcp-config.ps1
   ```
3. 将生成的 `ai/mcp-config.local.json` 中的 `ai-for-music` 条目加入 Claude Code、Codex、Cursor 等支持 MCP 的客户端：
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
4. 连接后可让助手先调用 `get_project` 读取段落、轨道与片段结构，再下达局部编曲或混音指令。完整参数说明见 [ai/README.md](ai/README.md)。

---

## 仓库目录与回归验证

```text
AIForMusic-Dev/
├── src/            # C++20 原生宿主、实时音频图、内置 DSP 设备、命令总线与本地控制服务
├── ui/             # React 18 + TypeScript 桌面界面源码（通过 WebView2 挂载）
├── ai/             # 官方 MCP Python SDK 服务端（暴露 251 项类型化工具）
├── scripts/        # 依赖初始化、增量编译、模型拉取校验与 MCP 配置脚本
├── tests/          # 沙盒化并行回归与实时音频延迟测试套件
├── docs/           # 桥接协议、子系统设计文档、评测记录与路线图索引
├── DEVELOPMENT.md  # 构建参数、工程容器规范与测试隔离准则
└── LICENSE         # GNU General Public License v3.0
```

运行快速分层回归与 MCP 服务端单元测试：

```powershell
python tests/run_regressions.py --tier quick
python -m unittest ai.test_mcp_tools -v
```

---

## 开源协议与研究数据声明

- **源代码许可**：本项目源码采用 **[GNU General Public License v3.0](LICENSE)** 开源协议，与上游 Tracktion Engine、Chordino、Rubber Band 及 FST 兼容头文件等 GPL 组件保持一致。
- **第三方组件与非商用研究资产声明**：完整的上游版权归属、模型权重授权、乐谱字体许可（SIL OFL 1.1）与数据集条款详见 **[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)**。其中离线移调归一化的和弦转移统计表（`ui/src/lib/chordStats.*.ts`）包含源自学术非商用语料（`CC BY-NC 4.0` / `CC BY-NC-SA 4.0`）的统计频次，仅限个人与学术非商业研究使用。
