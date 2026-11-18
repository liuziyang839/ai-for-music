# 和弦预测模型调研：离线商用 DAW 选型

**资料截点：2026 年 11 月 17 日。**

**结论：有专门为和弦续写、走向生成和旋律配和声训练的模型，也有成熟的商业功能；但本次未找到同时满足「适合现代流行和弦推荐、桌面 CPU 可交互运行、代码／权重／训练数据权利均可核验」的现成权重。** Hookpad Aria 是已产品化的例子；TheArtist 是目前最值得复现的公开研究之一，但其已发布权重明确限非商用。至于 GPT 和 Claude，**没有找到厂商披露它们专门接受过下一和弦预测训练的证据**；这不等于它们没见过乐理材料，也不等于它们不会给出有用建议。([arxiv.org](https://arxiv.org/html/2502.08122))

## 一、已核实：专用模型与相邻技术

先区分四个任务：**下一和弦预测**给已有走向排序；**走向生成**要处理多小节结构与和声节奏；**旋律配和声**还要满足旋律音、重拍和终止条件；**音频识别**是从录音还原已有和弦。给定和弦生成伴奏或音频，则是另一个方向。下表的「可本地」指有离线推理路径，不代表已实测 CPU 延迟；「未核」表示没有核实明确条款或数值，不等于禁止，也不等于许可。([arxiv.org](https://arxiv.org/html/2410.22046))

| 模型／任务 | 架构与训练数据 | 代码、权重、部署与质量 |
|---|---|---|
| **Hookpad Aria**：续写、填空、旋律↔和声 | 公开论文版本为 360M Anticipatory Transformer；Lakh MIDI 预训练，约 5 万份 TheoryTab 主旋律谱微调 | 在维护的 Hookpad 功能；未见 Aria 代码、权重或离线 SDK，条款不允许外部集成。论文报告 31.8 万次建议、7.4 万次被采纳，约 23%，不是受控准确率。([arxiv.org](https://arxiv.org/html/2502.08122)) |
| **TheArtist，arXiv 2605.04998 v4**：下一 token／走向 | 8 层相对注意力 Transformer，25.66M 参数；Chordonomicon（CC BY-NC 4.0）＋Billboard（CC0）预训练；爵士用 JHT、JazzStandards、Weimar、JAAH，条款不一 | 代码 MIT；六个原检查点及 `ft-pop80-v2` 已发布，权重 CC BY-NC 4.0。可离线，CPU 交互延迟未验证。2026-11-04 修订；见下文评测解读。([arxiv.org](https://arxiv.org/abs/2605.04998)) |
| **Chordonomicon 基线**：下一和弦 | RNN／GRU／LSTM，默认单层、隐藏维 256；约 66.6 万首众包走向，含段落标签 | Apache-2.0 代码，支持 CPU；文档列出 `best_LSTM_model.pth`，未独立核实可下载文件及单独权重许可；数据卡为 CC BY-NC 4.0。2026 年更新基准：严格匹配下 LSTM 最准，约 10–20 个和弦后上下文收益趋平。([github.com](https://github.com/spyroskantarelis/chordonomicon)) |
| **ChordGPT／MusicLang**：和弦续写 | `xiejoshua/chordgpt` 是 GPT-2 在 25% Chordonomicon 上微调；MusicLang 两个和弦模型为 GPT-2，6.82M／5.59M | Hugging Face 有模型条目；ChordGPT 精确参数、独立代码及权重条款未核，底层数据为 NC。MusicLang 的推理包为 GPL-3.0，和弦模型卡要求商用另谈，专用训练集未核；可本地，未见同口径质量基准。文本版不建模和声节奏；模型卡主要是 2024 年发布。([huggingface.co](https://huggingface.co/xiejoshua/chordgpt?utm_source=openai)) |
| **ReaLchords／ReaLJam**：实时旋律配和声 | 自回归 Transformer＋强化学习；前者用 HookTheory，后者另用 Nottingham、POP909 | 代码和 Hub 权重标 MIT；HookTheory 派生语料含 NC-SA，不能据此认定训练链已清权。公开本地运行及 ONNX／MLX 路径，有和声、多样性及即兴实验；不是任意桌面 CPU 的延迟保证。([github.com](https://github.com/lukewys/realchords-pytorch?utm_source=openai)) |
| **AccoMontage／2／3**：配和声与编配 | 1：乐句检索＋神经织体迁移；2：加和声模块，使用 Niko 派生的 5 千余走向；3：风格先验、自编码器与多轨编配，使用 Lakh／Slakh，POP909 用于整曲实验 | 三代代码均 MIT；1 有代码／演示，2 有运行所需二进制包，3 有检查点链接；权重及素材的独立商用权利未核。研究实现可本地搭建，未核统一参数量或 CPU 指标；2 的公开接口限 4/4 和 4／8 小节乐句。([github.com](https://github.com/zhaojw1998/AccoMontage)) |
| **SongDriver／BandNet／FIGARO**：伴奏或多轨生成 | SongDriver：Transformer 配和弦＋CRF 编配，含 àiSong 流行谱；BandNet：神经生成＋乐理规则，面向 Beatles 风格；FIGARO：44.6M Transformer＋可选 43.7M VQ-VAE，训练用 Lakh | SongDriver 代码与发布包标 MIT，含权重和数据，但其采集乐谱的权利未核；论文报告在其伴奏评测中优于基线。BandNet 是早期原型，未核可分发权重。FIGARO 代码 MIT、有权重，独立权重许可未核，可本地研究，质量指标衡量编配控制而非下一和弦。([huggingface.co](https://huggingface.co/karl-wang/SongDriver)) |
| **Stanford Anticipatory Music Transformer**：MIDI 补写 | 128M／360M／780M；小、中版用 Lakh，大版还用 MetaMIDI、FMA 及约 45 万首商业录音的转录 | **代码和公开权重确为 Apache-2.0**。Lakh 集合标 CC BY 4.0，但作者明确提示底层转录可能涉及第三方权利。可本地，官方示例偏 GPU；短片段伴奏有听评，不是和弦标签准确率。([openreview.net](https://openreview.net/pdf/d94bf6d7f75a438832ff37302b8782cb23ebacc3.pdf?utm_source=openai)) |
| **ChatMusician／MuPT／NotaGen**：符号音乐生成 | ChatMusician：Llama 2 7B＋约 40 亿 token MusicPile/ABC；MuPT：Llama 式 Transformer，v1 110M–1.3B，数百万 ABC 乐曲；NotaGen：双层级解码器 110M／244M／516M，160 万谱预训练、约 9 千首古典微调 | 均有公开权重；ChatMusician 卡标 MIT，仍需审 Llama 2 上游条款；MuPT 代码和所核权重标 Apache-2.0；NotaGen 代码和 Hub 标 MIT，有后续 X 版。均未核全量语料逐件授权。本地可部署，但不是几 MB 的交互模型；论文评的是 ABC 生成、控制或音乐性，不是现代流行下一和弦。([arxiv.org](https://arxiv.org/abs/2402.16153?utm_source=openai)) |
| **BachBot／DeepBach／Coconet**：四声部配和声 | 巴赫众赞歌；分别是双层 LSTM、分声部双向 LSTM＋采样、掩码卷积补全；不是流行和弦标签模型 | BachBot、DeepBach 代码 MIT，后者有预训练下载；Coconet 有 Magenta.js 浏览器检查点。旧研究／演示，能做本地原型；应单独核权重和数字谱版本，不能由作品年代推出文件许可。([mlmi.eng.cam.ac.uk](https://www.mlmi.eng.cam.ac.uk/files/liang_feynman_industry_day_poster.pdf?utm_source=openai)) |
| **Magenta Music Transformer／Improv RNN／MusicVAE** | 相对注意力钢琴 Transformer（JSB、Piano-e-Competition）；另有和弦条件 LSTM／VAE，输出旋律或多轨 | Music Transformer 展示了**给定和弦→演奏**；Improv RNN 有约 5.6 MB 公共包，官方称用数千 MIDI 预训练，另有 JS 本地路径。Apache-2.0 代码不替代检查点及训练素材审查；旧工具链，未见可比的下一和弦评测。([arxiv.org](https://arxiv.org/abs/1809.04281?utm_source=openai)) |
| **MusicGen／MusiConGen**：和弦条件音频 | EnCodec＋自回归 Transformer；MusicGen 用约 2 万小时协议授权音频，MusiConGen 加入明确和弦与节奏条件 | AudioCraft 代码 MIT，公开 MusicGen 权重 CC BY-NC 4.0；MusiConGen 发布检查点并沿用上游许可。可本地，偏 GPU；论文衡量音频质量与条件一致性，**不输出下一和弦**。([github.com](https://github.com/facebookresearch/audiocraft/blob/main/model_cards/MUSICGEN_MODEL_CARD.md?utm_source=openai)) |

**为什么不把 84% 写进产品指标？** TheArtist 的 Phase 0 流行测试为 top‑1 **84.21%**、top‑5 **97.09%**，但包括小节线、结束符及头部标签；流行测试目标只有 64% 是和弦 token。原 F1 下载权重实际上与 Phase 0 相同，不能套用论文最佳 epoch 的分数；要测爵士适配应取修正的 `ft-pop80-v2`。后续多风格研究也发现：去掉头部、给基线改用它熟悉的风格标签后，多数非巴赫类别的适配优势几乎消失。这些结果支持做可控的本地试验，不支持承诺“84% 的建议好听”。([arxiv.org](https://arxiv.org/html/2605.04998v4))

**商业竞品的公开证据。** [FL Studio](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/pianoroll_chordprogression.htm) 有生成与编辑工具；Scaler 3 公布按调性／音阶推荐及自动声部进行；Captain Chords Epic 公布热门走向预设和联动编配。三者的资料足以对标功能，不能据此断言用了神经网络。Lemonaide Seeds／Collab Club 明确称用合作制作人授权目录训练，未公开可分发权重；Staccato AI Instrument 明确生成 MIDI、提示在云端处理。未见这些产品公开可比较的预测准确率，或供第三方离线再分发的模型包。([image-line.com](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/pianoroll_chordprogression.htm?utm_source=openai))

### 音频识别：可以辅助制备语料，不等于获得语料权利

| 工具 | 已核实的差异与部署判断 |
|---|---|
| **BTC** | CQT＋双向 Transformer，有大小词表和公开检查点，可离线 CPU；原论文报告有竞争力的识别结果。代码 MIT，未见清楚的独立权重授权；训练标签来自 Isophonics／Robbie Williams／USPop2002，音频另从音乐服务取得。旧研究实现。([arxiv.org](https://arxiv.org/abs/1907.02698?utm_source=openai)) |
| **Chordino／madmom** | Chordino 是 CPU DSP：NNLS chroma＋和弦模板／时序解码，无神经权重；原插件 GPL，勿与包装器许可混淆。madmom 的 DeepChroma 可本地识别大／小三和弦，代码 BSD，模型／数据文件默认 CC BY-NC-SA 4.0。两者适合作基线，不宜把简单三和弦表现外推到复杂转位。([isophonics.net](https://isophonics.net/nnls-chroma?utm_source=openai)) |
| **Basic Pitch／SheetSage2** | Spotify Basic Pitch 是轻量多音高转 MIDI，公开模型随 Apache-2.0 软件提供，**输出音符，不输出和弦**；可接节拍对齐和规则标注。较新的 SheetSage2 可直接输出和弦、节拍和调性，但公开模型卡标 CC BY-NC 4.0，不是商用语料流水线的默认选项。([github.com](https://github.com/spotify/basic-pitch)) |

## 二、已核实：GPT、Claude 等到底会什么？

OpenAI 的 **GPT‑4o／GPT‑5** 系统卡和 Anthropic 的 **Claude** 透明度资料，没有披露和弦标注训练集、采样比例或下一和弦专门目标。**Gemini** 披露广泛的多模态预训练，包括音频；**Llama** 有公开技术报告，ChatMusician 是第三方对 Llama 2 的音乐专项训练，不能倒推基础模型也这么训。**Qwen** 有 Omni 音频训练与专门的 Qwen‑Music 歌曲生成报告，但后者不是通用 Qwen 的下一和弦训练证明。模型答对一道题，只能证明该版本在该输入上答对了。([cdn.openai.com](https://cdn.openai.com/gpt-4o-system-card.pdf?utm_source=openai))

| 评测 | 可用于决策的结果 |
|---|---|
| **MusicTheoryBench／ZIQI‑Eval** | 前者是大学乐理知识与推理；ChatMusician 零样本超过 Llama 2 和 GPT‑3.5，GPT‑4 用不同提示达到知识 **69.9**、推理 **39.5** 的各自峰值。后者是广域音乐问答，作者仓库其中一张表的 GPT‑4 作曲理论 **62.93%**、平均 **67.27%**；不是和弦续写命中率。([qmro.qmul.ac.uk](https://qmro.qmul.ac.uk/xmlui/bitstream/handle/123456789/97871/Benetos%20ChatMusician%20Understanding%20and%202024%20Accepted.pdf?isAllowed=y&sequence=2&utm_source=openai)) |
| **MuChoMusic／CMI‑Bench** | 前者是听音选择题，原论文 Qwen‑Audio **51.4%**，随机 **25%**；后者测音频指令和 MIR，11 个公开权重模型参测，任务包括调性、节拍及旋律提取，不是下一和弦榜，也不能把文中提到的 GPT‑4o／Gemini 当成实测成绩。([arxiv.org](https://arxiv.org/html/2408.01337)) |
| **ABC‑Eval／MSU‑Bench（2025）** | ABC‑Eval：GPT‑5 总均分 **55.02**，下一小节 **50.42%**，ABC 错误检测 Macro‑F1 **24.12**。MSU‑Bench 整谱 ABC 的「和弦与和声」分项：Gemini 2.5 Pro **38.67%**、ChatGPT‑5 **38.44%**、Claude Opus 4 和 Sonnet 4 均 **35.56%**。([arxiv.org](https://arxiv.org/html/2509.23350)) |
| **HMU‑Bench（2026）／SymBench 消歧** | HMU 的 ABC 和声题，GPT‑6 Astra **3.96/4**、Gemini 3.7 Flash **3.91/4**、Qwen 3.5 Omni Plus **2.72/4**；音频问答最高约 **1.33/4**，两部分题目不同，不能直接算模态降幅。能核实的 CodeSteer **SymBench** 是通用符号任务；乐谱推理应参考 **WildScore** 等，不混用。([arxiv.org](https://arxiv.org/html/2610.15773)) |

**已观察的错误与产品防线。** 评测记录了数错小节、漏检 ABC 错误、移调时错八度，以及把 *C7→Fm* 听成去往 F 大调。等音拼写与声部进行也应单独测：MIDI 音高相同不代表功能拼写正确，和弦名正确也不代表低音或各声部走得好。本次未找到覆盖所有厂商、能量化数拍、等音拼写和声部进行错误率的同一套测试。产品内应由解析器验每小节拍值、连音线和格式，由本地规则验拼写、转位及声部约束，而不是让另一个 LLM 判定可否写入工程。([arxiv.org](https://arxiv.org/html/2509.23350))

## 三、产品建议：规则保底，小模型排序

以下是**工程判断和粗估**，不是已测结果；人周假设已有规则引擎、MIDI 编辑和试听，不含法务谈判或大规模人工标注。

| 路线 | 建议、代价与预期 |
|---|---|
| **A．保留规则引擎** | **首发默认。** 约 **1–2 人周**补测试、排序与可解释标签。断网可用，结果可复现，可严格执行锁定和弦、调性和声部约束；不足是常见走向容易趋同，风格概率要手调。 |
| **B．自训小模型** | **最值得投入。** 先做带回退的 2–4 gram，再与 1–5M 参数小 Transformer 比较；INT8 权重约 **1–5 MB**，不含运行时。约 **2–4 人周**做首轮数据与 A/B，再 **4–8 人周**做跨平台和质量打磨。预期先改善流行走向的候选排序与多样性；授权数据稀薄的爵士、转调、复杂低音不保证胜过规则。 |
| **C．捆绑现成模型** | **暂不纳入发布计划。** 约 **1–2 人周**可做技术筛选，权利清理工期不可预估。TheArtist 权重明确 NC；MusicLang 可询价；AMT 是可审查的研究候选，但底层语料和体积不满足当前门槛。换成用户自行下载，也不应当作授权替代。([huggingface.co](https://huggingface.co/PearlLeeStudio/TheArtist-MusicTransformer-ft-pop80-v2)) |
| **D．可选云 LLM** | **只做解释／文字头脑风暴**，约 **2–4 人周**原型。用户主动开启，只传选中的和弦、调性和意图，默认不传完整工程或音频；断网不影响核心功能。需管理费用、延迟和数据保留。OpenAI API 与 Anthropic 商业产品默认不以输入输出训练模型，但**不训练不等于不留存**。([help.openai.com](https://help.openai.com/en/articles/7730893-data-controls-in-chatgpt?utm_source=openai)) |

**训练数据怎么起步。** 先用 [McGill Billboard](https://ddmal.ca/research/The_McGill_Billboard_Project_%28Chord_Analysis_Dataset%29/) 的 **CC0 标注**建流行基线，不把 CC0 延伸到原录音。ChoCo 按论文表 8 逐子库筛选 CC BY，保留原始来源和署名，不把整个汇编视作同一种许可。PDMX 只用逐件核查无冲突的公版谱，优先去重；它适合补充古典和声，不宜代替现代流行数据。缺口优先用委托创作、明确允许商用训练的 MIDI／录音填补。若用音频伪标注，分别核作品、录音、标注与识别器条款，抽查低置信样本、转位及节拍边界。**不要把“公开可下载”当作权利链。** ([ddmal.ca](https://ddmal.ca/research/The_McGill_Billboard_Project_%28Chord_Analysis_Dataset%29/?utm_source=openai))

**首个发布门槛。** 规则先生成合法候选，小模型按最近和弦、段落、调性及旋律重拍重排；规则仍负责拼写、转位、低音和可演奏性。按作品和近重复家族切分训练／测试，移调增强只放训练侧，另留有授权的风格盲测集。比较纯规则、规则＋n‑gram、规则＋Transformer：看**仅和弦** top‑k、盲听偏好、实际采纳率、约束违规率，以及目标 CPU 的 P95 延迟。**如果小模型没提高盲听偏好或采纳率，就不替换默认排序。** 对创作工具而言，用户愿意留下的第二或第三个选项，比猜中原曲唯一下一和弦更有价值。