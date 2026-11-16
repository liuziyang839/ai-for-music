# Windows AI DAW：音乐 AI 与 DSP 研究地图

> 检索与授权核查截止：2026-11-13。对应分支 `lane/music-ai-research`，实现基线 `0cd6852517525d7cc8372d70c6a8f9fa8573907e`。本轮交付研究文档和本机论文归档；没有修改音频引擎、下载模型权重或运行 DAW。

**P2-3 应先交付可解释的混音建议与试听：测量分轨 → 生成受约束的 gain/EQ/动态/发送方案 → 响度匹配 A/B → 单次事务应用。** 最有把握的路线是已有 C++ DSP 加离线规则/小规模参数搜索。2024–2026 的可微混音、推理时优化和效果链预测，为后续参数估计器提供了依据，但尚不能把论文系统直接当作本项目可分发的 AI 混音引擎。

## 阅读入口与实物归档

| 报告 | 主要决策 |
| --- | --- |
| [01 智能混音与母带](01-intelligent-mixing-and-mastering.md) | P2-3 架构、可微混音与 ITO、遮蔽/共振/低频、参考母带与验收 |
| [02 AI 编曲与律动](02-ai-arrangement-and-groove.md) | 条件式多轨编配、2/4 小节填空、Pocket、和弦及张力控制 |
| [03 音乐理解与速度结构](03-music-understanding-tempo-structure.md) | SongMap、Beat This!、Rubato、转录与 MIDI/MPE 边界 |
| [04 音色设计与采样智能](04-sound-design-and-sample-intelligence.md) | FourOsc 参数反演、预设检索、CLAP/MuQ/MERT、Kit Builder |
| [05 人声助手与实时神经效果](05-vocal-copilot-and-realtime-neural-fx.md) | 双轨时间/音高对齐、呼吸/齿音/音量、因果神经 DSP |
| [论文及许可证台账](papers-catalog.md) | 34 篇逐篇方法、局限、PDF 路径/哈希、代码与权重授权 |
| [06 第二轮音乐人省时工具调研](06-round2-musician-tools.md) | 2024–2026 十一大方向扩展调研、Top 16 落地清单与 6 项需决策事项 |
| [第二轮论文及项目台账](round2-catalog.md) | 新增 45 篇论文（`R01–R45`）+ 9 个开源项目（`P01–P09`）全文与许可证核查 |

