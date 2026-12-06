<p align="center">
  <img src="docs/assets/hero-banner.svg" alt="AI for Music — 支持人机协同编曲与混音的 Windows 数字音频工作站" width="100%" />
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Platform-Windows%20x64-4f8fb8?style=flat-square&labelColor=2d2822" alt="Windows x64" />
  <img src="https://img.shields.io/badge/Engine-C%2B%2B20%20%C2%B7%20JUCE%20%C2%B7%20Tracktion-4f9c86?style=flat-square&labelColor=2d2822" alt="C++20 JUCE Tracktion" />
  <img src="https://img.shields.io/badge/MCP-Structure--Aware%20%26%20Undoable-bf5f3a?style=flat-square&labelColor=2d2822" alt="MCP Structure-Aware & Undoable" />
  <img src="https://img.shields.io/badge/Status-Early%20Prototype-c97b4f?style=flat-square&labelColor=2d2822" alt="Early Prototype" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0%20%2B%20Research%20Notice-7fa35a?style=flat-square&labelColor=2d2822" alt="License" /></a>
</p>

<p align="center">
  <a href="README.md">English</a> · <strong>简体中文</strong> · <a href="#局部编曲演示只改指定段落一步撤销">实机演示</a> · <a href="#系统结构">系统结构</a> · <a href="ai/README.md">MCP 接口说明</a> · <a href="docs/README.md">文档目录</a>
</p>

---

**AI for Music** 是一个运行在 Windows 上的数字音频工作站（DAW），核心想做一件事：**让 AI 真正参与到多轨编曲和混音的过程里，而不是输入一句话、直接生成一段没法拆开改的成品音频。**

宿主底层用 C++20、JUCE 和 Tracktion Engine 搭建实时音频与插件引擎，桌面界面基于 React + TypeScript（WebView2），并通过本地 MCP（Model Context Protocol）服务与外部 AI 助手连接。它不内置特定大模型，也不绑订阅服务——你可以接入自己常用的 AI 客户端，直接读取当前工程里的段落标记、和声、轨道和 MIDI 音符，只对指定位置做修改；改完马上在时间线上试听，觉得不合适按一次撤销就能回到原样。

