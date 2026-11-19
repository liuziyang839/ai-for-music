# 和弦语料候选与来源核查

本轮用 `curl.exe` 查询 GitHub 仓库搜索、Hugging Face 数据集搜索和 Zenodo 记录搜索，然后核对相关候选的发布说明、许可和文件列表。GitHub 首轮匿名搜索在第 5 条查询后限流，随后分批重试。下表的大小优先用发布包或标注文件字节数，找不到发布包时用 GitHub 文件树或仓库索引估算。只列出和和声、乐谱或用于分桶的曲目元数据相关的候选。

## 搜索词

- GitHub 依次查询 `chord annotations`、`chord dataset`、`harmony corpus`、`roman numeral analysis`、`lead sheet dataset`、`jpop chord`、`anime chord`、`city pop`、`cantopop`、`mandopop`、`video game music chord`、`film score harmony`、`impressionism harmony`、`modal jazz`，另查嘻哈、Lo-fi、后摇、德彪西、巴赫、Billboard 和 Weimar。
- Hugging Face 查询 `chord`、`harmony`、`hooktheory`、`lead sheet`、`symbolic music`。Zenodo 查询 `chord annotations`、`harmony corpus`、`Weimar Jazz Database`、`Debussy harmony`、`jazz chord`、`video game harmony`、`Billboard chord`、`Bach chorale harmony`。

## 采用

