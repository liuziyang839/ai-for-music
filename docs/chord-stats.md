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

## 生成方法

在通道 worktree 根目录运行以下命令。生成器依赖 Python 标准库。传入 `--base-only` 可仅使用原有三个数据集来对照补录增量。默认的 `--output` 是生成模块的目录 `ui/src/lib`。

```powershell
python -I -B -X utf8 tools/chord-stats/build_chord_stats.py --datasets ../../.runtime/datasets --report .runtime/chord-stats-generated.md
python -I -B -X utf8 ui/tests/chord-stats-fixture.py
```

- Chordonomicon 对完整 Spotify 标签分桶，结合主流派和摇滚字段。旧 `pop`、`rock`、`rnb` 和 `film` 保留较宽的入口。样本可以同时进入多个桶，艺人示例只用于描述风格。
- Chordonomicon 的段落标签、JazzStandards 的分段、POP909 的调性段落、显式休止及未知和弦均用于划分上下文。JazzStandards 的末套结尾接在主段，其余结尾单独统计。JHT 使用已排序的和弦数组。
- POP909 按音频时标读取和弦与调性，取有效标注中持续最久的调作为全曲参考。Harte 低音音程转换为实际音名。可用现有品质表达的加音做归并，余下扩展保留基础品质。曲库按华语流行／抒情纳入，粤语桶继续依靠明确的粤语流行标签。
- DCML 用局部调和五度偏移还原根音与低音，按乐章全局调归一。部分增六、扩展及特殊标注超出应用的品质集合，会在报告计为未知并断开上下文。古典主义以莫扎特及贝多芬语料近似，包含跨时期作品。氛围配乐用少量显式氛围与配乐标签作近似。
- 缺调时从根音分布估调，结合和弦品质、段落首尾和五度解决。样本须有至少两个不同的连续 token。总量中的一条样本对应歌曲或有独立标注的曲段／乐章。来源间可能有重复曲目，统计使用各语料自身样本口径。
- token 由相对主音的 0–11 半音和 19 种和弦品质组成。转位共享根音与品质的转移，斜线低音另计。连续重复 token 折叠，按大、小调统计 1–3 阶后缀转移。
- 1／2／3 阶的最少计数为 3／5／8，最多 144／112／72 行，每行 10／8／6 条转移。按支持量排序，同计数按 token 编号排序。生成器限制每个模块 400,000 字节，合计 4,000,000 字节。
- 样本不足 300 或无保留转移的桶标记为规则为主，仍可将稀疏观测用作较弱的先验。旧 `classical` 综合预设保持纯规则。规则和命名进行在所有风格中都参与评分，每个子风格至少有一条大调和一条小调规则进行。

## 界面接入

- `chordSuggest.ts` 导出 `STYLE_FAMILIES` 和兼容的扁平 `STYLES`。每条元数据提供 `id`、`label`、`tip`、`examples`，规则主导时还提供 `ruleOnly: true`。旧 `Style` 仍是字符串 ID，也可用 `StyleId`。元数据对象类型是 `StyleMetadata`。
- 每个大类有一个动态导入的数据块。初次模块加载和空历史推荐或续写均可直接走规则。携带历史的查询在页面完成加载后启动所选风格的大类下载。同步结果先走规则，完成后按需解码对应的风格和调式，再在低阶和高阶后缀之间按保留支持量插值。
- 需要在界面更新结果时，按当前风格调用 `loadChordStats(style)`，完成后用同样的输入重算；`isChordStatsLoaded(style)` 可查就绪状态。无参数旧接口观察最近请求，尚无请求时等待首次模型加载。现有 UI 的分组及按风格刷新的改动由界面通道接入。
- 续写以 `length` 为含历史的总长度，保留历史原样。采用同一 seed 和同一加载状态可重现结果。按移调和循环等价识别固定进行，避免追加部分重复四和弦循环或跨候选复用完整套路。

## 风格样本表

原三库列为补录前样本数。来源简称和许可见上表。Chordonomicon、JazzStandards、JHT、POP909 分别记作 C、JS、JHT、P。DCML 的样本数以标注文件计。

