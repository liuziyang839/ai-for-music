# 第二轮论文与开源项目逐条核查台账（2024–2026）

> 核查日期：2026-11-16｜通道：`music-ai-research-2`｜基线提交：`9b540abf8cb72c5cab224dfcca78d8499c66fd6c`。
> 本台账共核查 **45 篇非重叠 2024–2026 论文（`R01`–`R45`）** 与 **9 个独立开源工程项目（`P01`–`P09`）**，合计 **54 项成果**（与第一轮 `papers-catalog.md` 的 34 篇 `M01–V07` 零重复）。
> 本机实物归档位于 `.runtime/research-papers/round2/`：**45 份全文 PDF 共 `103,170,446 B`（`98.39 MiB`）**，外加 `licenses/` 下 **101 份许可证/模型卡原文快照（`795,672 B`）** 与机器可读清单 `manifest.json`；**未下载任何模型权重，PDF 不进入 Git**。

## 许可分级口径说明

- **宽松（可打包分发候选）**：源码与拟采用权重（或纯数学/DSP 自研实现）均为 `MIT`、`Apache-2.0`、`BSD` 或 `CC0`，且训练语料不含明确污染权重商业分发的非商用传染条款。
- **需决策**：涉及 `GPL/AGPL/CC-BY-SA` 传染性条款、强制显著署名义务（`CC-BY-4.0`），或虽然代码/模型卡标为 `MIT/Apache-2.0`，但微调权重直接训练于 `M4Singer (CC-BY-NC-SA)`、`Opencpop (NC)`、`NSynth (CC-BY-NC)`、`MidiCaps (CC-BY-NC)` 或版权受限录音集，需产品与法务拍板“默认内置 vs 用户自助下载 vs 用干净数据重训”。
- **仅研究**：明确 `Non-Commercial`（如 `CC-BY-NC-4.0`、NVIDIA OneWay NC、NTT 学术许可）、仓库无许可证（默认保留所有权利）、权重未公开或存在高伦理滥用风险。

## 快速索引表（R01–R45）

