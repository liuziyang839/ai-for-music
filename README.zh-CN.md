<p align="center">
  <img src="docs/assets/hero-banner.svg" alt="AI for Music — 可控的人机协作音乐制作宿主" width="100%" />
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Platform-Windows%20x64-4f8fb8?style=flat-square&labelColor=2d2822" alt="Windows x64" />
  <img src="https://img.shields.io/badge/Engine-C%2B%2B20%20%C2%B7%20JUCE%20%C2%B7%20Tracktion-4f9c86?style=flat-square&labelColor=2d2822" alt="C++20 JUCE Tracktion" />
  <img src="https://img.shields.io/badge/UI-React%20%C2%B7%20WebView2-6a8fc4?style=flat-square&labelColor=2d2822" alt="React WebView2" />
  <img src="https://img.shields.io/badge/MCP-Structure--Aware%20%26%20Undoable-bf5f3a?style=flat-square&labelColor=2d2822" alt="MCP Structure-Aware & Undoable" />
  <img src="https://img.shields.io/badge/Status-Early%20Prototype-c97b4f?style=flat-square&labelColor=2d2822" alt="Early Prototype" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0%20%2B%20Research%20Notice-7fa35a?style=flat-square&labelColor=2d2822" alt="License" /></a>
</p>

<p align="center">
  <a href="README.md">English</a> · <strong>简体中文</strong> ·
  <a href="#-功能一览">功能一览</a> · <a href="#-功能详表">功能详表</a> · <a href="#-快速开始">快速开始</a> ·
  <a href="#-接入-ai-助手mcp">接入 AI</a> · <a href="ai/README.md">MCP 参考</a> · <a href="docs/README.md">文档</a>
</p>

---

**AI for Music** 是一个 Windows 数字音频工作站（DAW），核心想法只有一个：**AI 应该在你看得见、改得动的多轨工程里干活，而不是直接扔给你一段改不了的成品音频。**

底层是 C++20 + JUCE + Tracktion Engine，界面是 React + TypeScript（WebView2）。外部 AI 助手通过 **MCP（Model Context Protocol）** 接入，走的是和鼠标操作**同一套**命令层：AI 能读到你的段落、和弦、轨道和 MIDI，只改指定的那一段，马上在上下文里放给你听；不满意，一次撤销就回到原样。

<p align="center">
  <a href="docs/screenshots/overview.webp"><img src="docs/screenshots/overview.webp" alt="编排区、轨道头、检查器与和弦助手" width="100%" /></a>
  <br /><sub>编排区：Logic 式轨道头、片段、带通道条的检查器，下方是和弦助手。</sub>
</p>

<table>
  <tr>
    <td width="33%" valign="top"><strong>🎛️ 完整的工作室</strong><br /><sub>编排、录音、MIDI 与音频编辑，20 多种内置效果器混音，7 种内置乐器，乐谱排版。</sub></td>
    <td width="33%" valign="top"><strong>🤖 AI 参与，但你说了算</strong><br /><sub>每次 AI 修改都指明轨道和片段、核对工程版本，并进入正常的撤销历史。</sub></td>
    <td width="33%" valign="top"><strong>🎼 从和弦到一首歌</strong><br /><sub>和弦灵感、声部连接试听，然后一键写出跟着和弦走的贝斯、键盘、鼓、Pad 和主旋律。</sub></td>
  </tr>
</table>

> [!NOTE]
> **早期原型** —— 2026 年 11 月开始，用于个人音乐制作与音乐 AI 研究。音频/MIDI 路由、插件沙箱、延迟补偿、内置 DSP 与 MCP 编辑流程都有自动化回归测试覆盖；部分编辑器和生成功能仍在快速迭代。

---

## 🧭 功能一览

### AI 就地修改

<p align="center">
  <img src="docs/screenshots/mcp-section-edit-demo.gif" alt="只改副歌 2 的贝斯，其他轨道不动，一步撤销" width="100%" />
</p>

在 Release 版本上实测：工程里有 `Chorus 1` 和 `Chorus 2` 两段，助手先读取段落标记和轨道（`get_project`、`get_clip_notes`），**只把** `Chorus 2` 的贝斯改成切分节奏，`Chorus 1` 和所有和声片段保持不变，接着回放这一段；原来的音符**一步撤销**就能恢复。