| 大类 | ID | 子风格标签 | 原三库 | 最终样本 | 来源 | 规则为主 |
| --- | --- | --- | ---: | ---: | --- | --- |
| 流行 | `pop` | 欧美流行 | 124,701 | 124,701 | C | 否 |
| 流行 | `ballad` | 华语流行／抒情 | 18,010 | 18,919 | C、P | 否 |
| 流行 | `cantopop` | 粤语流行 | 41 | 41 | C | 是 |
| 流行 | `jpop` | J-pop／动漫流行 | 1,640 | 1,640 | C | 否 |
| 流行 | `city_pop` | City pop | 304 | 304 | C | 否 |
| 流行 | `kpop` | K-pop | 1,802 | 1,802 | C | 否 |
| 流行 | `synthpop` | 合成器流行／新浪潮 | 7,352 | 7,352 | C | 否 |
| 流行 | `indie_pop` | 独立流行／卧室流行 | 8,368 | 8,368 | C | 否 |
| 摇滚 | `rock` | 经典／迷幻摇滚 | 148,718 | 148,718 | C | 否 |
| 摇滚 | `art_rock` | 艺术摇滚／前卫 | 4,086 | 4,086 | C | 否 |
| 摇滚 | `alt_rock` | 另类／独立／垃圾摇滚 | 37,176 | 37,176 | C | 否 |
| 摇滚 | `britpop` | 英伦摇滚 | 4,017 | 4,017 | C | 否 |
| 摇滚 | `shoegaze` | 自赏／梦幻流行 | 2,973 | 2,973 | C | 否 |
| 摇滚 | `post_rock` | 后摇／数学摇滚 | 285 | 285 | C | 是 |
| 摇滚 | `punk` | 朋克／流行朋克／情绪 | 32,027 | 32,027 | C | 否 |
| 摇滚 | `metal` | 金属／前卫金属 | 17,326 | 17,326 | C | 否 |
| R&B／灵魂 | `soul` | 经典灵魂／Motown | 3,016 | 3,016 | C | 否 |
| R&B／灵魂 | `funk_disco` | 放克／迪斯科 | 1,697 | 1,697 | C | 否 |
| R&B／灵魂 | `rnb` | 当代 R&B | 9,918 | 9,918 | C | 否 |
| R&B／灵魂 | `neosoul` | Neo-soul | 1,099 | 1,099 | C | 否 |
| R&B／灵魂 | `gospel` | 福音 | 3,492 | 3,492 | C | 否 |
| 爵士 | `jazz` | 爵士综合 | 10,000 | 10,000 | C、JS、JHT | 否 |
| 爵士 | `swing` | 摇摆／比波普 | 966 | 966 | C、JS | 否 |
| 爵士 | `ballad_jazz` | 爵士抒情 | 273 | 273 | JS | 是 |
| 爵士 | `waltz` | 爵士华尔兹 | 166 | 166 | JS、JHT | 是 |
| 爵士 | `jazz_fusion` | 爵士融合 | 351 | 351 | C | 否 |
| 爵士 | `smooth_jazz` | Smooth jazz | 292 | 292 | C | 是 |
| 爵士 | `modal_jazz` | 调式爵士 | 4 | 4 | C | 是 |
| 电子 | `house` | House／Disco house | 1,136 | 1,136 | C | 否 |
| 电子 | `edm` | EDM／Future bass | 1,402 | 1,402 | C | 否 |
| 电子 | `lofi` | Lo-fi／Chillhop | 2,973 | 2,973 | C | 否 |
| 电子 | `ambient` | 氛围／Downtempo | 937 | 937 | C | 否 |
| 嘻哈 | `trap` | Trap／暗黑 | 1,585 | 1,585 | C | 否 |
| 嘻哈 | `boom_bap` | 爵士嘻哈／Boom bap | 105 | 105 | C | 是 |
| 嘻哈 | `east_coast` | 东海岸／硬核嘻哈 | 270 | 270 | C | 是 |
| 嘻哈 | `west_coast` | 西海岸／G-funk | 513 | 513 | C | 否 |
| 民谣／乡村／布鲁斯 | `folk` | 民谣 | 30,264 | 30,264 | C | 否 |
| 民谣／乡村／布鲁斯 | `country` | 乡村 | 54,646 | 54,646 | C | 否 |
| 民谣／乡村／布鲁斯 | `bluegrass` | 蓝草 | 3,356 | 3,356 | C | 否 |
| 民谣／乡村／布鲁斯 | `blues` | 布鲁斯 | 8,712 | 8,712 | C | 否 |
| 拉丁／世界 | `bossa` | 波萨诺瓦 | 561 | 561 | C、JS | 否 |
| 拉丁／世界 | `salsa` | 萨尔萨 | 383 | 383 | C | 否 |
| 拉丁／世界 | `reggae` | 雷鬼 | 4,790 | 4,790 | C | 否 |
| 拉丁／世界 | `reggaeton` | Reggaeton | 936 | 936 | C | 否 |
| 影视游戏 | `film` | 史诗电影配乐 | 1,000 | 1,000 | C | 否 |
| 影视游戏 | `game` | 游戏音乐 | 478 | 478 | C | 否 |
| 影视游戏 | `anime_score` | 动漫配乐 | 241 | 241 | C | 是 |
| 影视游戏 | `ambient_score` | 氛围配乐 | 5 | 5 | C | 是 |
| 古典 | `classical` | 古典综合 | 216 | 216 | C | 是 |
| 古典 | `baroque` | 巴洛克 | 48 | 197 | C、Corelli | 是 |
| 古典 | `classicism` | 古典主义 | 54 | 242 | C、Beethoven 奏鸣曲、ABC、Mozart | 是 |
| 古典 | `romantic` | 浪漫派 | 149 | 314 | C、Grieg、Schumann、Liszt、Chopin、Dvořák | 否 |
| 古典 | `impressionism` | 印象派／现代调式 | 73 | 77 | C、Debussy | 是 |