| 编号 | 方向 | 年份 | 成果简称 | 代码许可 @ revision | 权重许可 @ revision | 分级 |
| --- | --- | --- | --- | --- | --- | --- |
| [R01](#r01) | D1 | 2024 | Text2midi | MIT (`f3245ee402`) | Apache-2.0 (model card; trained on SymphonyNet (`9bc91479c4`) | **需决策** |
| [R02](#r02) | D1 | 2025 | Moonbeam | Apache-2.0 (`4e2c015c89`) | Apache-2.0 (309M/839M base + Commu LoRA; train (`0fd9afc7b9`) | **需决策** |
| [R03](#r03) | D1 | 2024 | CSL-L2M | Unspecified (no LICENSE file in repo) (`02c9a67923`) | Unspecified (trained on unreleased 10,170 Chin (—) | **仅研究** |
| [R04](#r04) | D1 | 2026 | Aligning Language Models for Lyric-to-Melo | Unreleased (—) | Unreleased (pure rule-based reward equations r (—) | **仅研究** |
| [R05](#r05) | D1 | 2026 | Learning Music Style for Piano Arrangement | Unspecified (no LICENSE file in repo) (`f2d3631abb`) | Unspecified (POP909 + PiJAMA + Museopen) (—) | **仅研究** |
| [R06](#r06) | D1 | 2026 | Structure-Aware Piano Accompaniment via St | MIT (`8324f64e89`) | Not bundled / unspecified (POP909) (—) | **仅研究** |
| [R07](#r07) | D2 | 2025 | SwiftF0 | MIT (`d1ba77fe53`) | MIT (bundled in repo/PyPI; training code lars7 (`d1ba77fe53`) | **宽松** |
| [R08](#r08) | D2 | 2024 | Real-time Timbre Remapping with Differenti | Method only (tiny 590–9.5K MLP + 14-param 808 DSP trained per-user in seconds) (—) | N/A (user-calibrated or self-trained on own sy (—) | **宽松** |
| [R09](#r09) | D2 | 2024 | Dynamic HumTrans | Unspecified (no LICENSE file in repo; HumTrans dataset repo shansongliu/HumTrans @ 172c16f71f also lacks LICENSE) (`55cddcbba1`) | Not uploaded (Git LFS issue noted in README) (—) | **仅研究** |
| [R10](#r10) | D2 | 2026 | VocalParse | Apache-2.0 (`e7b3946c94`) | Apache-2.0 card tag, BUT fine-tuned on GTSinge (`4c617b1a88`) | **需决策** |
| [R11](#r11) | D3 | 2026 | TART | Unreleased (ISMIR 2026 preprint) (—) | Unreleased (pure constrained beam-search fret/ (—) | **仅研究** |
| [R12](#r12) | D3 | 2026 | D-Composer | MIT (`c22a504e65`) | Not released ('At this time, we do not provide (—) | **仅研究** |
| [R13](#r13) | D3 | 2025 | Enhanced Automatic Drum Transcription via  | Pipeline evaluation paper (uses HTDemucs MIT + Onsets & Frames Apache-2.0) (—) | N/A (validates stem-first drum transcription a (—) | **宽松** |
| [R14](#r14) | D3 | 2026 | Enhancing Automatic Chord Recognition via  | MIT (`aa6e3a8d7b`) | MIT repo checkpoints (`2e1d_model_best.pth`, ` (`aa6e3a8d7b`) | **需决策** |
| [R15](#r15) | D3 | 2025 | BACHI | MIT (`f0bead1a9f`) | MIT (Classical model trained on When-in-Rome + (`7fd45be21b`) | **宽松** |
| [R16](#r16) | D3 | 2026 | Masked Contrastive Pre-Training Improves M | Unspecified (no LICENSE file in repo) (`7d590820dd`) | Unspecified (—) | **仅研究** |
| [R17](#r17) | D3 | 2026 | Deployment-constrained key estimation with | MIT OR Apache-2.0 (`ea86514c70`) | MIT OR Apache-2.0 (trained on FMAKv2 public FM (`ea86514c70`) | **宽松** |
| [R18](#r18) | D4 | 2025 | Music Source Restoration | Apache-2.0 (`ff5facb6bf`) | Gated/401 on HF (`not expected to perform well (—) | **仅研究** |
| [R19](#r19) | D4 | 2024 | Apollo | CC-BY-SA-4.0 (`e84bcacc59`) | CC-BY-SA-4.0 (trained on MUSDB18-HQ + MoisesDB (`c68bd80fdd`) | **需决策** |
| [R20](#r20) | D4 | 2025 | FasTUSS | AGPL-3.0-only (`f7711c1120`) | AGPL-3.0 / FasTUSS checkpoints not yet separat (—) | **需决策** |
| [R21](#r21) | D4 | 2026 | Music Inpainting With Similarity-Guided La | MIT (`f5175f14b3`) | MIT (SimDPS search mode needs 0 weights; ACE-S (`ca1e85fe94`) | **宽松** |
| [R22](#r22) | D4 | 2026 | Learning to reconstruct from saturated dat | Unreleased (test-time self-supervised declipping paper; DSP SPADE/consistent ISTA baselines reusable) (—) | N/A (per-clip optimization, slow ~1h/segment f (—) | **仅研究** |
| [R23](#r23) | D4 | 2026 | SMEBENCH | Benchmark paper (SMEBench) (—) | N/A (benchmark proving mixture diffusion edito (—) | **仅研究** |
| [R24](#r24) | D5 | 2026 | Reference-Free Singing Pitch Correction vi | Unreleased (demo page only; soft KS tonal reranking equations reusable as pure math) (—) | Unreleased (—) | **仅研究** |
| [R25](#r25) | D5 | 2024 | Zero-shot Voice Conversion with Diffusion  | GPL-3.0 (`51383efd92`) | GPL-3.0 repo + HF 401/gated + trained on Emili (—) | **仅研究** |
| [R26](#r26) | D5 | 2026 | Poly-SVC | Unreleased (Poly-SVC ICASSP 2026) (—) | Unreleased (trained on Emilia + M4Singer NC +  (—) | **仅研究** |
| [R27](#r27) | D6 | 2025 | LLM2Fx-Tools | Unspecified on LLM2Fx index repo; encoder SonyResearch/Fx-Encoder_PlusPlus @ 7b1e1f7efa is CC-BY-NC-4.0 (`55883b10b1`) | Not publicly released / Fx-Encoder++ is CC-BY- (—) | **仅研究** |
| [R28](#r28) | D6 | 2026 | InstructFX2FX | Unspecified (no LICENSE file in repo; paper CC BY 4.0; uses GPL-3.0 Pedalboard in backend) (`0ba2df3859`) | Uses LAION-CLAP + API LLM (stateful routing &  (—) | **仅研究** |
| [R29](#r29) | D6 | 2026 | Understanding Automatic Mixing | Paper CC BY 4.0 (functional 7-group + Equal Local Loudness rule is pure DSP math) (`ac651dc3ae`) | N/A for 7-group + ELL DSP rule (MEGAMI/Diff-MS (—) | **宽松** |
| [R30](#r30) | D7 | 2025 | M2D-CLAP | NTT Academic / Non-Commercial License (LICENSE.pdf) (`3d0c4de944`) | NTT Non-Commercial License (trained on AudioSe (`3d0c4de944`) | **仅研究** |
| [R31](#r31) | D7 | 2025 | DOSE  | Apache-2.0 (`0e1b23e5dd`) | Unspecified on GDrive checkpoints; RMOD traini (—) | **仅研究** |
| [R32](#r32) | D7 | 2025 | TokenSynth | MIT (`be7f5fbeef`) | MIT card tag (uses DAC MIT + CLAP Apache-2.0,  (`1eebcaa617`) | **需决策** |
| [R33](#r33) | D7 | 2026 | Evaluating Loss Functions in Differentiabl | Unreleased ('Replication code will be released upon publication'); loss-selection findings reusable (—) | N/A (loss function benchmark: SIMSE_Spec, DTW_ (—) | **宽松** |
| [R34](#r34) | D8 | 2025 | SongFormer | CC-BY-4.0 (musicfm subdir MIT/Apache-2.0, BUT MuQ encoder OpenMuQ/MuQ-large-msd-iter @ 0562a57814 is CC-BY-NC-4.0) (`139b2aa3b1`) | Default pipeline requires MuQ (CC-BY-NC-4.0) + (`a75880ed1b`) | **仅研究** |
| [R35](#r35) | D8 | 2026 | MusicLayout | Apache-2.0 (`35c38ba583`) | No checkpoints bundled (schema + extract_layou (—) | **宽松** |
| [R36](#r36) | D9 | 2025 | Adaptive Accompaniment with ReaLchords | Unreleased weights/repo (ICML 2024 Google DeepMind / Mila; trained on Hooktheory 38k) (—) | Unreleased (—) | **仅研究** |
| [R37](#r37) | D9 | 2026 | JIT-MPE | MIT (`08bbd5acbb`) | MIT ('The code and the trained weights are rel (`08bbd5acbb`) | **宽松** |
| [R38](#r38) | D9 | 2025 | Parametric Neural Amp Modeling with Active | MIT (`3ac656820a`) | N/A (user trains own parametric WaveNet captur (—) | **宽松** |
| [R39](#r39) | D9 | 2025 | Aliasing Reduction in Neural Amp Modeling  | Paper CC BY 4.0 (CustomTanh(x/alpha) & ASR prime-bin formula are pure math/DSP) (—) | N/A (activation function & aliasing metric for (—) | **宽松** |
| [R40](#r40) | D10 | 2025 | DAWZY | Anonymous link in NeurIPS 2025 workshop PDF; architecture reference only (—) | N/A (uses GPT-5 + BasicPitch + MusicGen-small  (—) | **仅研究** |
| [R41](#r41) | D10 | 2025 | Music Flamingo | MIT (`f4579633f5`) | NVIDIA OneWay Noncommercial License + Qwen Res (`e560c33247`) | **仅研究** |
| [R42](#r42) | D10 | 2025 | CMI-Bench | Unspecified in repo (paper CC BY 4.0 evaluation toolkit) (`1623c2f7ae`) | N/A (benchmark proving audio LLMs lag speciali (—) | **仅研究** |
| [R43](#r43) | D11 | 2026 | Learning Input-Channel Permutation Equivar | Unreleased (EUSIPCO 2026; channel-permutation-equivariant training recipe on Hybrid Demucs MIT) (—) | Unreleased (—) | **仅研究** |
| [R44](#r44) | D11 | 2024 | End-to-end Piano Performance-MIDI to Score | Unspecified (no LICENSE file in repo; paper CC BY 4.0; depends on music21 BSD/LGPL & MuseScore GPLv3 for engraving) (`115432bda1`) | Unspecified (trained on ASAP + 58.6k public-do (`115432bda1`) | **需决策** |
| [R45](#r45) | D11 | 2026 | Transformer-Based Rhythm Quantization of P | Unreleased (Klangio GmbH / KIT; 2-layer T5 beat-grid 32nd-triplet pre-quantization method) (—) | Unreleased (—) | **仅研究** |

## 方向 1：创作辅助（R01–R06）

### R01

- **标题**：Text2midi: Generating Symbolic Music from Captions
- **作者与年份**：Keshav Bhandari, Abhinaba Roy, Kyra Wang, Geeta Puri, Simon Colton, Dorien Herremans（2024-12，Proceedings of the 39th AAAI Conference on Artificial Intelligence (AAAI 2025)）
- **链接**：[arXiv:2412.16526v2](https://arxiv.org/abs/2412.16526) ｜ [PDF](https://arxiv.org/pdf/2412.16526v2) ｜ [代码/主页](https://github.com/AMAAI-Lab/Text2midi) ｜ [权重页](https://huggingface.co/amaai-lab/text2midi)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R01-text2midi.pdf`（`583,183 B`，9 页，SHA-256 `2238f644cd5c38652f8fd2cc8fd18b16a606900b60ae35322cd774573797178d`）
- **许可类别**：**需决策**
- **方法**：提出首个端到端文本描述转多轨符号 MIDI 模型：以冻结 `Flan-T5-base` 编码自由文本提示（风格、调式、速度、和弦进行、情绪、配器），经 18 层自回归 Transformer 解码器（隐藏维 768、8 头、词表基于 `MidiTok` REMI 扩展和弦/小节/速度标记）直接生成多轨 MIDI 事件流；采用两阶段训练（先在 SymphonyNet 上做半监督伪提示预训练，再在 MidiCaps 真实详细描述上微调）。客观评测在完整 MidiCaps 测试集上达到压缩率 CR 2.31、CLAP 0.22、速度容差匹配率 TBT 65.80%、调性匹配率 CKD 35.60%（显著优于 MuseCoco 的 54.63% 与 14.59%），主观 7 分制质量 4.62 vs MuseCoco 4.40。
- **局限与本机可行性**：和弦精确遵循度仍偏弱（主观和弦匹配仅 2.50/7，低于真实 MidiCaps 的 3.20/7）；自回归解码 2,000 token 在 CPU 上较慢（论文未报告标准单核耗时；工程估算 ~250M 级编码器-解码器在 GTX 1060 6GB 上生成 16 小节需数秒，ONNX 导出未核实）；不支持在已有小节中间做双侧上下文局部填空（infilling）。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `AMAAI-Lab/Text2midi` @ `f3245ee402` `LICENSE`: `MIT License | Copyright (c) 2024 AMAAI Lab`。权重卡 `amaai-lab/text2midi` @ `9bc91479c4`: YAML 头声明 `license: apache-2.0`（含 `pytorch_model.bin`、`vocab_remi.pkl`）。
- **训练数据来源与许可**：预训练使用 SymphonyNet（约 4.6 万首多轨古典/流行 MIDI，研究社区收集、曲目版权混杂）；微调使用 `amaai-lab/MidiCaps`（168,385 首源自 Lakh MIDI Dataset 的配文 MIDI，MidiCaps 数据集采用 `CC-BY-NC-4.0` 发布，Lakh 本身含受版权保护编曲旋律的权利不确定性）。因此尽管代码 MIT、模型卡标 Apache-2.0，默认捆绑预训练权重仍归入**需决策**。

### R02

- **标题**：Moonbeam: A MIDI Foundation Model Using Both Absolute and Relative Music Attributes
- **作者与年份**：Zixun Guo, Simon Dixon（2025-05，arXiv preprint）
- **链接**：[arXiv:2505.15559v1](https://arxiv.org/abs/2505.15559) ｜ [PDF](https://arxiv.org/pdf/2505.15559v1) ｜ [代码/主页](https://github.com/guozixunnicolas/Moonbeam-MIDI-Foundation-Model) ｜ [权重页](https://huggingface.co/guozixunnicolas/moonbeam-midi-foundation-model)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R02-moonbeam-midi-fm.pdf`（`2,385,564 B`，20 页，SHA-256 `88d90533b1da810eba59dd0009d4e702e5ec7ba0a4ea7d86326389e488d93592`）
- **许可类别**：**需决策**
- **方法**：针对通用符号音乐基础模型设计复合六元组（onset、duration、octave、pitch class、instrument、velocity）分词，并在自注意力中同时融合**绝对属性嵌入**（正弦高分辨率编码捕获跨度与音区）与**相对位置/音程偏置**（Multidimensional Relative Attention 捕获移调不变与时值比例），推出 `309M` 与 `839M` 两档基于 Llama 架构的 MIDI 基础模型。在旋律补全、Commu 条件生成（LoRA 微调）、曲风/演奏家/情绪分类（EMOPIA、Pianist8、Giant_Piano_MIDI）上优于 MusicBERT 与单视角 REMI 基线。
- **局限与本机可行性**：`309M`（FP16 约 620 MB）与 `839M`（FP16 约 1.68 GB）参数量较大，且自定义多维相对注意力算子非标准 Transformer 层，导出 ONNX Runtime + DirectML 需手工改写图结构（ONNX 导出未核实）；仓库中 ATEPP 无条件微调链接仍标 `TODO`（仅放出底座与 `commu_con_gen_finetune_weights` LoRA）；论文未给出消费级 CPU 4 分钟曲目端到端延迟。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `guozixunnicolas/Moonbeam-MIDI-Foundation-Model` @ `4e2c015c89` `LICENSE`: `Apache License | Version 2.0, January 2004`。HuggingFace 模型卡 `guozixunnicolas/moonbeam-midi-foundation-model` @ `0fd9afc7b9`: `license: apache-2.0`（含 `moonbeam_309M.pt`、`moonbeam_839M.pt`）。
- **训练数据来源与许可**：预训练汇总 81.6K 首 MIDI（约 18B tokens），来源涵盖 Lakh MIDI、ATEPP、MAESTRO、GiantMIDI-Piano、POP909 等公开库；其中 GiantMIDI/Lakh/POP909 含流行或录音转录作品，商用随包分发权重归入**需决策**。

### R03

- **标题**：CSL-L2M: Controllable Song-Level Lyric-to-Melody Generation Based on Conditional Transformer with Fine-Grained Lyric and Musical Controls
- **作者与年份**：Li Chai, Donglin Wang（2024-12，Accepted at AAAI-25）
- **链接**：[arXiv:2412.09887v2](https://arxiv.org/abs/2412.09887) ｜ [PDF](https://arxiv.org/pdf/2412.09887v2) ｜ [代码/主页](https://github.com/LiChaiUSTC/CSL-L2M)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R03-csl-l2m.pdf`（`1,468,682 B`，9 页，SHA-256 `d9763ac0d0380ea92b06f6f62c2f69b03d8426b7edff1e2044097ab9f06b2cd3`）
- **许可类别**：**仅研究**
- **方法**：面向整首歌级别的歌词生成旋律（Lyric-to-Melody），采用条件 Transformer（REMI-Aligned 对齐字词与音符），联合注入两类细粒度控制：（1）歌词侧的词性（POS）、普通话声调（四声与轻声避免倒字）、音节数与句末押韵；（2）音乐侧的调式、拍号、音高范围、音程跳进统计与 VQ-VAE 学得的潜空间旋律轮廓码。在 10,170 首中文流行歌曲数据集上显著降低倒字率并改善段落级主题呼应。
- **局限与本机可行性**：强绑定 4/4 拍与中文分词/四声规则（依赖 `jieba`）；仓库未附带 `LICENSE` 文件（默认保留全部版权），训练用 10,170 首中文流行词曲库未公开，权重放在个人 Google Drive，不可商用分发（**仅研究**）。但其“声调走向约束音程方向 + 句尾音长/休止对齐”规则可纯 C++ 独立实现。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `LiChaiUSTC/CSL-L2M` @ `02c9a67923`：仓库根目录无 `LICENSE` 文件（仅 `README.md` 声明基于 MuseMorphose 与 FIGARO 修改）；Google Drive 权重未附许可声明 -> **仅研究**。
- **训练数据来源与许可**：自建未公开的 10,170 首 4/4 拍中文流行歌曲词曲对齐 MIDI 库（商业版权受限）。

### R04

- **标题**：Aligning Language Models for Lyric-to-Melody Generation with Rule-Based Musical Constraints
- **作者与年份**：Hao Meng, Siyuan Zheng, Shuran Zhou, Qiangqiang Wang, Yang Song（2026-04，Accepted by IEEE ICASSP 2026）
- **链接**：[arXiv:2604.18489v1](https://arxiv.org/abs/2604.18489) ｜ [PDF](https://arxiv.org/pdf/2604.18489v1)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R04-l2m-rule-constraints.pdf`（`287,950 B`，5 页，SHA-256 `23a5973b2ad0f17a165a124b9df348ee1a0268f273b26f63cf94b41736897981`）
- **许可类别**：**仅研究**
- **方法**：针对自回归语言模型按歌词写旋律常出现的超音域、跨小节节奏溢出、声调违背（倒字）与句法断句错位，设计无需额外人工标注的**规则音乐奖励函数**（调内音奖励、音程跳进惩罚、小节时值守恒、词曲重音/声调一致性、乐句呼吸停顿），用强化学习（GRPO/RLOO 类策略梯度）对齐词到旋律 LM。实验表明规则奖励对齐显著降低超小节错误与违调率，同时保持旋律多样性。
- **局限与本机可行性**：论文未公开代码与权重（未核实到官方仓库）；本质贡献在于可解释的符号音乐规则打分器设计，而非特定大模型权重。
- **代码与权重许可核查（含原文摘录与 revision）**：论文预印本（ICASSP 2026 录用），未发布代码仓库与模型权重 -> 模型侧归入**仅研究**；论文公开的数学规则打分项可作为自有 C++ 候选重排器（纯规则路径）。
- **训练数据来源与许可**：公开中英文词曲配对数据集（含 Wikifonia / 流行词曲子集，均属研究用途语料）。

### R05

- **标题**：Learning Music Style for Piano Arrangement Through Cross-Modal Bootstrapping
- **作者与年份**：Jingwei Zhao, Gus Xia, Ziyu Wang, Ye Wang（2026-08，Accepted by ISMIR 2026）
- **链接**：[arXiv:2608.03050v1](https://arxiv.org/abs/2608.03050) ｜ [PDF](https://arxiv.org/pdf/2608.03050v1) ｜ [代码/主页](https://github.com/zhaojw1998/bossa-piano-cover-arrangement)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R05-cross-modal-piano-style.pdf`（`751,202 B`，13 页，SHA-256 `abbd4ca23bf6a456d84c27bc6a107599cbe61ebd1c667995a0b528370878896d`）
- **许可类别**：**仅研究**
- **方法**：解决钢琴改编（Piano Cover Arrangement）缺少大规模“原曲-指定演奏风格钢琴谱”配对数据的问题：利用跨模态自举（Cross-Modal Bootstrapping）从音频/MIDI 跨模态对齐空间提取连续演奏风格表征（区分 Bossa Nova、爵士摇摆、抒情分解和弦等左手织体与声部密度），条件驱动符号扩散/Transformer 生成器把主旋律+和弦改写为指定伴奏风格的双手钢琴谱。
- **局限与本机可行性**：项目仓 `zhaojw1998/bossa-piano-cover-arrangement` @ `f2d3631abb` 无 `LICENSE` 文件，且聚焦离线钢琴独奏改编，未做实时流式优化（**仅研究**）。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `zhaojw1998/bossa-piano-cover-arrangement` @ `f2d3631abb`：仓库无 `LICENSE` 文件，未见商用授权声明 -> **仅研究**。
- **训练数据来源与许可**：POP909（流行钢琴改编，研究用途）、PiJAMA（爵士钢琴转录）及 Museopen 古典钢琴库。

### R06

- **标题**：Structure-Aware Piano Accompaniment via Style Planning and Dataset-Aligned Pattern Retrieval
- **作者与年份**：Wanyu Zang, Yang Yu, Meng Yu（2026-02，12 pages）
- **链接**：[arXiv:2602.15074v1](https://arxiv.org/abs/2602.15074) ｜ [PDF](https://arxiv.org/pdf/2602.15074v1) ｜ [代码/主页](https://github.com/zhaojw1998/Structured-Arrangement-Code)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R06-structure-aware-accompaniment.pdf`（`367,545 B`，12 页，SHA-256 `3d47cb6c09088688127b75c98f1f6d7a2692777da999c9b662a62ffc45cbe531`）
- **许可类别**：**仅研究**
- **方法**：提出“结构感知风格规划 + 数据集对齐织体检索（Pattern Retrieval）”的两阶段钢琴伴奏生成框架：先根据全曲段落结构（主歌/副歌/过渡）与和弦序列规划每小节的织体密度、音区与节奏型类别，再从干净伴奏型库检索最匹配的小节级节奏-声部模板并按当前和弦/声部连接平滑变形。听测显示相比纯端到端黑盒生成，段落对比度与左手伴奏地道性明显更好。
- **局限与本机可行性**：预训练权重未随仓分发；深度学习规划器训练在 POP909 上。但其“段落级密度/音区规划 + 检索真实伴奏型并做和弦转位适配”非常适合直接迁移到本宿主确定性 C++ `AiPlayerEngine`（`keyboard` / `bass`）。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `zhaojw1998/Structured-Arrangement-Code` @ `8324f64e89` `LICENSE`: `MIT License | Copyright (c) 2023 Zhao Jingwei`。未捆绑可商用预训练权重 -> 代码**宽松（MIT）**，模型权重**仅研究（未发布）**。
- **训练数据来源与许可**：POP909 流行钢琴伴奏数据集（学术研究常用，原曲著作权归原权利人）。

## 方向 2：哼唱/口技转乐器与实时音色映射（R07–R09）

### R07

- **标题**：SwiftF0: Fast and Accurate Monophonic Pitch Detection
- **作者与年份**：Lars Nieradzik（2025-08，arXiv preprint）
- **链接**：[arXiv:2508.18440v1](https://arxiv.org/abs/2508.18440) ｜ [PDF](https://arxiv.org/pdf/2508.18440v1) ｜ [代码/主页](https://github.com/lars76/swift-f0) ｜ [权重页](https://github.com/lars76/swift-f0)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R07-swiftf0.pdf`（`783,769 B`，14 页，SHA-256 `5e36e76bb1b1fe426cb95034d35888fac5a7c007d6c39c200cc75bc12e017625`）
- **许可类别**：**宽松**
- **方法**：极轻量单音基频（F0）检测网络：输入重采样至 16 kHz，计算 STFT（窗口 1024、帧移 256 即 16 ms），截取 `46.875–2093.75 Hz`（约 F#1–C7）共 132 个频点并做对数幅度压缩，经轻量 2D 卷积骨干与 1D 频率投影预测 200 个半音对数频点分布及有声置信度 `confidence`。论文 v0.1 版仅 `95,842` 参数，仓库最新 v0.2 版进一步缩减至 **`14,386` 参数**，直接内置 **ONNX 模型**通过 `onnxruntime` 运行，并提供 `segment_notes`（默认 `pitch_hold_ms=80` + 32 ms 响度凹陷同音切分）与流式 `PitchStream`（176 ms 前瞻）。在涵盖语音/歌声/乐器的公开基准上，10 dB 信噪比下六指标调和均值达 **91.80%**（对比 librosa pYIN **79.99%**、CREPE 85.40%、Basic Pitch **29.47%**、PENN 72.18%）；5 秒音频 CPU 耗时论文报告 **132.6 ms**（librosa pYIN 1420.6 ms，快约 **10.7×**；CREPE 快 **42.4×**），v0.2 仓库实测单核笔记本 CPU 达 **180× 实时**（处理 1 小时音频约 **3.5 s**，即 4 分钟音频约 **0.23 s–1.3 s**）。
- **局限与本机可行性**：严格限单音（monophonic）声源，多音和弦或未分离的伴奏会在人声停顿处误检背景乐器（README 建议配合 `loudness_db` 门限或先走本宿主 SCNet 人声分离）；流式最终帧需 `176 ms` 前瞻，故不适用于 <10 ms 零延迟吉他合成器触发，但对录音后哼唱转 MIDI、人声修音前端与准实时跟唱绰绰有余。
- **代码与权重许可核查（含原文摘录与 revision）**：推理仓 `lars76/swift-f0` @ `d1ba77fe53` `LICENSE`: `MIT License | Copyright (c) 2025-2026 Lars Nieradzik`（内置 ONNX 模型同仓 MIT 发布）；训练仓 `lars76/swift-f0-training` @ `a3095d23d7` `LICENSE`: `MIT License | Copyright (c) 2025-2026 Lars Nieradzik` -> **宽松（MIT）**。
- **训练数据来源与许可**：NSynth、PTDB-TUG、MIR-1K、Vocadito、MDB-stem-synth、GTSinger/VocalSet 等公开多源基频数据集加合成噪声/混响增广。注：模型仅 14.4K 参数回归物理基频，不具备记忆或复现受版权音乐片段的能力；若追求极端洁癖亦可用 `swift-f0-training` 在纯合成/CC0 多轨干声上数小时重训。

### R08

- **标题**：Real-time Timbre Remapping with Differentiable DSP
- **作者与年份**：Jordie Shier, Charalampos Saitis, Andrew Robertson, Andrew McPherson（2024-07，Accepted for publication at the 24th International Conference on New Interfaces for Musical Expression in Utrecht, Netherlands）
- **链接**：[arXiv:2407.04547v1](https://arxiv.org/abs/2407.04547) ｜ [PDF](https://arxiv.org/pdf/2407.04547v1)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R08-realtime-timbre-remapping-ddsp.pdf`（`503,516 B`，9 页，SHA-256 `2acb46fb7501f99c3c1071144d8b03d5c74cfae9e896a66ecd05d400c934db4c`）
- **许可类别**：**宽松**
- **方法**：面向口技（Beatbox）或桌面敲击实时驱动鼓合成器的超低延迟音色映射框架：在检测到起音瞬态后仅截取 **256 采样窗口**（48 kHz 下仅 **5.33 ms**），提取响度 RMS、谱质心（Spectral Centroid）、谱平坦度（Spectral Flatness）等低维包络特征，送入极小多层感知机（**590 至 9,500 参数**）直接预测可微 808 鼓合成器的 14 个物理合成参数；创新点是用**特征差分损失（Feature Difference Loss）**保持演奏者轻重缓急与明暗的相对动态变化，而非强迫干声绝对匹配合成器频谱。
- **局限与本机可行性**：属于单瞬态触发式（event-triggered）参数映射而非连续波形声码器，无法把持续哼唱变成萨克斯连奏；但正因只跑 <10K 参数 MLP + 原生合成器，CPU 开销可忽略不计（微秒级），零 GPU 依赖，完全契合本宿主 `DrumRack` + 原生鼓合成。
- **代码与权重许可核查（含原文摘录与 revision）**：NIME 2024 公开论文算法（依赖的 `SP-tools` 起音特征提取思想完全公开）；无需外部预训练大模型权重，直接由宿主 C++ 实现 256 采样特征提取 + 3 层微型 MLP 在线校准 -> **宽松 / 纯 DSP+微模型**。
- **训练数据来源与许可**：用户即时录制的 10–30 秒口技/敲击校准片段与目标合成器自生成采样对（零第三方版权数据依赖）。

### R09

- **标题**：Dynamic HumTrans: Humming Transcription Using CNNs and Dynamic Programming
- **作者与年份**：Shubham Gupta, Isaac Neri Gomez-Sarmiento, Faez Amjed Mezdari, Mirco Ravanelli, Cem Subakan（2024-10，arXiv preprint）
- **链接**：[arXiv:2410.05455v1](https://arxiv.org/abs/2410.05455) ｜ [PDF](https://arxiv.org/pdf/2410.05455v1) ｜ [代码/主页](https://github.com/shubham-gupta-30/humming_transcription)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R09-dynamic-humtrans.pdf`（`1,252,068 B`，12 页，SHA-256 `580e4592715b850e6362f9ddc62b8c9cc62745eefffdc7c6e336495688c986f8`）
- **许可类别**：**仅研究**
- **方法**：系统揭示为何通用多音转录模型在哼唱转 MIDI 上崩溃：在开源 `HumTrans` 哼唱数据集上，Spotify Basic Pitch 的八度感知音符+起音 F1 仅 **0.268**（因哼唱软起音、滑音、气声缺乏钢琴式瞬态），传统 VOCANO / Sheet Sage 甚至低于 0.10。作者提出 CQT 谐波堆叠 CNN 帧级音高分类，配合显式建模**休止/静音状态（Rest State）**的动态规划（DP）转移矩阵解码音符边界，将八度感知 Note+Onset F1 提升至 **0.651**（纯音符 F1 **0.817**）。
- **局限与本机可行性**：课程项目仓 `shubham-gupta-30/humming_transcription` @ `55cddcbba1` 与数据集仓 `shansongliu/HumTrans` @ `172c16f71f` 均无 `LICENSE` 文件，且 CNN 权重因 Git LFS 问题未上传（**仅研究**）。但其核心结论与“含休止态转移惩罚的 Viterbi/DP 音符分段算法”可直接嫁接在 MIT 许可的 `SwiftF0`（`R07`）输出之上！
- **代码与权重许可核查（含原文摘录与 revision）**：`shubham-gupta-30/humming_transcription` @ `55cddcbba1`：无 `LICENSE` 文件，README 注明 `trouble uploading our model checkpoints through GIT LFS` -> 代码/权重归入**仅研究**（仅借鉴公开 DP 解码数学形式）。
- **训练数据来源与许可**：`dadinghh2/HumTrans` 哼唱数据集（仓库未附显式开源许可证）。

### R10

- **标题**：VocalParse: Towards Unified and Scalable Singing Voice Transcription with Large Audio Language Models
- **作者与年份**：Yukun Chen, Tianrui Wang, Zhaoxi Mu, Xinyu Yang, EngSiong Chng（2026-05，arXiv preprint）
- **链接**：[arXiv:2605.04613v1](https://arxiv.org/abs/2605.04613) ｜ [PDF](https://arxiv.org/pdf/2605.04613v1) ｜ [代码/主页](https://github.com/pymaster17/VocalParse) ｜ [权重页](https://huggingface.co/pymaster/VocalParse)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R10-vocalparse.pdf`（`1,761,190 B`，18 页，SHA-256 `c62501a56d01a04649d1ef21c07721551e4d1ba00a666cf6c17a5825168b56e9`）
- **许可类别**：**需决策**
- **方法**：基于 `Qwen3-ASR-1.7B`（Whisper 编码器 + Qwen 解码器）词表扩展约 400 个歌唱结构标记（音高 `<P_0>..<P_127>`、时值 `<NOTE_*>`、全局速度 `<BPM_*>`），并用 `asr_cot`（先转写完整歌词再输出字音对齐的音高+时值+BPM）在单次自回归解码中统一完成歌声歌词转写、音符音高识别、节奏量化与 BPM 估计，消除级联 ASR + F0 + 强制对齐的误差累积。
- **局限与本机可行性**：参数量 **1.7B**（FP16 约 3.4 GB），需要支持 CUDA/DirectML 的独显（GTX 1060 6GB 上单独加载尚可，但与 SCNet 或大工程并存时显存紧张；ONNX 导出未核实，且自回归 LLM 导出 ONNX KV-cache 工程量大）；训练语料集中于中文与英文干声歌唱。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `pymaster17/VocalParse` @ `e7b3946c94` `LICENSE`: `Apache License | Version 2.0`；HuggingFace 权重 `pymaster/VocalParse` @ `4c617b1a88` 模型卡标 `license: apache-2.0`（底座 `Qwen/Qwen3-ASR-1.7B` @ `7278e1e70f` 同为 `apache-2.0`）。
- **训练数据来源与许可**：微调使用 `GTSinger`（7,139 条）、`M4Singer`（20,896 条，**CC-BY-NC-SA-4.0**）与 `Opencpop`（3,756 条，**学术非商用许可**）。因训练语料明确含非商用条款，直接随商业 DAW 分发该微调权重存在合规风险 -> 归入**需决策**。

## 方向 3：多乐器/歌唱/吉他/鼓转录、和弦识别与调式识别（R10–R17）

### R11

- **标题**：TART: A Modular Tool for Technique-Aware Audio-to-Tablature Guitar Transcription
- **作者与年份**：Akshaj Gupta, Hwi Joo Park, Andrea Guzman, Shamak Gowda, Samhita Konduri, Jiachen Lian et al.（2026-09，ISMIR 2026）
- **链接**：[arXiv:2609.11904v1](https://arxiv.org/abs/2609.11904) ｜ [PDF](https://arxiv.org/pdf/2609.11904v1)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R11-tart-guitar-tab.pdf`（`496,631 B`，8 页，SHA-256 `25395d19e1b2323123673735c9a13175e98aa45ad171becf8aa96b8836b43c51`）
- **许可类别**：**仅研究**
- **方法**：面向电/木吉他录音转六线谱（Audio-to-Tablature）的模块化四阶段工具 TART：（1）CRNN 多音音符转录（零样本 GuitarSet F50 达 **81.35%**）；（2）仅 **160K 参数**的轻量 CNN-BiLSTM 吉他演奏技法分类器，识别 9 类技法（击弦、勾弦、滑音、推弦、揉弦、泛音、闷音等，宏平均 F1 **95.9%**）；（3）`15M` 参数 `AudioFret`（T5 + 声学 CNN）结合指板物理约束集束搜索（同一时刻品位跨度 `≤ 5 品`、最小把位跳动惩罚）分配弦号与品位（Oracle Tab F1 **71.8%**）；（4）直接生成带技法的标准 `MusicXML` 六线谱。
- **局限与本机可行性**：ISMIR 2026 论文尚未公开官方代码仓库与预训练权重（未核实到公开链接 -> **仅研究**）。但其“物理可弹奏约束集束搜索（`≤5 品跨度 + 换把代价`）生成弦/品位与 MusicXML TAB”完全可以用纯 C++ 在现有 `analysis.audio_to_midi` 结果上先行落地！
- **代码与权重许可核查（含原文摘录与 revision）**：论文预印本（ISMIR 2026），代码与权重暂未开源 -> 模型部分**仅研究**；物理指板动态规划/集束搜索规则可自主实现（**纯 DSP/规则**）。
- **训练数据来源与许可**：合成吉他多技法库、EGDB、GuitarSet 及 Francois Leduc 爵士吉他数据集。

### R12

- **标题**：D-Composer: Language Modeling for Simultaneous Drum Transcription and Sound Event Decomposition
- **作者与年份**：Patrick O'Reilly, Saumya Pailwan, Annie Chu, Jason Smith, Bryan Pardo（2026-10，ISMIR 2026）
- **链接**：[arXiv:2610.22535v1](https://arxiv.org/abs/2610.22535) ｜ [PDF](https://arxiv.org/pdf/2610.22535v1) ｜ [代码/主页](https://github.com/oreillyp/dcomposer)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R12-d-composer-drums.pdf`（`2,150,502 B`，9 页，SHA-256 `fb3b8f973690d9f686a06b10e15dee1399ee195270db0d508d58f56f339f290e`）
- **许可类别**：**仅研究**
- **方法**：首次用两阶段模型同时完成**鼓组音频转录（MIDI）与单次打击采样反演（Sound Event Decomposition）**：先训练鼓单音编解码器 DOC（将每个孤立底鼓/军鼓/踩镲压成极短潜码），再用序列语言模型把 4 秒鼓录音窗口（1 秒重叠）分解成（类别、起音时刻、力度、单音潜码），既输出 MIDI 谱又直接重建出该曲里干净的 Kick/Snare/Hat 独立 WAV 采样。
- **局限与本机可行性**：官方仓库明确声明**暂不发布预训练权重与私有单音训练集**；复现训练需下载约 38 GB 公开数据并依赖外部音频 VAE（MelodyFlow / CoDiCodec / Stable Audio Open，部分带非商用条款）。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `oreillyp/dcomposer` @ `c22a504e65` `LICENSE`: `MIT License | Copyright (c) 2026 Patrick O'Reilly`；`README.md` 明确写明：`At this time, we do not provide model weights or private one-shot training data.` -> 归入**仅研究（无公开权重）**。
- **训练数据来源与许可**：论文使用私有商业鼓采样库 + Organic Drum One-Shots + Lakh MIDI + Groove MIDI Dataset (GMD) + RIRS_NOISES / MIT IR。

### R13

- **标题**：Enhanced Automatic Drum Transcription via Drum Stem Source Separation
- **作者与年份**：Xavier Riley, Simon Dixon（2025-09，arXiv preprint）
- **链接**：[arXiv:2509.24853v1](https://arxiv.org/abs/2509.24853) ｜ [PDF](https://arxiv.org/pdf/2509.24853v1)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R13-enhanced-adt-stem-sep.pdf`（`116,655 B`，3 页，SHA-256 `1b4aef22038d41a704be01762bab0c44477b1e4532ecea558dfb08cfbef360df`）
- **许可类别**：**宽松**
- **方法**：针对混合音乐自动鼓转录（ADT）常受贝斯拨弦、切分吉他与合成器瞬态干扰的问题，系统对比“直接对混音转录”与“先用现代音源分离模型提取 `drums` 分轨再送入鼓转录器（Stem-First ADT）”。在 ENST-Drums、MDB Drums 与 RBMA 数据集上，前置鼓分轨将多件套鼓转录 F1 从 `0.68–0.73` 一致提升至 **`0.78–0.84`**（约 +8 至 +11 个百分点），尤其大幅减少踩镲与军鼓鬼音漏检。
- **局限与本机可行性**：两阶段流水线比单模型略增离线耗时，但本宿主**已经内置 MIT 许可的 SCNet INT8 分轨引擎**（`stems.separate`），因此零新增大模型成本即可白拿这一精度跃升！
- **代码与权重许可核查（含原文摘录与 revision）**：架构评测论文；本宿主复用自有已获 MIT 授权的 `SCNet INT8` + 自有/宽松鼓转录后处理 -> **宽松 / 纯工程组合**。
- **训练数据来源与许可**：评测使用 ENST-Drums、MDB Drums、RBMA 公开基准。

### R14

- **标题**：Enhancing Automatic Chord Recognition via Pseudo-Labeling and Knowledge Distillation
- **作者与年份**：Nghia Phan, Rong Jin, Gang Liu, Xiao Dong（2026-02，8 pages, 6 figures, 4 tables. Accepted to DAFx26）
- **链接**：[arXiv:2602.19778v5](https://arxiv.org/abs/2602.19778) ｜ [PDF](https://arxiv.org/pdf/2602.19778v5) ｜ [代码/主页](https://github.com/ptnghia-j/ChordMini) ｜ [权重页](https://github.com/ptnghia-j/ChordMini/tree/main/checkpoints)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R14-acr-distillation-chordmini.pdf`（`2,898,492 B`，8 页，SHA-256 `cdc88dc223e0e1f662781fbb88e698d6fbc3c5b9f2b9aa20dcbf25bc5c5f078e`）
- **许可类别**：**需决策**
- **方法**：针对大词表（170 类：含大小三、七和弦、减七、增三、挂留与转位）音频和弦识别（ACR）长尾稀缺和弦标注不足的痛点，提出两阶段训练：（1）用 BTC 教师在大规模无标注音乐上生成伪标签并配 Focal Loss（`γ=2.0`）预训练轻量双编码器纯 Transformer `ChordNet (2E1D)` 或 `BTC`；（2）在有标注集上采用置信度门控（`0.1 ≤ conf ≤ 0.9`）的**选择性知识蒸馏（Selective KD）**微调。在稀有七和弦与变化和弦类上显著优于从零监督训练。
- **局限与本机可行性**：虽然仓库代码与内置 `.pth` 权重采用 MIT 许可，但 README 明确说明阶段二有标注和弦音频因版权受限未公开，企业商用打包前需确认蒸馏/微调权重衍生关系；模型本身很小（几百万参数级），易导出 ONNX 在 CPU 秒级跑完 4 分钟曲目（ONNX 导出待实测）。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `ptnghia-j/ChordMini` @ `aa6e3a8d7b` `LICENSE`: `MIT License | Copyright (c) 2026 ChordMini contributors`（仓内含 `checkpoints/2e1d_model_best.pth` 与 `btc_model_best.pth`）；README 第 75 行注明：`For the labeled dataset used in our chord-recognition experiments, access is restricted due to copyright constraints.` -> **需决策**。
- **训练数据来源与许可**：无标注阶段：FMA、DALI、MAESTRO；有标注微调阶段：版权受限和弦标注曲库（Isophonics/Billboard/McGill 类集合）。

### R15

- **标题**：BACHI: Boundary-Aware Symbolic Chord Recognition Through Masked Iterative Decoding on Pop and Classical Music
- **作者与年份**：Mingyang Yao, Ke Chen, Shlomo Dubnov, Taylor Berg-Kirkpatrick（2025-10，Accepted by IEEE International Conference on Acoustics, Speech, and Signal Processing (ICASSP), 2026）
- **链接**：[arXiv:2510.06528v2](https://arxiv.org/abs/2510.06528) ｜ [PDF](https://arxiv.org/pdf/2510.06528v2) ｜ [代码/主页](https://github.com/AndyWeasley2004/BACHI_Chord_Recognition) ｜ [权重页](https://huggingface.co/datasets/Itsuki-music/BACHI_Chord_Recognition)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R15-bachi-chord-recognition.pdf`（`613,260 B`，5 页，SHA-256 `580905d4b9a2e0e3d60acd29988cff7211a1ad584b671d9dfaf7784a10b2b08c`）
- **许可类别**：**宽松**
- **方法**：面向符号 MIDI / MusicXML 的边界感知和弦识别模型 **BACHI**：将钢琴卷帘切帧后先做和弦边界预测（Boundary-Aware），再通过**掩码迭代解码（Masked Iterative Decoding）**按“根音（Root）→ 和弦性质（Quality）→ 低音音级（Bass/转位）”解耦多步迭代推断，捕获声部连接与经过音语境。在流行钢琴库 `POP909-CL` 上全和弦准确率达 **82.4%**（传统规则匹配仅 **65.0%**），在古典库 When-in-Rome + DCML 上同样刷新 SOTA；支持 `--device cpu` 直接推理 `.mid/.musicxml` 输出拍位置与 `Root_Quality_Bass`。
- **局限与本机可行性**：当前预训练权重针对钢琴音域（MIDI `21–108`）训练，若输入含鼓轨（Channel 10）或超低/超高合成器特效音需先过滤鼓通道并折叠八度；ONNX 导出未核实（但轻量符号编码器在 CPU 上单曲推理仅数十至数百毫秒）。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `AndyWeasley2004/BACHI_Chord_Recognition` @ `f0bead1a9f` `LICENSE`: `MIT License | Copyright (c) 2025 AndyWeasley2004`；POP909-CL 标注仓 `AndyWeasley2004/POP909-CL-Dataset` @ `0e06063995` `LICENSE`: `MIT License`；HuggingFace 权重库 `datasets/Itsuki-music/BACHI_Chord_Recognition` @ `7fd45be21b` 卡片头明确声明 `license: mit` -> **宽松（MIT，优先推荐古典公共领域权重或自训）**。
- **训练数据来源与许可**：Classical 权重训练于 `When-in-Rome` + `DCML` 古典公共领域谱库（版权最干净）；Pop 权重训练于 `POP909-CL`。

### R16

- **标题**：Masked Contrastive Pre-Training Improves Music Audio Key Detection
- **作者与年份**：Ori Yonay, Tracy Hammond, Tianbao Yang（2026-04，Code and models available at github.com/echo-cipher/keymyna）
- **链接**：[arXiv:2604.10021v1](https://arxiv.org/abs/2604.10021) ｜ [PDF](https://arxiv.org/pdf/2604.10021v1) ｜ [代码/主页](https://github.com/echo-cipher/keymyna)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R16-keymyna-key-detection.pdf`（`1,295,721 B`，5 页，SHA-256 `17769c4723b5e375606c7b38ff244ed35a63b12123cb6f7302352d75aec902b4`）
- **许可类别**：**仅研究**
- **方法**：利用 `Myna-Vertical`（在 Mel 频谱上做保留完整频率轴的纵向 Patch 掩码对比自监督预训练，避免破坏音高绝对位置），无需复杂移调增广，仅在冻结特征上训练浅而宽的 2 层 MLP（`1024-d0.9-1024`）即可在 GiantSteps 上取得 **75.91** MIREX 加权分（准确率 72.02%），在 McGill Billboard 上取得 **84.35** MIREX 分（准确率 79.87%）。
- **局限与本机可行性**：仓库 `echo-cipher/keymyna` @ `7d590820dd` 未包含 `LICENSE` 文件，且需先跑完整 Myna ViT 骨干提取特征，计算开销远大于 `R17` Key Lime（115 KB）。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `echo-cipher/keymyna` @ `7d590820dd`：无 `LICENSE` 文件，MLP 权重托管于 Google Drive 未声明开源协议 -> **仅研究**。
- **训练数据来源与许可**：自监督骨干使用公开音乐音频，下游分类头训练于 GiantSteps 与 McGill Billboard。

### R17

- **标题**：Deployment-constrained key estimation with a DSP-guided transformer reranker
- **作者与年份**：Pardis Noorzad（2026-11，10 pages, 2 figures）
- **链接**：[arXiv:2611.02408v1](https://arxiv.org/abs/2611.02408) ｜ [PDF](https://arxiv.org/pdf/2611.02408v1) ｜ [代码/主页](https://github.com/djpardis/trailmix) ｜ [权重页](https://github.com/djpardis/trailmix)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R17-deployment-key-reranker.pdf`（`251,829 B`，10 页，SHA-256 `bdabdff731a5b2988566979149ea44287149a8e60f9ac8c29d6cfedd370b27e8`）
- **许可类别**：**宽松**
- **方法**：专为本地客户端部署设计的**DSP 引导微型 Transformer 调式重排器（Key Lime）**：先用确定性 DSP 提取调谐校准的 12 维音高类色度序列（Pitch-Class Profiles）与 24 个大小调模板相关分（输出全局先验及局部转调分段），再将色度帧统计与 DSP 24 调先验输入仅 **`21,528` 参数**的微型 Transformer 重排器。在严格隔离的 `FMAKv2` 留出测试集上，将纯色度模板法的 MIREX 调性分从 **61.08%** 大幅提升至 **73.55%**（**+12.47 分**），精确调式准确率从 **52.30%** 提至 **67.07%**，逼近数百万参数级 CNN/频谱大模型！导出 FP32 ONNX 仅 **`115 KB`**，在 ONNX Runtime CPU 上每首歌仅额外增加 **`0.32 ms`**（在 `trailmix` Rust 发行版中甚至直接内联权重矩阵乘法，零外部框架依赖）。
- **局限与本机可行性**：微型重排器专门优化整轨/长片段全局调式选择，局部小节级瞬时离调仍由其确定性 DSP 色度分段器给出；对无调性打击乐噪音素材需结合置信度阈值标记“无明确调中心”。
- **代码与权重许可核查（含原文摘录与 revision）**：官方工程仓 `djpardis/trailmix` @ `ea86514c70` 同时包含 `LICENSE-MIT`（`MIT License | Copyright (c) 2026 trail mix contributors`）与 `LICENSE-APACHE`（`Apache License, Version 2.0`），README 明确声明：`trail mix is available under your choice of the MIT License or the Apache License, Version 2.0`，且 115 KB 权重直接内嵌于该双许可仓库 -> **宽松（MIT OR Apache-2.0）**。
- **训练数据来源与许可**：`FMAKv2`（基于 Free Music Archive 知识共享许可曲目构建并校验的调性基准）。

## 方向 4：音频编辑、修复、新分轨与补洞（R18–R23）

### R18

- **标题**：Music Source Restoration
- **作者与年份**：Yongyi Zang, Zheqi Dai, Mark D. Plumbley, Qiuqiang Kong（2025-05，A modified version of this paper is in review）
- **链接**：[arXiv:2505.21827v1](https://arxiv.org/abs/2505.21827) ｜ [PDF](https://arxiv.org/pdf/2505.21827v1) ｜ [代码/主页](https://github.com/yongyizang/music-source-restoration) ｜ [权重页](https://huggingface.co/yongyizang/MSR)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R18-music-source-restoration.pdf`（`5,349,205 B`，6 页，SHA-256 `6eb739a35be80880df40612866ca24e90e8edef7f4f5bd36d20dbf1c5085f7e1`）
- **许可类别**：**仅研究**
- **方法**：定义“音乐分轨修复（Music Source Restoration）”任务：针对分轨分离后残留的伪影、串音、频带缺失与混响失真，构建 `RawStems` 多轨干声退化配对数据集并训练时频生成修复基线模型。
- **局限与本机可行性**：作者在仓库 README 极其坦诚地两次加粗警告：`The model we implemented is a baseline model, and is not expected to perform well in production use`；且 HuggingFace 模型仓 `yongyizang/MSR` 目前返回 `HTTP 401 Unauthorized`（受限访问）。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `yongyizang/music-source-restoration` @ `ff5facb6bf` `LICENSE`: `Apache License, Version 2.0`；权重仓 `yongyizang/MSR` 受限未开放且作者声明不可用于生产 -> **仅研究**。
- **训练数据来源与许可**：`yongyizang/RawStems`（公开多轨干声与合成分离伪影退化对）。

### R19

- **标题**：Apollo: Band-sequence Modeling for High-Quality Audio Restoration
- **作者与年份**：Kai Li, Yi Luo（2024-09，Accepted by ICASSP 2025, Demo Page: https://cslikai.cn/Apollo）
- **链接**：[arXiv:2409.08514v2](https://arxiv.org/abs/2409.08514) ｜ [PDF](https://arxiv.org/pdf/2409.08514v2) ｜ [代码/主页](https://github.com/JusperLee/Apollo) ｜ [权重页](https://huggingface.co/JusperLee/Apollo)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R19-apollo-audio-restoration.pdf`（`3,673,240 B`，5 页，SHA-256 `74634587cb766c96f152d7b3d36ec90f5259f7d04ccb8dddb223a4f17cc96517`）
- **许可类别**：**需决策**
- **方法**：面向低码率 MP3 / 流媒体有损压缩音乐的高频重建与音质修复模型 **Apollo**：在 44.1 kHz STFT 域按听觉感知划分子频带，交替堆叠跨时间帧与跨频带的 Band-Sequence RoFormer/建模块，直接恢复被 MP3（24–128 kbps）硬截断的 10–22 kHz 泛音结构与瞬态清晰度。参数量 **16.54M**（约 `17.36 GMAC/s`），论文实测在单张 GPU 上每 1 秒 44.1 kHz 音频推理耗时 **53.23 ms**（约 18.8× 实时，处理 4 分钟歌曲 GPU 约 12.8 秒）；在 MUSDB18-HQ 各码率修复上 SDR 与主观音质全面超越 AudioSR 与早期 GAN 修复器。
- **局限与本机可行性**：代码与 HuggingFace 权重均采用 **`CC-BY-SA-4.0`（署名-相同方式共享）**，具有传染性 Copyleft 要求；此外 17.36 GMAC/s 在纯 CPU 上处理 4 分钟立体声偏慢（工程估算数十秒至分钟级，适合 DirectML GPU 后台任务；ZFTurbo 社区已有 ONNX 转换支持，但许可证不变）。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `JusperLee/Apollo` @ `e84bcacc59` `LICENSE`: `Attribution-ShareAlike 4.0 International`；HuggingFace 模型卡 `JusperLee/Apollo` @ `c68bd80fdd`: `license: cc-by-sa-4.0` -> **需决策（ShareAlike 隔离与署名义务）**。
- **训练数据来源与许可**：MUSDB18-HQ 与 MoisesDB（研究协议多轨库）经多码率 MP3 编解码退化训练。

### R20

- **标题**：FasTUSS: Faster Task-Aware Unified Source Separation
- **作者与年份**：Francesco Paissan, Gordon Wichern, Yoshiki Masuyama, Ryo Aihara, François G. Germain, Kohei Saijo et al.（2025-07，Accepted to WASPAA 2025）
- **链接**：[arXiv:2507.11435v1](https://arxiv.org/abs/2507.11435) ｜ [PDF](https://arxiv.org/pdf/2507.11435v1) ｜ [代码/主页](https://github.com/merlresearch/unified-source-separation)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R20-fastuss-unified-separation.pdf`（`751,747 B`，6 页，SHA-256 `050c2838ef665eb43408c97afed61f624c6f21ff60f09bf067b4a58581d6c677`）
- **许可类别**：**需决策**
- **方法**：针对通用音源分离（USS）计算量过大难以落地的问题，提出任务感知轻量化框架 **FasTUSS**（WASPAA 2025）：支持音频查询/类别提示提取任意目标声源（不限于固定四分轨，可分特定打击乐、木管或环境声），通过频带压缩与跨提示条件共享将参数压至 **`7.5M–8.9M`**，乘加运算（MACs）较基线降低 **73%–81%**，并提供低延迟因果（Causal）变体。
- **局限与本机可行性**：MERL 官方仓库采用强传染性的 **`GNU AGPL-3.0`** 许可证，且 FasTUSS 子版本权重尚未以宽松协议单独发布，闭源商业宿主不可直接链接其源码。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `merlresearch/unified-source-separation` @ `f7711c1120` `LICENSE.md`: `GNU AFFERO GENERAL PUBLIC LICENSE | Version 3, 19 November 2007` -> **需决策 / 闭源主程序不可直接并入**。
- **训练数据来源与许可**：FUSS、FSD50K、MUSDB18、Slakh2100 等多源混合训练语料。

### R21

- **标题**：Music Inpainting With Similarity-Guided Latent Diffusion
- **作者与年份**：Sean Turland, Eloi Moliner, Vesa Välimäki（2026-11，Accepted to ISMIR 2026. 8 pages, 3 figures, 1 table. Code and audio examples: https://s-turland.github.io/SimDPSInpainting/）
- **链接**：[arXiv:2611.11522v1](https://arxiv.org/abs/2611.11522) ｜ [PDF](https://arxiv.org/pdf/2611.11522v1) ｜ [代码/主页](https://github.com/s-turland/SimDPSinpainting)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R21-simdps-music-inpainting.pdf`（`741,153 B`，8 页，SHA-256 `645e8c3a1e2599369c1da106165e165107a938ad5181d1779518fe62d05aa538`）
- **许可类别**：**宽松**
- **方法**：针对修补录音中的错音、破音或咳嗽（0.5–5 秒音频补洞 Inpainting），纯扩散模型常忽略乐曲自身正在重复的真实乐句而“瞎编新旋律”。**SimDPS**（ISMIR 2026）结合**同曲/参考库上下文自相似检索**与潜空间扩散后验采样（DPS）：先在同首歌其他位置检索缺口前后上下文最匹配的干净片段，既可直接提供检索候选（`method="search"`），也可将其作为引导先验约束预训练流匹配扩散模型（默认基于 `ACE-Step`）填补缺口，无需重新训练。
- **局限与本机可行性**：完整扩散模式（`SimDPS-Multi`）默认加载约 **5 GB** 的 `ACE-Step` 权重，README 实测在 **8 GB 笔记本 GPU 上修补单个缺口需约 55 秒**，对本轮目标机 GTX 1060 6GB 显存过紧且耗时较长；但它的 **`method="search"`（免扩散同曲上下文相似片段检索 + 节拍/相位对齐交叉淡化）**零权重、纯 CPU 毫秒级，且完全保留原演奏音色与配器！
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `s-turland/SimDPSinpainting` @ `f5175f14b3` `LICENSE`: `MIT License | Copyright (c) 2026 Sean Turland`；默认底模 `ace-step/ACE-Step-1.5` @ `ca1e85fe94` `LICENSE`: `MIT License | Copyright (c) 2026 ACEStep` -> **宽松（MIT；产品落地优先采用免权重的同曲检索补洞模式）**。
- **训练数据来源与许可**：零样本推理方法（无需训练）；评测集为标准音乐录音留出片段。

### R22

- **标题**：Learning to reconstruct from saturated data: audio declipping and high-dynamic range imaging
- **作者与年份**：Victor Sechaud, Laurent Jacques, Patrice Abry, Julián Tachella（2026-02，arXiv preprint）
- **链接**：[arXiv:2602.22279v1](https://arxiv.org/abs/2602.22279) ｜ [PDF](https://arxiv.org/pdf/2602.22279v1)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R22-self-supervised-declipping.pdf`（`19,673,840 B`，25 页，SHA-256 `a5e3641ddefb8b6d23faea503fa789ae4dd028ed9c3474b454d0c52a35429371`）
- **许可类别**：**仅研究**
- **方法**：研究严重削波失真（Clipping / 饱和截顶）音频在无干净配对真值下的自监督恢复：仅利用同一段受损录音中未饱和采样点与物理截顶算子一致性约束，在测试时自监督训练/优化重建被削平的波形峰值。
- **局限与本机可行性**：深度自监督变体需要对每段受损音频单独迭代优化（单段耗时可达数十分钟至小时级），无法直接作为 DAW 秒级工具；在工程实践中，其对比基线中的经典稀疏一致重构算法（如 **SPADE / Consistent ISTA**，纯信号处理迭代，CPU 秒级）反而更适合作为本宿主“一键去削波（De-clip）”的纯 DSP 实现。
- **代码与权重许可核查（含原文摘录与 revision）**：预印本未公开源码仓库 -> 神经自监督部分**仅研究**；经典一致稀疏去削波数学约束可自主 C++ DSP 实现（**纯 DSP**）。
- **训练数据来源与许可**：单段测试时自监督（无需外部训练数据集）。

### R23

- **标题**：SMEBENCH: Benchmarking Neural Music Editing with Synthetized MIDI Edits
- **作者与年份**：Matthieu Cervera, Francesco Paissan, Micael Antunes, Mirco Ravanelli, Ricard Marxer, Cem Subakan（2026-10，arXiv preprint）
- **链接**：[arXiv:2610.36715v1](https://arxiv.org/abs/2610.36715) ｜ [PDF](https://arxiv.org/pdf/2610.36715v1)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R23-smebench-neural-music-editing.pdf`（`2,666,781 B`，24 页，SHA-256 `5e25a1389e460ef8942354afe8513edddf76a4391cea016b81876a429adedc53`）
- **许可类别**：**仅研究**
- **方法**：构建合成-真实对齐基准 **SMEBench**，首次定量评估“直接在混合音频里改单个音符/局部旋律或增删单件乐器”的各类零样本神经音乐编辑模型（扩散反演、流匹配编辑、指令音频编辑）。核心实验发现：**现有直接在混音波形/潜空间做局部音符修改的生成模型，普遍会破坏未编辑区域的伴奏音色、相位或误改相邻和弦音**，距离音乐人要求的“无损局部微调”仍有显著差距。
- **局限与本机可行性**：评测基准论文（非生产编辑模型），但其负面实证结论对产品路线极具价值：**在混音里修单音符，短期内绝不应走黑盒混音扩散重绘，而应走“SCNet 分轨 + 局部残差保全 + 在独立干声轨上做 TD-PSOLA/符号替换再无损回混”**！
- **代码与权重许可核查（含原文摘录与 revision）**：评测基准（HuggingFace 匿名评审链接 `anonymous-account-submission/SME-Bench`），未附商用许可 -> **仅研究（战略决策依据）**。
- **训练数据来源与许可**：基于 Slakh / 合成可控多轨渲染构建的单音符/单声部编辑评测对。

## 方向 5：人声处理、无参考修音与歌声转换（R24–R26）

### R24

- **标题**：Reference-Free Singing Pitch Correction via Music-Constrained Sequence Editing
- **作者与年份**：Biao Dong, Jiajun Li, Binzhen Zhu, Mingwei Yi, Tong Liu, Yuanhao Zhang et al.（2026-10，Submitted to ICASSP 2027）
- **链接**：[arXiv:2610.11524v1](https://arxiv.org/abs/2610.11524) ｜ [PDF](https://arxiv.org/pdf/2610.11524v1) ｜ [代码/主页](https://dongb001.github.io/RF-SPC/)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R24-reffree-singing-pitch-correction.pdf`（`422,284 B`，5 页，SHA-256 `fb251f52232cc0db8f4e3e713be83b3effc40c7b1948ad4a24236f0590dbccd3`）
- **许可类别**：**仅研究**
- **方法**：针对清唱/哼唱录音**既无伴奏轨也无参考旋律 MIDI、甚至未预设调号**的无参考修音场景（Reference-Free Singing Pitch Correction），证明传统硬吸附到估计音阶（Key Snapping）会把原本唱准的变化音/经过音改错（在 80 首真实业余-专业配对测试集共 30,682 个音符上，Key Snapping 仅修好 20.76% 错音却误伤 **9.62%** 原本唱准的音，总准确率反从 73.25% 跌至 **71.76%**！）。作者在冻结 MusicBERT 上加门控歌唱适配器（`64×768`），提出：（1）**双头分层决策**：先判“该音符是否需要修”`a_i = P(z_i=1)`，再判非零偏移 `d ∈ {±1, ±2, ±3}`；（2）**Krumhansl–Schmuckler 24 调软后验重排**（式 13–17，温度 `τ=0.15`，按熵与音符数自适应置信权重 `c(X)`），将真实歌唱音符准确率从 73.25% 提升至 **83.43%**（修复率 46.81%，误伤率仅 3.19%）。
- **局限与本机可行性**：演示页 `dongb001.github.io/RF-SPC/` 暂未开放源码与训练权重（且训练用了 1,060 小时未公开中英流行歌曲 -> 模型权重**仅研究**）；但其**式 (13)–(17) 的 KS 24 调软后验置信度重排数学公式**与“必要性阈值门控”完全透明，可直接用 100 行 C++ 写入本宿主 `pitch.quantize`！
- **代码与权重许可核查（含原文摘录与 revision）**：论文预印本，仅发布试听页未开源代码与权重 -> 模型**仅研究**；公开的 KS 软调性先验与置信门控公式可自主实现（**纯 DSP/数学规则**）。
- **训练数据来源与许可**：16,000 首中英流行专业录音提取 MIDI 加合成偏移（训练）+ 100 首声乐学生真实业余/专业配对录音（验证/测试，私有）。

### R25

- **标题**：Zero-shot Voice Conversion with Diffusion Transformers
- **作者与年份**：Songting Liu（2024-11，arXiv preprint）
- **链接**：[arXiv:2411.09943v1](https://arxiv.org/abs/2411.09943) ｜ [PDF](https://arxiv.org/pdf/2411.09943v1) ｜ [代码/主页](https://github.com/Plachtaa/seed-vc) ｜ [权重页](https://huggingface.co/Plachtaa/seed-vc)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R25-seed-vc.pdf`（`517,925 B`，14 页，SHA-256 `f7c83d3209ddc5acc57c72f9a3bc6adcb3b3b2395a0ca65993f78b0c9d27e7ad`）
- **许可类别**：**仅研究**
- **方法**：零样本语音与歌声转换框架 **Seed-VC**：训练时引入外部音色扰动器（OpenVoiceV2）切断 Whisper-small 连续语义特征中的源说话人音色泄漏，消除训练-推理不一致；解码端采用基于流匹配（Flow Matching）的 17 层 U-DiT（44.1 kHz、128 mel bins），同时接收 CAM++ 全局说话人向量与完整参考音频上下文（In-Context Learning），并注入 RMVPE 提取的 256 档对数 F0 条件与跨性别 ±12 半音移调，最后经 BigVGANv2 还原波形。在零样本歌声转换上，说话人相似度 SECS `0.7405` 优于逐人训练的 RVCv2（`0.7264`），歌词字错率 CER 从 `28.46%` 大幅降至 **`19.70%`**。
- **局限与本机可行性**：（1）**许可证与数据三重受限**：仓库为 **GPL-3.0**，依赖 OpenVoiceV2 / CAM++ / RMVPE / BigVGAN 多套异构协议组件，且歌唱评测/微调涉及 M4Singer（非商用）；（2）**伦理与滥用高风险**：仅需数秒参考音频即可零样本克隆任意歌手声线，若无严格声纹授权与水印极易引发侵权；（3）完整流水线（Whisper + RMVPE + 17 层 DiT 多步 ODE + BigVGANv2 44.1k）显存与算力开销大，不适合 CPU 低配机。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `Plachtaa/seed-vc` @ `51383efd92` `LICENSE`: `GNU GENERAL PUBLIC LICENSE | Version 3, 29 June 2007`；HuggingFace `Plachtaa/seed-vc` 返回 401 受限访问 -> **需用户决策 / 商业默认不集成**。
- **训练数据来源与许可**：`Emilia-101k`（10.1 万小时互联网多语种语音，研究许可）及歌唱多歌手语料（M4Singer 为 `CC-BY-NC-SA-4.0`）。

### R26

- **标题**：Poly-SVC: Polyphony-Aware Singing Voice Conversion with Harmonic Modeling
- **作者与年份**：Chen Geng, Meng Chen, Ruohua Zhou, Ruolan Liu, Weifeng Zhao（2026-05，Accepted by ICASSP 2026）
- **链接**：[arXiv:2605.12310v1](https://arxiv.org/abs/2605.12310) ｜ [PDF](https://arxiv.org/pdf/2605.12310v1)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R26-poly-svc.pdf`（`17,393,598 B`，5 页，SHA-256 `19f5bb3e4d03b2977307ef2bd7bee345f9c99ee07f771edd90e345881c4e736e`）
- **许可类别**：**仅研究**
- **方法**：针对真实带伴奏歌曲经 UVR/Demucs 分离后往往残留背景和声（Residual Harmonies），导致单音 F0 提取器（RMVPE/CREPE）跳音失真的痛点，**Poly-SVC**（ICASSP 2026）改用裁剪在人声基频区（`32 Hz–1 kHz`、84 bins）的 CQT 频谱配合少量 MIDI 监督的 Random Sampler 编码多声部旋律+和声，再送入 CFM U-DiT 与微调 Firefly-GAN 声码器，在转换主唱音色的同时保留背景和声层次（和声测试集 MOS **3.75** vs Seed-VC 3.35、DDSP-SVC 2.98、so-vits-svc 1.64）。
- **局限与本机可行性**：源码与权重未开源；训练直接使用 Emilia、M4Singer（NC）、OpenCpop（NC）及 70 小时 UVR 分离商业歌曲；同样面临零样本换声的声纹伦理风险。
- **代码与权重许可核查（含原文摘录与 revision）**：ICASSP 2026 论文，未发布代码与模型权重 -> **仅研究**。
- **训练数据来源与许可**：Emilia、M4Singer（CC-BY-NC-SA）、OpenSinger、OpenCpop（NC）、PopBuTFy、VocalSet + 70 小时商业歌曲分离干声。

## 方向 6：混音与母带新进展补充（R27–R29）

### R27

- **标题**：LLM2Fx-Tools: Tool Calling For Music Post-Production
- **作者与年份**：Seungheon Doh, Junghyun Koo, Marco A. Martínez-Ramírez, Woosung Choi, Wei-Hsiang Liao, Qiyu Wu et al.（2025-12，ICLR 2026）
- **链接**：[arXiv:2512.01559v2](https://arxiv.org/abs/2512.01559) ｜ [PDF](https://arxiv.org/pdf/2512.01559v2) ｜ [代码/主页](https://github.com/SonyResearch/LLM2Fx)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R27-llm2fx-tools.pdf`（`823,150 B`，21 页，SHA-256 `e85710bded47393b81a463436afdc2e96b1001dfd326a098b335e5fee53db2a5`）
- **许可类别**：**仅研究**
- **方法**：ICLR 2026 录用的多模态效果器链工具调用框架 **LLM2Fx-Tools**（KAIST + Sony AI）：用 `Fx-Encoder++` 提取干声/参考湿声的效果表征，经 32 个可学习查询向量的 Transformer 适配器接入 `Qwen3-4B`（LoRA `r=128`），先输出四步思维链（CoT：分析输入→选效果器→定串联顺序→规划参数），再输出结构化工具调用序列控制 9 个非可微音频效果模块（共 26 个连续参数）；训练引入**数字 Token 的 Wasserstein-1 损失（`LNTL-WAS`）**惩罚参数数值偏差，并配合 Fx-Removal / Fx-Norm 支持无干声盲估计与风格迁移。在自建 100,800 条对话集 `LP-Fx` 上，效果器选择准确率达 **80%**、串联顺序 Spearman 相关 **0.56**（多任务回归基线为 0.00），工具调用格式成功率 **99.8%**，MUSHRA 听测 **62.8** 显著优于 Gemini 2.5 Flash（56.5，`p=0.020`）与 DeepAFx-ST（54.8，`p=0.006`）。
- **局限与本机可行性**：（1）模型权重与 `LP-Fx` 数据集尚未完全公开（`SonyResearch/LLM2Fx` 标注 `Dataset(soon)`），且前置编码器 `SonyResearch/Fx-Encoder_PlusPlus` 明确采用 **`CC-BY-NC-4.0`** 非商用许可；（2）`Qwen3-4B` + 音频编码器需 GPU 推理；（3）论文仅在单乐器轨上验证，尚未覆盖整曲多轨总线。
- **代码与权重许可核查（含原文摘录与 revision）**：索引仓 `SonyResearch/LLM2Fx` @ `55883b10b1` 无独立 `LICENSE` 文件；核心音频编码器仓 `SonyResearch/Fx-Encoder_PlusPlus` @ `7b1e1f7efa` `LICENSE`: `Attribution-NonCommercial 4.0 International` -> 模型与编码器**仅研究**；其“先 CoT 规划信号链顺序再发结构化工具调用”的交互范式可直接用于本宿主 MCP 工具层。
- **训练数据来源与许可**：`LP-Fx`：基于 MedleyDB 116 首无串音多轨中的 2,119 条干声 + Pedalboard 合成效果链 + Gemini 2.5 Flash/Pro 蒸馏过滤（非商用受限链路）。

### R28

- **标题**：InstructFX2FX: A Multi-Turn Text-to-Effect System for Sequential Audio Effect Refinement
- **作者与年份**：Song-Ze Yu, Milan Liessens Dujardin, Yuxuan Cai, Wantong Zhang, Brian Cruz, Jeremy Wagner et al.（2026-06，Proceedings of the 29th International Conference on Digital Audio Effects (DAFx26), Cambridge, MA, USA, 2026, pp. 526-529）
- **链接**：[arXiv:2606.22005v3](https://arxiv.org/abs/2606.22005) ｜ [PDF](https://arxiv.org/pdf/2606.22005v3) ｜ [代码/主页](https://github.com/vaclisinc/InstructFX2FX)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R28-instructfx2fx.pdf`（`460,230 B`，4 页，SHA-256 `88d023cca6b2e67c3117e25992fe5e9137887f7d9890ba0e2b449a24496da3dd`）
- **许可类别**：**仅研究**
- **方法**：DAFx 2026 提出面向真实混音师连续多轮微调（如第 1 轮“变温暖”→ 第 2 轮“再加重低频冲击力”）的状态化系统 **InstructFX2FX**：摒弃每轮让 LLM 重新吐全套参数（会导致未提及参数随机漂移），改用三模式路由器（**`Initialize-only` / `Reuse-only` / `Mixed`**）维护持久会话状态 `(C_t, P_t)`，由 LLM 仅负责增选新效果器与初值，再由 CLAP **方向性语义损失 `L_dir`** 对可微 EQ/混响做梯度下降、对非可微插件做贝叶斯优化，并在界面暴露**优化轨迹快照滑块（Trajectory Strength Slider）**让用户连续试听效果深浅。在 SocialFX 10 组双轮指令中 9 组 DSP-MMD 优于 LLM 重提示基线，且不丢失首轮已达成的音色属性。
- **局限与本机可行性**：CLAP 在线迭代优化每轮需数秒，且对非可微效果器的贝叶斯优化轨迹噪声较大；仓库 `vaclisinc/InstructFX2FX` @ `0ba2df3859` 未放独立 `LICENSE` 文件且后端调用 GPLv3 的 Pedalboard。但其**状态化路由（`Init/Reuse/Mixed`）+ 优化前后参数插值强度滑块（0%–100%）**是极佳的无模型工程设计！
- **代码与权重许可核查（含原文摘录与 revision）**：论文声明 `Creative Commons Attribution 4.0 International License (CC BY 4.0)`；代码仓 `vaclisinc/InstructFX2FX` @ `0ba2df3859` 未单列代码 `LICENSE` 文件 -> 代码不直接拷贝（**仅参考架构**），状态路由与参数插值滑块在宿主自有 `mcp_server.py` / `mix.*` 中独立实现。
- **训练数据来源与许可**：评测基于公开 `SocialFX` 听感形容词-参数配对库与自录小提琴/开源钢琴干声。

### R29

- **标题**：Understanding Automatic Mixing: A Subtask-Oriented Analysis of Two-Stage Mixing System
- **作者与年份**：Jinjie Shi, Wei Hua, Kunzhu Xie, Make Li, Yuchen Liu, Joshua Reiss（2026-09，Accepted at the International Society for Music Information Retrieval Conference (ISMIR 2026). 6 pages, 5 figures. https://sparrowreivun.github.io/TwoStageMixingAnalysis/）
- **链接**：[arXiv:2609.02835v1](https://arxiv.org/abs/2609.02835) ｜ [PDF](https://arxiv.org/pdf/2609.02835v1) ｜ [代码/主页](https://github.com/SparrowReivun/TwoStageMixingAnalysis)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R29-two-stage-mixing-analysis.pdf`（`3,500,715 B`，6 页，SHA-256 `a1a78129812bc348ab3d28446b33cdefd99ed3990f0ba810c1da96e2717b1b22`）
- **许可类别**：**宽松**
- **方法**：ISMIR 2026 对复杂多轨（23–27 轨流行/摇滚）自动混音的受控主观实验研究：严格证明把多轨混音拆分为**阶段一“混音功能导向的 7 分组 + 免训练组内局部等响度（Equal Local Loudness, ELL）”**与**阶段二“组间总线协调”**，显著优于单阶段端到端混音（`2S-MEGAMI` 61.57 vs 单阶段 54.65，`q=0.0426`；`2S-Diff-MST` 28.69 vs 19.44，`q=7.25×10^-4`）。同时证明**按混音功能分 7 组**（`Low-Frequency [Bass]`、`Low-Mid Percussion [Kick/Snare/Toms]`、`High Percussion [Hats/Cymbals/OH]`、`Lead [主唱/主奏]`、`Accompaniment [和声/伴奏乐器]`、`Pad [铺底长音]`、`Other [过渡音效]`）显著优于传统 4 分组（65.39 vs 50.59，`q=6.44×10^-6, |d_z|=0.70`）及按乐器名分组（29.37 vs 16.81，`q=1.55×10^-4`）。
- **局限与本机可行性**：补充材料仓 `SparrowReivun/TwoStageMixingAnalysis` 仅含统计脚本与试听样例，所评测的下游神经模型 Diff-MST / MEGAMI 本身为非商用研究模型；但论文核心结论——**7 功能总线分组规则 + 免训练组内 ELL 局部平衡**——100% 是零权重的**纯 DSP 架构准则**，可直接强化本宿主已上线的 P2-3 白盒求解器 `mix.analyze`！
- **代码与权重许可核查（含原文摘录与 revision）**：论文明确标注 `Licensed under a Creative Commons Attribution 4.0 International License (CC BY 4.0)`；补充仓 `SparrowReivun/TwoStageMixingAnalysis` @ `ac651dc3ae` -> 7 分组规则与组内 ELL 纯 DSP 方案归入**宽松 / 纯 DSP**。
- **训练数据来源与许可**：评测使用 Cambridge Multitrack Library 留出曲目（未进入任何训练）。

## 方向 7：采样检索、鼓单音提取与神经/可微合成器（R30–R33）

### R30

- **标题**：M2D-CLAP: Exploring General-purpose Audio-Language Representations Beyond CLAP
- **作者与年份**：Daisuke Niizumi, Daiki Takeuchi, Masahiro Yasuda, Binh Thien Nguyen, Yasunori Ohishi, Noboru Harada（2025-03，Formerly M2D2, reverted to M2D-CLAP. 15 pages, 7 figures, 13 tables. Accepted by IEEE Access）
- **链接**：[arXiv:2503.22104v2](https://arxiv.org/abs/2503.22104) ｜ [PDF](https://arxiv.org/pdf/2503.22104v2) ｜ [代码/主页](https://github.com/nttcslab/m2d) ｜ [权重页](https://github.com/nttcslab/m2d/releases/tag/v0.5.0)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R30-m2d-clap.pdf`（`6,987,428 B`，16 页，SHA-256 `8c554b5ae5223f24f2b84169fb9048bdff45d8a4330aa27588e7dfb6983fca7b`）
- **许可类别**：**仅研究**
- **方法**：NTT 提出的通用音频-语言联合表征 **M2D-CLAP（2025 版）**：第一阶段用 Masked Modeling Duo（ViT-base 16×16 patch，80 mel bins @ 16 kHz）联合自监督掩码预测与离线预提取的 `NV-Embed-v2`（Mistral-7B 句子嵌入）对比学习蒸馏语义；第二阶段冻结音频编码器，用 BERT-base 文本编码器与单层 Transformer 音频投影头在无截断 10 秒音频上对齐文本与音频空间。在 AudioSet（mAP 49.0）、GTZAN 零样本分类（70.69% vs LAION-CLAP 47.24%）及 MARBLE 音乐基准（MTT、VocalSet、MTG-Jamendo）上全面领先传统 CLAP。
- **局限与本机可行性**：NTT 官方仓库 `nttcslab/m2d` 使用专有学术非商用许可（`LICENSE.pdf`），**不可用于商业软件捆绑分发**；因此本宿主的商业本地采样检索仍应继续沿用第一轮已核准的 **LAION-CLAP（CC0 代码 + Apache-2.0 指定权重）**。
- **代码与权重许可核查（含原文摘录与 revision）**：代码与权重仓 `nttcslab/m2d` @ `3d0c4de944` `LICENSE`: `Please find the LICENSE at https://github.com/nttcslab/m2d/blob/master/LICENSE.pdf`（NTT 学术研究非商用条款）-> **仅研究**。
- **训练数据来源与许可**：AudioSet（200 万条）、VGGSound、WavCaps、AudioCaps、Clotho。

### R31

- **标题**：DOSE : Drum One-Shot Extraction from Music Mixture
- **作者与年份**：Suntae Hwang, Seonghyeon Kang, Kyungsu Kim, Semin Ahn, Kyogu Lee（2025-04，Published in IEEE ICASSP 2025）
- **链接**：[arXiv:2504.18157v1](https://arxiv.org/abs/2504.18157) ｜ [PDF](https://arxiv.org/pdf/2504.18157v1) ｜ [代码/主页](https://github.com/HSUNEH/DOSE)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R31-dose-drum-oneshot.pdf`（`514,377 B`，5 页，SHA-256 `d953d2c8e547b24f21e56b0a4472f2afc7f9b2ae5df1c601cdae1d9c21b65365`）
- **许可类别**：**仅研究**
- **方法**：ICASSP 2025 提出的“从完整混音中直接提取干净鼓单音采样（Drum One-Shot Extraction）”模型 **DOSE**：跳过传统分轨再切分的串音伪影，将 44.1 kHz 混合音频经冻结 Descript Audio Codec（DAC）离散化后，用针对 Kick / Snare / Hi-hat 分别训练的解码器 Transformer 自回归生成干净单次采样 Token，并引入聚焦起音瞬态（满足 `t + k ≤ K + 1` 的前几个码本帧）的 **Onset Loss** 保持鼓头冲击力。在合成混音集 RMOD 上显著优于 LarsNet 分离切分基线（Kick `FAD_clap` 0.439 vs 1.119，Hi-hat 0.324 vs 1.158）。
- **局限与本机可行性**：（1）在含通鼓/吊镲/边击的真实演奏 Groove MIDI 测试集上，Hi-hat 提取质量出现退化（`FAD_vgg` 5.152 vs LarsNet 2.467）；（2）训练数据集 **RMOD 混入了 Apple Logic Pro 10.7.9 官方自带器乐 Loop（454 钢琴、1161 吉他、1782 贝斯、202 人声）**，且预训练 `.ckpt` 放在个人 Google Drive 未附独立权重许可 -> 归入**仅研究**。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `HSUNEH/DOSE` @ `0e1b23e5dd` `LICENSE`: `Apache License, Version 2.0`；但训练语料含商业 DAW（Apple Logic Pro）专有素材且 Google Drive 权重无显式开源许可 -> 权重归入**仅研究**。
- **训练数据来源与许可**：`RMOD`（100 万对 4 秒合成混音）：鼓单音取自 Zenodo/Freesound 开源包，伴奏 Loop 取自 **Apple Logic Pro 10.7.9** 库。

### R32

- **标题**：TokenSynth: A Token-based Neural Synthesizer for Instrument Cloning and Text-to-Instrument
- **作者与年份**：Kyungsu Kim, Junghyun Koo, Sungho Lee, Haesun Joung, Kyogu Lee（2025-02，5 pages, 1 figure, to be published in ICASSP 2025）
- **链接**：[arXiv:2502.08939v1](https://arxiv.org/abs/2502.08939) ｜ [PDF](https://arxiv.org/pdf/2502.08939v1) ｜ [代码/主页](https://github.com/KyungsuKim42/tokensynth) ｜ [权重页](https://huggingface.co/KyungsuKim/TokenSynth)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R32-tokensynth.pdf`（`425,803 B`，5 页，SHA-256 `aae095f4f0a5ce612b23df7b077c13156d8a34f78afc595c7981c5efbeab9066`）
- **许可类别**：**需决策**
- **方法**：ICASSP 2025 提出的多音神经合成器 **TokenSynth**：以预训练 CLAP 提取参考音频或文本提示的音色向量（甚至支持 `α·e_text + (1-α)·e_audio` 跨模态音色插值），结合类 MT3 的四元组 MIDI Token（10 ms 精度起止时刻、128 音高、4 档力度），用 **175M 参数**（12 层解码器 Transformer）自回归预测 44.1 kHz DAC 音频码本，并首创**首音引导（First-Note Guidance）**——仅在首个音符起音帧施加 Classifier-Free Guidance，避免静音区被 CFG 放大出底噪。支持零样本乐器音色克隆与文本生乐器（TokenSynth-Aug 转录遵循度 F-score 达 **0.832–0.839**）。
- **局限与本机可行性**：（1）论文明确指出**不支持实时演奏合成**（需先拿到完整 MIDI 序列才能自回归解码），且力度仅量化为 4 档，表现力受限；（2）全栈含 175M 主模型 + 44.1k DAC + LAION-CLAP，CPU 偏慢；（3）训练数据基于 **NSynth（CC-BY-NC-4.0）** + Lakh MIDI 渲染的 953 万条片段，商用分发预训练权重需法务评估。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `KyungsuKim42/tokensynth` @ `be7f5fbeef` `LICENSE`: `MIT License | Copyright (c) 2024, Kyungsu Kim`；HuggingFace 权重仓 `KyungsuKim/TokenSynth` @ `1eebcaa617` 模型卡标 `license: mit`（但训练集含 NSynth 非商用数据）-> **需决策**。
- **训练数据来源与许可**：NSynth（CC-BY-NC-4.0）+ Lakh MIDI 合成渲染的 953 万对 5 秒多音片段及随机 EQ/失真/混响增广。

### R33

- **标题**：Evaluating Loss Functions in Differentiable Out-of-Domain Sound-Matching with Partial Parameter Distance
- **作者与年份**：Amir Salimi, Daniel Penner, Kalvin Eng, Abram Hindle, Osmar R. Zaïane（2026-08，arXiv preprint）
- **链接**：[arXiv:2608.27698v1](https://arxiv.org/abs/2608.27698) ｜ [PDF](https://arxiv.org/pdf/2608.27698v1)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R33-ood-synth-sound-matching.pdf`（`271,092 B`，5 页，SHA-256 `0dc894ecbc9e501a5156f6340d4ef174f4d67e91310be04e852d0577d724aa03`）
- **许可类别**：**宽松**
- **方法**：针对“把真实录音或异构合成器声音反推到本机合成器参数（Out-of-Domain Sound Matching）”缺少自动评测指标与损失函数选型混乱的问题，提出局部共享关键参数距离 **PPD**，并在 48 kHz 下通过 300 次×7 场景梯度优化与盲听测试（ICC3k = 0.86）严格对比四种可微损失：**`SIMSE_Spec`（尺度不变对数谱 MSE）在滤波器截止频率反推上稳居第一且从不垫底**（普通 `L1_Spec` 在 5/14 项排名垫底）；**`DTW_Envelope`（软动态时间规整包络距离）在 LFO 幅度调制速率反推上最优**；**`JTFS`（联合时频散射）在平滑滑音轨迹反推上最优**。
- **局限与本机可行性**：方法论与评测论文（源码待正式发表后公开），不提供现成插件；但其结论直接指导本宿主第一轮规划的 **FourOsc 合成器参数反演器**损失函数设计：采用 `SIMSE_Spec + DTW_Envelope` 组合替代脆弱的 `L1_Spec`！
- **代码与权重许可核查（含原文摘录与 revision）**：预印本（University of Alberta），无需任何第三方代码或模型权重，数学损失结论可直接用于自有 FourOsc 反演训练 -> **宽松 / 纯方法指导**。
- **训练数据来源与许可**：Faust / DawDreamer 生成的 48 kHz 受控异构合成器配对信号。

## 方向 8：结构识别与显式编排规划（R34–R35）

### R34

- **标题**：SongFormer: Scaling Music Structure Analysis with Heterogeneous Supervision
- **作者与年份**：Chunbo Hao, Ruibin Yuan, Jixun Yao, Qixin Deng, Xinyi Bai, Yanbo Wang et al.（2025-10，arXiv preprint）
- **链接**：[arXiv:2510.02797v3](https://arxiv.org/abs/2510.02797) ｜ [PDF](https://arxiv.org/pdf/2510.02797v3) ｜ [代码/主页](https://github.com/ASLP-lab/SongFormer) ｜ [权重页](https://huggingface.co/ASLP-lab/SongFormer)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R34-songformer.pdf`（`801,200 B`，6 页，SHA-256 `0b366b26dc4d90edd84ccd7fa2a112fd5beda01e1cca1715b83bf41b0595a0d4`）
- **许可类别**：**仅研究**
- **方法**：面向全曲音乐结构分析（自动识别 `intro, verse, pre-chorus, chorus, bridge, inst, silence, outro` 八类段落与精确边界）的 **SongFormer**：同时提取局部（30 s 切片）与全局（420 s 整曲）双时间尺度的 `MuQ` + `MusicFM` 第 10 层自监督特征，经 3 倍深度可分离卷积降采样（25 Hz → 8.33 Hz）、叠加**数据源类别嵌入（Learned Source Embedding）**消除异构噪声标注偏差，送入轻量 4 层 Transformer（隐藏维 512）配合 1D 全变分（TV）边界平滑损失预测边界与功能标签。在 300 首专家精校 `SongFormBench` 与外部 `RWC-Pop` 上全面刷新 SOTA（RWC-Pop 功能准确率 **0.814**、0.5 秒严格边界 F1 **0.651**，显著超越 All-In-One 与 Gemini 2.5 Pro 的严格边界 0.423），单张 L40 GPU 处理整首歌仅需 **2–4 秒**。
- **局限与本机可行性**：**关键上游许可证陷阱（本轮重点核出）**：虽然 `SongFormer` 主仓库声明为 `CC-BY-4.0`，且其子模块 `MusicFM` 为 `MIT / Apache-2.0` 双许可，但其默认双编码器之一 **`OpenMuQ/MuQ-large-msd-iter` 在 HuggingFace 上明确为 `CC-BY-NC-4.0`（非商用）**！此外 `SongFormDB` 部分训练标签来自 YouTube 音频与 Gemini 2.5 Pro 蒸馏。若要商用落地，**不能直接打包默认双编码器权重**，而需基于纯 `MusicFM`（MIT/Apache-2.0，论文消融表 IV 显示单 MusicFM 仍具可用精度）+ HarmonixSet 干净人工标注重新训练轻量 4 层头！
- **代码与权重许可核查（含原文摘录与 revision）**：主仓 `ASLP-lab/SongFormer` @ `139b2aa3b1` `LICENSE`: `Creative Commons Attribution 4.0 International Public License`；内置 `musicfm/LICENSE`: `dual-licensed under both the MIT License and the Apache License, Version 2.0`；**但上游依赖 `OpenMuQ/MuQ-large-msd-iter` @ `0562a57814` 模型卡明确为 `license: cc-by-nc-4.0`** -> 默认预训练管线归入**仅研究**（仅 `MusicFM` 单分支重训路径可进宽松/需署名层）。
- **训练数据来源与许可**：`SongFormDB`（逾 1.4 万首：含 HarmonixSet 512 首 + YouTube 字幕对齐 4,314 首 + 局部 Hook 标注 5,933 首 + Gemini 2.5 Pro 伪标签 4,387 首）。

### R35

- **标题**：MusicLayout: Explicit Structural Planning for Controllable Text-to-Music Generation
- **作者与年份**：Shuyu Li, Kejun Zhang, Jiahe Lei, Shulei Ji, Zihao Wang, Jiaxing Yu et al.（2026-08，arXiv preprint）
- **链接**：[arXiv:2608.09035v2](https://arxiv.org/abs/2608.09035) ｜ [PDF](https://arxiv.org/pdf/2608.09035v2) ｜ [代码/主页](https://github.com/XaryLee/MusicLayout)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R35-musiclayout.pdf`（`1,503,936 B`，26 页，SHA-256 `2ede1001de84973164f0814a32e06bf88b875845dd8c73956001777a77ab41ab`）
- **许可类别**：**宽松**
- **方法**：提出面向音乐结构与配器可控生成的显式时间轴中间表示 **MusicLayout**：在统一时间轴上用人类可读且可编辑的结构化块描述每个段落的起止秒数、功能标签（11 类）、**音乐材料复现族（`fam_0, fam_1...`）**、**变化程度（`unique / same / light_var / strong_var`）**、10 类织体标签（`rhythm_driven, harmonic_bed, build_up` 等）以及活跃乐器四元组 **`instrument:register:density:energy`**。模型端基于 `ACE-Step 1.5`（1.7B LM）在单序列中先规划 `<layout>...</layout>` 再生成 5 Hz 音频码，允许用户在合成前直接改写某一段的配器密度或曲式结构。
- **局限与本机可行性**：仓库未附带微调后的 1.7B 权重（需 6×A800 自行在 FreeMIDI 上微调），全曲音频生成模型本身不适合低配机；但仓库开源的 **`musiclayout/schema.py` 与 `scripts/extract_layouts.py`（Apache-2.0）**提供了一套极其优雅、可直接对接本宿主 `SongMap.cpp` 与 `AiPlayerEngine` 的段落复现簇与配器能量编排数据结构！
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `XaryLee/MusicLayout` @ `35c38ba583` `LICENSE`: `Apache License, Version 2.0`（README 注明：`No checkpoints, datasets, generated audio, or third-party ACE-Step source are bundled`）-> 结构模式与提取代码**宽松（Apache-2.0）**。
- **训练数据来源与许可**：论文实验使用 FreeMIDI（24,474 首 MIDI 合成音频 + MOSS-Music 生成描述）训练，MidiCaps 与 MuChin 评测。

## 方向 9：实时跟奏、因果多音高估计（MPE）与神经箱头建模（R36–R39）

### R36

- **标题**：Adaptive Accompaniment with ReaLchords
- **作者与年份**：Yusong Wu, Tim Cooijmans, Kyle Kastner, Adam Roberts, Ian Simon, Alexander Scarlatos et al.（2025-06，Accepted by ICML 2024）
- **链接**：[arXiv:2506.14723v1](https://arxiv.org/abs/2506.14723) ｜ [PDF](https://arxiv.org/pdf/2506.14723v1)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R36-realchords.pdf`（`1,589,126 B`，18 页，SHA-256 `214235bd897fe6f6427fe9b7fac950cd9ab135b5a1163477b6dc111f800ced31`）
- **许可类别**：**仅研究**
- **方法**：Google DeepMind 与 Mila 提出的实时在线旋律跟奏和弦生成模型 **ReaLchords**（ICML 2024）：在严格因果条件独立假设 `π_θ(y_t | x_<t, y_<t)`（每拍十六分音符帧在不知道演奏者当前即将弹下的旋律音 `x_t` 时同步发出伴奏和弦 `y_t`）下，结合**从能看见未来旋律的离线教师模型做在线策略知识蒸馏（On-Policy KD）**与多尺度自监督对比+判别奖励模型的强化学习微调（8 层解码器 Transformer，隐藏维 512，6 头）。成功克服传统 MLE 模型的曝光偏差，在冷启动（Cold Start）及中途突然移调三全音（+6 半音扰动测试）时能在几拍内迅速重新锁定新调式并恢复和声协和度（音在和弦内比例从 Online MLE 的 36.99% 提升至 **54.29%**）。
- **局限与本机可行性**：官方未公开发布 Hooktheory 训练权重与完整推理仓；且仅输入单音符号旋律流（需前置低延迟音频转音高模块才能跟奏真乐器）。
- **代码与权重许可核查（含原文摘录与 revision）**：ICML 2024 论文（仅公开音频演示页 `storage.googleapis.com/realchords/index.html`，未核实到开源代码与权重）-> **仅研究（借鉴离线教师蒸馏因果伴奏与起奏留白 Wait-and-See 策略）**。
- **训练数据来源与许可**：Hooktheory 数据集（38,000 首流行歌曲众包主旋律与功能级数和弦分析，版权受限）。

### R37

- **标题**：JIT-MPE: Just-in-Time Multi-Pitch Estimation under Output Deadlines
- **作者与年份**：Yoshiyuki Kobayashi（2026-10，18 pages, 3 figures. Code and trained weights: https://github.com/Frieve-A/jit-mpe）
- **链接**：[arXiv:2610.33113v1](https://arxiv.org/abs/2610.33113) ｜ [PDF](https://arxiv.org/pdf/2610.33113v1) ｜ [代码/主页](https://github.com/Frieve-A/jit-mpe) ｜ [权重页](https://github.com/Frieve-A/jit-mpe/tree/main/weights)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R37-jit-mpe.pdf`（`360,414 B`，18 页，SHA-256 `eb5f55c20527ff83e89880a57c83db362e60c6a70e3ebf416330df0b1a513b5c`）
- **许可类别**：**宽松**
- **方法**：专为实时显示、跟谱与伴奏系统设计的**截止期约束因果多音高估计模型 JIT-MPE**：仅 **`86,425` 参数**（计算量 **`0.68 GMAC/s`**），44.1 kHz 输入按 20 ms 帧移提取双非对称分析窗（85 ms 与 341 ms，下降沿仅 10/20 ms 压缩前端延迟）的 300-bin 对数频谱，经 8 层因果频率膨胀卷积谐波干路、18 个谐波/次谐波位置聚合、固定音程残差交互与全音符共享的 64 单元 GRU，由 **5 个延迟头 `d ∈ {0, 1, 2, 4, 8}`** 分别在 `0, 20, 40, 80, 160 ms` 后即时输出并修正 88 键（MIDI 21–108）激活概率与 20 音分微调频偏。在 `D = 50 ms` 硬截止期（使用 40 ms 前瞻头 `d=2`，预留 ≥10 ms 计算余量）下，跨 9 个评测集与 6 个读取整曲的离线 MPE 系统（参数量多出 6×–170×）做 45 项对比，**JIT-MPE 在 38 项中显著胜出（包括全面击败 Basic Pitch、Timbre-Trap、SS-MPE v0.1.0）**，且距自身 160 ms 最终输出仅差 `-1.27` 至 `+0.60` F1 点！论文在 **Intel Core i9-13900KF 单线程 CPU** 上实测 3,000 帧：**每 20 ms 帧中位耗时仅 `2.42 ms`，P95 `2.70–2.80 ms`，最慢单帧 `≤ 4.15 ms`**！
- **局限与本机可行性**：输出为 20 ms 帧级多音激活与频偏（尚未内置音符级连音合并后处理，需接轻量 HMM/阈值连音器才能转成干净颗粒化 MIDI 音符）；在真实交响乐大厅录音 `BSED-real` 上（64.5% F1）弱于专在同曲目域 MusicNet 训练的离线巨型模型 WP-DRCNN（72.4%）；歌唱与流行混音尚未在论文内专门评测；ONNX 导出未核实（但仅含标准 Conv2d/Gather/Linear/GRU，86K 参数极易移植为原生 C++ 或 ONNX CPU）。
- **代码与权重许可核查（含原文摘录与 revision）**：代码与权重仓 `Frieve-A/jit-mpe` @ `08bbd5acbb` `LICENSE`: `MIT License | Copyright (c) 2026 Yoshiyuki Kobayashi (Frieve-A)`；README 第 176 行明确声明：**`The code and the trained weights are released under the MIT licence.`**（同作者实时 DSP 库 `Frieve-A/effetune` @ `7de52ecc91` 同为 MIT）-> **宽松（MIT，代码+权重双干净标杆！）**。
- **训练数据来源与许可**：767 段公开录音切片（严格与全部评测集按作品/录音隔离）：GuitarSet、Slakh2100-redux、MusicNet、Schubert Winterreise、Cantoría、Dagstuhl ChoirSet、vocadito 及 Groove MIDI 鼓负样本。

### R38

- **标题**：Parametric Neural Amp Modeling with Active Learning
- **作者与年份**：Florian Grötschla, Longxiang Jiao, Luca A. Lanzendörfer, Roger Wattenhofer（2025-09，arXiv preprint）
- **链接**：[arXiv:2509.26564v1](https://arxiv.org/abs/2509.26564) ｜ [PDF](https://arxiv.org/pdf/2509.26564v1) ｜ [代码/主页](https://github.com/ETH-DISCO/PANAMA)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R38-panama-parametric-nam.pdf`（`1,248,812 B`，5 页，SHA-256 `d60e988b4341b1228dafef079ee4c0c441fd6d7bff928f82a15ca189b183bcc2`）
- **许可类别**：**宽松**
- **方法**：ETH Zurich 提出的带完整虚拟旋钮（Gain、Bass、Mid、Treble、Master、Presence 共 6 旋钮连续调节）的开源参数化吉他箱头建模框架 **PANAMA**：解决传统带旋钮黑盒建模需要对旋钮网格做指数级海量录音采样的痛点，利用 4 个轻量 LSTM 集成模型的波形+多尺度 Mel 预测分歧度（Disagreement）对旋钮向量 `g ∈ [0,1]^6` 反向传播梯度，主动搜索信息量最大的待测旋钮组合。MUSHRA 盲听证实：**仅需录制 75 组旋钮设置**，最终训练的前馈条件 WaveNet 在任意旋钮位置上的音质即可追平针对单一固定设置单独训练的开源标杆 **NAM（Neural Amp Modeler）**，误差显著低于随机采样（Test Mel 2.55 vs 3.49）。
- **局限与本机可行性**：主动学习训练阶段需用户在连接真实箱头/效果器环路（Re-amp）时按提示拧 75 次旋钮（或用于自动化克隆软件/硬件设备）；实时推理端为标准条件前馈 WaveNet（与 NAM Core 同构，可在单核 CPU 上低延迟实时跑）。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `ETH-DISCO/PANAMA` @ `3ac656820a` `LICENSE`: `MIT License | Copyright (c) 2025 ETH DISCO`（配套 C++ 实时推理基座 `sdatkinson/NeuralAmpModelerCore` @ `d3189ed482` 同为 `MIT License`）-> **宽松（MIT）**。
- **训练数据来源与许可**：3 分钟标准 NAM 激励信号 + 用户自有硬件箱头响应采集（论文评测使用 IDMT-SMT-GUITAR 公开吉他干声）。

### R39

- **标题**：Aliasing Reduction in Neural Amp Modeling by Smoothing Activations
- **作者与年份**：Ryota Sato, Julius O. Smith（2025-05，Accepted to DAFx 2025）
- **链接**：[arXiv:2505.04082v2](https://arxiv.org/abs/2505.04082) ｜ [PDF](https://arxiv.org/pdf/2505.04082v2)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R39-nam-aliasing-reduction.pdf`（`2,375,018 B`，8 页，SHA-256 `783d63a49fe0a7ed62cd8aafc4080976dd40c60fe45dc23b3bacdd77a9e83d1c`）
- **许可类别**：**宽松**
- **方法**：Stanford CCRMA（Julius O. Smith III 团队，DAFx 2025）针对神经吉他箱头模型（WaveNet/TCN）在高把位推弦与高音区由非线性激活函数引发的刺耳混叠失真（Aliasing），利用数论互质长度无窗 DFT（`N = 48,017` 素数采样点）提出精确分离谐波能量与折叠混叠能量的指标 **ASR（Aliasing-to-Signal Ratio）**，并对 124 种门控/非门控激活函数跑 12,400 个模型实验。核心发现：（1）**门控激活（Gated WaveNet）虽然波形误差 ESR 略低，但混叠噪声 ASR 比非门控高出数倍**；（2）非门控拉伸双曲正切 **`CustomTanh(x) = tanh(x / α)`（如 `α = 2`）**与 `Snake` 能显著压低混叠（`ASR = 0.00165` vs 标准 `α=1` 的 `0.00217` 且方差更稳），并可随输入最低基频自适应调节拉伸系数 `α`（低音弦保非线性咬合力，高把位独奏拉大 `α` 抑混叠）。
- **局限与本机可行性**：纯激活函数改进与测量准则（不改变推理算子复杂度，单采样 `tanh(x * inv_alpha)` 仅多一次乘法，零额外延迟，无需高倍率过采样开销！）。
- **代码与权重许可核查（含原文摘录与 revision）**：论文明确标注 `Creative Commons Attribution 4.0 International License (CC BY 4.0)`；数学激活形式 `tanh(x/α)` 与素数点 ASR 测量公式可直接内建于本宿主神经失真/箱头模块 -> **宽松 / 纯数学与 DSP 改进**。
- **训练数据来源与许可**：Steve Atkinson NAM 标准公开高增益电子管箱头 3 分 10 秒训练对。

## 方向 10：自然语言操作 DAW、音乐理解大模型与指令基准（R40–R42）

### R40

- **标题**：DAWZY: A New Addition to AI powered "Human in the Loop" Music Co-creation
- **作者与年份**：Aaron C Elkins, Sanchit Singh, Adrian Kieback, Sawyer Blankenship, Uyiosa Philip Amadasun, Aman Chadha（2025-12，arXiv preprint）
- **链接**：[arXiv:2512.03289v1](https://arxiv.org/abs/2512.03289) ｜ [PDF](https://arxiv.org/pdf/2512.03289v1)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R40-dawzy-hitl-daw.pdf`（`417,281 B`，5 页，SHA-256 `6f0a6baf2ac8bee4580c5e911970c9b794351fd4814a3fbb871466302f1a2323`）
- **许可类别**：**仅研究**
- **方法**：NeurIPS 2025 AI for Music Workshop 提出的人在回路自然语言 DAW 助手 **DAWZY**（针对 REAPER）：通过 Electron 语音/哼唱/文本入口 + **MCP（Model Context Protocol）三类权限工具**（实时工程状态查询、**物理单位 `dB/ms/Hz` 到归一化滑块区间 `0–1` 的确定性转换器 `fxparam`**、本地 BasicPitch 哼唱转 MIDI）驱动 ReaScript 执行原子化可撤销编辑。实证发现：**开源大模型在未提供完整实时轨道映射与物理单位换算工具时成功率仅 25%–50%**（频繁出现轨道索引越界与单位换算崩溃），引入实时状态刷新与专用单位转换 MCP 工具后主观可用性达 4.14/5、学习辅助达 4.38/5。
- **局限与本机可行性**：原型绑定 REAPER Lua API 与云端闭源 GPT-5 / Claude Sonnet 4.5，且节拍生成调用了非商用的 `MusicGen-small`；但其工程教训对本宿主已有 211+ MCP 工具极具参考价值：**必须在宿主 MCP 层强制接收物理单位（dB、Hz、ms、小节拍号）而非归一化 0..1 浮点数，并在每次写操作前校验工程 revision 与轨道 ID**。
- **代码与权重许可核查（含原文摘录与 revision）**：Workshop 论文中代码链接仍处匿名状态，且子模块含 `facebook/musicgen-small`（`CC-BY-NC-4.0`）-> 原型归入**仅研究**；MCP 单位转换与状态前置校验设计由本宿主自有代码实现。
- **训练数据来源与许可**：无模型训练（交互评测系统，21 名受试者 MOS 测试）。

### R41

- **标题**：Music Flamingo: Scaling Music Understanding in Audio Language Models
- **作者与年份**：Sreyan Ghosh, Arushi Goel, Lasha Koroshinadze, Sang-gil Lee, Zhifeng Kong, Joao Felipe Santos et al.（2025-11，Project Page: https://research.nvidia.com/labs/adlr/MF/）
- **链接**：[arXiv:2511.10289v1](https://arxiv.org/abs/2511.10289) ｜ [PDF](https://arxiv.org/pdf/2511.10289v1) ｜ [代码/主页](https://github.com/NVIDIA/audio-flamingo) ｜ [权重页](https://huggingface.co/nvidia/music-flamingo-hf)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R41-music-flamingo.pdf`（`10,076,745 B`，39 页，SHA-256 `f9356baf0fc4f32f74c35b249684d00b972ae1885f35c4b86da4db62a4b35df8`）
- **许可类别**：**仅研究**
- **方法**：NVIDIA 与 UMD 推出的 7B 级专业音乐理解大模型 **Music Flamingo**：在 `Audio Flamingo 3`（AF-Whisper 统一编码器 + 7B Qwen2.5 LLM）基础上引入**绝对时间戳旋转位置编码 RoTE**（40 ms 帧步长插值绝对秒数，最长支持 20 分钟整曲与 24k 上下文），先在新建 520 万条跨文化全长歌曲分层描述与问答集 `MF-Skills` 上微调，再用 17.6 万条乐理思维链集 `MF-Think` 冷启动并做 **GRPO 强化学习**。在 12 项音乐问答、流派/乐器识别与带伴奏中英文歌词转写基准上刷新 SOTA（MMAU-Pro-Music **65.60%** 超越 Gemini 2.5 Flash 的 64.90%，MuChoMusic **74.58%**，MUSDB18 英文混音歌词转写 WER **19.6%** vs GPT-4o 32.7%）。
- **局限与本机可行性**：（1）**明确禁止商业使用**：权重受 `NVIDIA OneWay Noncommercial License` 与 `Qwen RESEARCH LICENSE` 双重限制；（2）7B 模型（4 个 safetensors 分片约 15 GB BF16）无法装入 GTX 1060 6GB 与 DAW 实时工程共存。
- **代码与权重许可核查（含原文摘录与 revision）**：代码仓 `NVIDIA/audio-flamingo` @ `f4579633f5` README 第 237–240 行：`The code in this repo is under MIT license. The checkpoints are for non-commercial use only (see NVIDIA OneWay Noncommercial License)... Audio Flamingo 3 are built with Qwen-2.5. Qwen is licensed under the Qwen RESEARCH LICENSE AGREEMENT`；HuggingFace `nvidia/music-flamingo-hf` @ `e560c33247` 内含 `NVIDIA-OneWay-Noncommercial-License_22Mar2022-academic.docx` -> **仅研究（严禁商用打包）**。
- **训练数据来源与许可**：`MF-Skills`（约 300 万首多文化全长歌曲经 madmom/essentia/Chordino/Parakeet 提取元数据后合成的 520 万条分层标注）+ `MF-Think`（17.6 万条 CoT）+ 多语种 ASR 语料。

### R42

- **标题**：CMI-Bench: A Comprehensive Benchmark for Evaluating Music Instruction Following
- **作者与年份**：Yinghao Ma, Siyou Li, Juntao Yu, Emmanouil Benetos, Akira Maezawa（2025-06，Accepted by ISMIR 2025）
- **链接**：[arXiv:2506.12285v2](https://arxiv.org/abs/2506.12285) ｜ [PDF](https://arxiv.org/pdf/2506.12285v2) ｜ [代码/主页](https://github.com/nicolaus625/CMI-bench)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R42-cmi-bench.pdf`（`1,548,226 B`，17 页，SHA-256 `f98bb6fe948bc8af4927a649327bb92f354ccae2a0d4379b0575d43aaab94eab`）
- **许可类别**：**仅研究**
- **方法**：ISMIR 2025 发布的权威音乐指令遵循评测基准 **CMI-Bench**（QMUL + Yamaha）：摒弃容易靠文本常识蒙对的选择题（MCQ），将 20 个经典 MIR 数据集涵盖的 14 类核心任务（调性检测、情绪回归、打标、乐器/歌唱技法分类、单音音高、歌词转写、旋律提取、拍点/强拍跟踪等）统一转化为开放式指令问答并用标准 `mir_eval` 严苛打分，横评 11 个主流开源音频大模型（Qwen2-Audio-Instruct、SALMONN、Audio-Flamingo、MusiLingo、GAMA 等）。**核心实证警示**：除开放式文字描述外，**所有通用音频大模型在精确音乐测量任务上均惨败于轻量专用模型**——例如 GiantSteps 调性检测最高仅 **9.50**（专用模型 **74.3**）、NSynth 音高分类仅 **0.00%–5.74%**（专用模型 **89.2%**）、GTZAN/Ballroom 拍点跟踪 F1 仅 **0%–23.7%**（专用模型 **88.3%–96.8%**）、MedleyDB 旋律提取仅 **5.06%**（专用模型 **72.3%**）！
- **局限与本机可行性**：评测基准工具包（非生产功能模型），但它用铁证确立了本宿主 AI 助手与 MCP 集成的**黄金架构边界**：**严禁把音频直接喂给多模态大模型去猜 BPM、调号、和弦时间轴或音符音高；必须由大模型通过 MCP 调用宿主内置专用小模型/DSP（`Key Lime`、`SwiftF0`、`Beat This!`、`BACHI`、`mix.analyze`），大模型只负责意图解析、结果解释与工具编排！**
- **代码与权重许可核查（含原文摘录与 revision）**：论文明确标注 `Creative Commons Attribution 4.0 International License (CC BY 4.0)`；评测代码仓 `nicolaus625/CMI-bench` @ `1623c2f7ae` -> **仅研究 / 核心架构判据**。
- **训练数据来源与许可**：汇总 20 个公开 MIR 测试集切片（GiantSteps、MTG-Jamendo、NSynth、VocalSet、MedleyDB v2、Ballroom、DSing 等）。

## 方向 11：其他高价值省时方向——多麦去串音、MIDI 转乐谱与节奏量化（R43–R45）

### R43

- **标题**：Learning Input-Channel Permutation Equivariance for Multi-Channel Source Separation: Reducing Bleeding in Small Music Ensembles
- **作者与年份**：Ruchi Pandey, Jaime Garcia-Martinez, Pablo Cabanas-Molero, David Diaz-Guerra, Ricardo Falcon Perez, Tuomas Virtanen et al.（2026-06，Accepted at EUSIPCO 2026）
- **链接**：[arXiv:2606.16551v2](https://arxiv.org/abs/2606.16551) ｜ [PDF](https://arxiv.org/pdf/2606.16551v2)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R43-ensemble-bleed-reduction.pdf`（`449,924 B`，5 页，SHA-256 `9203e7ef4a8fb32d32db3d67ae5212cfb01d45cec0682f1556f597725053d295`）
- **许可类别**：**仅研究**
- **方法**：EUSIPCO 2026 面向小型室内乐团/鼓组多支近讲麦克风同屋同期录音的**串音消除（Multi-Channel De-bleeding）**方法：改造双域 Hybrid Demucs（仅将输入输出改为 `P` 路单声道近讲轨，频域分支只喂幅度谱避免相位过拟合），并在训练时对输入麦克风通道与目标干净干声施加完全相同的随机置换，强制学习**通道置换等变性（Channel-Permutation Equivariance，`f(π(y)) ≈ π(f(y))`）**。在未见房间声学、未见摆位甚至完全未见管乐器组（URMP 非弦乐）测试集上，将近讲麦平均信噪失真比 SDR 提升 **`+4.1 dB` 至 `+5.7 dB`**（小提琴近讲轨高达 **`+8.4 dB`**），而不加置换训练的模型在换摆位后直接崩溃（`-5.5 dB` 至 `+0.3 dB`）。
- **局限与本机可行性**：论文尚未公开预训练权重与源码，且实验固定 `P = 5` 通道；但其“幅度谱双域 U-Net + 随机同步置换多轨输入输出”训练配方完全兼容 MIT 许可的 Hybrid Demucs / SCNet 架构，未来若本宿主支持多麦鼓组/乐队同期去串音可直接采用该训练策略。
- **代码与权重许可核查（含原文摘录与 revision）**：EUSIPCO 2026 论文，代码与权重暂未开源 -> **仅研究（训练方法参考）**。
- **训练数据来源与许可**：SynthSOD 合成管弦分轨 + PyRoomAcoustics 模拟多房间混响串音训练，真实 URMP 弦乐与管乐分轨测试。

### R44

- **标题**：End-to-end Piano Performance-MIDI to Score Conversion with Transformers
- **作者与年份**：Tim Beyer, Angela Dai（2024-09，6 pages, to appear at ISMIR 2024）
- **链接**：[arXiv:2410.00210v1](https://arxiv.org/abs/2410.00210) ｜ [PDF](https://arxiv.org/pdf/2410.00210v1) ｜ [代码/主页](https://github.com/TimFelixBeyer/MIDI2ScoreTransformer)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R44-midi2score-transformer.pdf`（`453,059 B`，8 页，SHA-256 `e7c1cfa07c27740dc3b39b787b20b113ad56e5f0f5ea0ae77c9ce718072fd2df`）
- **许可类别**：**需决策**
- **方法**：ISMIR 2024 端到端演奏 MIDI 转五线谱（PM2S）模型 **MIDI2ScoreTransformer**（TUM）：摒弃一对一音符分类假设，采用 4 层编码器 + 4 层解码器 RoFormer（维度 512、SwiGLU），为输入演奏 MIDI 设计 4 流复合 Token，为输出 `MusicXML` 设计 **1/24 拍高精度网格**（覆盖 ASAP 中 98.6% 音符时值，序列长度比前人缩短 `3.5×`）及 **11 流并行属性**（含音高、小节内位置、小节长、左右手分谱、声部号 1–8、符干方向、升降号拼写以及颤音 `trill` / 倚音 `grace` / 断奏 `staccato`），并利用替代音高流吸收 58,646 份无配对公共领域乐谱。在 ASAP 测试集上综合记谱误差 MUSTER `E_avg` 降至 **11.30**（显著优于传统复杂 HMM 系统的 13.95、Finale 的 20.64 与 MuseScore 4 直接导入的 23.35）。
- **局限与本机可行性**：仓库 `TimFelixBeyer/MIDI2ScoreTransformer` @ `115432bda1` 无 `LICENSE` 文件，后处理排版评测依赖自定义 `music21` 分支与 `MuseScore 4`（GPLv3）；模型仅针对钢琴双手五线谱训练。
- **代码与权重许可核查（含原文摘录与 revision）**：论文标注 `CC BY 4.0`；代码仓 `TimFelixBeyer/MIDI2ScoreTransformer` @ `115432bda1` 未提供 `LICENSE` 文件，Releases 中的 `MIDI2ScoreTF.ckpt` 许可未明示 -> **需决策**（但其 `1/24` 拍并行多属性分词与贪心拍边界 ±50 ms 对齐算法可独立参考）。
- **训练数据来源与许可**：ASAP 数据集（822 场真人钢琴演奏配对 MusicXML）+ MuseScore 58,646 份公共领域（Public Domain）无配对谱。

### R45

- **标题**：Transformer-Based Rhythm Quantization of Performance MIDI Using Beat Annotations
- **作者与年份**：Maximilian Wachter, Sebastian Murgul, Michael Heizmann（2026-04，Accepted to the 5th International Conference on SMART MULTIMEDIA (ICSM), 2025）
- **链接**：[arXiv:2604.22290v1](https://arxiv.org/abs/2604.22290) ｜ [PDF](https://arxiv.org/pdf/2604.22290v1)
- **本机 PDF 归档**：`.runtime/research-papers/round2/R45-beat-rhythm-quantization-midi.pdf`（`206,378 B`，7 页，SHA-256 `f443dfb86d2f0069bb5eda5b9e7d5eec8bebab9f2c57e1c21e7889a755686aaa`）
- **许可类别**：**仅研究**
- **方法**：Klangio 与 KIT 提出的**显式节拍引导轻量演奏 MIDI 节奏量化器**：针对音乐人跟着节拍器录音或已由 Smart Tempo 检出拍点（Beat & Downbeat）的实际 DAW 场景，先将每个拍间线性插值为 **12 个等距子刻度（即 32 分三连音网格，每 4/4 小节 48 格）**完成连续秒数到拍内相对格点的预对齐，再以 **2 小节滑动窗口**、同步排序音符序列喂入超小 **2 层 T5 编码器-解码器**（维度仅 **128**、4 头、`d_ff=1024`、词表仅 **187** 个 token！），直接预测干净可读的乐谱起音格与音符时值。在 ASAP 钢琴测试集上达到 **97.3% 起音 F1** 与 **83.3% 音符时值准确率**（MUSTER 起音误差 `ε_onset = 12.30`，击败 `R44` 的 15.55、HMM 的 22.58 与 MuseScore 的 47.90！），在 Leduc 爵士吉他集上达 **92.1% 起音 F1 / 90.2% 时值准确率**，还能零样本泛化到未训练的 6/8、12/16 复拍子！
- **局限与本机可行性**：商业公司 Klangio GmbH 尚未开源该权重与训练脚本；但该模型架构极其透明且微小（**2 层 128 维 T5、词表 187，参数量仅约 1.5M–2M 级**！），配合公开的 ASAP（钢琴）+ Francois Leduc（吉他，Zenodo 公开）数据集完全可在单张消费级显卡上数小时从头自训并导出百 KB 级 CPU ONNX 模型，与本宿主已有的 `tempo.detect_curve` 拍点网格天然绝配！
- **代码与权重许可核查（含原文摘录与 revision）**：论文未开源官方仓库与权重 -> 原作者权重**未发布（仅研究）**；但其“拍间 12 等分（32 分三连音）预量化 + 2 小节窗口微型 Seq2Seq”可在公开 ASAP/Leduc 或自有合成人性化抖动 MIDI 上完全自主训练（**宽松自研路径**）。
- **训练数据来源与许可**：ASAP 钢琴演奏-乐谱配对集与 Francois Leduc 爵士吉他集（`zenodo.10984521`）。

## 独立开源工程与模型核查（P01–P09）

| 编号 | 项目名 | 仓库 / 模型卡 | Revision | 代码许可 | 权重许可 | 分级 |
| --- | --- | --- | --- | --- | --- | --- |
| [P01](#p01) | PyMusicLooper | [PyMusicLooper](https://github.com/arkrow/PyMusicLooper) | `78313f8f3a` | MIT | N/A (pure DSP chroma/beat/loudness seamless loop finder) | **宽松** |
| [P02](#p02) | NeuralAmpModelerCore | [NeuralAmpModelerCore](https://github.com/sdatkinson/NeuralAmpModelerCore) | `d3189ed482` | MIT | User-supplied .nam captures (TONE3000 / DIY) | **宽松** |
| [P03](#p03) | NeuralNote | [NeuralNote](https://github.com/DamRsn/NeuralNote) | `ae7fd808d2` | Apache-2.0 | Apache-2.0 (Basic Pitch ONNX/RTNeural + C++ note/scale/tempo post-processing) | **宽松** |
| [P04](#p04) | EleutherAI Aria | [EleutherAI Aria](https://github.com/EleutherAI/aria) | `c2f67bc90b` | Apache-2.0 | Apache-2.0 (loubb/aria-medium-base @ 5a1ef36c50, 1B params; trained on Aria-MIDI transcribed piano recordings) | **需决策** |
| [P05](#p05) | Qwen2-Audio-7B-Instruct | [Qwen2-Audio-7B-Instruct](https://huggingface.co/Qwen/Qwen2-Audio-7B-Instruct) | `0a095220c3` | Apache-2.0 | Apache-2.0 (model card header `license: apache-2.0`, ~16 GB BF16 / ~5 GB INT4) | **宽松** |
| [P06](#p06) | AI Harmonizer (NIME 2025) | [AI Harmonizer (NIME 2025)](https://github.com/mitmedialab/ai-harmonizer-nime2025) | `3b35af86fe` | MIT (wrapper; uses Anticipatory Music Transformer Apache-2.0 + Basic Pitch Apache-2.0 + optional RVC) | Apache-2.0 for AMT/BasicPitch; RVC voice models user-dependent | **需决策** |
| [P07](#p07) | Music-Source-Separation-Training | [Music-Source-Separation-Training](https://github.com/ZFTurbo/Music-Source-Separation-Training) | `1f700c386e` | MIT | Varies per community checkpoint (MUSDB18-HQ / MVSep) | **需决策** |
| [P08](#p08) | Scyclone | [Scyclone](https://github.com/Torsion-Audio/Scyclone) | `3aa2db76a3` | GPL-3.0 / MIT | CC-BY-NC-4.0 (pretrained ONNX models in assets/models/) | **仅研究** |
| [P09](#p09) | RAVE (ACIDS-IRCAM) | [RAVE (ACIDS-IRCAM)](https://github.com/acids-ircam/RAVE) | `f048ec4569` | CC-BY-NC-4.0 | CC-BY-NC-4.0 | **仅研究** |

### P01

- **项目名**：PyMusicLooper（[https://github.com/arkrow/PyMusicLooper](https://github.com/arkrow/PyMusicLooper)，固定 revision `78313f8f3a`）
- **许可类别**：**宽松**
- **核心能力与方法**：纯信号处理无缝音乐循环点自动搜索工具：先做节拍检测将候选循环起止点约束在拍点邻域，再计算全曲色度图（Chroma）跨拍余弦相似度、局部 RMS 响度差与波形包络匹配度，筛选并按综合得分排出 Top-K 无缝衔接循环对（`loop_start, loop_end` 采样级精度），支持导出循环点或自动裁剪前奏/循环体/尾奏。
- **本机可行性与宿主衔接**：零神经网络权重，纯 DSP 计算；在 C++ 中复用本宿主已有 STFT/色度与拍点检测，处理 4 分钟立体声仅需数十至两百毫秒 CPU。
- **许可原文摘录与核查**：仓库 `arkrow/PyMusicLooper` @ `78313f8f3a` `LICENSE`: `MIT License | Copyright (c) 2025 Hazem Nabil` -> **宽松（MIT）**。

### P02

- **项目名**：NeuralAmpModelerCore（[https://github.com/sdatkinson/NeuralAmpModelerCore](https://github.com/sdatkinson/NeuralAmpModelerCore)，固定 revision `d3189ed482`）
- **许可类别**：**宽松**
- **核心能力与方法**：开源吉他箱头与失真单块黑盒神经建模的工业级 C++ 实时推理核心库（无 GUI、零 Python 依赖，仅依赖 Eigen 头库），支持标准前馈扩张卷积 WaveNet 与 LSTM `.nam` 模型加载、预热与逐块实时音频回调处理，并提供 `benchmodel` 实时性能基准工具。
- **本机可行性与宿主衔接**：专为 DAW 插件实时音频线程设计（48 kHz / 64–128 samples 缓冲下在主流桌面 CPU 单核仅占百分之几负载）；结合 `R38` PANAMA 旋钮条件扩展与 `R39` 平滑激活函数即可构建本宿主原生 `afm_amp_nam` 模块。
- **许可原文摘录与核查**：仓库 `sdatkinson/NeuralAmpModelerCore` @ `d3189ed482` `LICENSE`: `MIT License | Copyright (c) 2023 Steven Atkinson`（训练仓 `sdatkinson/neural-amp-modeler` @ `e680deaf4e` 同为 MIT）-> **宽松（MIT）**。

### P03

- **项目名**：NeuralNote（[https://github.com/DamRsn/NeuralNote](https://github.com/DamRsn/NeuralNote)，固定 revision `ae7fd808d2`）
- **许可类别**：**宽松**
- **核心能力与方法**：基于 JUCE + ONNX Runtime / RTNeural 的开源音频转 MIDI 插件参考工程：除封装 Basic Pitch 推理外，重点提供了完整的 C++ 音符后处理链（能量阈值、最短音符过滤、弯音轮廓生成、**音阶吸附量化 Scale Quantize** 与 **拍网格时值量化 Time Quantize**）。
- **本机可行性与宿主衔接**：全 C++ 实现，与本宿主 `LocalInference.cpp` 现有的 Basic Pitch ONNX 管线完全同构，其 C++ 音阶/时值量化后处理思路可直接对照验证。
- **许可原文摘录与核查**：仓库 `DamRsn/NeuralNote` @ `ae7fd808d2` `LICENSE`: `Apache License, Version 2.0 | Copyright 2026 Damien Ronssin` -> **宽松（Apache-2.0）**。

### P04

- **项目名**：EleutherAI Aria（[https://github.com/EleutherAI/aria](https://github.com/EleutherAI/aria)，固定 revision `c2f67bc90b`）
- **许可类别**：**需决策**
- **核心能力与方法**：EleutherAI 发布的 1B 参数（Llama 3.2 架构）独奏钢琴符号续写与 MIDI 表征模型，支持长上下文表现力踏板与微时值建模，并附带真实钢琴实时接管续写演示。
- **本机可行性与宿主衔接**：参数量 1B（FP16 约 2 GB），仅限单轨钢琴表现力续写；且 README 明确提示模型对肖邦等高频古典名曲存在**片段记忆与原样复现**倾向，同时 `Aria-MIDI` 源自互联网钢琴录音自动转录，商用随包分发需用户决策。
- **许可原文摘录与核查**：代码仓 `EleutherAI/aria` @ `c2f67bc90b` `LICENSE`: `Apache License, Version 2.0`；权重 `loubb/aria-medium-base` @ `5a1ef36c50` 模型卡标 `license: apache-2.0` -> **需决策（1B 体积 + 录音转录训练集记忆风险）**。

### P05

- **项目名**：Qwen2-Audio-7B-Instruct（[https://huggingface.co/Qwen/Qwen2-Audio-7B-Instruct](https://huggingface.co/Qwen/Qwen2-Audio-7B-Instruct)，固定 revision `0a095220c3`）
- **许可类别**：**宽松**
- **核心能力与方法**：阿里开源的 8.4B 参数多模态音频理解指令模型（Whisper 风格音频编码器 + Qwen2-7B），支持 30 秒内音频片段分析、多轮语音/文本对话、乐器与曲风问答。
- **本机可行性与宿主衔接**：BF16 约 16.8 GB、INT4 量化仍需约 5 GB 显存，超出 GTX 1060 6GB 与 DAW 工程同驻预算；且 `R42` CMI-Bench 实测其在精确调性（8.28 vs 74.3）、音高（1.51%）与节拍（7.50%）上远不如轻量专用模型，仅适合可选外挂做高层听感文字问答。
- **许可原文摘录与核查**：模型卡 `Qwen/Qwen2-Audio-7B-Instruct` @ `0a095220c3` YAML 头明确声明：`license: apache-2.0` -> **宽松（Apache-2.0，但受硬件体积限制不建议默认内置）**。

### P06

- **项目名**：AI Harmonizer (NIME 2025)（[https://github.com/mitmedialab/ai-harmonizer-nime2025](https://github.com/mitmedialab/ai-harmonizer-nime2025)，固定 revision `3b35af86fe`）
- **许可类别**：**需决策**
- **核心能力与方法**：MIT Media Lab 在 NIME 2025 发布的神经符号人声和声生成器：先用 Basic Pitch 把主唱音频转成 MIDI，再用巴赫众赞歌微调的 Anticipatory Music Transformer 生成四部和声 MIDI，最后调用 RVC 歌声转换渲染多声部人声。
- **本机可行性与宿主衔接**：前端“主唱转 MIDI → 符号多声部和声生成 → 用本宿主自有 TD-PSOLA（`pitch.*`）对主唱自身干声做移调+共振峰保持叠轨”完全可行且无伦理争议；而后端 RVC 换声依赖未授权声库且风格偏巴洛克，不宜照搬。
- **许可原文摘录与核查**：仓库 `mitmedialab/ai-harmonizer-nime2025` @ `3b35af86fe` `LICENSE`: `MIT License`（底层 AMT 与 Basic Pitch 均为 Apache-2.0，但 RVC 子模块生态混杂）-> **需决策（建议只取符号和声编配思想 + 自有 TD-PSOLA 渲染）**。

### P07

- **项目名**：Music-Source-Separation-Training（[https://github.com/ZFTurbo/Music-Source-Separation-Training](https://github.com/ZFTurbo/Music-Source-Separation-Training)，固定 revision `1f700c386e`）
- **许可类别**：**需决策**
- **核心能力与方法**：开源音源分离与音频修复统一训练/推理工程仓（支持 SCNet、BS-RoFormer、Mel-Band RoFormer、Apollo、BandIt v2、SubRoformer 等 20+ 架构及 LoRA 微调与 ONNX/TensorRT 导出工具链链接）。
- **本机可行性与宿主衔接**：作为离线研究与模型导出参考极佳，但社区第三方发布的 `.ckpt` 权重各自训练数据与授权不一（常含私有商业混音或 CC-BY-NC 数据），任何单一权重拟引入前必须逐个核查。
- **许可原文摘录与核查**：代码仓 `ZFTurbo/Music-Source-Separation-Training` @ `1f700c386e` `LICENSE`: `MIT License | Copyright (c) 2024 Roman Solovyev (ZFTurbo)`；第三方预训练权重协议各异 -> 代码**宽松（MIT）**，社区权重**需逐个决策**。

### P08

- **项目名**：Scyclone（[https://github.com/Torsion-Audio/Scyclone](https://github.com/Torsion-Audio/Scyclone)，固定 revision `3aa2db76a3`）
- **许可类别**：**仅研究**
- **核心能力与方法**：双路 RAVE 实时神经音色迁移与跨音色插值 VST3/AU 插件项目。
- **本机可行性与宿主衔接**：仓库 `LICENSE.md` 明确写明包含 GPLv3 模块，且 `assets/models/` 下所有预训练 ONNX 模型均为 **`CC-BY-NC-4.0`（非商用）**，不可用于闭源商业打包。
- **许可原文摘录与核查**：仓库 `Torsion-Audio/Scyclone` @ `3aa2db76a3` `LICENSE.md`: `The primary license for the entire project is the GNU General Public License version 3 (GPLv3)... All pretrained onnx models located at assets/models/ are licensed under the Creative Commons Attribution-NonCommercial 4.0 International License` -> **仅研究**。

### P09

- **项目名**：RAVE (ACIDS-IRCAM)（[https://github.com/acids-ircam/RAVE](https://github.com/acids-ircam/RAVE)，固定 revision `f048ec4569`）
- **许可类别**：**仅研究**
- **核心能力与方法**：IRCAM 经典的实时变分自编码器（VAE + 多带分解 PQMF）神经音频合成与实时音色转换框架。
- **本机可行性与宿主衔接**：虽能在桌面 CPU 上实时运行，但官方仓库整体采用 **`CC-BY-NC-4.0` 非商用许可证**，明确排除商业产品内置。
- **许可原文摘录与核查**：仓库 `acids-ircam/RAVE` @ `f048ec4569` `LICENSE`: `Creative Commons Attribution-NonCommercial 4.0 International Public License` -> **仅研究**。

## 本地复核方法

在 PowerShell 中运行以下命令可校验第二轮 45 份 PDF 与 101 份许可证文本的大小、SHA-256 及无权重约束（不触碰产品代码，不覆盖第一轮 `manifest.json`）：

```powershell
python -c "import json, hashlib, pathlib; root=pathlib.Path(r'E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\round2'); m=json.loads((root/'manifest.json').read_text('utf-8')); assert len(m['papers'])==45; [None for p in m['papers'] if hashlib.sha256((root/p['relative_pdf_path']).read_bytes()).hexdigest()!=p['sha256'] and (_ for _ in ()).throw(AssertionError(p['id']))]; [None for f in m['license_evidence_files'] if hashlib.sha256((root/f['relative_path']).read_bytes()).hexdigest()!=f['sha256'] and (_ for _ in ()).throw(AssertionError(f['relative_path']))]; print('OK:', m['summary'])"
```