### 从和弦到编曲

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/arrange-song.webp"><img src="docs/screenshots/arrange-song.webp" alt="按和弦整首编曲" width="100%" /></a>
      <p align="center"><sub><strong>整首编曲</strong> —— 选曲风、勾声部，宿主自动新建轨道、配好合适的内置音色，再按和弦把每个声部写好。</sub></p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/arrange-part.webp"><img src="docs/screenshots/arrange-part.webp" alt="给一条轨配 MIDI" width="100%" /></a>
      <p align="center"><sub><strong>或者只给一条轨配</strong> —— 9 个声部 × 几十种风格，57 种伴奏型库（POP909 提取 + 乐理编写），贝斯、键盘、鼓还能交给 AI 演奏员。</sub></p>
    </td>
  </tr>
</table>

和弦可以来自和弦轨，**也可以从你导入的和弦 MIDI 里自动识别**。12 种曲风（流行、抒情、摇滚、R&B、Lo-fi、House、Trap、Funk、爵士、波萨诺瓦、雷鬼、影视）会给每个声部设好风格和摇摆；主旋律在强拍落和弦音、弱拍走音阶，两小节动机按 A A′ B A 重复变化。上方的**和弦助手**会推荐下一个和弦、按多种思路续写进行，用轨道自己的音色按声部连接试听，草稿可撤销、有历史版本。

### 七种内置乐器

<p align="center">
  <a href="docs/screenshots/synth-window.webp"><img src="docs/screenshots/synth-window.webp" alt="内置波表合成器窗口" width="100%" /></a>
  <br /><sub><strong>AFM 合成器</strong> —— 三个波表振荡器（每个两级扭曲）、次振荡器和噪声（带实时频谱）、两个滤波器、四个包络、六个 LFO、八个宏、调制矩阵、琶音器和效果链。不放走带、直接弹琴时显示也会跟着动。</sub>
</p>

<table>
  <tr>
    <td width="50%" valign="top"><img src="docs/screenshots/epiano.webp" alt="电钢琴" width="100%" /><p align="center"><sub><strong>电钢琴</strong> —— 音叉（类 Rhodes）与簧片（类 Wurlitzer）电钢琴的物理建模。</sub></p></td>
    <td width="50%" valign="top"><img src="docs/screenshots/organ.webp" alt="音轮风琴" width="100%" /><p align="center"><sub><strong>音轮风琴</strong> —— 91 个音轮、九根拉杆、打击音、扫描颤音和 Leslie 122 旋转音箱。</sub></p></td>
  </tr>
  <tr>
    <td width="50%" valign="top"><img src="docs/screenshots/physmod.webp" alt="物理建模" width="100%" /><p align="center"><sub><strong>物理建模</strong> —— 拨弦（Karplus-Strong）与敲击的木条、钟和鼓膜。</sub></p></td>
    <td width="50%" valign="top"><img src="docs/screenshots/granular.webp" alt="颗粒纹理" width="100%" /><p align="center"><sub><strong>颗粒纹理</strong> —— 用内置素材或你自己的音频生成颗粒云。</sub></p></td>
  </tr>
  <tr>
    <td width="50%" valign="top"><img src="docs/screenshots/drumsynth.webp" alt="鼓合成器" width="100%" /><p align="center"><sub><strong>鼓合成器</strong> —— 八种实时合成的鼓，放在 GM 鼓位上，11 套鼓组。</sub></p></td>
    <td width="50%" valign="top"><img src="docs/screenshots/synth-dock.webp" alt="设备栏里的合成器" width="100%" /><p align="center"><sub><strong>停靠栏与窗口同一套设计</strong> —— 每个乐器在下方设备栏和独立窗口里外观一致。另有 SFZ/SF2 多采样器和采样器。</sub></p></td>
  </tr>
</table>

### 用物理单位调的混音套件

