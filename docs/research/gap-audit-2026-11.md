# 2026-11 个人离线宿主审计

审计基准为 `dcd5811`，分支 `codex/plugin-browser-transport-controls`。产品状态按当前源码、UI 调用和协议交叉判定。旧实验记录用于解释历史取舍和已知问题。许可历史的检索范围含 23 份 docs 顶层文档、11 份 docs/research 文档、59 份既有任务结果与第三方声明。以下本机判断是静态评估，历史测量标明出处。没有运行宿主或构建。

本机物理内存 17,086,173,184 B（15.91 GiB）。`nvidia-smi` 检出 GTX 1060 6GB（6144 MiB，查询时已用 1545 MiB），WDDM，驱动 560.94，报告的 CUDA 兼容版本 12.6。该版本号不能证明已安装工具链，也不能证明具体模型或算子兼容。模型磁盘体积与 ORT 展开权重、激活、驱动显存分别计算。下文「估」为单份权重按参数换算或文档估算，运行时和依赖另计。

## A. 解禁清单

个人非商用决定移除了原先的商业打包门槛。明确允许相应用途的 NC 权重、GPL/AGPL 代码及 CC BY-SA 资产可重新评估。访问审批、研究目的限制、独立检查点许可和录音/曲谱/声音权利按各发布方的条款核对。保留版本、来源与署名。SA 关注共享改编材料的条件，AGPL 另有修改版网络交互条款。无许可、未发布或受限的项目继续保留状态。声音克隆仅用于本人或明确同意的声音。禁止抓取违反条款的网站。 [Creative Commons FAQ](https://creativecommons.org/faq/) · [GNU GPL FAQ](https://www.gnu.org/licenses/gpl-faq.html) · [GNU AGPL](https://www.gnu.org/licenses/agpl-3.0.html)

### A.1 分离、修复、和弦与人声

| 项目及用途 | 历史取舍与状态 | 相对当前实现的预期收益 | 本机离线与体积 | 难度 | 优先级 | 权利与伦理 |
|---|---|---|---|---|---|---|
| SCNet / SCNet-large、MUSDB18-HQ | 权重已是 MIT 且已经集成。训练库限研究/教育，历史未下载。 `THIRD_PARTY_NOTICES.md:108`、`docs/stem-separation.md:53`、`docs/stem-separation.md:80` | 保留四轨基线。满足用途条款时可引入研究评测集，检查串音与速度 | CPU/DirectML 已有历史记录，权重 12,900,277 / 45,082,486 B | 低 | P1 | 检查数据集用途与曲目权利，保留权重/数据两份许可 |
| HTDemucs / htdemucs_ft 等 Demucs 权重 | MIT 代码，维护者未确认权重授权，旧决定排除。 `.runtime/codex-briefs/stems.result.md:14`、`.runtime/codex-briefs/finish-stems.result.md:27` | 与 SCNet 比较人声残留、鼓瞬态。多模型档可能更慢 | 约 80 MB/单 HT 检查点、FT 四模型约 320 MB（估），CPU 可做短段，GPU 需分块 | 高 | P1（许可明确后） | 逐个固定官方权重与条款，继续保留授权疑点 |
| Kim MelBand RoFormer | 原模型卡 MIT，历史因双轨、体积超门槛排除。 `.runtime/codex-briefs/finish-stems.result.md:27` | 人声/伴奏专用高质量档，四轨缺口由 SCNet 覆盖 | 913,106,900 B，离线短窗候选，6GB 需测峰值，CPU 慢 | 中高 | P1 | 只处理用户有权处理的录音，保留作者与转换来源 |
| BS-RoFormer / Viperx、UVR 的第三方 MDX/RoFormer 权重 | Viperx 权重无明确授权；UVR 自有模型声明范围有限；镜像 MIT 不能继承。 `.runtime/codex-briefs/finish-stems.result.md:27`、`docs/research/round2-catalog.md:687` | 某些权重可能提高人声/伴奏分离，亦可比较四轨变体 | 具体包待选，常见数百 MB 至约 1 GB（估），CPU 可短段；GPU 需分块 | 高 | P1（许可明确后） | 固定训练者、检查点、数据来源和哈希，未授权权重保留待核 |
| Spleeter / ZFTurbo 训练工具链 | Spleeter 有许可，旧选择偏向 SCNet；ZFTurbo MIT 工具可用，社区 ckpt 逐个核。 `.runtime/codex-briefs/finish-stems.result.md:17`、`docs/research/round2-catalog.md:690` | Spleeter 低门槛参考；ZFTurbo 提供可控数据训练和导出对照 | Spleeter 候选 146,308,147 B；框架及导出依赖另计，本机训练规模受限 | 中高 | P2 | 区分工具与模型；自训素材取得相应授权 |
| Apollo 有损音频高频修复 | 代码/权重 CC BY-SA 4.0，因署名/共享同协议及训练来源待决策。 `docs/research/round2-catalog.md:287`、`docs/research/06-round2-musician-tools.md:165` | 增加低码率伴奏修复，SCNet 和 EQ 目前无对应重建 | 16.54M，FP32 约 66 MB（估）；CPU 批处理，DirectML/ONNX 算子待核 | 中高 | P1 | 保存原音频，标记生成的高频，试听后应用，保留署名和上游条款 |
| FasTUSS 提示式目标分离 | 历史 AGPL 隔离决策，特定检查点未单独确认。 `docs/research/round2-catalog.md:299`、`docs/research/06-round2-musician-tools.md:168` | 从 SCNet 的 other 继续分出查询目标，类别/参考音频提示 | 7.5–8.9M，FP32 约 30–36 MB（估）；可离线分段评估，延迟待测 | 高 | P1（先核检查点） | 上游现行仓库写 AGPL-3.0-or-later，实际采用时按固定版本核；检查提示音频授权和网络条款 |
| TheArtist 下一和弦、风格排序 | 代码 MIT，权重 CC BY-NC 4.0，历史只给研究。 `docs/chord-assistant-roadmap.md:68`、`docs/research/chord-models-2026-11.md:14` | 在现有规则＋转移计数候选上二次排序；按仅和弦指标、听评和采纳率验证 | 25.66M，FP32 约 103 MB / INT8 约 26 MB（估）；CPU 可试，交互延迟待测 | 中 | P1 | 私用、署名，避免同曲泄漏；原 F1 权重问题用修订版核 |
| madmom DeepChroma / 节拍，Chordino 和弦识别，SheetSage2 分析 | madmom BSD 代码、模型/数据 CC BY-NC-SA，Chordino GPL，SheetSage2 权重 NC。 `docs/research/chord-models-2026-11.md:35` | 作为现有 HPCP/KS、Smart Tempo、手工和弦轨的离线基线；补充自动和弦与拍点 | madmom/Chordino 可 CPU，Chordino 0 权重；其余具体包大小待核 | 中 | P1 | 不从曲库站补音频，不把识别结果当作曲谱许可 |
| BTC / ChordGPT / MusicLang | BTC, ChordGPT 权重许可未核；MusicLang GPL-3.0 且模型卡商用另谈。 `docs/research/chord-models-2026-11.md:16`、`docs/research/chord-models-2026-11.md:34` | BTC 给大/小词表识别参考；另外两者给续写排序参考 | 本地 CPU 候选；MusicLang 5.59M/6.82M，FP32 约 22/27 MB；另两项待核 | 中 | P2 | 固定明确获准的模型，分别记录录音、数据和标注 |
| Seed-VC、Poly-SVC、AI Harmonizer/RVC | Seed-VC GPL、权重受限、M4Singer NC；Poly-SVC 记录未开源且含 NC 与商业歌干声；Harmonizer MIT 主仓、RVC 检查点生态混杂。 `docs/research/06-round2-musician-tools.md:162`、`docs/research/round2-catalog.md:369`、`docs/research/round2-catalog.md:382`、`docs/research/round2-catalog.md:685` | 由现有 TD-PSOLA 移调扩展到受同意的音色转换、合成和声；合成可控性待测 | 仅具体获准版本可做离线短段，CPU 慢；整链含多模型，包及峰值待核 | 高 | P2 | 本人或明确同意，避免第三人声音和未授权模型，保留溯源 |
| Scyclone / RAVE 连续音色转换；MPEcho 翻唱 | 前两项为 GPL/NC 或整体 NC；MPEcho 权重仅写泛 CC。 `docs/research/round2-catalog.md:695`、`docs/research/round2-catalog.md:703`、`docs/research/papers-catalog.md:486` | 增加音色迁移与实验性合成，现有音高编辑只覆盖移调/共振峰等 | 小型 RAVE/Scyclone 有 CPU 候选，具体档大小/延迟待测；MPEcho 包待核 | 高 | P2 | 逐检查点核素材和许可，人物声使用相同同意范围 |
| MusicGen / MusiConGen | AudioCraft MIT 代码，权重 NC，MusiConGen 沿用上游。 `docs/research/chord-models-2026-11.md:24`、`docs/research/round2-catalog.md:559` | 按和弦、节奏生成音频草稿，现有 AI Players 产出可编辑 MIDI | small 300M，纯 FP16 参数约 600 MB（估），编码器另计；优先短段离线，GPU 适配未测 | 高 | P2 | 仅用获准提示/条件，不把可生成的风格当作样本权利 |
| Music Flamingo / Qwen2-Audio-7B | 前者 NVIDIA OneWay NC+Qwen Research，后者 Apache-2.0，均因硬件成本降级。 `docs/research/06-round2-musician-tools.md:174`、`docs/research/round2-catalog.md:571`、`docs/research/round2-catalog.md:675` | 可选听感点评和分层描述，现有 DSP 继续提供节拍、调性与响度测量 | Flamingo BF16 约 15 GB，Qwen 8.4B 纯 BF16 参数约 16.8 GB，整链不能与宿主舒适共驻；INT4 约 5 GB 才有 CPU/offload 短段试验余地 | 高 | P2 | 音频留本机，先核自用是否符合研究条款；区分推断与实际测量 |
| MIDI2ScoreTransformer / MuseScore | 转换器代码/权重无明示许可，MuseScore GPLv3。 `docs/research/round2-catalog.md:601`、`docs/research/06-round2-musician-tools.md:177` | 现有 Score 已能编辑和导出 MusicXML；可提升演奏 MIDI 的节奏、复声部可读性 | MuseScore 可离线使用；Transformer 包待核、CPU 分段试验，依赖另计 | 中高 | P2 | 有许可的外部打谱与无明确许可的模型分开，优先用自有演奏评测 |
| 原生 VST2 FST / VeSTige，Rubber Band R3 | GPL 路线已在源码和 NOTICE，前者替代未选择的原厂 SDK，后者已是复音/噪声回退。 `THIRD_PARTY_NOTICES.md:31`、`THIRD_PARTY_NOTICES.md:89` | 已覆盖旧 x64 工程与本地人声音高处理，此处无新增模型收益 | 本机 CPU，均 0 模型权重 | 低（保留） | P2 | 原厂 SDK、插件本身和工程素材各自有条款；保留准确归属 |

Demucs 和 FasTUSS 以官方仓库及仓库历史固定版本为核对入口；TheArtist 和 Apollo 的模型卡分别限定所发布检查点。 [Demucs 固定版说明](https://github.com/adefossez/demucs/blob/829d21890023800713e5dd231c67e43ecc06069b/README.md#license) · [MERL TUSS](https://github.com/merlresearch/unified-source-separation) · [TheArtist 修订权重](https://huggingface.co/PearlLeeStudio/TheArtist-MusicTransformer-ft-pop80-v2) · [Apollo 模型卡](https://huggingface.co/JusperLee/Apollo)

### A.2 研究台账中其余受限模型、代码与方法

| 项目及用途 | 当时为什么没用与证据 | 预期收益 | 本机离线与体积 | 难度 | 优先级 | 权利与伦理 |
|---|---|---|---|---|---|---|
| Diff-MST、ITO-Master 参考混音/母带 | CC BY-NC-SA、CC BY-NC，权重独立许可范围不同。 `docs/research/papers-catalog.md:51`、`docs/research/papers-catalog.md:101` | 给现有可解释 Mix Assistant 多一个参考链参数建议 | 仅后台短段试验，权重实际体积待核 | 高 | P2 | 采用许可覆盖的发行物，源轨和参考混音须有权处理 |
| Mixing Graph Pruning、Diff2Mix、Neural Multi-Band、MEGAMI | 实现/权重许可未确认，MEGAMI 为研究模型。 `docs/research/papers-catalog.md:84`、`docs/research/papers-catalog.md:119`、`docs/research/papers-catalog.md:151`、`docs/research/round2-catalog.md:419` | 增加信号链结构搜索、跨轨平衡或参考 EQ 研究 | 独立 DSP 原型可 CPU，原模型体积/离线待核 | 高 | P2 | 论文方法独立实现，避免复制未经授权实现或训练用艺术家干轨 |
| GETMusic、Composer’s Assistant 2、MIDI-GPT、GrooveTransformer | 外链未核、发行包另列许可、衍生权重 NC/研究、源码/模型未见明确许可。 `docs/research/papers-catalog.md:236`、`docs/research/papers-catalog.md:253`、`docs/research/papers-catalog.md:270`、`docs/research/papers-catalog.md:305` | 补现有 AI Players 规则路线的多轨补空、风格和鼓微时序 | 小段离线可评估，运行包和 RAM 未核 | 高 | P2 | MIDI-GPT 核专门条款；其余检查点保持待核，不能从源码 MIT 外推 |
| Text2midi / Moonbeam / VocalParse / ChordMini | 代码/权重声明较宽松，训练分别含 MidiCaps/Lakh、POP909、M4Singer/Opencpop、未公开版权音频。 `docs/research/06-round2-musician-tools.md:171` | 文本生成编曲、哼唱转录、音频和弦标签；对照规则、Basic Pitch 和手工和弦轨 | 文本/音频短段离线候选；Moonbeam 309M/839M，FP16 约 0.62/1.68 GB（估）；其余待核 | 中高 | P1（转录/识别），P2（生成） | 训练语料和公开检查点条款分别记账，标注带置信度 |
| YourMT3+ / hFT / BeatNet+ | GPL 代码且检查点未核、hFT 权重 NC-SA、BeatNet+ 匹配检查点未核。 `docs/research/papers-catalog.md:347`、`docs/research/papers-catalog.md:364`、`docs/research/papers-catalog.md:381` | 对比 Basic Pitch 的多乐器/钢琴转录及 Smart Tempo 拍点 | 钢琴/节拍子任务优先 CPU 分窗；多乐器峰值和三者权重大小待核 | 高 | P1（hFT），P2（其余） | 获准录音和数据，分别核实模型文件；保留来源 |
| MuQ / MuLan / MERT / SongFormer | 两个 MuQ 和 MERT v1 权重为 NC，SongFormer 默认用 NC MuQ，部分训练标签来源受限。 `docs/research/papers-catalog.md:449`、`docs/research/papers-catalog.md:468`、`docs/research/round2-catalog.md:475` | 素材相似度、歌词/文本检索及自动标段连接手工 Song Map | MERT 95M/330M，FP16 参数约 190/660 MB；SongFormer 需双编码器分批，实际包待核 | 高 | P1 | 只索引获准本地素材，不新增受限网站采集；声学相似不代表授权 |
| M2D-CLAP / DOSE / TokenSynth | NTT 学术 NC；DOSE 私链权重不明且含 DAW 专有 Loop；TokenSynth MIT 权重使用 NC NSynth。 `docs/research/round2-catalog.md:425`、`docs/research/round2-catalog.md:437`、`docs/research/round2-catalog.md:449` | 语义采样检索、鼓分离、MIDI 离线换乐器音色 | M2D 约 86M 音频编码器（FP32 344 MB 估）；TokenSynth 175M（FP16 350 MB 估）另加 DAC/CLAP；DOSE 待核 | 高 | P1（检索），P2（其余） | 学术目的按条款，专有 Loop 不作独立再利用，保留 NSynth 来源 |
| LLM2Fx / Fx-Encoder++ / InstructFX2FX / DAWZY | 编码器 NC、前两种整栈代码许可或发布不全，Instruct 引 GPL 依赖，DAWZY 依赖匿名代码、云模型及 NC MusicGen。 `docs/research/round2-catalog.md:387`、`docs/research/round2-catalog.md:399`、`docs/research/round2-catalog.md:551` | 参考混音工具编排、物理单位参数和可撤销建议，接现有 Mix Assistant | 本地 Encoder + 4B 量化实验可行，整栈无可验证离线包；DAWZY 原路线有云依赖 | 高 | P2 | 素材留本地，未发布实现只参考方法，写操作需确认 |
| Aria（EleutherAI）、Stanford AMT 大版、Hookpad Aria | 前两者 Apache-2.0 但涉及转录曲目/记忆；Hookpad 商业服务无离线 SDK。 `docs/research/round2-catalog.md:663`、`docs/research/chord-models-2026-11.md:13`、`docs/research/chord-models-2026-11.md:20` | 钢琴续写和多轨补空；Hookpad 可做体验对照 | EleutherAI 1B FP16 约 2 GB 估，AMT 128/360/780M；Hookpad 无本地包 | 高 | P2 | 对转录训练来源与生成复现单独核对 |
| ReaLchords / ReaLJam、AccoMontage 1/2/3、SongDriver / BandNet / FIGARO | 后期公开 ReaLchords 权重标 MIT，HookTheory 等训练权利仍待核；另几组有权重缺条款、专有/未核曲谱的情况。 `docs/research/chord-models-2026-11.md:17`、`docs/research/chord-models-2026-11.md:18`、`docs/research/chord-models-2026-11.md:19`、`docs/research/round2-catalog.md:501` | MIDI 低延迟伴奏与改编；现有规则伴奏可作为同题基线 | 部分已可本地跑；FIGARO 44.6M 加可选 43.7M，其他包待核 | 高 | P2 | 避免直接复现训练曲，旧台账的未发布状态与新版发布分开 |
| ChatMusician / MuPT / NotaGen、BachBot / DeepBach / Coconet、Magenta | 上游 Llama 2、ABC 数字谱、独立检查点及训练素材仍有核对项。 `docs/research/chord-models-2026-11.md:21`、`docs/research/chord-models-2026-11.md:22`、`docs/research/chord-models-2026-11.md:23` | 乐谱、古典复声部和给定和弦→演奏补充 | 7B 需量化/offload；小型符号模型 CPU 候选；Improv RNN 约 5.6 MB，其余按具体包 | 中高 | P2 | 核查模型与数字谱版本，老作品年代不能证明数字化资产权利 |
| NAM 社区捕获和 IR、Serum/Nexus 反演 | NAM 核心 MIT，社区捕获/IR 各自许可；专有插件和预设无一般训练/复制授权。 `docs/research/05-vocal-copilot-and-realtime-neural-fx.md:113`、`docs/research/04-sound-design-and-sample-intelligence.md:75` | 箱头/饱和捕获，或 FourOsc 自有参数搜索；优先做自采目标 | 小型 NAM 捕获可 CPU，大小随配置；商业插件反演完整链未核 | 中高 | P2 | 授权设备、预设和 IR 分开，优先自产训练对 |
| CSL-L2M、Aligning LMs for Lyric-to-Melody、Piano Style、Structure-Aware Piano、Dynamic HumTrans、TART、D-Composer、Masked Chord Pretraining | 仅研究，涉及无许可证、无检查点或未公开数据。 `docs/research/round2-catalog.md:19`、`docs/research/round2-catalog.md:25`、`docs/research/round2-catalog.md:32` | 为歌词旋律、结构化伴奏、哼唱、吉他指法和和弦识别提供算法参考 | 无可确认成套权重；规则/约束自研 CPU 可行，0 权重 | 各中高 | P2 | 授权歌词、演奏和标注；可复现的公开算法自行实现 |
| Music Source Restoration、神经 declipping、RF-SPC、独立歌词对齐 | 受限访问或无发布；RF-SPC 另涉及未公开歌曲。 `docs/research/round2-catalog.md:275`、`docs/research/round2-catalog.md:323`、`docs/research/round2-catalog.md:349`、`docs/research/papers-catalog.md:504` | 去伪影、去削波、调性引导音高修正、对词；现有剪辑与 pYIN 可做自研接点 | 原包不可确认；纯 DSP/数学部分 CPU 0 权重 | 中高 | P2 | 只在获准语音、歌唱及歌词上研究，保留原始材料 |
| Synth Sound Matching、SSM 虚拟模拟、KLANN、Tone Stack、TBPTT | 权重、样本或实现许可未核。 `docs/research/papers-catalog.md:416`、`docs/research/papers-catalog.md:519`、`docs/research/papers-catalog.md:535`、`docs/research/papers-catalog.md:553`、`docs/research/papers-catalog.md:585` | 增强 FourOsc 反推、虚拟模拟建模和自有模型训练效率 | 自建小规模 CPU/GPU 训练可试，原包大小待核 | 高 | P2 | 自有/获准设备采样，未授权代码权重保持研究 |
| SME-Bench、CMI-Bench、声道置换等变训练、节拍引导节奏量化器 | 评测发布/许可待核或原实现未发布。 `docs/research/round2-catalog.md:335`、`docs/research/round2-catalog.md:575`、`docs/research/round2-catalog.md:589`、`docs/research/round2-catalog.md:613` | 作为混音编辑/音乐理解验收参考，改善声道稳健性和乐谱预量化 | 以获准本地样本复现实验，规则可离线 0 权重；原评测/模型包待核 | 中 | P2 | 评测音频和标签按授权使用，未公开实现保持研究 |

### A.3 数据与权利未决来源

| 数据与用途 | 历史取舍与证据 | 收益 | 本机离线与体积 | 难度 | 优先级 | 权利与伦理 |
|---|---|---|---|---|---|---|
| Chordonomicon v2、Jazz Harmony Treebank、JazzStandards、POP909 | 和弦功能此前已获个人非商用决定并做聚合；JazzStandards 数据许可未明示，POP909 MIT 与曲作权利分开。 `docs/chord-assistant-roadmap.md:105`、`docs/chord-stats.md:5` | 已提供风格排序；可用合格部分做去重后的训练/听评 | CPU；264 MB / 1,170 首 / 1,382 首 / 909 首，后三项磁盘体积未核 | 中 | P1 | 不上传原始谱，不从根许可证外推曲作授权 |
| ChoCo NC-SA 子库、作者发布的 Sheet Sage TheoryTab、DCML 长十九世纪钢琴 | 历史宽松方案曾剔除 CASD、Mozart、JAAH，后续统计已采用相应 NC-SA 或公开发行。 `docs/chord-assistant-roadmap.md:87`、`docs/chord-stats-research.md:14`、`docs/chord-stats-research.md:17` | 扩大特定风格与古典/爵士上下文，收益取决于去重 | CPU；ChoCo 数据版 186.8 MB、TheoryTab JSON 20.1 MB、DCML 13.6 MB | 低中 | P1 | 按子库许可与署名，使用合法发布的标注 |
| m-a-p HookTheory、Chords1217、HookTheory MIDI 镜像、PARC | 学术审批、登录条款、镜像许可不明、同源数据未取得独立包。 `docs/chord-stats-research.md:27` | 可增加对齐和弦与音频，用已纳入公开标注做收益对照 | 整库约 129.4 GB / 27.4 GB / 2.59 GB，PARC 树 31.8 MB；CPU 流式解析 | 高 | P2 | 审批和访问条款继续适用；不绕过限制，防同源混计 |
| LMD Chords 与 LMD 四小节、原始 Lakh/Aria-MIDI、GMD 与商用采样包 | SA 下游兼容性、来源不明、Aria-MIDI NC-SA、原作品/训练权限未核。 `docs/chord-stats-research.md:31`、`docs/research/02-ai-arrangement-and-groove.md:143` | 和弦/MIDI 补写、律动与钢琴模型训练 | CPU 可做索引；LMD 26.7 MB / 1.56 GB；其余依版本 | 中高 | P2 | 购买样本不自动允许训练，按原作品和版本核，使用自采对照 |
| ChordVerse 华语语料、DCML Debussy/Bach/Choro、When in Rome、AugmentedNet | AGPL 与第三方来源；NC-SA 或逐作品条款；部分重复或缺和弦标签。 `docs/chord-stats-research.md:35`、`docs/chord-stats-research.md:41`、`docs/chord-stats-research.md:56` | 华语/古典/巴西风格覆盖，只有有效标签和净增量才入库 | CPU；约 27 KB / 16.6 MB / 389 首 / 2.4 MiB / 189 MiB / 16 MB | 中 | P2 | 不运行未授权的站点导入器；保留子集条款和去重索引 |
| CoCoPops、RWC 快照、CASD 原仓、tmc323 / fabianmoss、wayne391、Chord Melody、Cole Porter、OGCP、Bluegrass、VGMIDI | 数据条款待核或另有限制，部分已由 ChoCo 等覆盖、缺标签。 `docs/chord-stats-research.md:39`、`docs/chord-stats-research.md:46`、`docs/chord-stats-research.md:58` | 只在发现新曲目/新增准确标注时补齐风格；VGMIDI 倾向情感/MIDI 任务 | CPU；依上表来源约 41 KiB–695 MB，VGMIDI 200 标注文件；按包分别核 | 中高 | P2 | 按来源许可，勿扩展 OCR、歌词和录音权限 |
| PDMX 公版筛选、Ultimate Guitar / Chordify 等网站 | PDMX 要逐份核权利；原文禁止违反站点条款的抓取。 `docs/chord-assistant-roadmap.md:93`、`docs/chord-assistant-roadmap.md:96` | 公版谱补古典和复声部；站点抓取不进入候选 | PDMX 约 25 万份候选，离线标注可 CPU 流式读；包大小待核 | 高 | P2 | 明确公开许可与作品权利；站点条款约束仍适用 |

### A.4 逐篇台账补充

| 项目及用途 | 当时为什么没用与证据 | 预期收益 | 本机离线与体积 | 难度 | 优先级 | 权利与伦理 |
|---|---|---|---|---|---|---|
| ST-ITO / AFx-Rep | ST-ITO 源码许可与 AFx-Rep 检查点分开，后者未核。 `docs/research/papers-catalog.md:69` | 参考音色匹配优化接入现有混音建议 | 小片段离线优化候选，模型包待核 | 高 | P2 | 参考音频及检查点按各自条款 |
| Adaptive Filtering / Agentic Music Post-Production | 前者没有可打包的第三方实现；后者链接 HTTP 409。 `docs/research/papers-catalog.md:168`、`docs/research/papers-catalog.md:184` | 自研频域遮蔽辅助和混音任务编排 | DSP 可 CPU 0 权重；Agentic 原实现/体积未核 | 中高 | P2 | 参考论文做独立实现，用户确认后应用工程修改 |
| Explicit Tonal Tension / DiffMoog | 代码可按已核许可复用，完整生成或反演权重未核。 `docs/research/papers-catalog.md:290`、`docs/research/papers-catalog.md:410` | 为现有和弦排序加入张力条件，为 FourOsc 提供反推试验 | 规则和小 DSP 模型可 CPU；成品权重无已核大小 | 中高 | P2 | 自有合成器与获准参考曲，保留源码署名 |
| All-In-One 自动结构 | 源码许可已核，指定检查点和分离、注意力依赖须另核。 `docs/research/papers-catalog.md:324`、`docs/research/03-music-understanding-tempo-structure.md:33` | 从手工 Song Map 扩展至自动段落和拍点候选 | 可按分离及结构两阶段离线试验，算子和运行大小待核 | 高 | P1（检查点核实后） | 仅处理获准素材，和 SongFormer 比较，用置信度供确认 |

开放的 GRAFX、Beat This!、LAION-CLAP 指定检查点、Basic Pitch、DeepFilterNet、SwiftF0、Key Lime 等原本就可按其条款评估，取舍主要来自适用范围、精度、性能或工程量。Spleeter 和 Kim MelBand 的历史排除也有质量、任务范围和体积原因。纸面可运行性不代表本轮在 GTX 1060 上验证过。

## B. 功能差距审计

**状态口径。**「有」表示找到后端行为和日常操作入口，或该功能本身就在界面实现。「部分」表示支持范围有限或缺少完整入口。「无」表示在当前产品分派、状态、原生入口和 UI 中未发现端到端实现。无项引用已读的最接近入口。测试开关、浏览器模拟数据和第三方插件自带功能不计为宿主原生功能。命令通常从 `ui/src/store.ts:238` 发出，走 `src/WebHost.cpp:109` 附近桥接、`src/Session.cpp:1104` 附近的版本与事务检查、`src/Commands.cpp:71` 起的分派。协议用于补充确认，状态优先由源码决定。

**对照手册。** 下表缩写 Cb = Cubase Pro，Lg = Logic Pro，Lv = Ableton Live，Bw = Bitwig Studio，FL = FL Studio，S1 = Studio One，Rp = REAPER。按功能选代表做法，版本与版本档位会影响具体可用性。

- [Cubase Pro 操作手册](https://www.steinberg.help/api/khub/documents/O4PvzgK5U8lOyn4ANi_gKg/content) · [Cubase 工程备份选项](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/project_handling/project_handling_back_up_project_options_r.html)
- [Logic Pro Mac 用户指南](https://support.apple.com/guide/logicpro/welcome-lgcpe355f8be/mac) · [Logic Project Chooser](https://support.apple.com/guide/logicpro/create-projects-lgcpce0f09d9/mac)
- [Ableton Live 12 手册](https://www.ableton.com/en/live-manual/12/) · [文件和 Set 管理](https://www.ableton.com/en/live-manual/12/managing-files-and-sets/) · [录音与 Capture MIDI](https://www.ableton.com/en/live-manual/12/recording-new-clips/)
- [Bitwig 手册](https://www.bitwig.com/userguide/) · [Dashboard](https://www.bitwig.com/userguide/latest/the_dashboard/) · [多项目](https://www.bitwig.com/userguide/latest/working_with_multiple_projects/)
- [FL Studio Playlist](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/playlist.htm) · [Browser](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/browser.htm) · [工程文件与打包](https://www.image-line.com/fl-studio-learning-content/fl-studio-online-manual/html/fformats_project.htm) · [Edison](https://www.image-line.com/fl-studio-learning-content/fl-studio-online-manual/html/plugins/Edison.htm)
- [PreSonus Studio One 启动页](https://support.presonus.com/hc/en-us/articles/210050353-Studio-One-3-Start-Page) · [Studio One Pro 7 官方手册入口](https://support.presonus.com/hc/en-us/articles/8768283634317--8-Studio-One-Pro-7-Where-Can-I-Find-the-Studio-One-Pro-7-Manual)
- [REAPER 用户指南](https://www.reaper.fm/userguide.php) · [REAPER 在线手册](https://dlx.reaper.fm/userguide/html/)

### B.1 工程管理与 Hub

1. **决定存储根。** 默认是 Windows 文档目录下的 `AI for Music`。显式 `--workspace` 优先；文件布局符合 `<便携根>/app/AIForMusic.exe` 且有 `Start Music.vbs` 时采用便携根，设置目录可取同级 `Settings`。本审计检出的源码工作区没有可读的 `.runtime/recent.txt`，也未枚举到 `Projects` 子目录。实际部署根的上次工程无法据此确定。 `src/Main.cpp:34`、`src/Main.cpp:133`。
2. **决定首个打开对象。** UI 启动接受绝对 `.aimusic` 路径，或含 `project.aimusic` 的目录。显式启动请求先写入工作区的 `.runtime/recent.txt`，再构造 Session，避免先实例化旧工程插件。常规启动读取该文本的单一路径；路径缺失、无效或 `openProject` 抛标准异常时创建新工程，构造器吞掉该错误。空工程为 120 BPM，新建即落盘。正常 UI 在收到 session 后直接显示编曲台，恢复选择在工程界面弹出。 `src/Main.cpp:43`、`src/Main.cpp:159`、`src/Session.cpp:294`、`src/Session.cpp:345`、`ui/src/App.tsx:409`、`ui/src/App.tsx:427`。
3. **工程物理布局。** 新建默认是 `<workspace>/Projects/Untitled-<UUID 前 8 位>/`，其中 `project.aimusic` 是 JSON 清单，`session.tracktionedit` 是实际编辑状态，常规导入复制到 `Assets/`。可打开其他目录里的合法清单。手工保存把 edit 和清单各自用临时文件替换并写回最近路径。自动保存使用工程内 `.autosave/recovery.tracktionedit` 与 active 标记。 `src/Session.cpp:351`、`src/Session.cpp:364`、`src/Session.cpp:503`、`src/CommandsClips.cpp:233`、`src/ProjectRecovery.cpp:7`。
4. **并存与切换。** 普通 UI 每工作区持有一个进程锁。第二次启动转发请求到现有窗体，同一窗口切换当前工程；每个工程也独立锁住，防止另一实例同时写。一个 Session 持有单个活动 edit，无同窗标签、多工程并存或共享设备切换管理。新建或打开前完成录音并保存当前 edit；另存为复制并切换。不同工作区的实例锁键不同。 `src/Main.cpp:144`、`src/Main.cpp:208`、`src/Main.cpp:269`、`src/Session.cpp:345`、`src/Session.cpp:373`、`src/Commands.cpp:26`、`src/ProjectRecovery.cpp:9`。
5. **Hub 交付边界。** 首屏从“继续上次 / 最近 / 新建 / 打开”进入，保留文件关联直开。最近条目至少显示工程名、路径、时间、丢失/恢复状态，打开失败留在 Hub 并显示具体原因；模板和打包可接在同一入口。可先保持单活动工程。多工程标签涉及设备、插件池、工单、锁和恢复归属，适合后续独立实现。Bitwig 的 Dashboard 和项目标签支持这两个阶段的对照。 [Bitwig Dashboard](https://www.bitwig.com/userguide/latest/the_dashboard/) · [Bitwig 多项目](https://www.bitwig.com/userguide/latest/working_with_multiple_projects/)

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| 新建与命名 | 部分 | `src/Commands.cpp:142`、`src/Session.cpp:345`、`ui/src/components/TopBar.tsx:223` | Cb Hub、Lg Project Chooser 先选模板和位置 | 空白工程立即写到 Untitled；欠命名/位置选项 | P0 |
| 打开与文件关联启动 | 有 | `src/Main.cpp:43`、`src/Main.cpp:279`、`src/Session.cpp:364`、`ui/src/components/TopBar.tsx:18` | Cb、Bw、S1 启动页也提供文件入口 | 菜单打开与系统转发均有，启动错误需要易达的处理入口 | P0 |
| Hub / 首屏 | 无 | `src/Main.cpp:179`、`ui/src/App.tsx:396`、`ui/src/store.ts:596` | Bw Dashboard、Cb Hub、S1 Start Page | 无首次空白页、启动策略、模板卡、恢复/失效路径汇总 | P0 |
| 最近工程 | 部分 | `src/Session.cpp:300`、`src/Session.cpp:401`、`src/Session.cpp:520`、`ui/src/components/TopBar.tsx:222` | Bw、S1 最近项目列表 | 仅保存上一条路径，无 MRU、固定、失效状态和 Open Recent 菜单 | P0 |
| 多工程标签 | 无 | `src/Main.cpp:146`、`src/Main.cpp:279`、`src/Session.cpp:374` | Bw、Rp 项目标签并切换活动音频工程 | 工作区单活动项目；共享音频设备与引擎资源需定义 | P2 |
| 工程模板 | 无 | `src/Session.cpp:345`、`src/Commands.cpp:141`、`src/Presets.cpp:119` | Cb、Lg、Lv、Rp 模板 | 有设备/轨道预设；无整工程模板、模板创建与实例化 | P0 |
| 保存 / 另存为 | 有 | `src/Session.cpp:503`、`src/Commands.cpp:26`、`ui/src/components/TopBar.tsx:226` | Cb/Rp 保持副本位置和素材选项可见 | 复制完整目录并切换，缺预检/进度/失败回收 | P0 |
| 工程归档 / 收集素材 | 部分 | `src/CommandsClips.cpp:233`、`src/Commands.cpp:39`、`docs/bridge-protocol.md:622` | Lv Collect All and Save、Cb Backup Project、FL Zipped Loop Package | 缺外部引用清单、失联媒体重链、选择性收集、可校验归档 | P0 |
| 自动保存 / 恢复 | 有 | `src/Autosave.cpp:13`、`src/Autosave.cpp:56`、`src/ProjectRecovery.cpp:7`、`ui/src/components/Recovery.tsx:22` | Rp 多份备份、Lg 启动恢复 | 默认 120 秒、单快照，异常重启可选两版；无可浏览的历史版本 | P0 |

### B.2 编曲

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| 标记、拍号、区段定位 | 有 | `src/Commands.cpp:120`、`ui/src/components/Arranger.tsx:938` | Cb Marker，Rp Markers/Regions | 标记可操作，长工程还可补全列表搜索和导出联动 | P2 |
| 编曲轨 / 段落 / 播放顺序 | 有 | `src/Commands.cpp:111`、`src/Arrangement.cpp:577`、`ui/src/components/PlaybackOrders.tsx:55` | Cb Arranger Chain，S1 Arranger/Scratch Pads | 有段落操作与播放顺序，欠并排试排和跨工程复用 | P2 |
| 时间伸缩 | 有 | `src/Warp.cpp:135`、`src/CommandsClips.cpp:312`、`ui/src/components/Warp.tsx:86` | Lv Warp、Lg Flex Time | 波形锚点和节拍对齐已有；材料专用算法与批量编辑较少 | P1 |
| 折叠轨 | 有 | `src/Commands.cpp:89`、`ui/src/components/FolderControls.tsx:5`、`ui/src/components/Arranger.tsx:560` | Cb Folder，Lg Track Stack，Bw Group | 有文件夹折叠，可扩展全局显示场景 | P2 |
| 轨道文件夹 | 有 | `src/TrackFolders.cpp:128`、`src/Commands.cpp:89`、`ui/src/components/FolderControls.tsx:5` | Lg Folder/Summing Stacks 标签区分组织和汇流 | 复杂嵌套下可加强路由/折叠状态识别 | P2 |
| 轨道版本 | 有 | `src/TrackVersions.cpp:252`、`src/TrackVersions.cpp:261`、`ui/src/components/TrackVersions.tsx:115` | Cb Track Versions、Lg Track Alternatives | 有版本切换和片段复制；缺跨多轨的成组版本切换 | P2 |
| Clip Launcher / Follow | 有 | `src/Scenes.cpp:337`、`src/Scenes.cpp:374`、`ui/src/components/Scenes.tsx:81`、`ui/src/components/Scenes.tsx:151` | Lv Session、Bw Launcher 有队列状态和写回编曲 | 场景捕捉在编曲循环打开时受限，侧重启动捕捉 | P1 |
| 音频与 MIDI comping | 有 | `src/Commands.cpp:122`、`src/TakeComp.cpp:385`、`ui/src/components/Takes.tsx:49`、`ui/src/components/Takes.tsx:61` | Lg Quick Swipe Comping、Lv Take Lanes | 有录次、区段和试听；多轨联动选录次能力待补 | P1 |
| 交叉淡化 | 有 | `src/ClipFades.cpp:260`、`ui/src/components/Arranger.tsx:998` | Rp 自动交叉淡化、Cb Crossfade Editor | 两个相邻合法片段，可选等增益/等功率；三片叠加场景受限 | P2 |
| 网格与吸附 | 有 | `ui/src/components/Arranger.tsx:1240`、`ui/src/components/PianoRoll.tsx:189` | Cb Snap Modes、Lv 自适应网格 | 小节/1⁄4 至 1⁄32 与关闭；编曲缺完整相对/事件/瞬态网格策略 | P1 |
| 多选编辑 | 部分 | `ui/src/store.ts:229`、`ui/src/components/Arranger.tsx:865`、`src/CommandsClips.cpp:250`、`src/CommandsClips.cpp:273` | Rp Item grouping、Cb 批量编辑 | 支持框选、移动、复制、删除等；多选属性、批量事务和跨轨跟随不足 | P1 |
| 范围工具 | 部分 | `ui/src/components/TopBar.tsx:32`、`ui/src/components/Arranger.tsx:672`、`src/CommandsClips.cpp:169` | Cb Range Selection、Rp Razor Edits | 有循环/补录区间和范围切分后端；缺独立拖出跨轨时间范围并剪切、搬移、复制的工作流 | P1 |

### B.3 MIDI 编辑

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| 钢琴卷帘 | 有 | `ui/src/components/PianoRoll.tsx:87`、`src/CommandsClips.cpp:419` | FL Piano roll、Cb Key Editor | 已有音符、力度、音阶吸附与参考音符，可扩多轨同时编辑 | P2 |
| 鼓编辑器 | 有 | `ui/src/components/DrumSteps.tsx:75`、`ui/src/components/DrumSteps.tsx:105`、`src/Commands.cpp:116` | Cb Drum Editor / Drum Maps，FL Channel Rack | Pattern 鼓行和逐步属性已有；自定义鼓映射与普通鼓 MIDI 编辑可统一 | P1 |
| 乐谱 | 部分 | `ui/src/components/Score.tsx:262`、`ui/src/components/Score.tsx:379`、`ui/src/lib/scoreEdit.ts:1` | Lg Score、Cb Dorico 系列制谱 | 可编辑/导出当前片段；缺完整多轨排版、分谱与演奏量化工作流 | P1 |
| 步进 | 有 | `src/CommandsClips.cpp:436`、`ui/src/components/Steps.tsx:15`、`ui/src/components/DrumSteps.tsx:105` | FL Channel Rack、Lg Step Sequencer | 通用步进与鼓 Pattern 已有，可补外设步进与灵活长度 | P2 |
| 表情 / MPE | 部分 | `src/Commands.cpp:129`、`src/CommandsClips.cpp:399`、`src/CommandsClips.cpp:419`、`ui/src/components/Articulations.tsx:91` | Bw/Lv 逐音 MPE、Cb Note Expression | 有 articulation 与通道；未发现逐音 bend/pressure/timbre 存储、编辑与端到端分配 | P1 |
| CC 线 | 部分 | `src/MidiExchange.cpp:54`、`src/CommandsClips.cpp:115`、`src/CommandsClips.cpp:419`、`ui/src/components/PianoRoll.tsx:948` | Cb Controller Lanes、Lv Clip Envelopes | 有导入/导出和保留控制事件；当前卷帘的音符力度和轨道自动化不覆盖任意 CC 曲线 | P1 |
| 量化 / Groove | 有 | `src/Commands.cpp:81`、`src/Commands.cpp:115`、`ui/src/components/MidiTools.tsx:19` | Cb Quantize Panel、Lv Groove Pool | 可恢复时值并关联 Groove，补多轨同相及 MIDI 表情回归 | P2 |
| 逻辑编辑器 | 有 | `src/Commands.cpp:79`、`src/LogicalEditor.cpp:824`、`ui/src/components/LogicalEditor.tsx:28` | Cb Logical Editor / Project Logical Editor | 有 MIDI 条件、动作、预设；项目级跨轨与宏调度仍缺 | P2 |
| 和弦轨 / 和弦 Pads | 有 | `src/Commands.cpp:78`、`src/Commands.cpp:114`、`ui/src/components/Harmony.tsx:280`、`ui/src/components/ChordAssistant.tsx:214` | Cb Chord Track/Pads、S1 Chord Track | 人工/辅助和弦，缺离线音频和弦分析对齐及候选比较 | P1 |
| 琶音器 | 有 | `src/Commands.cpp:77`、`src/Arpeggiator.cpp:413`、`ui/src/components/MidiTools.tsx:19` | Lv Arpeggiator、Lg MIDI FX | 已有规则和打印入口，可扩成可编排的实时 MIDI FX 链 | P2 |

### B.4 音频编辑

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| Warp / 伸缩 | 有 | `src/Warp.cpp:147`、`src/Warp.cpp:165`、`ui/src/components/Warp.tsx:86` | Lv Warp 模式，Cb AudioWarp | 有手工标记和速度适配；重编鼓等素材的多算法 A/B 可扩 | P1 |
| 音高编辑 | 有 | `src/PitchEdits.cpp:195`、`src/PitchEdits.cpp:249`、`ui/src/components/PitchEditor.tsx:30` | Lg Flex Pitch、Cb VariAudio、S1 ARA | 可分析、分合音符、变调和离线缓存。复音质量和商用插件互通留待验证 | P1 |
| 切片 / 瞬态 | 有 | `src/Commands.cpp:104`、`src/CommandsClips.cpp:169`、`ui/src/components/TransientEditor.tsx:30` | Cb Hitpoints、Lv Slice to New MIDI Track、FL Slicex | 有瞬态预览/应用、切分和 Slice Pads；缺集中样本管理 | P2 |
| 淡入淡出 | 有 | `src/ClipFades.cpp:232`、`ui/src/components/Arranger.tsx:451`、`ui/src/components/AudioProcess.tsx:52` | Rp Item fades、Cb Fade Editor | 有曲线和边缘操作，批量与预设仍可提升 | P2 |
| Clip Gain / 增益包络 | 部分 | `src/ClipFades.cpp:254`、`ui/src/components/AudioProcess.tsx:21`、`ui/src/components/Arranger.tsx:627` | Rp Take Volume Envelope、Cb Event Volume Curves | 有片段定值、淡化与轨道包络；缺片段随动增益多点包络 | P1 |
| 反向 | 有 | `src/ClipFades.cpp:249`、`ui/src/components/AudioProcess.tsx:39` | Lv Clip Reverse、FL Edison | 有片段反向，组合处理的适用限制需要 UI 反馈 | P2 |
| 标准化 | 有 | `src/CommandsClips.cpp:390`、`src/ClipFades.cpp:177`、`ui/src/components/AudioProcess.tsx:39` | FL Edison、Rp Peak/LUFS Normalization | 片段峰值标准化已接通，缺响度标准化与批次 | P1 |
| 频谱编辑 | 无 | `src/BuiltinAnalysis.cpp:83`、`ui/src/components/BuiltinAnalysis.tsx:127`、`ui/src/components/TransientEditor.tsx:30` | Rp 频谱编辑、FL Edison 频谱视图和修复工具 | 有频谱显示和 EQ；无时频选择及局部修复 | P2 |
| 采样编辑器 | 部分 | `src/Commands.cpp:103`、`ui/src/components/Warp.tsx:30`、`ui/src/components/TransientEditor.tsx:30`、`ui/src/components/Sampler.tsx:18` | Cb Sample Editor、FL Edison | 波形处理分散在 Warp/瞬态/音高/采样器，缺统一样本精度选择、危险编辑预览与替换 | P1 |

### B.5 混音

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| 推子、声像、Mute/Solo | 有 | `src/Commands.cpp:301`、`src/Commands.cpp:412`、`ui/src/components/Controls.tsx:11`、`ui/src/components/Mixer.tsx:163` | Cb MixConsole、S1 Console | 已有混音控制，需围绕多轨联动继续做可用性 | P2 |
| 发送与回传 | 有 | `src/CommandsRouting.cpp:226`、`ui/src/components/Routing.tsx:111` | Cb FX Channels、Lv Return tracks | 路由可前/后推子，并独立自动化；增加调音台内批量路由效率 | P2 |
| 编组 / 总线 | 有 | `src/CommandsRouting.cpp:200`、`src/TrackFolders.cpp:128`、`ui/src/components/Routing.tsx:111` | Cb Group Tracks、Lg Summing Stack | 可用组总线；可补快速选路、总线折叠和显示关联 | P2 |
| VCA | 有 | `src/Commands.cpp:88`、`src/VcaControls.cpp:336`、`ui/src/components/VcaControls.tsx:22` | Cb VCA、S1 VCA Faders | 已有成员联动与后推子；可做编组操作体验与可视化 | P2 |
| 侧链 | 有 | `src/CommandsRouting.cpp:173`、`ui/src/components/Routing.tsx:44`、`docs/plugin-isolation.md:147` | Lv 设备内声源菜单、Cb MixConsole 侧链路由 | 配置可用，需在具体设备组合中验证兼容 | P1 |
| 插入槽 / 并联链 | 有 | `src/CommandsPlugins.cpp:134`、`src/CommandsPlugins.cpp:530`、`src/Commands.cpp:128`、`ui/src/components/Devices.tsx:364` | Lv Audio Effect Rack、Bw device chains | 有插入、移动、机架；可补跨轨复制链反馈 | P2 |
| 母带 | 部分 | `src/Commands.cpp:71`、`src/CommandsPlugins.cpp:50`、`ui/src/components/MixAssistant.tsx:1` | S1 Project Page、Cb Control Room 与响度管理 | 主总线和助手已有；无多首专辑编排、发行元数据、审核工作流 | P1 |
| 环绕 / Atmos | 无 | `src/CommandsRouting.cpp:200`、`src/ExportFormat.h:5`、`src/Jobs.cpp:238` | Lg Spatial Audio/Dolby Atmos、Cb Pro 多声道 | 缺对象、环绕声床/声像、解码监听与 ADM BWF | P2 |
| 自动化模式 | 有 | `src/CommandsAutomation.cpp:63`、`ui/src/components/AutomationMode.tsx:9` | Cb/S1 Touch/Latch/Write 的统一控制 | Off / Read / Touch / Latch / Write 存在 | P2 |
| 自动化录制 | 有 | `src/Commands.cpp:93`、`src/AutomationModes.cpp:24`、`src/Session.cpp:951`、`ui/src/components/Controls.tsx:11` | Cb Automation Panel，Rp trim/read 等 | 实时手势及模式实现可见，可扩预览、局部覆盖与跨轨管理 | P1 |
| 自动化曲线编辑 | 部分 | `ui/src/components/Arranger.tsx:622`、`src/CommandsAutomation.cpp:132` | Rp Envelope shapes、Lv Automation curves | 有点编辑/网格自由绘制；原生新增点曲率固定 0，缺曲率参数与把手 | P1 |
| PDC | 有 | `cmake/tracktion-dynamic-pdc.patch:1`、`tests/test_pdc.py:1`、`docs/latency-compensation.md:106` | Lv Delay Compensation、Cb Constrain Delay Compensation | 静态和动态交接均有；监听减延迟模式、跨设备和多插件覆盖仍可补 | P1 |

### B.6 录音

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| 输入监听 | 部分 | `src/CommandsRecording.cpp:322`、`src/CommandsRecording.cpp:505`、`ui/src/components/Inspector.tsx:138` | Lv In/Auto/Off、Cb 录音/监听独立 | 自动监听跟 arm，UI 以输入选择与 arm 为主，无独立三态 | P0 |
| 打点 / 区间补录 | 有 | `src/CommandsRecording.cpp:372`、`src/CommandsRecording.cpp:490`、`ui/src/components/TopBar.tsx:177` | Lv Punch In/Out、Rp Auto-punch | 区间、前后滚和预备可设置，可扩独立单端打点 | P1 |
| 循环录音 | 有 | `src/CommandsRecording.cpp:406`、`src/CommandsRecording.cpp:413`、`ui/src/components/TopBar.tsx:184` | Lg Take Folders、Lv Take Lanes | 音频分圈，MIDI 分圈或叠录，改进场景/multitrack 合成衔接 | P1 |
| 多轨录音 | 有 | `src/CommandsRecording.cpp:413`、`src/CommandsRecording.cpp:511`、`ui/src/components/TopBar.tsx:306` | Cb/Lg 多轨布防与输入路由 | 已录到布防目标；可增加成组 take 编辑与清晰输入状态 | P1 |
| 节拍器 / 预备拍 | 部分 | `src/Commands.cpp:205`、`src/CommandsRecording.cpp:490`、`ui/src/App.tsx:354` | Lv 通用 Count-In、Cb Click Pattern | 节拍器、重拍、耳返目标和 Punch 预备已有；常规起录独立 count-in 入口缺 | P1 |
| MIDI 回溯录音 | 有 | `src/MidiRecall.cpp:297`、`src/Commands.cpp:124`、`ui/src/components/MidiRecall.tsx:109` | Lv Capture MIDI、Cb Retrospective Record | 有预览/应用；可完善停录节拍推断和控制器表达保留 | P2 |
| 耳返 / Cue | 有 | `src/CueMix.cpp:878`、`src/CueMix.cpp:899`、`src/CueMix.cpp:1043`、`ui/src/components/Cues.tsx:187` | Cb Control Room Cue Sends | 有 Cue 总线、发送、主输出独听和节拍路由；外接设备实测仍有价值 | P1 |

### B.7 插件

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| 扫描 | 有 | `src/Commands.cpp:102`、`src/Jobs.cpp:30`、`ui/src/components/Browser.tsx:27` | Cb Plug-in Manager、S1 Plug-in Manager | 有目录和单项任务、结果与缓存；可补增量及手动重扫决策 | P1 |
| 格式 | 部分 | `src/PluginHost.cpp:1480`、`src/CommandsPlugins.cpp:92`、`docs/vst2-hosting.md:10` | Bw VST3/CLAP，Rp VST/CLAP 等 | Windows 原生 x64 VST2/VST3；CLAP 等无接入，32 位无桥接 | P2 |
| 黑名单 | 部分 | `src/Jobs.cpp:43`、`src/Jobs.cpp:46`、`src/CommandsPlugins.cpp:61`、`ui/src/components/PluginScanSettings.tsx:8` | Cb Blocklist、S1 扫描排除/重置 | 扫描失败/不支持有报告，未见失败自动加入持久拒绝清单或排除/恢复管理 | P1 |
| 隔离与恢复 | 有 | `src/CommandsPlugins.cpp:338`、`src/CommandsPlugins.cpp:373`、`src/PluginHost.cpp:1348`、`ui/src/components/PluginIsolation.tsx:17` | Bw 按插件/厂商/组的沙箱，Rp separate/dedicated process | 已有原进程、单独、厂商、轨道、共用；故障后 reload 及模式成本需按项目选择 | P1 |
| 预设浏览 | 有 | `src/Presets.cpp:389`、`ui/src/components/Presets.tsx:66`、`ui/src/components/Presets.tsx:107` | Cb MediaBay、Bw Pop-up Browser | 本地设备/链/轨道预设及收藏；第三方原生预设统一索引仍缺 | P1 |
| 插件延迟 | 有 | `ui/src/components/Devices.tsx:100`、`cmake/tracktion-dynamic-pdc.patch:1`、`docs/latency-compensation.md:140` | Cb 插件延迟显示和低延迟监听，Lv PDC | 延迟参与 PDC，自带动力设备有样本延迟读数；缺通用轨道/插件延迟视图及一键低延迟监听 | P1 |
| 多输出 | 有 | `src/CommandsRouting.cpp:171`、`src/CommandsInstrument.cpp:75`、`ui/src/components/InstrumentOutputs.tsx:10` | Cb Instrument Outputs、S1 multi-out | 多输出可显式启用，冻结及隔离组合需保留回归 | P1 |
| ARA | 部分 | `src/AraEdits.cpp:91`、`src/AraEdits.cpp:126`、`ui/src/components/AraEditor.tsx:15`、`THIRD_PARTY_NOTICES.md:67` | S1/Rp 在音频事件或 Item 中直接开启 ARA | ARA2 SDK、区域与文档状态已接入，参考插件有历史验收；本机商业 Auto-Tune/Melodyne ARA2 验收仍空缺 | P1 |

### B.8 自带乐器和效果

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| 合成器 | 有 | `src/CommandsPlugins.cpp:171`、`ui/src/components/Devices.tsx:364` | Lv Drift/Wavetable、Bw Polymer、FL Sytrus | FourOsc 已有，波表/FM/物理建模覆盖度较低 | P2 |
| 采样器 | 有 | `src/CommandsPlugins.cpp:178`、`src/Commands.cpp:118`、`ui/src/components/Sampler.tsx:18` | Lg Sampler/Quick Sampler、Lv Simpler/Sampler | 有采样、切片、包络和区域，缺大型库组织和成熟映射流程 | P1 |
| 鼓机 / 鼓架 | 有 | `src/CommandsPlugins.cpp:177`、`src/CommandsPlugins.cpp:179`、`ui/src/components/Sampler.tsx:162` | Lv Drum Rack、FL FPC | 已有鼓机、808/909、垫和输出，补样本库与打击映射 | P1 |
| 混响 | 有 | `src/CommandsPlugins.cpp:173`、`ui/src/components/Devices.tsx:364` | Lg Space Designer、Lv Hybrid Reverb | 基本算法混响；缺原生卷积 IR 工作流与素材库 | P2 |
| 延迟 | 有 | `src/CommandsPlugins.cpp:174`、`ui/src/components/Devices.tsx:364` | Lv Echo、Lg Delay Designer | 基本延迟；可扩多抽头及反馈链编辑 | P2 |
| 合唱 | 有 | `src/CommandsPlugins.cpp:176`、`ui/src/components/Devices.tsx:364` | Lv Chorus-Ensemble、Lg Chorus | 有合唱，欠多种声部拓扑 | P2 |
| 镶边 | 无 | `src/CommandsPlugins.cpp:171`、`src/BuiltinDynamics.cpp:125` | Lv Phaser-Flanger、FL Fruity Flanger | 自带设备没有专用镶边算法与面板 | P2 |
| EQ | 有 | `src/CommandsPlugins.cpp:172`、`src/BuiltinAnalysis.cpp:143`、`ui/src/components/BuiltinAnalysis.tsx:127` | Cb Frequency、Lg Channel EQ | 已有基础 EQ 与带频谱 EQ；可补动态频带编辑 | P2 |
| 压缩 | 有 | `src/CommandsPlugins.cpp:175`、`src/BuiltinDynamics.cpp:128` | Lv Compressor/Glue、Lg Compressor | 单段和多段已覆盖，更多拓扑是扩展 | P2 |
| 限制 | 有 | `src/BuiltinDynamics.cpp:125`、`src/BuiltinDynamics.cpp:167` | Lg Adaptive Limiter、Lv Limiter | 已有前瞻/真峰值，需和批量导出响度工作流连接 | P1 |
| 门限 | 有 | `src/BuiltinDynamics.cpp:126`、`src/BuiltinDynamics.cpp:169` | Cb Gate、Rp ReaGate | 有门控和侧链闪避，可扩频率键控体验 | P2 |
| 饱和 | 有 | `src/BuiltinDynamics.cpp:127`、`src/BuiltinDynamics.cpp:172` | Lv Saturator、FL Waveshaper | 有多种曲线/过采样；神经捕获可选扩展 | P2 |
| 多段 | 有 | `src/BuiltinDynamics.cpp:128`、`src/BuiltinDynamics.cpp:176` | Lv Multiband Dynamics、S1 Multiband Dynamics | 已有多段压缩/扩展，可补更多跨频联动 | P2 |
| 调制效果 / 参数调制 | 部分 | `src/Commands.cpp:127`、`src/Modulators.cpp:1597`、`ui/src/components/Modulators.tsx:104` | Bw 设备调制器、Lv Shaper/LFO | 已有参数调制和合唱，缺更完整的相位/镶边/颤音专用效果集合 | P2 |
| 音高修正 | 部分 | `src/PitchEdits.cpp:203`、`src/PitchEdits.cpp:249`、`ui/src/components/PitchEditor.tsx:30` | Lg Pitch Correction、Cb VariAudio、FL Newtone | 有离线半自动音高编辑；未见低延迟实时自动修正设备 | P1 |

### B.9 浏览器 / 素材管理

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| 采样库与索引 | 无 | `ui/src/components/Browser.tsx:69`、`ui/src/components/Browser.tsx:99`、`ui/src/components/Sampler.tsx:18` | FL Browser、Lv Places、Bw Samples | 有设备和预设浏览、外部音频导入；无扫描本地采样目录和持续索引 | P1 |
| 标签 | 部分 | `ui/src/components/Browser.tsx:109`、`ui/src/components/Presets.tsx:113` | Lv Tags、Bw 分类/标签 | 有类型/厂家分组，缺用户标签、BPM、调性、用途和多条件筛选 | P1 |
| 预听 | 部分 | `ui/src/components/Sampler.tsx:172`、`src/TakeComp.cpp:467`、`ui/src/components/Browser.tsx:69` | Lv 可同步预听，FL Browser 单击预听 | 有已载入的鼓垫/Take 试听；缺导入前文件试听、预听音量和同步 | P1 |
| 收藏 | 部分 | `src/Presets.cpp:389`、`ui/src/components/Presets.tsx:66` | Lv Collections、FL 星标 | 预设收藏可用；缺样本和通用集合 | P2 |
| 搜索 | 部分 | `ui/src/components/Browser.tsx:82`、`ui/src/components/Presets.tsx:113` | Bw 即时多条件过滤、Lv 浏览器搜索 | 有插件/预设搜索，缺文件、作者、BPM/调性和音频相似搜索 | P1 |
| 拖放 | 部分 | `ui/src/components/Arranger.tsx:1090`、`ui/src/components/Arranger.tsx:1112`、`src/CommandsClips.cpp:233` | FL Browser 到 Playlist/Channel Rack，Lv Browser 到轨道 | 外部音频/MIDI 拖放已接；处理 `files[0]`，缺采样库和批量拖入 | P1 |

### B.10 导出

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| 混音导出 | 有 | `src/Commands.cpp:102`、`src/Jobs.cpp:238`、`src/Jobs.cpp:255`、`ui/src/components/TopBar.tsx:232` | Cb Audio Mixdown、Rp Region Render Matrix | 可导出混音、区间/标记/播放顺序；混音单次限 600 秒，欠批量矩阵和完整导出预设 | P1 |
| 分轨导出 | 有 | `src/StemExport.cpp:10`、`src/StemExport.cpp:97`、`ui/src/components/StemExport.tsx:91` | S1 Export Stems、Rp 矩阵 | 有独立分轨工单和目录；可扩跨区段命名、组合和批处理 | P1 |
| 格式 / 参数 | 部分 | `src/ExportFormat.h:6`、`ui/src/components/StemExport.tsx:127` | Lv 可并导 PCM/MP3、Rp 多格式 | WAV 24/32 float、FLAC 24；缺 16 位交付、AIFF/MP3 等及抖动设置 | P1 |
| 响度标准 / 标准化 | 部分 | `src/BuiltinAnalysis.cpp:143`、`src/BuiltinDynamics.cpp:167`、`src/ExportFormat.h:6`、`src/Jobs.cpp:296` | Rp Render Normalize/Limit、Cb Loudness | 可测 LUFS/真峰值；缺导出闭环目标、复核和批量报告 | P1 |
| MIDI 导出 | 有 | `src/MidiExchange.cpp:70`、`src/MidiExchange.cpp:294`、`ui/src/components/FileExchange.tsx:107` | Cb/Lg 标准 MIDI 文件及范围选项 | 单/多轨标准 MIDI 可用；复杂逐音表情来回保真待做 | P1 |
| MusicXML | 有 | `ui/src/components/Score.tsx:379`、`ui/src/lib/musicxml.ts:7`、`src/WebHost.cpp:109` | Lg/Cb 乐谱交换 | 有当前片段 MusicXML；缺整工程和多声部分谱、往返导入对照 | P1 |

### B.11 硬件与控制器

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| MIDI Learn | 有 | `src/Commands.cpp:87`、`src/MidiMapping.cpp:426`、`ui/src/components/MidiMapping.tsx:136`、`docs/bridge-protocol.md:335` | Lv MIDI Map、Rp Learn | 有 Pickup、曲线、项目/全局映射；可拓冲突诊断和更多目标 | P2 |
| MCU | 有 | `src/MidiControllers.cpp:86`、`src/MidiControllers.cpp:261`、`ui/src/components/MidiControllers.tsx:29` | Lg/Cb MCU 控制面 | 有 bank、触摸、反馈等；真机覆盖按机型累积 | P1 |
| HUI | 无 | `src/MidiControllers.cpp:86`、`src/MidiControllers.cpp:261`、`ui/src/components/MidiControllers.tsx:29` | Lg HUI、Rp HUI 控制面 | MCU 实现不能代替 HUI 握手及状态映射 | P2 |
| 控制器模板 | 有 | `src/MidiControllers.cpp:359`、`ui/src/components/MidiControllers.tsx:42`、`docs/bridge-protocol.md:381` | Lg Controller Assignments、Bw Controller Scripts | 内置八旋钮/八推子；缺设备专用协议脚本和模板交换 | P2 |
| 音频设备设置 | 有 | `src/CommandsRecording.cpp:38`、`src/CommandsRecording.cpp:80`、`ui/src/components/AudioSettings.tsx:27` | Cb Studio Setup、Lg Audio Settings | 有设备、采样率、缓冲、测试音和原生面板；可加录音往返校准 | P1 |

### B.12 工作流

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| 快捷键自定义 | 无 | `ui/src/App.tsx:207`、`ui/src/App.tsx:248`、`ui/src/components/Settings.tsx:36` | Cb Key Commands、Lg Key Commands、Rp Actions | 固定键位与速查；缺冲突检测、绑定和导入/导出 | P1 |
| 工作流宏 | 部分 | `src/Commands.cpp:126`、`ui/src/components/TrackMacros.tsx:229`、`ui/src/App.tsx:248` | S1 Macro Toolbar、Rp Custom Actions | 有设备参数宏；缺编辑/录音动作串联、参数化执行与键位 | P2 |
| 撤销历史 | 部分 | `src/Commands.cpp:422`、`ui/src/components/TopBar.tsx:238` | Cb Edit History、Rp Undo History | 有撤销/重做和当前动作名，缺可浏览/跳转的历史列表 | P1 |
| 窗口布局 / 工作区 | 部分 | `src/Main.cpp:250`、`ui/src/App.tsx:414`、`ui/src/lib/layout.ts:15` | Cb Workspaces、Rp Screensets | 有窗体状态、停靠区边栏尺寸；缺命名布局、项目关联及快速切换 | P1 |
| 多显示器 | 部分 | `src/Main.cpp:247`、`src/Main.cpp:257`、`ui/src/App.tsx:437` | Lv Second Window、Cb 多窗口 | 窗体可跨屏并防离屏、有浮动设备，缺可拆出混音/编曲窗和多屏预设 | P2 |
| 主题 | 有 | `ui/src/App.tsx:397`、`ui/src/components/Settings.tsx:62`、`ui/src/components/Settings.tsx:82` | Rp 可换主题、Bw 配色 | 已有颜色预设和自定义，主题交换与无障碍可补 | P2 |
| 触控 | 部分 | `ui/src/components/TopBar.tsx:81`、`ui/src/styles.css:353`、`ui/src/styles.css:1121` | Lg iPad 触控设计、S1 Remote | Pointer 事件支持部分操作；缺专用手势、触控目标和设备验收 | P2 |
| 帮助 | 部分 | `ui/src/App.tsx:133`、`ui/src/App.tsx:222`、`ui/src/App.tsx:307` | Lv Info View/Help、FL 手册上下文 | 有提示和 F1 快捷键，缺可搜索功能帮助和按场景引导 | P2 |

### B.13 其他

| 功能 | 我们的状态 | 证据（文件:行） | 哪些宿主有、最好的做法 | 缺口描述 | 建议优先级 |
|---|---|---|---|---|---|
| 视频轨 / 音画同步 | 无 | `src/Commands.cpp:226`、`src/CommandsClips.cpp:233`、`ui/src/components/TopBar.tsx:229` | Cb Video Track、Lg Movie、Rp 视频 | 缺本地视频导入、帧时间码、同步预览与视频交付 | P2 |
| 调音器 | 无 | `src/BuiltinAnalysis.cpp:143`、`src/Commands.cpp:74`、`ui/src/components/BuiltinAnalysis.tsx:127` | Lv Tuner、Lg Tuner、Rp ReaTune | 离线音高分析存在；没有现场输入频率/cents 调音表 | P2 |
| 频谱 / 响度表 | 有 | `src/BuiltinAnalysis.cpp:143`、`src/CommandsPlugins.cpp:50`、`ui/src/components/BuiltinAnalysis.tsx:138` | Lg Multimeter、Cb SuperVision、Lv Spectrum | 有频谱、峰值保持、响度统计，可补历史比较与导出长图 | P2 |
| 云协作 | 无 | `src/Session.cpp:503`、`src/ControlServer.cpp:96`、`ui/src/components/TopBar.tsx:222` | FL Studio 与外部分享链路可作交付参考；多人写入需独立版本模型 | 当前工程和控制 API 均本地；无远端协作、版本冲突或成员管理 | P2 |
| 手机遥控 | 无 | `src/ControlServer.cpp:98`、`src/MidiControllers.cpp:86` | S1 Remote、Rp Web Interface | 本地控制桥与 MCU 已有，缺移动端 UI、配对与传输方案 | P2 |
| ReWire | 无 | `src/Commands.cpp:96`、`src/PluginHost.cpp:1480` | 旧版 Lv/Rp 有历史工作流；新做法用 Link 或 MIDI Clock | 无 ReWire 主/从设备。只在有具体遗留工程需求时重评 | P2 |
| Ableton Link 同步 | 无 | `src/Commands.cpp:146`、`src/Commands.cpp:190`、`src/CommandsRecording.cpp:38` | Lv 与 Bw Link；可参考节拍、相位、启动停止解耦 | 无 Link session/同网同步 UI；内部节拍和循环不提供同等功能 | P2 |
| MIDI 2.0 | 无 | `src/MidiControllers.cpp:261`、`src/MidiExchange.cpp:70`、`src/CommandsClips.cpp:419` | Lg 支持 MIDI 2.0 的模式可作对照 | 未见 UMP、MIDI-CI、协议协商与高分辨率事件模型 | P2 |

S1 的母带项目和移动遥控、Lv 的 Link 均按官方说明对照。 [Studio One Project](https://support.presonus.com/hc/en-us/articles/210044103-Studio-One-Do-I-have-to-mix-down-my-song-before-I-add-it-to-a-Project) · [Studio One Remote](https://support.presonus.com/hc/en-us/articles/360045543251-Studio-One-Remote-not-connecting-to-Studio-One) · [Ableton Link](https://www.ableton.com/en/live-manual/12/synchronizing-with-link-tempo-follower-and-midi/)

### B.14 已有但不完善

| 现有能力 | 已定位的限制或失败 | 建议优先级 |
|---|---|---|
| 启动与错误回收 | `src/Main.cpp:162` 在验证清单前先覆盖最近路径，`src/Session.cpp:300` 捕获启动打开错误后立刻调用新建，`src/Session.cpp:362` save 会再覆盖最近路径。比如近期工程临时离线或某些打开错误，启动完成后最近指针会变成新空工程。应保留失败项和错误说明 | P0 |
| 工程切换、退出与保存语义 | `src/Session.cpp:349`、`src/Session.cpp:378`、`src/Session.cpp:485` 会保存当前工程，`src/Main.cpp:239` 只在保存失败弹警告。缺明确的脏状态提示和「保存 / 放弃 / 取消」控制，用户需要能保留上次手工保存状态 | P0 |
| Save As 可移植性 | `src/Commands.cpp:39` 直接保存并复制目标目录，`src/Commands.cpp:48` 只重绑解析后仍在原目录内的素材，`src/Commands.cpp:59` 最后再保存。外部引用可能保留，复制或二次保存失败缺原子发布和显式失败回收。历史切换崩溃修复见 `.runtime/codex-briefs/saveas-crash.result.md:1`，本条是当前路径的独立限制 | P0 |
| 恢复版本有限 | `src/ProjectRecovery.cpp:7` 固定单一快照，要求 active 存在且时间戳同时晚于两个工程文件；`ui/src/components/Recovery.tsx:27` 提供恢复或使用保存版。若希望应对单快照损坏或误改，需要独立历史入口 | P0 |
| 录音监听与长工程导出 | `src/CommandsRecording.cpp:324` 设置自动监听，与布防绑定；常用三态缺入口。混音和 Cue 工单在 `src/Jobs.cpp:251`、`src/Jobs.cpp:266`、`src/Jobs.cpp:273` 限 600 秒，长演出或播客要切段 | P0 监听，P1 长导出 |
| 范围编辑、导入与剪辑参数 | `src/CommandsClips.cpp:169` 已有范围切分，`ui/src/components/TopBar.tsx:32` 工具栏无范围剪辑工具；`ui/src/components/Arranger.tsx:1112` 仅处理首个文件；`src/ClipFades.cpp:254` 是片段定值增益。可优先打通跨轨范围、批量拖入和片段多点增益 | P1 |
| 自动化曲率与 MIDI 表情 | `src/CommandsAutomation.cpp:139` 曲率硬编码 0；`ui/src/components/Arranger.tsx:634` 主要以格点采样自由绘制。普通 `midi.set_notes` 在 `src/CommandsClips.cpp:419`，底层存在 MPE source 和导出能力，例如 `src/Arpeggiator.cpp:287`、`src/Arpeggiator.cpp:313`；用户端仍缺任意 CC 和逐音编辑 | P1 |
| 启动量化与捕捉 | `ui/src/components/Scenes.tsx:162` 明示打开编曲循环时无法捕捉；`src/Scenes.cpp:349` 进入捕捉的后端。适合补循环切换验证和乐段重录的边界提示 | P1 |
| 插件失败与大工程隔离 | `src/Jobs.cpp:44` 持久化已知插件，失败条目仅进入工单结果；`src/PluginHost.cpp:1348` 故障状态报 automaticReload=false。历史本机 186 实例试跑最多 120 个独立进程后遇到 MMCSS 限制，112 实例通过并保留分组对照。应给高密度工程分组选择和明确的恢复预期。 `docs/plugin-isolation.md:202` | P1 |
| ARA 商用目标兼容性 | `src/AraEdits.cpp:126` 及编辑 UI 已接通，参考夹具有历史回归；本机安装目标只核到旧 Pro 的 ARA1，Auto-Tune/Melodyne ARA2 未验。用户自用决定不能替代二进制能力。 `THIRD_PARTY_NOTICES.md:67`、`docs/plugin-isolation.md:6` | P1 |
| PDC 组合与可观察性 | 动态过渡的历史失配已进入新交接方案，不能据旧表称仍失败。现有验证范围依赖固定托管设备/插件，真实驱动和特定商业插件尾部仍待测，总补偿/插件延迟显示欠缺。 `cmake/tracktion-dynamic-pdc.patch:1`、`docs/latency-compensation.md:106`、`docs/latency-compensation.md:135` | P1 |
| Stem 分离实际质量 | `src/StemSeparation.cpp:139` 和 UI 有本地四轨分离；历史 `docs/stem-separation.md:135` 明示自动化未覆盖真实歌曲/人工听感。最终提速合入的历史结果见 `.runtime/codex-briefs/stems-perf9.result.md:1`，快速与高质量的停播基线分别为 36.037、74.657 秒/音频分钟，工作集峰值 0.743、1.384 GiB。应以同一素材对比新模型的串音、速度、重建误差及 GPU 峰值 | P1 |
| 谱面交换与响度交付 | `ui/src/components/Score.tsx:379` 按当前片段保存 MusicXML，`src/ExportFormat.h:6` 仅规定格式参数。已有符号编辑和响度表，缺整工程乐谱导出及文件级响度/真峰值目标 | P1 |

## C. 汇总

### P0 · 优先解决日常工作流

- **启动 Hub、最近工程和新建模板｜Codex 后端与测试，Claude 界面。** 首屏应能继续上次工程、查看最近列表、选择模板或位置，并在工程失联时给出可处理的错误。
- **工程保存、恢复与素材归档｜Codex 后端与测试，Claude 界面。** 显式保存选择、历史快照和可校验归档能减少误覆盖、丢素材和迁移失败。
- **录音输入监听｜Codex 实时路径与测试，Claude 界面。** 将 In / Auto / Off 与录音布防分开，才能明确控制监听、耳返与录音。

### P1 · 补齐生产能力与高收益离线模型

- **范围编辑、多选、采样库和批量导入｜Claude 界面主做，Codex 负责素材索引与编辑事务。** 直接减少日常找素材、预听和跨轨剪辑的操作次数。
- **MIDI CC、逐音表情和自动化曲线｜Codex 数据模型与往返测试，Claude 编辑器。** 补齐可编辑控制事件、逐音表达和可调曲率。
- **导出与插件可靠性｜Codex 后端与回归，Claude 导出及诊断界面。** 优先处理长工程、响度交付、扫描黑名单，并补真实插件 ARA2 和 PDC 组合验收。
- **TheArtist、madmom / SheetSage2 与 hFT｜Codex 离线评测与部署，Claude 候选试听和结果预览。** 用同题对照衡量和弦排序、音频和弦/拍点识别和钢琴转录，保留现有规则和 Basic Pitch 作基线。
- **Apollo、Kim MelBand、FasTUSS 及授权明确的分离权重｜Codex 推理与资源测试，Claude 调用与 A/B 试听。** 以 SCNet 为基线增加有损修复、人声专用档或目标声源分离，FasTUSS 及权利未明的检查点先核版本和条款。
- **SongFormer / MuQ 与本地语义检索｜Codex 本地索引与模型测试，Claude 标记确认和搜索界面。** 自动分段可接 Song Map，语义标签和相似搜索可接采样库，先实测 6GB 显存下的离线预算。

### P2 · 按实际需求扩展

- **多工程标签、工作区、快捷键宏和外部同步｜Claude 交互，Codex 会话隔离与同步测试。** Hub 稳定后再扩展多工程、多屏工作流和 Ableton Link。
- **视频、Atmos、移动遥控、MIDI 2.0 与扩展设备｜Codex 引擎和协议验证，Claude 对应界面。** 按实际配乐、空间音频或硬件需求决定投入顺序。
- **MIDI2Score、MusicGen、7B 音频理解和获同意的换声｜Codex 许可与离线质量评估，Claude 可选工具界面。** 这些能力有专门用途，优先核实发行权利、声音同意及本机内存预算。
