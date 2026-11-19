# 和弦风格与曲库转移统计

## 来源和使用范围

曲库用于用户确认的个人非商用用途。原始标注在工作区的 `.runtime/datasets`。仓库和安装包只包含裁剪后的聚合转移计数，以及运行时使用的手写风格规则。聚合文件使用 CC BY-NC-SA 4.0。JazzStandards 的明确数据再分发许可仍待核实，POP909 的 MIT 文件是仓库许可，曲作本身的权利另计。[CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/)

| 原有来源 | 本地文件 | 许可和用途 |
| --- | --- | --- |
| Chordonomicon v2（Kantarelis 等） | `chordonomicon/chordonomicon_v2.csv` | CC BY-NC 4.0。[论文](https://doi.org/10.48550/arXiv.2410.22046) · [数据](https://github.com/spyroskantarelis/chordonomicon) |
| JazzStandards（iReal Pro 社区谱） | `jazzstandards/JazzStandards.json` | 下载版说明未给出明确的数据许可，本项目按个人非商用使用。[iReal Pro 曲单](https://www.irealpro.com/main-playlists) |
| Jazz Harmony Treebank（Harasim 等） | `jht/treebank.json` | CC BY-NC-SA 4.0。[论文与数据](https://doi.org/10.5281/zenodo.4245406) · [上游](https://github.com/DCMLab/JazzHarmonyTreebank) |

新增下载的大小以 GitHub 树 API 的所选 blob 字节数为准，并对照该快照的长度和 Git blob 哈希校验实际文件。POP909 只取 `POP909/*/{chord_audio,key_audio}.txt`，DCML 只取 `harmonies/*.harmonies.tsv`；DCML 的本地目录以 `dcml-` 开头。下载内容只经 Python 隔离模式作文本解析。

| 新增来源 | 本地目录 | 文件数 | 下载字节 | 上游许可 |
| --- | --- | ---: | ---: | --- |
| [POP909](https://github.com/music-x-lab/POP909-Dataset) | `pop909` | 1,818 | 4,340,309 | [MIT（仓库）](https://raw.githubusercontent.com/music-x-lab/POP909-Dataset/d83e6edba6872a704f5d3b8b32f5cb540088dae6/LICENSE) |
| [DCML 科雷利小提琴奏鸣曲](https://github.com/DCMLab/corelli) | `dcml-corelli` | 149 | 1,126,789 | [CC BY-NC-SA 4.0](https://raw.githubusercontent.com/DCMLab/corelli/5d58a0f3982da87de3d1e74cf1808c807d72fafb/LICENSE) |
| [DCML 贝多芬弦乐四重奏（ABC）](https://github.com/DCMLab/ABC) | `dcml-ABC` | 70 | 2,292,208 | [CC BY-NC-SA 4.0](https://raw.githubusercontent.com/DCMLab/ABC/b6b7d38500bacb30c81db7e09d8790df1a2edd46/LICENSE) |
| [DCML 莫扎特钢琴奏鸣曲](https://github.com/DCMLab/mozart_piano_sonatas) | `dcml-mozart_piano_sonatas` | 54 | 1,225,582 | [CC BY-NC-SA 4.0](https://raw.githubusercontent.com/DCMLab/mozart_piano_sonatas/5337257a5318711e6302cfe85c3f1a6ade3c6271/LICENSE) |
| [DCML 贝多芬钢琴奏鸣曲](https://github.com/DCMLab/beethoven_piano_sonatas) | `dcml-beethoven_piano_sonatas` | 64 | 1,836,420 | [CC BY-NC-SA 4.0](https://raw.githubusercontent.com/DCMLab/beethoven_piano_sonatas/ea7181bff88abc8713257234f7ec4033178c57a9/LICENSE) |
| [DCML 肖邦玛祖卡](https://github.com/DCMLab/chopin_mazurkas) | `dcml-chopin_mazurkas` | 55 | 756,187 | [CC BY-NC-SA 4.0](https://raw.githubusercontent.com/DCMLab/chopin_mazurkas/5931135e614985023b96de2a291c74b7ef90b287/LICENSE) |
| [DCML 德沃夏克《剪影》](https://github.com/DCMLab/dvorak_silhouettes) | `dcml-dvorak_silhouettes` | 12 | 124,930 | [CC BY-NC-SA 4.0](https://raw.githubusercontent.com/DCMLab/dvorak_silhouettes/f228006fcd8696c809cfc8e701ed215cec3d07f1/LICENSE) |
| [DCML 格里格《抒情小品》](https://github.com/DCMLab/grieg_lyric_pieces) | `dcml-grieg_lyric_pieces` | 66 | 711,492 | [CC BY-NC-SA 4.0](https://raw.githubusercontent.com/DCMLab/grieg_lyric_pieces/91a304563521f3f273b8c0aadec1ce2ede2d1384/LICENSE) |
| [DCML 舒曼《童年情景》](https://github.com/DCMLab/schumann_kinderszenen) | `dcml-schumann_kinderszenen` | 13 | 78,401 | [CC BY-NC-SA 4.0](https://raw.githubusercontent.com/DCMLab/schumann_kinderszenen/ee929c1556bc937fe1ea7303cac4476e37caa4d1/LICENSE) |
| [DCML 李斯特《旅行岁月》](https://github.com/DCMLab/liszt_pelerinage) | `dcml-liszt_pelerinage` | 19 | 445,735 | [CC BY-NC-SA 4.0](https://raw.githubusercontent.com/DCMLab/liszt_pelerinage/f1cfd308adba5763aad3a18885eac48d42449fc4/LICENSE) |
| [DCML 德彪西《贝加莫组曲》](https://github.com/DCMLab/debussy_suite_bergamasque) | `dcml-debussy_suite_bergamasque` | 4 | 87,553 | [CC BY-NC-SA 4.0](https://raw.githubusercontent.com/DCMLab/debussy_suite_bergamasque/322ece590e536924308a551a69d9c1520248d3d5/LICENSE) |

候选核查后，HookTheory 的数据页要求人工审批，VGMIDI 提供钢琴 MIDI 与情感标签，本通道没有从中提取推断和弦。When in Rome 的转换和原始分析适用的许可可能不同，DCML 的巴赫众赞歌版本没有和声标注且上游记录了变音记号转换问题。未采用这些候选的原始文件。[HookTheory](https://huggingface.co/datasets/m-a-p/HookTheory) · [VGMIDI](https://github.com/lucasnfe/vgmidi) · [When in Rome](https://github.com/MarkGotham/When-in-Rome#licence-citation-contribution) · [DCML 巴赫众赞歌](https://github.com/DCMLab/bach_chorales)

### 第二轮补录

| 数据 | `.runtime/datasets` 下的文件 | 字节 | 许可 |
| --- | --- | ---: | --- |
| [ChoCo v1.0.0 发布数据包](https://github.com/smashub/choco/releases/download/v1.0.0/v1.0.0.zip) | `choco/choco-v1.0.0-data.zip` | 186,752,842 | CC BY 4.0。CASD、Mozart Piano Sonata 和 JAAH 为 CC BY-NC-SA 4.0 |
| [Sheet Sage 的 TheoryTab 标注](https://github.com/chrisdonahue/sheetsage#hooktheory-dataset) | `sheetsage/Hooktheory.json.gz` | 20,075,896 | CC BY-NC-SA 3.0 |
| [DCML 长十九世纪钢琴语料](https://zenodo.org/records/10171721) | `dcml-tonal-piano/dcml_corpora.zip` | 13,559,187 | CC BY-NC-SA 4.0 |
| [Bach Chorales Melody-Harmony Corpus](https://github.com/MusicCogCompLab/BCMH) | `bcmh/BCMH_dataset.zip` | 241,023 | CC BY 4.0。[Sears、Verbeten、Percival](https://doi.org/10.1037/xhp0001103) |

以上四份数据共 220,628,948 字节。ChoCo 使用发布资产的数据专包，SHA-256 为 `f50bc9e763cafd891d5934d06f2b4b8adcaee7a258c8a0514ace02561c41726d`。Sheet Sage 校验其发布说明的 SHA-256，DCML 数据包校验 Zenodo 的 MD5，BCMH 校验 Git 树的 blob 哈希。候选核查另用了粤语流行曲目表和 Lo-Fi Chords 元数据。聚合统计以 CC BY-NC-SA 4.0 发布，并为 CC BY-NC-SA 3.0 的改编数据保留上游署名及许可链接。[候选、审核结果和各数据包大小](chord-stats-research.md) · [CC BY-NC-SA 3.0](https://creativecommons.org/licenses/by-nc-sa/3.0/)

四份新语料读取 46,898 条曲目、乐章或片段，保留 30,771 条有有效转移的样本，排除 15,097 条重复，其余 1,030 条没有可用的连续转移。24 个风格的样本数增加，规则为主的风格从 14 个降到 10 个。

## 生成方法

在通道 worktree 根目录运行以下命令。生成器依赖 Python 标准库。传入 `--before-data2` 可复现本轮补录前的来源组合，传入 `--base-only` 可只使用最初三个数据集。重跑基线时用 `--output` 指定单独的输出目录。

```powershell
python -I -B -X utf8 tools/chord-stats/build_chord_stats.py --datasets ../../.runtime/datasets --report .runtime/chord-stats-generated.md
python -I -B -X utf8 ui/tests/chord-stats-fixture.py
```

- Chordonomicon 对完整 Spotify 标签分桶，结合主流派和摇滚字段。旧 `pop`、`rock`、`rnb` 和 `film` 保留较宽的入口。样本可以同时进入多个桶，艺人示例只用于描述风格。
- Chordonomicon 的段落标签、JazzStandards 的分段、POP909 的调性段落、显式休止及未知和弦均用于划分上下文。JazzStandards 的末套结尾接在主段，其余结尾单独统计。JHT 使用已排序的和弦数组。
- POP909 按音频时标读取和弦与调性，取有效标注中持续最久的调作为全曲参考。Harte 低音音程转换为实际音名。可用现有品质表达的加音做归并，余下扩展保留基础品质。曲库按华语流行／抒情纳入，粤语桶继续依靠明确的粤语流行标签。
- DCML 用局部调和五度偏移还原根音与低音，按乐章全局调归一。部分增六、扩展及特殊标注超出应用的品质集合，会在报告计为未知并断开上下文。古典主义以莫扎特及贝多芬语料近似，包含跨时期作品。氛围配乐用少量显式氛围与配乐标签作近似。
- ChoCo 从 JAMS 取一条主和弦标注，避免合并平行标注轨。优先用 Harte，RS 200 优先解析带调的罗马数字，超出罗马数字子集时用同时标的 Harte 标注。Harte 的低音音程转换为实际音名，参考调取覆盖最久的有效标注。结构和局部调边界分开统计。
- ChoCo 的 iReal Pro 用其谱面风格细分摇摆、爵士抒情、华尔兹、波萨、流行、摇滚等。Weimar 等爵士库按已确认的曲名和署名给少量调式曲目加标签，例如 Miles Davis 的《Milestones》。RS 200 进摇滚综合，Nottingham 进民谣，有明确历史语境的古典语料按作曲家和作品进巴洛克、古典主义或浪漫派。Wikifonia、Band-in-a-Box 及语言混合的 RWC-Pop 归流行综合。
- Sheet Sage 从标注的根音、音程列表和转位取和弦。沿片段首调归一，在改调、休止或标注空隙断开上下文。Nintendo、Sega、Game Freak 等明确游戏署名归游戏。City pop 用山下达郎、竹内玛莉亚的署名。动画配乐使用久石让、菅野洋子、菅野祐悟署名下的已核对主题。德彪西、拉威尔、萨蒂归印象派／现代调式。Bach 归巴洛克。粤语目录核对到郑秀文《我們都是這樣長大的》。其余缺明确小风格的片段归流行综合。[粤语曲目表](https://github.com/jasonleeubc/Cantopop-corpus/blob/018e88540b917c40dc3f7248ed98908208544b54/Cantopop%20corpus%20list_final.csv)
- BCMH 读取 Bach 众赞歌的 Humdrum `**harm` 声部，分开带延长记号的乐句，按局部调解释罗马数字。DCML 长十九世纪扩展包新增 Medtner《童话》和柴科夫斯基《四季》，沿用 DCML 的局部调和五度坐标。
- 缺调时从根音分布估调，结合和弦品质、段落首尾和五度解决。样本须有至少两个不同的连续 token。每条样本对应歌曲、独立乐章或留用的一段歌曲标注。新记录用规范化标点、重音和可识别版本后缀后的曲名与作曲／艺人匹配，允许同一艺人下的少量拼写差异。古典重叠还用作品和乐章编号，JazzStandards 与 JHT 的曲目优先保留。
- Chordonomicon CSV 只有匿名曲目 ID 和 Spotify ID，POP909 本地版为编号。新来源缺少可对照的连接字段，无法完整验证它们与这两库的标题去重。Real Book 等有些记录缺作曲家或艺人，继续按来源作品计。这个口径还可能把同曲同作曲者的不同版本或少量名称相近的作品合并。
- token 由相对主音的 0–11 半音和 19 种和弦品质组成。转位共享根音与品质的转移，斜线低音另计。连续重复 token 折叠，按大、小调统计 1–3 阶后缀转移。
- 1／2／3 阶的最少计数为 3／5／8，最多 144／112／72 行，每行 10／8／6 条转移。按支持量排序，同计数按 token 编号排序。生成器限制每个模块 400,000 字节，合计 4,000,000 字节。
- 样本不足 300 或无保留转移的桶标记为规则为主，稀疏观测仍参与评分。古典综合使用通过去重的古典分期样本。规则和命名进行在所有风格中都参与评分，每个子风格至少有一条大调和一条小调规则进行。

## 界面接入

- `chordSuggest.ts` 导出 `STYLE_FAMILIES` 和兼容的扁平 `STYLES`。每条元数据提供 `id`、`label`、`tip`、`examples`，规则主导时还提供 `ruleOnly: true`。旧 `Style` 仍是字符串 ID，也可用 `StyleId`。元数据对象类型是 `StyleMetadata`。
- 每个大类有一个动态导入的数据块。初次模块加载和空历史推荐或续写均可直接走规则。携带历史的查询在页面完成加载后启动所选风格的大类下载。同步结果先走规则，完成后按需解码对应的风格和调式，再在低阶和高阶后缀之间按保留支持量插值。
- 需要在界面更新结果时，按当前风格调用 `loadChordStats(style)`，完成后用同样的输入重算；`isChordStatsLoaded(style)` 可查就绪状态。无参数旧接口观察最近请求，尚无请求时等待首次模型加载。现有 UI 的分组及按风格刷新的改动由界面通道接入。
- 续写以 `length` 为含历史的总长度，保留历史原样。采用同一 seed 和同一加载状态可重现结果。按移调和循环等价识别固定进行，避免追加部分重复四和弦循环或跨候选复用完整套路。

## 风格样本表

补录前使用本轮开始时提交的统计。每首曲目可进入多个风格，故各桶不可相加为唯一曲目总数。

| 大类 | ID | 子风格 | 补录前 | 补录后 | 规则为主 |
| --- | --- | --- | ---: | ---: | --- |
| 流行 | `pop` | 欧美流行 | 124,701 | 149,829 | 否 → 否 |
| 流行 | `ballad` | 华语流行／抒情 | 18,919 | 18,919 | 否 → 否 |
| 流行 | `cantopop` | 粤语流行 | 41 | 42 | 是 → 是 |
| 流行 | `jpop` | J-pop／动漫流行 | 1,640 | 1,649 | 否 → 否 |
| 流行 | `city_pop` | City pop | 304 | 313 | 否 → 否 |
| 流行 | `kpop` | K-pop | 1,802 | 1,802 | 否 → 否 |
| 流行 | `synthpop` | 合成器流行／新浪潮 | 7,352 | 7,352 | 否 → 否 |
| 流行 | `indie_pop` | 独立流行／卧室流行 | 8,368 | 8,368 | 否 → 否 |
| 摇滚 | `rock` | 经典／迷幻摇滚 | 148,718 | 149,029 | 否 → 否 |
| 摇滚 | `art_rock` | 艺术摇滚／前卫 | 4,086 | 4,086 | 否 → 否 |
| 摇滚 | `alt_rock` | 另类／独立／垃圾摇滚 | 37,176 | 37,176 | 否 → 否 |
| 摇滚 | `britpop` | 英伦摇滚 | 4,017 | 4,017 | 否 → 否 |
| 摇滚 | `shoegaze` | 自赏／梦幻流行 | 2,973 | 2,973 | 否 → 否 |
| 摇滚 | `post_rock` | 后摇／数学摇滚 | 285 | 285 | 是 → 是 |
| 摇滚 | `punk` | 朋克／流行朋克／情绪 | 32,027 | 32,027 | 否 → 否 |
| 摇滚 | `metal` | 金属／前卫金属 | 17,326 | 17,326 | 否 → 否 |
| R&B／灵魂 | `soul` | 经典灵魂／Motown | 3,016 | 3,042 | 否 → 否 |
| R&B／灵魂 | `funk_disco` | 放克／迪斯科 | 1,697 | 1,709 | 否 → 否 |
| R&B／灵魂 | `rnb` | 当代 R&B | 9,918 | 9,925 | 否 → 否 |
| R&B／灵魂 | `neosoul` | Neo-soul | 1,099 | 1,099 | 否 → 否 |
| R&B／灵魂 | `gospel` | 福音 | 3,492 | 3,492 | 否 → 否 |
| 爵士 | `jazz` | 爵士综合 | 10,000 | 13,354 | 否 → 否 |
| 爵士 | `swing` | 摇摆／比波普 | 966 | 982 | 否 → 否 |
| 爵士 | `ballad_jazz` | 爵士抒情 | 273 | 312 | 是 → 否 |
| 爵士 | `waltz` | 爵士华尔兹 | 166 | 172 | 是 → 是 |
| 爵士 | `jazz_fusion` | 爵士融合 | 351 | 351 | 否 → 否 |
| 爵士 | `smooth_jazz` | Smooth jazz | 292 | 292 | 是 → 是 |
| 爵士 | `modal_jazz` | 调式爵士 | 4 | 6 | 是 → 是 |
| 电子 | `house` | House／Disco house | 1,136 | 1,136 | 否 → 否 |
| 电子 | `edm` | EDM／Future bass | 1,402 | 1,402 | 否 → 否 |
| 电子 | `lofi` | Lo-fi／Chillhop | 2,973 | 2,973 | 否 → 否 |
| 电子 | `ambient` | 氛围／Downtempo | 937 | 937 | 否 → 否 |
| 嘻哈 | `trap` | Trap／暗黑 | 1,585 | 1,585 | 否 → 否 |
| 嘻哈 | `boom_bap` | 爵士嘻哈／Boom bap | 105 | 105 | 是 → 是 |
| 嘻哈 | `east_coast` | 东海岸／硬核嘻哈 | 270 | 270 | 是 → 是 |
| 嘻哈 | `west_coast` | 西海岸／G-funk | 513 | 513 | 否 → 否 |
| 民谣／乡村／布鲁斯 | `folk` | 民谣 | 30,264 | 31,277 | 否 → 否 |
| 民谣／乡村／布鲁斯 | `country` | 乡村 | 54,646 | 54,676 | 否 → 否 |
| 民谣／乡村／布鲁斯 | `bluegrass` | 蓝草 | 3,356 | 3,356 | 否 → 否 |
| 民谣／乡村／布鲁斯 | `blues` | 布鲁斯 | 8,712 | 8,766 | 否 → 否 |
| 拉丁／世界 | `bossa` | 波萨诺瓦 | 561 | 640 | 否 → 否 |
| 拉丁／世界 | `salsa` | 萨尔萨 | 383 | 383 | 否 → 否 |
| 拉丁／世界 | `reggae` | 雷鬼 | 4,790 | 4,790 | 否 → 否 |
| 拉丁／世界 | `reggaeton` | Reggaeton | 936 | 936 | 否 → 否 |
| 影视游戏 | `film` | 史诗电影配乐 | 1,000 | 1,000 | 否 → 否 |
| 影视游戏 | `game` | 游戏音乐 | 478 | 902 | 否 → 否 |
| 影视游戏 | `anime_score` | 动漫配乐 | 241 | 249 | 是 → 是 |
| 影视游戏 | `ambient_score` | 氛围配乐 | 5 | 5 | 是 → 是 |
| 古典 | `classical` | 古典综合 | 216 | 1,227 | 是 → 否 |
| 古典 | `baroque` | 巴洛克 | 197 | 409 | 是 → 否 |
| 古典 | `classicism` | 古典主义 | 242 | 305 | 是 → 否 |
| 古典 | `romantic` | 浪漫派 | 314 | 536 | 否 → 否 |
| 古典 | `impressionism` | 印象派／现代调式 | 77 | 85 | 是 → 是 |

## 实测统计

| 文件 | 原始字节 | gzip 字节 |
| --- | ---: | ---: |
| chordStats.pop.ts | 243,438 | 85,009 |
| chordStats.rock.ts | 281,003 | 99,258 |
| chordStats.soul.ts | 156,158 | 53,150 |
| chordStats.jazz.ts | 114,441 | 38,384 |
| chordStats.electronic.ts | 89,321 | 28,958 |
| chordStats.hiphop.ts | 58,011 | 18,904 |
| chordStats.roots.ts | 142,214 | 50,392 |
| chordStats.world.ts | 80,493 | 26,748 |
| chordStats.screen.ts | 56,324 | 18,092 |
| chordStats.classical.ts | 92,996 | 29,824 |
| chordStats.coverage.ts | 1,417 | 539 |
| 合计 | 1,315,816 | 449,258 |

| 来源 | 读取曲目／片段 | 纳入统计 | 排除重复 | 估调曲目 | 已解析和弦 | 未识别符号 | 斜线低音 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| chordonomicon | 679,807 | 326,068 | 0 | 326,068 | 25,375,057 | 616 | 652,757 |
| jazzstandards | 1,382 | 1,379 | 0 | 233 | 54,828 | 212 | 2,277 |
| jht | 1,170 | 1,170 | 0 | 0 | 59,150 | 0 | 0 |
| pop909 | 909 | 909 | 0 | 0 | 96,729 | 189 | 7,496 |
| dcml-corelli | 149 | 149 | 0 | 0 | 14,042 | 1 | 5,121 |
| dcml-beethoven_piano_sonatas | 64 | 64 | 0 | 0 | 21,507 | 173 | 9,548 |
| dcml-grieg_lyric_pieces | 66 | 66 | 0 | 0 | 8,033 | 118 | 2,696 |
| dcml-schumann_kinderszenen | 13 | 13 | 0 | 0 | 917 | 2 | 358 |
| dcml-liszt_pelerinage | 19 | 19 | 0 | 0 | 4,958 | 79 | 1,785 |
| dcml-ABC | 70 | 70 | 0 | 0 | 27,809 | 181 | 11,930 |
| dcml-mozart_piano_sonatas | 54 | 54 | 0 | 0 | 14,888 | 142 | 6,095 |
| dcml-chopin_mazurkas | 55 | 55 | 0 | 0 | 8,887 | 106 | 2,131 |
| dcml-dvorak_silhouettes | 12 | 12 | 0 | 0 | 1,522 | 4 | 537 |
| dcml-debussy_suite_bergamasque | 4 | 4 | 0 | 0 | 1,009 | 4 | 444 |
| bcmh | 100 | 89 | 11 | 9 | 4,783 | 245 | 1,824 |
| tonal-piano/ABC | 70 | 0 | 70 | 0 | 27,808 | 181 | 11,928 |
| tonal-piano/beethoven_piano_sonatas | 64 | 0 | 64 | 0 | 21,507 | 173 | 9,548 |
| tonal-piano/chopin_mazurkas | 55 | 0 | 55 | 0 | 8,887 | 106 | 2,131 |
| tonal-piano/corelli | 149 | 0 | 149 | 0 | 14,042 | 1 | 5,121 |
| tonal-piano/debussy_suite_bergamasque | 4 | 0 | 4 | 0 | 1,009 | 4 | 444 |
| tonal-piano/dvorak_silhouettes | 12 | 0 | 12 | 0 | 1,522 | 4 | 537 |
| tonal-piano/grieg_lyric_pieces | 66 | 0 | 66 | 0 | 8,033 | 118 | 2,696 |
| tonal-piano/liszt_pelerinage | 19 | 0 | 19 | 0 | 4,957 | 79 | 1,784 |
| tonal-piano/medtner_tales | 19 | 19 | 0 | 0 | 6,314 | 134 | 2,381 |
| tonal-piano/mozart_piano_sonatas | 54 | 0 | 54 | 0 | 14,888 | 142 | 6,095 |
| tonal-piano/schumann_kinderszenen | 13 | 0 | 13 | 0 | 917 | 2 | 358 |
| tonal-piano/tchaikovsky_seasons | 12 | 12 | 0 | 0 | 2,943 | 49 | 1,230 |
| choco/weimar | 456 | 214 | 218 | 11 | 26,680 | 181 | 378 |
| choco/schubert-winterreise-score | 24 | 24 | 0 | 0 | 2,106 | 58 | 741 |
| choco/schubert-winterreise-audio | 216 | 0 | 216 | 0 | 18,549 | 927 | 6,264 |
| choco/ireal-pro | 2,048 | 624 | 1,418 | 0 | 132,860 | 2,064 | 9,213 |
| choco/jaah | 89 | 81 | 8 | 0 | 17,238 | 100 | 338 |
| choco/rock-corpus | 200 | 184 | 11 | 0 | 18,430 | 48 | 910 |
| choco/rwc-pop | 100 | 100 | 0 | 100 | 13,198 | 6 | 1,632 |
| choco/isophonics | 225 | 215 | 9 | 7 | 17,523 | 1,639 | 907 |
| choco/billboard | 890 | 714 | 166 | 0 | 117,441 | 2,537 | 10,894 |
| choco/casd | 50 | 5 | 45 | 0 | 22,935 | 0 | 1,738 |
| choco/robbie-williams | 62 | 62 | 0 | 10 | 6,281 | 153 | 371 |
| choco/uspop2002 | 195 | 170 | 25 | 170 | 24,374 | 176 | 2,949 |
| choco/mozart-piano-sonatas | 54 | 0 | 54 | 0 | 23,630 | 924 | 11,478 |
| choco/when-in-rome | 449 | 325 | 124 | 0 | 100,096 | 843 | 38,021 |
| choco/jazz-corpus | 76 | 76 | 0 | 0 | 3,065 | 19 | 0 |
| choco/real-book | 2,846 | 2,658 | 171 | 0 | 169,376 | 3,426 | 9,241 |
| choco/nottingham | 1,002 | 1,001 | 0 | 0 | 60,525 | 348 | 1,126 |
| choco/wikifonia | 6,114 | 4,963 | 1,100 | 28 | 336,626 | 13,707 | 17,691 |
| choco/biab-internet-corpus | 4,990 | 4,990 | 0 | 0 | 305,247 | 3,542 | 26,361 |
| sheetsage | 26,175 | 14,245 | 11,015 | 0 | 418,826 | 2,051 | 60,610 |

共排除 15,097 条重复。保留记录来源为 bcmh 11、choco/billboard 366、choco/ireal-pro 160、choco/isophonics 282、choco/jaah 2、choco/real-book 55、choco/robbie-williams 7、choco/rock-corpus 189、choco/schubert-winterreise-score 216、choco/uspop2002 200、choco/weimar 133、choco/when-in-rome 29、choco/wikifonia 456、dcml-ABC 140、dcml-beethoven_piano_sonatas 89、dcml-chopin_mazurkas 55、dcml-corelli 149、dcml-debussy_suite_bergamasque 4、dcml-dvorak_silhouettes 12、dcml-grieg_lyric_pieces 66、dcml-liszt_pelerinage 19、dcml-mozart_piano_sonatas 108、dcml-schumann_kinderszenen 13、jazzstandards 2,323、jht 116、sheetsage 9,897。

| 桶 | 大调曲目 | 小调曲目 | 大调 token | 小调 token | 词表 token | 保留转移 | 来源及样本数 | 规则为主 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- |
| pop | 110,092 | 39,737 | 8,026,459 | 2,774,060 | 176 | 5,536 | chordonomicon 124,701、choco/ireal-pro 142、choco/rwc-pop 100、choco/isophonics 215、choco/billboard 714、choco/casd 5、choco/robbie-williams 62、choco/uspop2002 170、choco/wikifonia 4,963、choco/biab-internet-corpus 4,990、sheetsage 13,767 | 否 |
| ballad | 14,998 | 3,921 | 1,299,263 | 342,481 | 176 | 5,311 | chordonomicon 18,010、pop909 909 | 否 |
| cantopop | 30 | 12 | 2,873 | 925 | 40 | 396 | chordonomicon 41、sheetsage 1 | 是 |
| jpop | 1,151 | 498 | 131,425 | 57,186 | 163 | 3,744 | chordonomicon 1,640、sheetsage 9 | 否 |
| city_pop | 187 | 126 | 16,216 | 12,413 | 133 | 1,888 | chordonomicon 304、sheetsage 9 | 否 |
| kpop | 1,008 | 794 | 89,812 | 75,411 | 147 | 3,277 | chordonomicon 1,802 | 否 |
| synthpop | 5,169 | 2,183 | 413,950 | 179,766 | 169 | 4,565 | chordonomicon 7,352 | 否 |
| indie_pop | 6,313 | 2,055 | 449,229 | 153,531 | 162 | 4,344 | chordonomicon 8,368 | 否 |
| rock | 109,742 | 39,287 | 8,610,490 | 3,209,652 | 165 | 5,534 | chordonomicon 148,718、choco/ireal-pro 127、choco/rock-corpus 184 | 否 |
| art_rock | 2,811 | 1,275 | 249,199 | 113,456 | 166 | 4,556 | chordonomicon 4,086 | 否 |
| alt_rock | 27,875 | 9,301 | 2,173,470 | 764,727 | 172 | 5,121 | chordonomicon 37,176 | 否 |
| britpop | 2,929 | 1,088 | 213,398 | 83,937 | 159 | 4,009 | chordonomicon 4,017 | 否 |
| shoegaze | 2,315 | 658 | 159,021 | 48,364 | 143 | 3,547 | chordonomicon 2,973 | 否 |
| post_rock | 217 | 68 | 17,429 | 4,931 | 88 | 1,339 | chordonomicon 285 | 是 |
| punk | 25,935 | 6,092 | 2,058,083 | 516,341 | 168 | 4,643 | chordonomicon 32,027 | 否 |
| metal | 10,149 | 7,177 | 917,617 | 681,699 | 170 | 4,886 | chordonomicon 17,326 | 否 |
| soul | 2,218 | 824 | 155,946 | 72,858 | 171 | 4,245 | chordonomicon 3,016、choco/ireal-pro 26 | 否 |
| funk_disco | 1,148 | 561 | 96,561 | 50,072 | 168 | 3,759 | chordonomicon 1,697、choco/ireal-pro 12 | 否 |
| rnb | 6,262 | 3,663 | 460,899 | 298,957 | 170 | 5,163 | chordonomicon 9,918、choco/ireal-pro 7 | 否 |
| neosoul | 622 | 477 | 50,364 | 36,169 | 159 | 3,067 | chordonomicon 1,099 | 否 |
| gospel | 3,221 | 271 | 208,858 | 19,129 | 150 | 3,053 | chordonomicon 3,492 | 否 |
| jazz | 10,276 | 3,078 | 630,236 | 207,502 | 196 | 5,387 | chordonomicon 7,451、jazzstandards 1,379、jht 1,170、choco/weimar 214、choco/ireal-pro 325、choco/jaah 81、choco/jazz-corpus 76、choco/real-book 2,658 | 否 |
| swing | 756 | 226 | 29,044 | 9,154 | 142 | 1,802 | chordonomicon 118、jazzstandards 848、choco/ireal-pro 16 | 否 |
| ballad_jazz | 249 | 63 | 12,191 | 3,144 | 124 | 1,119 | jazzstandards 273、choco/ireal-pro 39 | 否 |
| waltz | 112 | 60 | 4,286 | 1,892 | 101 | 726 | jazzstandards 88、jht 78、choco/ireal-pro 6 | 是 |
| jazz_fusion | 216 | 135 | 14,778 | 10,372 | 122 | 1,738 | chordonomicon 351 | 否 |
| smooth_jazz | 192 | 100 | 15,959 | 9,695 | 137 | 1,908 | chordonomicon 292 | 是 |
| modal_jazz | 5 | 1 | 254 | 45 | 12 | 36 | chordonomicon 4、choco/weimar 2 | 是 |
| house | 725 | 411 | 56,021 | 33,152 | 113 | 2,264 | chordonomicon 1,136 | 否 |
| edm | 968 | 434 | 81,240 | 36,360 | 115 | 2,319 | chordonomicon 1,402 | 否 |
| lofi | 2,436 | 537 | 161,911 | 36,798 | 151 | 3,439 | chordonomicon 2,973 | 否 |
| ambient | 530 | 407 | 35,545 | 24,883 | 126 | 2,314 | chordonomicon 937 | 否 |
| trap | 869 | 716 | 63,069 | 59,490 | 104 | 2,413 | chordonomicon 1,585 | 否 |
| boom_bap | 63 | 42 | 4,530 | 3,076 | 51 | 690 | chordonomicon 105 | 是 |
| east_coast | 152 | 118 | 11,700 | 9,648 | 72 | 1,131 | chordonomicon 270 | 是 |
| west_coast | 317 | 196 | 23,915 | 16,988 | 110 | 1,626 | chordonomicon 513 | 否 |
| folk | 25,507 | 5,770 | 1,949,745 | 446,192 | 172 | 5,075 | chordonomicon 30,264、choco/ireal-pro 12、choco/nottingham 1,001 | 否 |
| country | 47,506 | 7,170 | 3,355,970 | 508,226 | 169 | 4,885 | chordonomicon 54,646、choco/ireal-pro 30 | 否 |
| bluegrass | 3,008 | 348 | 208,603 | 26,142 | 122 | 2,732 | chordonomicon 3,356 | 否 |
| blues | 6,537 | 2,229 | 443,802 | 170,738 | 171 | 4,586 | chordonomicon 8,712、choco/ireal-pro 54 | 否 |
| bossa | 349 | 291 | 22,358 | 17,964 | 179 | 2,437 | chordonomicon 450、jazzstandards 111、choco/ireal-pro 79 | 否 |
| salsa | 253 | 130 | 15,111 | 8,381 | 70 | 1,386 | chordonomicon 383 | 否 |
| reggae | 2,989 | 1,801 | 218,040 | 131,296 | 150 | 3,464 | chordonomicon 4,790 | 否 |
| reggaeton | 576 | 360 | 39,001 | 24,017 | 73 | 1,687 | chordonomicon 936 | 否 |
| film | 685 | 315 | 50,595 | 22,820 | 137 | 2,609 | chordonomicon 1,000 | 否 |
| game | 519 | 383 | 24,070 | 18,125 | 136 | 2,184 | chordonomicon 478、sheetsage 424 | 否 |
| anime_score | 165 | 84 | 14,016 | 6,174 | 96 | 1,426 | chordonomicon 241、sheetsage 8 | 是 |
| ambient_score | 1 | 4 | 16 | 156 | 9 | 24 | chordonomicon 5 | 是 |
| classical | 744 | 483 | 101,390 | 54,040 | 130 | 3,509 | chordonomicon 216、dcml-corelli 149、dcml-beethoven_piano_sonatas 64、dcml-grieg_lyric_pieces 66、dcml-schumann_kinderszenen 13、dcml-liszt_pelerinage 19、dcml-ABC 70、dcml-mozart_piano_sonatas 54、dcml-chopin_mazurkas 55、dcml-dvorak_silhouettes 12、dcml-debussy_suite_bergamasque 4、bcmh 89、tonal-piano/medtner_tales 19、tonal-piano/tchaikovsky_seasons 12、choco/schubert-winterreise-score 24、choco/when-in-rome 325、sheetsage 36 | 否 |
| baroque | 197 | 212 | 14,171 | 15,572 | 79 | 1,618 | chordonomicon 48、dcml-corelli 149、bcmh 89、choco/when-in-rome 95、sheetsage 28 | 否 |
| classicism | 235 | 70 | 59,629 | 16,188 | 96 | 2,402 | chordonomicon 54、dcml-beethoven_piano_sonatas 64、dcml-ABC 70、dcml-mozart_piano_sonatas 54、choco/when-in-rome 63 | 否 |
| romantic | 334 | 202 | 28,487 | 21,976 | 126 | 2,368 | chordonomicon 149、dcml-grieg_lyric_pieces 66、dcml-schumann_kinderszenen 13、dcml-liszt_pelerinage 19、dcml-chopin_mazurkas 55、dcml-dvorak_silhouettes 12、tonal-piano/medtner_tales 19、tonal-piano/tchaikovsky_seasons 12、choco/schubert-winterreise-score 24、choco/when-in-rome 167 | 否 |
| impressionism | 48 | 37 | 3,180 | 2,964 | 81 | 708 | chordonomicon 73、dcml-debussy_suite_bergamasque 4、sheetsage 8 | 是 |

占比以所有来源已解析的和弦符号总数为分母。等价写法不计入有损归并。

| 符号族 | 归并到 | 次数 | 占比 |
| --- | --- | ---: | ---: |
| 带扩展音的 sus2 | `sus2` | 9,953 | 0.0360% |
| sus / 带扩展音的 sus4 | `sus4` | 50,487 | 0.1826% |
| 省略三音 | `power` | 450,143 | 1.6285% |
| 小大九／十一／十三 | `minor_major7` | 155 | 0.0006% |
| 大九变音／大十一／大十三 | `major9` | 5,877 | 0.0213% |
| 大七加变音 | `major7` | 470 | 0.0017% |
| 小九变音／小十一／小十三 | `minor9` | 11,760 | 0.0425% |
| 小三和弦加音或变音 | `minor` | 32,278 | 0.1168% |
| 大三和弦加十一／十三 | `add9` | 107,082 | 0.3874% |
| 大六加九 | `sixth` | 1,056 | 0.0038% |
| 增三和弦加大七或扩展音 | `augmented` | 2,459 | 0.0089% |
| 减三和弦加音或变音 | `diminished` | 406 | 0.0015% |
| 属七变音／7alt | `dominant7` | 7,401 | 0.0268% |
| 属九变音／属十一／属十三 | `dominant9` | 20,079 | 0.0726% |
| 合计 | | 699,606 | 2.5310% |