本机归档根目录是 `E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\`。五个主题文件夹分别包含 **10 / 7 / 5 / 5 / 7 篇 PDF**，共 **47,234,815 B（45.05 MiB）**；每份均经真实 HTTPS GET 下载、`%PDF-` 签名、大于 20 KiB、SHA-256、`pdfinfo` 与 `pdftotext -layout` 检查。`manifest.json` 是机器可读台账，目录下还保存完整提取文本、逐篇阅读笔记、原始页面、许可证/模型卡及固定 revision。PDF 不进入 Git。

这不是只依据摘要整理的链接清单。方法、与产品有关的实验结论及局限已对照下载的全文；没有进行论文复现实验，文中的论文性能与本机已有测试、拟议工程门槛分开标记。数学式用 `$...$` / `$$...$$`；同号论文可在台账定位。

## 已核对的本项目基线

| 已有实现 | 实际能力与研究接点 |
| --- | --- |
| [BuiltinAnalysisDSP.*](../../src/BuiltinAnalysisDSP.h)、[BuiltinAnalysis.cpp](../../src/BuiltinAnalysis.cpp) | 八段 EQ，频率/gain/Q/斜率及立体声、M/S、单侧处理；频谱与 LUFS/真峰值测量。仓库没有 `src/SpectralEq.cpp`，后续方案应接到这些实际文件。现有静态 EQ 不能写成已具备动态共振抑制。 |
| [BuiltinDynamicsDSP.*](../../src/BuiltinDynamicsDSP.h)、[BuiltinDynamics.cpp](../../src/BuiltinDynamics.cpp) | 限制器、门限、饱和、多段压缩及参数元数据；已有侧链和延迟报告。原有宿主压缩器、发送与路由也可参与候选方案。 |
| [LocalInference.cpp](../../src/LocalInference.cpp)、[SCNetInference.cpp](../../src/SCNetInference.cpp)、[模型清单](../../models/manifest.json) | Basic Pitch 的 CPU ORT **1.23.2**；SCNet 的独立 DirectML ORT **1.23.0**，DirectML DLL **1.15.4**。不是同一份“1.23.2 GPU/CPU”运行时。模型/运行库先校验尺寸和 SHA-256，推理在分析工作进程。 |
| [Harmony.cpp](../../src/Harmony.cpp)、[Groove.cpp](../../src/Groove.cpp) | 已有和弦/调式/转位/斜线低音、关联伴奏及律动捕获/应用；研究应补候选和声与条件依赖，而非另造一套不兼容时间表示。 |
| [SongMap.cpp](../../src/SongMap.cpp)、[TempoMap.cpp](../../src/TempoMap.cpp) | 人工定位点、范围段落、拍号和速度图。还不能把人工段落入口描述成自动 Verse/Chorus 分类器。 |
| [AiPlayerEngine.*](../../src/AiPlayerEngine.h)、[AI 演奏员说明](../ai-players.md) | C++20 规则鼓手、贝斯、键盘；固定种子、绝对小节、底鼓跟随、三种键盘织体与最小声部移动。已有阶段 A 生成计算测试；这些耗时不含模型推理、宿主应用或 UI。 |
| [MCP 服务](../../ai/mcp_server.py) | 已有读取参数、设置混音/插件、渲染分析、和声/律动/标记及分析任务接口。新混音规划器和新模型的接口在本报告中均为提案。 |

依据同时包括 [README](../../README.md)、[开发说明](../../DEVELOPMENT.md)、[第三方声明](../../THIRD_PARTY_NOTICES.md)、[音频分析](../audio-analysis.md)、[人声音高编辑](../vocal-pitch-editing.md) 和 [分轨说明](../stem-separation.md)。既有真实录音、商业 ARA、PDC 动态切换等限制继续按原文理解；本次研究不为它们补写新的验收结论。

## 三层采用规则

1. **独立实现的 DSP / 音乐规则。** 公开方法、数学关系和新的工程设计可作为实现依据；不复制未授权源码、专有预设或训练资产。优先用于 P2-3 的测量、候选解释、响度匹配和受约束参数搜索。具体技术的专利或依赖问题在选定实现时核查。
2. **授权明确的开源组件 / 指定权重。** 分别读取源码 LICENSE 和权重声明，固定 revision、转换过程与归属。MIT、Apache-2.0、BSD、CC0 是本批优先范围。获得许可不代表已经导出 ONNX、满足显存或通过产品质量测试。
3. **研究参考。** 非商用权重、授权不明、GPL 路线尚未选择、没有发布的实现均停留在研究层。GPL 本身允许商用，但其分发义务需要另做产品决策，不能当作宽松许可代码直接并入本批闭源打包方案。模型转换、量化、蒸馏也不会自动消除原有许可限制。

`manifest.json` 中 `commercial_safe_to_bundle` 的定义仅针对写明的 `bundle_scope`。`true` 是所选资产授权文本允许商用和再分发的证据；不是整套产品的发行批准。`false` 既可能是明确禁止该用途，也可能只是证据不足。训练数据许可、模型许可、论文许可和生成结果权利分别记录。

| 指定对象 | 本轮核查结果 | 实际采用边界 |
| --- | --- | --- |
| GRAFX | 源码 Apache-2.0 | 可用研究工具；没有附带一个已经验证的自动混音模型 |
| Beat This! | README 明确代码及已发布权重 MIT | 优先验证 `small0`，ONNX 与 Windows 性能待测 |
| Anticipatory small-800k | 代码、指定 128M 权重及作者模型卡均 Apache-2.0 | 短片段候选；作者也明确 Lakh 中存在版权音乐和权利不确定性 |
| MuseCoco attribute2music | 代码 MIT、该 HF 权重 Apache-2.0 | 仅属性到音乐阶段，不扩展为整个 MuseCoco 资产集合 |
| StemFX bsfilm | 代码 MIT、指定模型卡 MIT | 仅模型/编码器；第三方效果和 MultiAFx 依赖另审 |
| LAION CLAP unfused | 原库 CC0，指定 HF 权重 Apache-2.0 | 可优先做本地检索；保留两套适用声明 |
| DeepFilterNet | 仓库明确代码及仓库内权重 MIT 或 Apache-2.0 | 可做离线增强实验，论文 40 ms 算法延迟不符合超低延迟监听 |

具体固定版本和证据见[逐篇台账](papers-catalog.md)。Diff-MST 代码为 CC-BY-NC-SA，ITO-Master 为 CC-BY-NC；MIDI-GPT、MuQ、MERT、hFT 的所选权重含非商用限制。Composer’s Assistant 2 源码 MIT，但模型发行包内许可尚未读取，因此没有擅自把权重记为 MIT。

## Top 15：按产品收益与落地顺序排序

下表的目标机器为 **i7-10700KF + GTX 1060 6GB**。除特别标注的仓库历史实测外，资源数字都是**工程估算 / 初始预算，未在本轮测量**；假设 48 kHz、16–32 轨、单个后台分析任务。GPU 不承担实时音频回调；机器总内存未知，不能承诺所有大型模型可装入。

| 排名 / 功能 | 依据及方法 | DSP / AI | 代码 / 权重与采用层 | 目标机器成本估算 | 主要风险 / 验证 | 建议阶段 |
| --- | --- | --- | --- | --- | --- | --- |
| 1 可解释 AutoMix 起点 | [M02/M03/M04](papers-catalog.md#m02)：分轨测量、规则、受限参数搜索 | DSP，AI 后加 | 自有实现，层 1；不带 NC 检查点 | CPU 离线；256 候选初始预算，耗时待测；GPU 0 | 错误目标、把更响当更好；必须逐项解释与撤销 | **P2-3 核心** |
| 2 参考曲与响度匹配 A/B | [M02/M05](papers-catalog.md#m05)：分段音色、动态、空间分布 | DSP | 自有测量/匹配，层 1 | 线性扫描，几十 MiB 缓存预算；GPU 0 | 参考编配不同，不能用波形距离跨内容拟合 | **P2-3 核心** |
| 3 遮蔽与动态 EQ | [M08/M09](papers-catalog.md#m09)：声部优先级、相对能量、侧链包络 | DSP | 新增自主算法，层 1 | 控制率分析 + 每轨 2–4 动态带；需测音频 p99 | 误削主旋律、泵动、多个声部互相追逐 | **P2-3 保守版** |
| 4 Kick–808 相位 / 增益体检 | 起音约束互相关、极性/延迟备选、LUFS/峰值分开 | DSP | 自有实现，层 1 | 只分析选区低频；CPU 离线，GPU 0 | 808 滑音与不同音高使全曲固定对齐失效 | **P2-3 诊断** |
| 5 母线动态 / M-S 检查 | [M05](papers-catalog.md#m05)：PLR、短时分布、频带 M/S、真峰值 | DSP | 自有实现，层 1 | 复用表计；限制器前视沿用 PDC | 无通用 LUFS 标准能替代音乐意图 | **P2-3 核心** |
| 6 SongMap 自动段落候选 | [U01](papers-catalog.md#u01)：联合边界、节拍及功能标签 | AI + 规则 | 代码 MIT；权重范围/依赖未完核，层 3 | 分离 + 注意力，多阶段秒至分钟；显存先以 <4 GiB 目标裁剪 | NATTEN/模型集成、EDM 与流行曲分布差异 | P2 后续 |
| 7 Smart Tempo / Rubato | [U02/U05](papers-catalog.md#u02)：small0、置信度、锚点、多候选 | AI + DSP | small0 MIT；BeatNet+ 研究对照 | 约 2M 参数、原检查点约 8.1 MB；CPU 优先，峰值内存待测 | 连续性、半/倍速、弱起与拍号变化 | P2 后续 |
| 8 Pocket 与乐器化演奏 | [A07](papers-catalog.md#a07)：相关微时值、力度、底鼓锁定 | DSP / 规则优先 | 既有自有引擎，层 1 | 现有阶段 A 单次生成计算历史最大约 0.1051 ms；新增规则需重测 | 独立随机抖动破坏 Pocket；键盘不可只堆根音 | P2 演奏员后续 |
| 9 2/4 小节条件填空 | [A01/A04/A05](papers-catalog.md#a04)：锁定已有音符、双侧上下文 | AI + 硬约束 | A01 指定权重可选；A04/A05 各有许可门槛 | 128M FP32 仅参数约 488 MiB；KV/激活另计，离线秒级起预算 | 长上下文、移植、内容复现；不接实时线程 | P3；P2 先定义协议 |
| 10 和弦 / 张力候选 | [A06](papers-catalog.md#a06)：功能和声、TIV、最小声部移动 | 规则，AI 候选可选 | 自有规则或 MIT 算法，层 1/2 | 短进行 beam search，CPU 毫秒到秒目标 | 张力不等于能量；旋律倚音不能机械判错 | P2 后续 |
| 11 本地 Sample Search / Kit Builder | [S03](papers-catalog.md#s03)：CLAP 召回 + 包络/调性/亮度重排 | AI + DSP | 指定权重 Apache-2.0，层 2 | 单模型单批量；估计 2–4 GiB GPU 工作集；索引可纯 CPU | 语义相似不等于可混用；不复制第三方素材包 | P2 后续 |
| 12 FourOsc 反演 / 预设近邻 | [S01/S02](papers-catalog.md#s01)：自生成训练对、多解候选 | AI + DSP | 自有数据/模型；参考 MIT 合成模块 | 小 MLP/卷积可 CPU；离线候选渲染 | 音高与音色混淆、强 FM、多解性 | P3 |
| 13 人声 Clip Gain / De-ess | [V01/V02](papers-catalog.md#v02)：事件保护、局部包络、保守频带控制 | DSP 优先 | 自有实现；Phonsa 权重许可不明 | CPU 扫描后写包络；GPU 0 | 吞气口、辅音和颤音，误检要可见 | P2 后续 |
| 14 Double 时间 / 音高对齐 | 约束 DTW、音素/能量锚点、TD-PSOLA 有声段处理 | DSP + 可选 AI | 现有音高引擎 + 自主对齐，层 1 | 带约束 DTW；长文件分句，CPU 离线 | 重复歌词、擦音、不同颤音，不等于相位对齐 | P2 后续 |
| 15 实时神经音色效果 | [V03/V04/V05](papers-catalog.md#v03)：小 TCN/LSTM/SSM、控制率网络 | AI + DSP | RTNeural BSD / NAM Core MIT；模型另审 | 64 样本块仅 1.33 ms；CPU 单实例预算从块周期 20% 起测 | 块耗时与算法延迟分离；状态、采样率和长尾稳定性 | P3 |

## 五条最值得先投入的路线

1. **P2-3 混音建议闭环。** 先做确定性测量、受限候选、响度匹配试听和可撤销参数事务；再加参考风格、遮蔽控制与稀疏化。不要把自动生成整段波形作为首个里程碑。
2. **SongMap + Smart Tempo。** 先解决可信拍点、半/倍速选择、人工锚点和秒/拍转换，再接功能段落；Beat This! small0 是最合适先做部署验证的新模型候选。
3. **音乐上下文驱动的 AI 演奏员。** 复用现有和弦、律动、段落与确定性种子，先加强 Pocket、声部移动和过门，再扩到局部神经填空。
4. **本地采样检索与 FourOsc 候选。** CLAP 做召回，声学特征做重排；合成器反演从自有小参数空间和自生成素材起步。
5. **可编辑的人声助手。** 先做对齐预览、辅音/呼吸保护和 Clip Gain，再验证针对歌唱的增强模型；超低延迟神经 FX 单列 P3。

## P2-3 的交付边界与后续研究门槛

首个里程碑是一个可审阅的 `MixPlan`，包含输入指纹、工程版本、每项参数前后值、依据和置信度。后台渲染候选；试听采用固定补偿增益；用户应用后走现有撤销事务。第一版只使用已支持的 gain、声像、EQ、压缩/门限、饱和、多段、限制器和发送，不承诺自动识别任意 VST 参数语义。

神经模型进入主线之前，逐个完成：许可快照与权重哈希 → 固定前后处理 → 原始框架/ONNX 数值对照 → CPU/DirectML 逐项一致性 → 本机完整任务耗时/内存/取消 → 真实录音留出集与响度匹配听测。不得用“模型能载入”“单窗口能运行”代替完整验收。

DirectML 官方文档还要求关闭内存模式、使用顺序执行，同一 session 不并行 `Run`；自定义 CUDA 算子也不会自动变成 DirectML 算子。当前文档说明 DirectML 转入持续维护、新功能转向 WinML，这值得长期评估，但本轮不因此更换仓库锁定的运行时。[官方部署说明](https://onnxruntime.ai/docs/execution-providers/DirectML-ExecutionProvider.html)

## 检索与排除方法

检索覆盖 2023–2026，重点为 2024–2026 的 ISMIR、ICASSP、DAFx、AES、IEEE/ACM TASLP、NeurIPS、ICML、ICLR 及 arXiv `cs.SD` / `eess.AS`。先查论文/作者/会议原页，再沿代码和模型卡核实；采用范围跨期的背景文献时显式注明。未把博客、商业宣传或第三方排行榜当作算法性能证据。

这是面向本项目工程决策的定向调研，不是声称穷尽所有会议论文的系统综述；原始检索词、版本更正和排除理由另存本机 `search-log.md`。没有为了覆盖会议名称而降低相关性或补足某个会议的篇数。

2026 文献包括 Diff2Mix、StemFX、MPEcho 的作者接收声明，以及 10 月 MixAgent 预印本。BeatFM 的当前原始页面要求勿引用正在修订的草稿，已从核心集替换为同行评审的 BeatNet+。对 Trackspacer、Soothe2、Gullfoss、Vocalign/ReVoice Pro 只讨论用户任务；没有把独立 DSP 方案冒充为这些产品的已公开原理或质量复刻。

`docs/research/` 中只有七份 Markdown 进入提交。归档的 `work-plan.md`、脚本、manifest、PDF 和证据保留在指定共享运行目录；验证方法见[台账末尾](papers-catalog.md#本地复核)。