## 实测统计

| 文件 | 原始字节 | gzip 字节 |
| --- | ---: | ---: |
| chordStats.pop.ts | 242,886 | 84,553 |
| chordStats.rock.ts | 281,000 | 99,246 |
| chordStats.soul.ts | 155,945 | 53,053 |
| chordStats.jazz.ts | 110,275 | 36,818 |
| chordStats.electronic.ts | 89,321 | 28,958 |
| chordStats.hiphop.ts | 58,011 | 18,904 |
| chordStats.roots.ts | 142,083 | 50,335 |
| chordStats.world.ts | 78,790 | 26,017 |
| chordStats.screen.ts | 54,409 | 17,489 |
| chordStats.classical.ts | 56,733 | 18,096 |
| chordStats.coverage.ts | 1,399 | 533 |
| 合计 | 1,270,852 | 434,002 |

| 来源 | 读取曲目 | 纳入统计 | 估调曲目 | 已解析和弦 | 未识别符号 | 斜线低音 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| chordonomicon | 679,807 | 326,068 | 326,068 | 25,375,057 | 616 | 652,757 |
| jazzstandards | 1,382 | 1,379 | 233 | 54,828 | 212 | 2,277 |
| jht | 1,170 | 1,170 | 0 | 59,150 | 0 | 0 |
| pop909 | 909 | 909 | 0 | 96,729 | 189 | 7,496 |
| dcml-corelli | 149 | 149 | 0 | 14,042 | 1 | 5,121 |
| dcml-beethoven_piano_sonatas | 64 | 64 | 0 | 21,507 | 173 | 9,548 |
| dcml-grieg_lyric_pieces | 66 | 66 | 0 | 8,033 | 118 | 2,696 |
| dcml-schumann_kinderszenen | 13 | 13 | 0 | 917 | 2 | 358 |
| dcml-liszt_pelerinage | 19 | 19 | 0 | 4,958 | 79 | 1,785 |
| dcml-ABC | 70 | 70 | 0 | 27,809 | 181 | 11,930 |
| dcml-mozart_piano_sonatas | 54 | 54 | 0 | 14,888 | 142 | 6,095 |
| dcml-chopin_mazurkas | 55 | 55 | 0 | 8,887 | 106 | 2,131 |
| dcml-dvorak_silhouettes | 12 | 12 | 0 | 1,522 | 4 | 537 |
| dcml-debussy_suite_bergamasque | 4 | 4 | 0 | 1,009 | 4 | 444 |