<table>
  <tr>
    <td width="50%" valign="top"><img src="docs/screenshots/eq.webp" alt="均衡器" width="100%" /><p align="center"><sub><strong>均衡器</strong> —— 大显示屏工作流、M/S 频段、输出增益与电平表；另有线性相位与匹配 EQ。</sub></p></td>
    <td width="50%" valign="top"><img src="docs/screenshots/multiband.webp" alt="多段压缩" width="100%" /><p align="center"><sub><strong>多段压缩</strong> —— 每段向上、向下压缩，零延迟分频。</sub></p></td>
  </tr>
  <tr>
    <td width="50%" valign="top"><img src="docs/screenshots/reverb.webp" alt="混响" width="100%" /><p align="center"><sub><strong>混响</strong> —— 大厅、房间、混响室、板式；早期反射、扩散、冻结、闪避。</sub></p></td>
    <td width="50%" valign="top"><img src="docs/screenshots/convolution.webp" alt="卷积混响" width="100%" /><p align="center"><sub><strong>卷积混响</strong> —— 内置空间，或载入你自己的脉冲响应。</sub></p></td>
  </tr>
</table>

<table>
  <tr>
    <td width="45%" valign="top">
      <a href="docs/screenshots/mixer.webp"><img src="docs/screenshots/mixer.webp" alt="混音台" width="100%" /></a>
      <p align="center"><sub><strong>混音台</strong> —— 插件槽、发送、VCA、轨道延迟、独奏保护、快照、监听区与 LUFS 表。</sub></p>
    </td>
    <td width="55%" valign="top">
      <a href="docs/screenshots/drum-sequencer.webp"><img src="docs/screenshots/drum-sequencer.webp" alt="鼓组音序器" width="100%" /></a>
      <p align="center"><sub><strong>鼓组音序器</strong> —— 自动列出音源里配置了鼓声的所有音；力度、每行速率、共享节奏。</sub></p>
    </td>
  </tr>
</table>

### 分析与乐谱

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/song-analysis.png"><img src="docs/screenshots/song-analysis.png" alt="Beat This! 与 Chordino 歌曲分析" width="100%" /></a>
      <p align="center"><sub><strong>节拍与和弦分析</strong> —— <code>Beat This!</code> 节拍跟踪，原生 <code>Chordino</code> 和弦候选与级数。</sub></p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/score-engraving.png"><img src="docs/screenshots/score-engraving.png" alt="整工程乐谱排版" width="100%" /></a>
      <p align="center"><sub><strong>总谱与分谱</strong> —— 多声部排版、移调乐器，矢量 PDF / MusicXML 4.0 导出。</sub></p>
    </td>
  </tr>
</table>

---

## 🧩 功能详表

### 编排、录音、编辑
- **工程与时间线** —— 工程中心（模板、版本、`.zip` 归档）；音频、乐器、鼓、文件夹与汇总轨；段落标记、速度曲线、拍号变化；Logic/Cubase 式轨道头，轨道名一栏可拖宽。
- **录音** —— 直接录到选中的轨道（像 Logic 一样临时进入录音准备并选好默认输入），实时输入电平，边录边画波形和 MIDI 音符；预备拍、循环/补录分轨、MIDI 回溯录音、ASIO（自动回退 WASAPI）、MIDI Learn（`CC` / `CC14` / `NRPN`）与 MCU 控制器。
- **MIDI 编辑** —— 音阶折叠、CC 与 MPE 通道、可回溯的律动量化、人性化、连奏、扫弦、琶音器、步进输入、Pattern 与规则化逻辑编辑器；音符和片段可跨轨**复制粘贴**（粘贴到空轨道会自动新建对应长度的 MIDI 块）。
- **批量编辑与吸附** —— 多选后一次完成切割、静音、移调、增益、淡入淡出、标准化、重命名、复制，一步撤销；随缩放变化的网格、三连音网格，吸附到片段边缘、标记、循环区与播放头。
- **音频** —— 非破坏采样编辑器、Smart Tempo（自由速度节拍曲线）、分轨分离（`SCNet`、`SCNet-large`、`Kim Mel-Band RoFormer`）、实时 **Pitch Tune** 与离线人声音高编辑、Celemony ARA 2.3。

### 用和弦写歌
- **和弦助手** —— 按功能分组的下一和弦推荐（顺阶、借用、副属、转调），多种思路的续写，10 大类风格，用轨道音色按声部连接试听，任意伴奏型，可锁定的草稿（可撤销、有历史版本），可用电脑键盘演奏的和弦板。
- **按和弦编曲** —— 12 种曲风 × 9 个声部（贝斯、键盘、吉他、弦乐、Pad、Pluck、琶音、主旋律、鼓），几十种风格，57 种伴奏型库，AI 演奏员；和弦来自和弦轨或从 MIDI 片段识别；支持整首编曲。
- **AI 演奏员** —— 跟着和弦和段落演奏的鼓手、贝斯手和键盘手，可调复杂度和能量。