| 候选 | 大小 | 许可 | 用法 |
| --- | ---: | --- | --- |
| [ChoCo v1.0.0](https://github.com/smashub/choco/releases/tag/v1.0.0) | 186,752,842 B 数据版；467,069,896 B [Zenodo 全仓快照](https://zenodo.org/records/7706751) | CC BY 4.0；CASD、Mozart Piano Sonata 和 JAAH 为 CC BY-NC-SA 4.0 | 仅用 GitHub 公布的数据包，读取其中 20,086 份 JAMS 和随包许可，不运行上游代码 |
| [Rock Corpus RS 200](https://rockcorpus.midside.com/) | 原站 672,666 B；ChoCo 200 份 JAMS | CC BY 4.0 | 走 ChoCo 的 Rock Corpus 分区，只统计一份 |
| [Weimar Jazz Database](https://jazzomat.hfm-weimar.de/download/download.html) | 原站 SQLite 42,512,384 B；ChoCo 456 份 JAMS | 原库 ODbL 1.0；ChoCo 标注发布为 CC BY 4.0 | 使用 ChoCo 版本；原库不下载、不混计 |
| [Sheet Sage 作者的公开 TheoryTab 发布](https://github.com/chrisdonahue/sheetsage#hooktheory-dataset) | 20,075,896 B | CC BY-NC-SA 3.0 | 作者直接公开的简化 JSON，26,175 个片段，歌曲内优先保留最长和声标注 |
| [DCML 长十九世纪钢琴语料数据包](https://zenodo.org/records/10171721) | 13,559,187 B | CC BY-NC-SA 4.0 | Medtner《童话》、柴科夫斯基《四季》；已有 DCML 乐章按语料和乐章 ID 去重 |
| [Bach Chorales Melody-Harmony Corpus](https://github.com/MusicCogCompLab/BCMH) | 241,023 B | CC BY 4.0，按上游要求引论文 | Sears、Verbeten、Percival 的 100 首和声与旋律缩编，解析人工标注的 Roman numeral 声部。[论文](https://doi.org/10.1037/xhp0001103) |

ChoCo 子集在生成报告中逐项列出。Isophonics、Billboard、USPOP2002、Robbie Williams、RWC-Pop、Wikifonia 和 Band-in-a-Box 归到流行综合，独立 CASD 版本与 ChoCo 的 CASD 重叠。JAAH、Real Book 和 Jazz Corpus 归爵士综合，iReal Pro 再按谱面风格细分。Schubert 两种版本、When in Rome、Mozart、Nottingham 也分别核对和计数。[ChoCo 分区及许可](https://github.com/smashub/choco#dataset)

## 核对后未纳入

| 候选 | 大小 | 许可 | 原因 |
| --- | ---: | --- | --- |
| [m-a-p/HookTheory](https://huggingface.co/datasets/m-a-p/HookTheory) | API 报整个库 129,412,525,639 B | 页面注明 CC BY-NC 4.0，人工审批且要求学术机构资质 | 未申请、未下载；Sheet Sage 是另一份由作者明示公开的发行 |
| [Chords1217](https://huggingface.co/datasets/m-a-p/Chords1217) | 整库 27,370,320,919 B，含 1,217 小时音频 | CC BY-NC 4.0，需登录同意 | 未访问受限文件 |
| [HookTheory MIDI 镜像](https://huggingface.co/datasets/hidude562/hooktheory-music-midi) | 整库 2,593,361,090 B | 数据来源及再分发条款未核实 | 超过 2 GB，已有作者公开文本发行 |
| [PARC](https://github.com/ThiagoPoppe/parc) | GitHub 树 31,783,500 B；论文称 54,068 个片段，完整特征包大小未核实 | 代码 MIT，数据 CC BY-NC-SA 3.0 | 同源 TheoryTab，无法从已核实的发行单独取得有明确大小的和声与流派包 |
| [LMD Chords](https://huggingface.co/datasets/ohollo/lmd_chords) | 26,737,058 B | CC BY-SA 4.0 | MIDI 和声推断，来源的 SA 条款和本项目聚合条款不同 |
| [LMD 四小节片段](https://huggingface.co/datasets/MikeMpapa/lmd_clean_4bar_mulang_key_chordprog) | 1,561,162,598 B | 上游音乐许可与标注许可未核实 | MIDI 推断的短片段，缺可核对的曲目身份和小风格标签 |
| [Chord-Llama](https://huggingface.co/datasets/Chord-Llama/chord_llama_dataset) | 1,802,671,972 B | 数据卡 Apache-2.0 | 训练用文本样例，缺独立曲目标注与可追溯流派 |
| [Cantopop 2000–2020](https://github.com/jasonleeubc/Cantopop-corpus) | 树 920,630 B，曲目表 13,469 B | CC BY 4.0 | 105 首有旋律、歌词、读音。仅用曲目表核对 Sheet Sage 的《我們都是這樣長大的》 |
| [ChordVerse 华语曲库](https://github.com/vecyang1/chordverse) | `chinese_modern_corpus.json` 27,481 B | 项目 AGPL-3.0-or-later，嵌入曲谱、缓存和第三方数据的适用条件未单独说明 | 未采用，也未调用其 Yopu 或 HookTheory 导入器 |
| [OpenGufeng](https://github.com/yongyizang/OpenGufeng) | 树 324,504 B | 仓库 MIT | 原始 MIDI，风格为古风，缺合适目标桶与可直接复用的曲目和弦标注 |
| [POP909-CL](https://github.com/AndyWeasley2004/POP909-CL-Dataset) | GitHub 仓库约 26.8 MiB | 仓库 MIT | 同一 POP909 曲库的不同标注，已计过这些曲目 |
| [Anime Chord Annotations](https://github.com/anime-song/Chord-Annotations) | 树 26,256,511 B | 仓库 MIT | 模型从视频预测的和弦，含主题歌、翻弹、MAD；缺配乐与歌曲分类以及结构化的曲名、艺人 |
| [VGMIDI](https://github.com/lucasnfe/vgmidi) | 200 份标注 MIDI；其余见文件列表 | 项目许可及曲谱权利分开 | 主要是钢琴 MIDI 与情感标签，没有和弦标注 |
| [Lo-Fi Chords](https://zenodo.org/records/17819350) | 元数据 268,524 B；音频合计约 28.2 GB | CC BY 4.0 | 8,000 份 JSON 只列乐器、速度、拍号；音频分卷超限，未下载 |
| [Debussy Préludes](https://github.com/DCMLab/debussy_preludes) | 树 16,605,966 B | CC BY-NC-SA 4.0 | 24 首有音符和小节表，README 的 harmony labels 全为 0 |
| [When in Rome](https://github.com/MarkGotham/When-in-Rome#licence-citation-contribution) | GitHub 仓库约 189 MiB | 各原分析与数据转换适用不同条件 | 走许可明确的 ChoCo 转换版；独立语料中的四首德彪西已由 DCML 统计 |
| [DCML Bach Chorales](https://github.com/DCMLab/bach_chorales) | 389 首，公开仓库 | CC BY-NC-SA 4.0 | 检查的 DCML 版本无和声标签，选用独立公开的 BCMH |
| [Bach Chorales Multiple Chord Labels](https://zenodo.org/records/5068319) | 4,187,530 B | CC BY 4.0 | 四组算法对 120 首众赞歌的自动标注，选用带人工分析的 BCMH |
| [AugmentedNet](https://github.com/napulen/AugmentedNet) | 树 15,967,309 B | 仓库 MIT，原分析依各来源条款 | 包含合成增广及已有古典分析的转换 |
| [CoCoPops](https://github.com/Computational-Cognitive-Musicology-Lab/CoCoPops) | GitHub 仓库约 84 MiB，[Zenodo 论文](https://zenodo.org/records/10265267) 1,081,658 B | 论文 CC BY 4.0，另查数据条款 | 涵盖 ChoCo 已含的 McGill Billboard 与 RS 200，同曲不同记法 |
| [JAAH 论文](https://zenodo.org/records/1492457) | 300,350 B | 论文 CC BY 4.0 | 该记录仅论文，标注走 ChoCo 的 NC-SA 分区 |
| [RWC 网站快照](https://zenodo.org/records/15804654) | 694,929,238 B | CC BY-NC-SA 4.0 | ChoCo 已打包可用的 RWC-Pop 标注 |
| [Chordify CASD 原仓](https://github.com/chordify/CASD) | 树 16,046,318 B | 独立数据条款见上游；ChoCo 转换为 CC BY-NC-SA 4.0 | 走 ChoCo，未访问 Chordify 曲谱网站 |
| [tmc323 Chord-Annotations](https://github.com/tmc323/Chord-Annotations) | 树 2,807,921 B | 未见可确认的标注许可 | RWC／美国流行标注和 ChoCo 有重叠 |
| [fabianmoss Chord Annotations](https://github.com/fabianmoss/chord-annotations) | 树 17,860,342 B | 语料许可需按来源核查 | 聚合同类古典标注，已采用可溯源的 DCML／ChoCo 分区 |
| [Wikifonia 索引工具](https://github.com/frothywater/wikifonia-dataset) | 树 16,239 B | 工具 MIT | ChoCo 已含 6,114 份标注 |
| [wayne391 Lead Sheet Dataset](https://github.com/wayne391/lead-sheet-dataset) | 树 8,697,318 B | 多种上游格式及来源，未见统一数据许可 | 与已纳入的 lead sheets 有重叠 |
| [Chord Melody Dataset](https://github.com/shiehn/chord-melody-dataset) | GitHub 约 8.4 MiB | 仓库 MIT，OCR 原谱条款未单独说明 | 固定每小节两和弦，增移调副本，与原曲去重的身份不足 |
| [Cole Porter Dataset](https://github.com/code91/cole-porter-dataset) | 树 2,119,369 B | 自定义条款，未确认为本输出许可 | 来自特定版本的歌词／旋律对齐和和声，爵士标准重叠 |
| [DCML Choro](https://github.com/DCMLab/choro) | GitHub 约 2.4 MiB | 上游 CC BY-NC-SA 4.0 | Choro 不等同波萨诺瓦／萨尔萨，现有桶无合适位置 |
| [OGCP Pilot](https://github.com/Zaosusu/ogcp-pilot) | GitHub 约 234 KiB | 数据许可未进一步核实 | 小型试验语料，分桶和重复情况未核实 |
| [Bluegrass Corpus](https://github.com/ethancbonnell/bluegrass-corpus) | GitHub 约 41 KiB | 未确认 | 上游标注与许可未核实 |

本轮没有找到可确认分桶且许可明确、可直接复用的粤语流行、后摇、东海岸嘻哈、Boom bap 或氛围配乐大型标注。City pop、动漫配乐和印象派有小批公开的曲目匹配，报告保留真实增量。