| 桶 | 大调曲目 | 小调曲目 | 大调 token | 小调 token | 词表 token | 保留转移 | 来源及样本数 | 规则为主 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- |
| pop | 91,572 | 33,129 | 7,255,852 | 2,653,263 | 165 | 5,528 | chordonomicon 124,701 | 否 |
| ballad | 14,998 | 3,921 | 1,299,263 | 342,481 | 176 | 5,311 | chordonomicon 18,010、pop909 909 | 否 |
| cantopop | 29 | 12 | 2,859 | 925 | 40 | 396 | chordonomicon 41 | 是 |
| jpop | 1,144 | 496 | 131,319 | 57,148 | 162 | 3,741 | chordonomicon 1,640 | 否 |
| city_pop | 180 | 124 | 16,110 | 12,375 | 133 | 1,885 | chordonomicon 304 | 否 |
| kpop | 1,008 | 794 | 89,812 | 75,411 | 147 | 3,277 | chordonomicon 1,802 | 否 |
| synthpop | 5,169 | 2,183 | 413,950 | 179,766 | 169 | 4,565 | chordonomicon 7,352 | 否 |
| indie_pop | 6,313 | 2,055 | 449,229 | 153,531 | 162 | 4,344 | chordonomicon 8,368 | 否 |
| rock | 109,461 | 39,257 | 8,584,144 | 3,206,819 | 165 | 5,534 | chordonomicon 148,718 | 否 |
| art_rock | 2,811 | 1,275 | 249,199 | 113,456 | 166 | 4,556 | chordonomicon 4,086 | 否 |
| alt_rock | 27,875 | 9,301 | 2,173,470 | 764,727 | 172 | 5,121 | chordonomicon 37,176 | 否 |
| britpop | 2,929 | 1,088 | 213,398 | 83,937 | 159 | 4,009 | chordonomicon 4,017 | 否 |
| shoegaze | 2,315 | 658 | 159,021 | 48,364 | 143 | 3,547 | chordonomicon 2,973 | 否 |
| post_rock | 217 | 68 | 17,429 | 4,931 | 88 | 1,339 | chordonomicon 285 | 是 |
| punk | 25,935 | 6,092 | 2,058,083 | 516,341 | 168 | 4,643 | chordonomicon 32,027 | 否 |
| metal | 10,149 | 7,177 | 917,617 | 681,699 | 170 | 4,886 | chordonomicon 17,326 | 否 |
| soul | 2,199 | 817 | 154,288 | 72,273 | 169 | 4,234 | chordonomicon 3,016 | 否 |
| funk_disco | 1,139 | 558 | 95,669 | 49,749 | 167 | 3,742 | chordonomicon 1,697 | 否 |
| rnb | 6,257 | 3,661 | 460,549 | 298,695 | 170 | 5,161 | chordonomicon 9,918 | 否 |
| neosoul | 622 | 477 | 50,364 | 36,169 | 159 | 3,067 | chordonomicon 1,099 | 否 |
| gospel | 3,221 | 271 | 208,858 | 19,129 | 150 | 3,053 | chordonomicon 3,492 | 否 |
| jazz | 7,213 | 2,787 | 449,949 | 189,517 | 197 | 5,288 | chordonomicon 7,451、jazzstandards 1,379、jht 1,170 | 否 |
| swing | 744 | 222 | 28,443 | 8,737 | 137 | 1,771 | chordonomicon 118、jazzstandards 848 | 否 |
| ballad_jazz | 222 | 51 | 10,015 | 2,210 | 100 | 852 | jazzstandards 273 | 是 |
| waltz | 110 | 56 | 4,108 | 1,648 | 92 | 678 | jazzstandards 88、jht 78 | 是 |
| jazz_fusion | 216 | 135 | 14,778 | 10,372 | 122 | 1,738 | chordonomicon 351 | 否 |
| smooth_jazz | 192 | 100 | 15,959 | 9,695 | 137 | 1,908 | chordonomicon 292 | 是 |
| modal_jazz | 3 | 1 | 232 | 45 | 12 | 36 | chordonomicon 4 | 是 |
| house | 725 | 411 | 56,021 | 33,152 | 113 | 2,264 | chordonomicon 1,136 | 否 |
| edm | 968 | 434 | 81,240 | 36,360 | 115 | 2,319 | chordonomicon 1,402 | 否 |
| lofi | 2,436 | 537 | 161,911 | 36,798 | 151 | 3,439 | chordonomicon 2,973 | 否 |
| ambient | 530 | 407 | 35,545 | 24,883 | 126 | 2,314 | chordonomicon 937 | 否 |
| trap | 869 | 716 | 63,069 | 59,490 | 104 | 2,413 | chordonomicon 1,585 | 否 |
| boom_bap | 63 | 42 | 4,530 | 3,076 | 51 | 690 | chordonomicon 105 | 是 |
| east_coast | 152 | 118 | 11,700 | 9,648 | 72 | 1,131 | chordonomicon 270 | 是 |
| west_coast | 317 | 196 | 23,915 | 16,988 | 110 | 1,626 | chordonomicon 513 | 否 |
| folk | 24,587 | 5,677 | 1,903,326 | 441,220 | 172 | 5,069 | chordonomicon 30,264 | 否 |
| country | 47,477 | 7,169 | 3,354,500 | 508,138 | 169 | 4,884 | chordonomicon 54,646 | 否 |
| bluegrass | 3,008 | 348 | 208,603 | 26,142 | 122 | 2,732 | chordonomicon 3,356 | 否 |
| blues | 6,488 | 2,224 | 442,174 | 170,335 | 170 | 4,578 | chordonomicon 8,712 | 否 |
| bossa | 290 | 271 | 17,677 | 16,521 | 174 | 2,170 | chordonomicon 450、jazzstandards 111 | 否 |
| salsa | 253 | 130 | 15,111 | 8,381 | 70 | 1,386 | chordonomicon 383 | 否 |
| reggae | 2,989 | 1,801 | 218,040 | 131,296 | 150 | 3,464 | chordonomicon 4,790 | 否 |
| reggaeton | 576 | 360 | 39,001 | 24,017 | 73 | 1,687 | chordonomicon 936 | 否 |
| film | 685 | 315 | 50,595 | 22,820 | 137 | 2,609 | chordonomicon 1,000 | 否 |
| game | 262 | 216 | 19,451 | 15,145 | 116 | 1,924 | chordonomicon 478 | 否 |
| anime_score | 164 | 77 | 14,004 | 6,036 | 94 | 1,418 | chordonomicon 241 | 是 |
| ambient_score | 1 | 4 | 16 | 156 | 9 | 24 | chordonomicon 5 | 是 |
| classical | 156 | 60 | 11,048 | 4,533 | 0 | 0 | chordonomicon 216 | 是 |
| baroque | 102 | 95 | 8,335 | 6,654 | 65 | 1,155 | chordonomicon 48、dcml-corelli 149 | 是 |
| classicism | 185 | 57 | 43,695 | 13,498 | 92 | 2,214 | chordonomicon 54、dcml-beethoven_piano_sonatas 64、dcml-ABC 70、dcml-mozart_piano_sonatas 54 | 是 |
| romantic | 203 | 111 | 17,210 | 11,736 | 115 | 1,835 | chordonomicon 149、dcml-grieg_lyric_pieces 66、dcml-schumann_kinderszenen 13、dcml-liszt_pelerinage 19、dcml-chopin_mazurkas 55、dcml-dvorak_silhouettes 12 | 否 |
| impressionism | 45 | 32 | 3,124 | 2,838 | 78 | 696 | chordonomicon 73、dcml-debussy_suite_bergamasque 4 | 是 |