> [!NOTE]
> **当前状态（早期原型）** — 这个项目从 2026 年 11 月开始搭建，目前还在持续迭代中（现阶段主要用于个人编曲制作与音乐 AI 研究实验）。底层的音频与 MIDI 链路、插件进程隔离、延迟补偿和 MCP 编辑流程已经有自动化回归测试覆盖，但不少界面细节、真实人声录音场景的打磨以及后续构想的作曲辅助功能还在继续完善（见 [研究问题与后续计划](#研究问题与后续计划)）。

---

## 局部编曲演示：只改指定段落，一步撤销

<p align="center">
  <img src="docs/screenshots/mcp-section-edit-demo.gif" alt="通过 MCP 只修改第二遍副歌的贝斯节奏，保留其余轨道并支持一步撤销" width="100%" />
</p>

上图是在本机 Release 版本上实测的一段典型流程：工程里包含 `Chorus 1` 和 `Chorus 2` 两个段落，AI 助手先读取段落位置与轨道结构，接着只把 `Chorus 2` 贝斯片段里的四个反拍音符改成切分节奏（`[0, 1, 2, 3, 4, 5, 6, 7]` → `[0, 1.5, 2, 3.5, 4, 5.5, 6, 7.5]`），`Chorus 1` 和所有和声轨完全不受影响；在时间线上试听后，按一次撤销即可恢复原来的全部音符。

---

## 工作台界面预览

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/workspace-overview.png"><img src="docs/screenshots/workspace-overview.png" alt="多轨编排时间线与钢琴卷帘" width="100%" /></a>
      <p align="center"><sub><strong>多轨时间线与钢琴卷帘</strong> — 段落标记、多轨编排、MIDI 力度/几率/控制器车道与右侧双通道检查器。</sub></p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/mixer-overview.png"><img src="docs/screenshots/mixer-overview.png" alt="多轨混音台、VCA 与白盒混音入口" width="100%" /></a>
      <p align="center"><sub><strong>混音台与路由</strong> — 插件插入链、侧链路由、VCA 编组、LUFS 响度表与白盒混音助手入口。</sub></p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/song-analysis.png"><img src="docs/screenshots/song-analysis.png" alt="Beat This! 与 Chordino 整曲拍点和弦分析" width="100%" /></a>
      <p align="center"><sub><strong>整曲拍点与和弦识别</strong> — <code>Beat This!</code> 变速拍点跟踪与原生 <code>Chordino</code> 和弦识别，支持点选替换候选和弦。</sub></p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/score-engraving.png"><img src="docs/screenshots/score-engraving.png" alt="整工程总谱双页排版" width="100%" /></a>
      <p align="center"><sub><strong>整工程总谱与分谱</strong> — 多轨谱表实时排版、移调乐器转换、中文字体显示及矢量 PDF / MusicXML 4.0 导出。</sub></p>
    </td>
  </tr>
</table>

---

## 系统结构

<p align="center">
  <img src="docs/assets/architecture.zh-CN.svg" alt="AI for Music 系统结构图" width="100%" />
</p>

- **界面与 AI 共用同一套编辑命令（`Session::request`）**：你在界面上用鼠标做的操作，和外部 AI 通过 MCP 发来的编辑请求，走的是同一层 C++ 命令实现和同一份工程状态，不会出现两边行为不一致的情况。
- **工程版本核对与一步撤销**：AI 每次修改都会带上明确的轨道/片段 ID 并核对当前工程版本号（`revision`），避免上下文滞后改错小节或轨道；所有常规编曲与混音改动都直接进入宿主自带的撤销/重做历史。
- **实时音频与重负载任务分离**：音频回调线程不做文件读写、网络通信或模型推理；插件扫描、拍点与和弦识别、音轨分离、混音分析和分轨导出都在独立的后台子进程里运行，避免卡顿或爆音。

---

## 目前已有的功能

### 编排、录音与 MIDI 编辑
- **工程管理与多轨时间线**：带模板、历史版本与归档打包（`.zip`）的工程中心；支持音频轨、乐器轨、鼓组轨、嵌套文件夹轨（纯分组或汇总总线）、范围框选编辑、段落标记与变速/变拍曲线。
- **钢琴卷帘与 MIDI 工具**：音阶折叠与吸附、CC 控制器车道与 MPE 逐音表情、可随时恢复原始时值的律动（Groove）/摇摆量化、人性化、连奏、扫弦、前置琶音器、多通道 Pattern 与跨片段 MIDI 逻辑编辑器。
- **跨轨批量编辑与吸附**：在任意轨道上多选片段或轨道，一次请求、一步撤销完成批量操作：统一切割、静音、移调（音频音高和 MIDI 一起移）、增益、淡入淡出、标准化、按序列重命名、复制或删除。吸附支持随缩放自动变化的网格、三连音网格，以及吸附到片段边缘、标记、循环区间和播放头。
- **低延迟录音与硬件控制**：支持 WASAPI 与 ASIO 驱动（打开前先用子进程预检 ASIO，异常自动退回 WASAPI）、三态输入监听、录音预备拍、循环多遍录次选段合成（Comping）、MIDI Learn 与 MCU 控台。

### 音频编辑、人声与乐谱
- **非破坏性采样编辑器**：样本级缩放与过零点吸附、选区裁剪、淡入淡出、片段多点增益线、LUFS 响度标准化、变调变速，以及把轨道上的效果器离线渲染到选区（不改动原音频文件）。
- **智能速度与整曲分析**：支持自由演奏音频/MIDI 的逐拍速度曲线检测与速度对齐（Smart Tempo）；集成 `Beat This!` 拍点检测与原生 `Chordino` 和弦/调性识别，识别结果可核对候选后一键写入和弦轨与速度图。
- **人声修音与总谱排版**：内置低延迟实时人声音高校正器 **Pitch Tune**，支持基础离线人声音高编辑与 Celemony ARA 2.3.0 插件扩展；支持整工程总谱与分谱双页排版，可导出矢量 **PDF** 与 **MusicXML 4.0**。

### 插件托管、内置效果器与 AI 辅助
- **插件进程隔离与延迟补偿**：支持 64 位 VST3 与原生 VST2 插件，提供五种进程隔离方式（插件崩溃不连累宿主，可保留参数状态一键重载），以及覆盖发送、总线、外部侧链与多输出音源的全路径动态延迟补偿（PDC）。
- **混音台、监听与路由**：主输出上的监听区（单声道、侧声道、左/右、左右互换、衰减、切断，以及一首与走带同步、按混音响度自动匹配的参考歌曲，不会进入导出）；混音快照，可保存、对比整套混音，并按一步撤销全部或部分召回；多源侧链（最多 8 条轨道作为触发源，每路单独增益，可选推子前/后取信号）；以及整条信号链的延迟视图，显示每个插件的延迟、每条轨道得到的补偿和实时往返延迟。
- **内置音源、效果与仪表**：64 复音采样器、合成 808/909 鼓机、8 段 M/S 频谱均衡器、多段动态、真峰值限制器、侧链噪声门、过采样饱和器，以及符合 EBU Tech 3341 标准的 LUFS 响度表与实时频谱仪。
- **AI 辅助工具**：覆盖段落、和声、MIDI、插件参数、混音路由与渲染分析的本地 MCP 接口（详见 [MCP 接口说明](ai/README.md)）；8 种曲风的规则 **AI 演奏员**（鼓、贝斯、键盘，可一键转成 MIDI 接着改）；三档后台 **音轨分离**（`SCNet`、`SCNet-large` 与按需下载的 `Kim Mel-Band RoFormer` 人声档）；**和弦助手**；以及支持等响度无缝 A/B 与盲听对比的 **白盒混音助手**。
- **自带合成器**：波表 + 虚拟模拟合成器。三个振荡器（10 张可平滑变形的抗混叠波表，同步、弯曲、调频、环形调制等 9 种扭曲方式，最多 16 声部齐奏），外加次振荡器和噪声；两个滤波器（12/24 dB 状态变量、梯形、梳状、元音），可串联或并联；3 个包络、4 个可节拍同步的 LFO、16 槽调制矩阵（带辅助来源）、4 个宏；自带失真、OTT 风格三段压缩、三段均衡、合唱、移相、延迟、混响，效果顺序可拖动调整；高品质模式让声部以两倍采样率运行。约 250 个参数全部用物理单位，AI 可以直接编程音色，还能按风格随机生成、或根据一段录音自动匹配音色。点“打开界面”在可拖动的独立窗口中编辑；附 64 个出厂音色和 200 多项离线 DSP 检查（音准、混叠、滤波斜率、包络、发声管理、效果、随机与匹配、稳定性、CPU）。
- **自带多采样乐器（SFZ / SF2）**：播放 SFZ 乐器（力度分层、键位范围、轮换采样、带 `rt_decay` 的释放采样、来自文件或 WAV `smpl` 块的循环、每个区域独立的包络和滤波、LFO（`amplfo`/`pitchlfo`/`fillfo`）和音高包络、键位切换、互斥组、同音复音限制、延音踏板、按 CC 条件/触发/调制，支持 `#define`/`#include`）和 SoundFont 2 音色（生成器叠加、循环、包络、滤波、调制/颤音 LFO、调制包络控制音高、互斥类）。大型 WAV/FLAC/OGG 音色库从硬盘流式读取，多个实例打开同一文件时共享采样内存。演奏风格（包络覆盖或缩放、滤波、亮度、力度响应、踏板、释放采样、轮换方式）都是物理单位的参数；不支持的 opcode 只报告、不报错。把免费音色库（如 Salamander 钢琴、VSCO 2 CE 管弦乐、FluidR3 GM）放到 `.runtime/instruments` 下，`list_multisample_library` 就能找到。附 100 多项离线检查（音准、力度曲线、包络、循环、滤波、硬盘流、SF2 单位换算、LFO）。
- **自带鼓合成器**：实时合成八种鼓——底鼓、军鼓、拍手、闭镲、开镲、低中高三个嗵鼓，按通用 MIDI 鼓音符演奏。每种鼓都有音高、音高扫频（深度和时间）、衰减、音色、噪声、推动、音量和声像，全部是物理单位；闭镲会切断开镲；同样的演奏每次渲染逐样本一致。窗口是鼓机面板式布局，每种鼓一列：显示屏、旋钮和打击垫；附 11 套出厂鼓组（808、909、Trap、Boom Bap、Techno 等）。离线检查按理论逐项验证每个模型（音高扫频、T60 衰减、滤波、推动、808 镲片频率比、拍手时序）。
- **自带电钢琴**：两种经典电机械钢琴的物理建模——锤子敲击音叉、电磁拾音（类似 Rhodes Mark I），或敲击钢簧片、静电拾音（类似 Wurlitzer 200A）。拾音偏移和拾音驱动决定音色从清亮到“咆哮”，钟声泛音（音叉第二振动模态，6.267 倍基频）有独立的音量和衰减，延音随音高变化，制音器和延音踏板与真琴一致；之后是低音/高音、功放推动和声像或音量颤音。10 个出厂音色（舞台、Suitcase、放克、钟声、簧片等）。离线测试用独立计算逐条验证（拾音谐波、钟声电平与 T60、衰减随音高、均衡、推动、颤音逐样本、混叠）。
- **自带音轮风琴**：Hammond B-3 的建模——91 个正弦音轮，频率按原琴的齿轮比计算（A = 440 Hz，其余音与十二平均律相差不到 1 音分），61 键带 B-3 的折返规则，九根拉杆每格 3 dB，单次触发的二次/三次打击泛音，触点不同步产生的键击声，7 Hz 扫描颤音/合唱（V1–C3），音轮串音，箱体前级推动，以及 Leslie 122 旋转音箱（号角和低音转筒按慢/快转速、实测加速时间旋转，含多普勒、指向性和两支话筒；调制轮切换快速）。窗口有真实的拉杆、打击开关和半月形开关；10 个出厂音栓组合（爵士 888、灵魂乐、福音、摇滚等）。离线测试用独立计算逐条验证（音轮频率、折返、拉杆电平、打击泛音、键击声、扫描颤音、转速、多普勒、加速、推动、串音）。
- **自带物理建模乐器**：按物理规律合成拨弦和敲击的声音。拨弦是扩展的 Karplus-Strong 弦（Jaffe & Smith），用全通滤波器精确调音，从拨弦位置的理想三角形开始振动（在那里有节点的谐波会消失），再由拨片硬度磨圆；基音按设定的 T60 衰减，高频阻尼让高次谐波衰减得更快。敲击用模态合成：材质可选按 1:4:10 调音的音条（类似马林巴）、自由金属条、Hemony 调音的钟或圆形鼓膜，由半正弦槌敲击（接触时间决定明亮度），并按敲击位置给每个模态加权。之后是三个共鸣峰的共鸣体、高音搁架和按音高展开的声像。10 个出厂音色（尼龙和钢弦吉他、竖琴、大键琴、拨弦贝斯、马林巴、颤音琴、钢片琴、教堂钟、手鼓）。离线测试用独立计算逐条验证（音准误差小于半音分、每个谐波的 T60、拨弦频谱、模态频率比和电平、槌的频谱、模态 T60、共鸣体、搁架、声像）。
- **自带颗粒纹理乐器**：从音源里读出大量加窗的短颗粒，组成声音云。音源有六种内置（正弦、C3→C6 扫频、失谐弦乐、在元音间变化的人声、钟、风），也可以导入自己的音频（混成单声道、重采样，最长 30 秒）。颗粒按设定的密度产生，可加时间抖动；用 Tukey 窗（长度和渐变可调）；围绕一个可随时间扫描的位置读取，并加随机偏移；按所弹的音高播放，加随机失谐，并在展开范围内随机定位声像；重叠时按 1/sqrt(密度×长度) 保持响度。窗口显示音源和读取范围、正在发声的颗粒、颗粒时间轴和音高/声像分布。10 个出厂音色（弦乐云、冻结人声、元音漂移、钟声尘埃、玻璃颗粒、风声、扫频上升、低频冥想、卡顿、稀疏点描）。离线测试逐条验证（时间、窗形、读取位置和扫描、音高、失谐范围、恒功率声像、响度归一、导入音频的重采样、包络、搁架、复音、颗粒上限）。
- **自带混音插件**：频谱均衡、动态均衡、压缩器、多段压缩、限幅器、门限、齿音消除、瞬态处理、饱和、立体声宽度、跟随速度的延迟、合唱/镶边/移相、自动滤波、颤音/自动声像、Lo-Fi、吉他箱头、磁带/黑胶、工具插件、FDN 混响和卷积混响（内置空间或载入自己的脉冲响应），参数全部用物理单位（dB、ms、Hz、%、秒）。AI 可以直接按数值调参（如 `阈值 = -18`），并读取增益衰减、相关度、响度等内部状态；每个插件都有离线 DSP 验收测试，按公式核对行为。做实验时可以用 [`ai/afm_fx.py`](ai/afm_fx.py) 在 Python 里直接调用同一套 DSP 渲染音频、批量扫参数，不用开宿主。

### 歌曲结构与研究模型
- **TOMI 整曲编排**（[说明](docs/tomi.md)）：按 TOMI（He、Xia、Wang，ISMIR 2025）公开的格式独立实现，用段落 × 轨道 × 素材 × 变换描述整首歌。AI 客户端通过 MCP 写出结构，宿主负责检查、生成（整首歌**一步撤销**，任何一步出错整体回滚）和把现有工程读回 TOMI。音频素材按采样库检索打分选择，不随机抽；停靠面板里有 TOMI 结构视图。结构一致性指标（ILS）按小节计算，数值不能和论文直接比较。
- **旋律骨干提取**：汪子俞老师的旋律缩减算法（出自整曲生成工作，ICLR 2024；MIT），把选中的旋律缩成骨干；在官方 5 首 POP909 示例上和官方结果逐音一致。
- **Poly-Dis 换织体**：保留和弦、重写伴奏织体（Wang 等，ISMIR 2020，MIT），可按和弦轨使用，也能在 TOMI 生成时使用。
- **Music-JEPA 钢琴扒谱**（[说明](docs/music-jepa.md)）：把钢琴独奏录音扒成带力度和延音踏板的 MIDI（Music-JEPA，Wang、Fang、LeCun 2026，代码 MIT）；再用智能速度让小节线跟着录音走，扒出来的谱可以直接读。
- 以上都是初步接入：流程有自动化测试，但 TOMI 生成歌曲的音乐性还比较粗糙。

---

## 研究问题与后续计划

1. **先做结构化编曲规划，能不能减少 AI 改错位置？**
   [TOMI（ISMIR 2025）](https://tomi-2025.github.io/) 用片段、变换、段落和轨道来组织多轨作品，它的结构格式已经在宿主里实现（见上文）。我想用它在真实多轨工程里做一组对照实验：*面对「只改第二遍副歌的贝斯节奏，保留原有和声」这类局部编曲要求，如果让模型先明确写出目标段落、目标轨道、允许的改动和需要保留的片段，再调用 MCP 执行，相比直接调工具能不能显著减少改错轨道或小节的情况？*
2. **重做离线人声音高编辑器（下一批排期）**
   参考 Melodyne / Cubase VariAudio 的操作方式，补齐自由缩放、音名与调内音标尺、点音试听、直接在音符块上拖拽的分工具（音高、颤音与漂移、共振峰、单音音量与齿音、时间对齐）、手画音高曲线与跟随和弦轨，并用真实人声录音做验收。
3. **给旋律配和弦与伴奏展开**
   继续完善 [和弦助手](docs/chord-assistant-roadmap.md)：支持在钢琴卷帘选中一段旋律后自动生成多套可对比的和弦方案（结合强拍、长音与经过音判断），支持跟着工程速度原位循环试听、锁住满意的小节只重配局部，以及把张力与意外感分开调节。
4. **指定乐器分离、音频修复与按声音找采样**
   评估接入按目标乐器分离（`FasTUSS`，比如单独分出吉他）、低码率音频修复（`Apollo`）、自动段落划分（`SongFormer` / `MuQ`）以及采样库的语义/相似音色检索（`CLAP` / `MuQ`）。完整计划见 [开发路线图](docs/roadmap-2026-11-personal.md)。

---

## 从源码运行

### 环境准备
- **系统**：Windows 10 / 11 x64
- **基础工具**：Git、Python 3.12+、Node.js（含 `npm`）、Microsoft Edge WebView2 Runtime

### 1. 拉取依赖与编译工具
克隆仓库后运行初始化脚本，自动准备锁定版本的 Tracktion Engine / JUCE、WebView2 SDK 以及本地 CMake / Ninja 与 Python 依赖。如果本机没有配置 MSVC 编译环境，审阅微软编译器许可条款后加上 `-AcceptCompilerLicense` 即可在 `.tools/msvc` 部署便携编译工具链：

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\bootstrap.ps1 -AcceptCompilerLicense
```

### 2. 编译构建
编译 C++20 宿主、准备推理运行库并打包前端界面（生成到 `app/AIForMusic.exe` 与 `app/ui/`）：

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1
```

### 3. 启动宿主
双击根目录的 `Start Music.vbs`，或在命令行指定工作区目录启动：

```powershell
.\app\AIForMusic.exe --workspace "E:\Workplace\AI for music"
```

---

## 连接 AI 助手（MCP）

宿主运行时会在工作区的 `.runtime/session.json` 写入仅限本机（`127.0.0.1`）访问的随机端口与临时令牌。

1. 先启动 **AI for Music**，打开或新建一个工程。
2. 在仓库根目录运行脚本生成本机 MCP 配置：
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\scripts\mcp-config.ps1
   ```
3. 把生成的 `ai/mcp-config.local.json` 里的 `ai-for-music` 配置加到 Claude Code、Codex、Cursor 等支持 MCP 的客户端：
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
4. 连上之后，可以先让助手调用 `get_project` 查看当前工程有哪些段落和轨道，再针对具体片段提修改要求。详细用法见 [ai/README.md](ai/README.md)。

---

## 目录结构与测试

```text
AIForMusic-Dev/
├── src/            # C++20 宿主、实时音频引擎、内置效果器、编辑命令层与本地通信服务
├── ui/             # React 18 + TypeScript 桌面界面源码（WebView2）
├── ai/             # Python MCP 服务端与工程工具定义
├── scripts/        # 依赖准备、增量构建、模型校验与 MCP 配置脚本
├── tests/          # 隔离沙盒回归测试与实时音频延迟测试套件
├── docs/           # 通信协议、各模块设计说明、评测记录与路线图
├── DEVELOPMENT.md  # 编译选项、工程文件结构与测试约定
└── LICENSE         # GNU General Public License v3.0
```

运行快速回归测试与 MCP 接口测试：

```powershell
python tests/run_regressions.py --tier quick
python -m unittest ai.test_mcp_tools -v
```

---

## 开源协议与数据说明

- **代码协议**：项目源码采用 **[GNU General Public License v3.0](LICENSE)** 协议，与上游使用的 Tracktion Engine、Chordino、Rubber Band 及 FST 兼容头文件等 GPL 组件保持一致。
- **第三方组件与研究数据说明**：完整的上游组件归属、模型权重授权、乐谱字体许可（SIL OFL 1.1）及数据集条款见 **[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)**。其中和弦助手使用的离线级数转移统计表（`ui/src/lib/chordStats.*.ts`）包含来自非商用学术语料（`CC BY-NC 4.0` / `CC BY-NC-SA 4.0`）的统计结果，仅用于个人与学术非商业研究。