### 乐器与效果器
所有内置设备都用物理单位（dB、ms、Hz、%、s），AI 可以直接按数值设置；每个设备都附带离线 DSP 验收测试，对照其公式逐项检查。

<details>
<summary><strong>内置乐器（7 种）</strong></summary>

- **合成器** —— 三个波表振荡器（可连续变形的限带波表，每个两级扭曲：同步、弯折、FM、环调…），最多 16 个齐奏声部，次振荡器与噪声（实时频谱），两个滤波器（SVF、梯形、梳状、共振峰）串联或并联，四个包络，六个可同步、带延迟和平滑的 LFO，八个宏，调制矩阵，力度/音符曲线，带曲线和仅连奏模式的滑音，7 种模式的琶音器和可排序效果链；高品质模式以两倍采样率运行声部。64+ 个出厂音色，200+ 项离线测试。
- **电钢琴** —— 电磁拾音的音叉或静电拾音的簧片；拾音偏移与驱动、钟声泛音、随音高变化的衰减、制音器与延音踏板、功放与颤音。10 个音色。
- **音轮风琴** —— 按 B-3 齿轮比的 91 个音轮，61 键折返，九根拉杆，打击音，按键咔嗒声，V1–C3 扫描颤音/合唱，串音，驱动，以及带实测加减速和多普勒的 Leslie 122。10 套音栓。
- **物理建模** —— 全通调音的扩展 Karplus-Strong 弦，可调拨弦位置和拨片形状；被半正弦槌敲击的模态木条、钟和鼓膜；琴体共鸣。10 个音色。
- **颗粒纹理** —— Tukey 窗颗粒，可调密度、抖动、位置扫描、散布、失谐和声像，重叠响度归一；6 种内置素材或你自己的音频。10 个音色。
- **鼓合成器** —— 底鼓、军鼓、拍手、踩镲和通鼓，带音高扫频、衰减、音色、噪声和驱动；11 套鼓组。
- **多采样器与采样器** —— SFZ（力度分层、轮换、释放触发、循环、LFO、键位切换、闷音组、CC 条件…）与 SoundFont 2，从磁盘流式读取；另有支持反向播放和力度控制截止频率的鼓垫采样器。
</details>

<details>
<summary><strong>内置效果器（20 多种）</strong></summary>

频谱均衡（M/S、线性相位、匹配 EQ、输出电平表）、动态均衡、压缩、多段压缩、限制器（真峰值）、门限、齿音消除、瞬态处理、饱和、立体声宽度、节拍同步延迟、合唱/镶边/移相、自动滤波、颤音/自动声像、Lo-fi、吉他箱头、磁带/黑胶、工具、FDN 混响（大厅/房间/混响室/板式，早期反射、扩散、冻结、闪避）与卷积混响，EBU R128 / LUFS 与 FFT 表。[`ai/afm_fx.py`](ai/afm_fx.py) 可以不启动宿主、直接在 Python 里用同一套 DSP 渲染音频。
</details>

- **第三方插件** —— VST3 与 64 位 VST2，五种进程隔离模式，崩溃自动恢复；全路径插件延迟补偿；通用参数面板与内置插件同一套设计，支持搜索、自动分组和钉选常用参数。
- **混音** —— 最多 8 路来源的侧链（每路增益、推子前/后），整条信号链延迟视图，混音快照，带响度匹配参考曲的监听区，以及可 A/B 与盲听 X/Y 的白盒混音助手。

### 研究模型
- **TOMI 编曲计划**（[文档](docs/tomi.md)）—— TOMI（He, Xia & Wang, ISMIR 2025）的独立实现：AI 写出 段落 × 轨道 × 片段 × 变换，宿主一步（可撤销）建成整首歌，也能把现有工程读回 TOMI。
- **旋律骨架**（汪子俞，ICLR 2024）、**Poly-Dis 织体改写**（ISMIR 2020）与 **Music-JEPA 钢琴扒谱**（[文档](docs/music-jepa.md)，含力度和踏板）。

---

## 🏗️ 系统架构