占比以所有来源已解析的和弦符号总数为分母。等价写法不计入有损归并。

| 符号族 | 归并到 | 次数 | 占比 |
| --- | --- | ---: | ---: |
| 带扩展音的 sus2 | `sus2` | 8,411 | 0.0327% |
| sus / 带扩展音的 sus4 | `sus4` | 35,310 | 0.1375% |
| 省略三音 | `power` | 450,143 | 1.7523% |
| 小大九／十一／十三 | `minor_major7` | 155 | 0.0006% |
| 大九变音／大十一／大十三 | `major9` | 5,789 | 0.0225% |
| 大七加变音 | `major7` | 470 | 0.0018% |
| 小九变音／小十一／小十三 | `minor9` | 11,201 | 0.0436% |
| 小三和弦加音或变音 | `minor` | 29,999 | 0.1168% |
| 大三和弦加十一／十三 | `add9` | 106,772 | 0.4156% |
| 大六加九 | `sixth` | 467 | 0.0018% |
| 增三和弦加大七或扩展音 | `augmented` | 2,459 | 0.0096% |
| 减三和弦加音或变音 | `diminished` | 406 | 0.0016% |
| 属七变音／7alt | `dominant7` | 7,401 | 0.0288% |
| 属九变音／属十一／属十三 | `dominant9` | 19,059 | 0.0742% |
| 合计 | | 678,042 | 2.6394% |