<p align="center">
  <img src="docs/assets/architecture.svg" alt="AI for Music 系统架构" width="100%" />
</p>

- **同一套命令层（`Session::request`）** —— 鼠标操作和 MCP 工具调用走同样的 C++ 处理函数，手动和 AI 的修改永远一致。
- **带版本校验、可撤销的修改** —— AI 修改指明稳定的轨道/片段 ID 和工程 `revision`，过期的上下文改不到错误的小节。
- **实时线程从不等待** —— 音频线程不碰磁盘、网络和模型推理；扫描、分析、分离和渲染都在工作进程里跑。

---

## 🔬 研究问题与路线图

1. **显式编辑计划能否减少越界修改？** 对“只改副歌 2 的贝斯节奏、保留原和声”这类指令，先让模型写出明确计划（目标段落、目标轨道、允许的修改、需保留的片段）再调用 MCP 工具，与直接调用工具相比，是否更少误改其他轨道或小节？TOMI 计划已在宿主内运行，用于验证这个问题。
2. **人声音高编辑器** 向 Melodyne / VariAudio 的易用性看齐，并在真实人声上评估。
3. **为旋律配和声**：在和弦助手里锁定小节、独立控制紧张度与意外度。
4. **目标乐器分离与语义采样检索**（`FasTUSS`、`Apollo`、`SongFormer` / `MuQ`、`CLAP`）。完整内容见 [路线图](docs/roadmap-2026-11-personal.md)。

---

## 🚀 快速开始

**环境：** Windows 10/11 x64、Git、Python 3.12+、Node.js（含 `npm`）、Microsoft Edge WebView2 Runtime。

```powershell
# 1. 拉取固定版本的 Tracktion Engine / JUCE、WebView2 SDK 和本地工具
#    （阅读条款后加 -AcceptCompilerLicense，会把便携版 MSVC 下载到 .tools/msvc）
powershell -ExecutionPolicy Bypass -File .\scripts\bootstrap.ps1 -AcceptCompilerLicense

# 2. 编译宿主并把界面构建到 app/
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1

# 3. 运行（或双击 "Start Music.vbs"）
.\app\AIForMusic.exe --workspace "E:\Workplace\AI for music"
```

## 🔌 接入 AI 助手（MCP）

运行时，宿主会写出 `.runtime/session.json`，里面是 `127.0.0.1` 端口和一次性令牌。

1. 启动 **AI for Music** 并打开一个工程。
2. 生成本地 MCP 配置：`powershell -ExecutionPolicy Bypass -File .\scripts\mcp-config.ps1`
3. 把 `ai/mcp-config.local.json` 里的 `ai-for-music` 条目加到 Claude Code、Codex、Cursor 或其他 MCP 客户端：
   ```json
   {
     "mcpServers": {
       "ai-for-music": {
         "command": "python",
         "args": ["<repo-root>\\ai\\mcp_server.py"],
         "env": { "AI_FOR_MUSIC_ENDPOINT": "<workspace-path>\\.runtime\\session.json" }
       }
     }
   }
   ```
4. 让助手先查看工程（`get_project`），再修改指定的段落或轨道。约定与示例见 [ai/README.md](ai/README.md)。

## 📁 目录结构与测试

```text
AIForMusic-Dev/
├── src/            # C++20 宿主：音频图、内置 DSP、命令层、本地 RPC
├── ui/             # React 18 + TypeScript 界面（WebView2）
├── ai/             # Python MCP 服务与工具定义
├── scripts/        # 环境准备、增量构建、MCP 配置
├── tests/          # 沙箱回归与实时音频测试
└── docs/           # 协议、子系统说明、评测与路线图
```

```powershell
python tests/run_regressions.py --tier quick
python -m unittest ai.test_mcp_tools -v
```

## 📜 许可与研究数据说明

- **源代码** —— [GNU GPL v3.0](LICENSE)，与 GPLv3 依赖（Tracktion Engine、Chordino、Rubber Band、FST 头文件）保持一致。
- **第三方声明与仅限研究的数据** —— 上游署名、模型许可、乐谱字体（SIL OFL 1.1）与数据集条款见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。和弦转移统计表（`ui/src/lib/chordStats.*.ts`）包含来自非商业许可语料（`CC BY-NC 4.0` / `CC BY-NC-SA 4.0`）的统计，仅用于个人与非商业研究。
