# 和弦曲库转移统计

## 来源和使用范围

本功能按用户确认的个人非商用用途使用以下三份本地曲库。原始文件由生成器从工作区的 `.runtime/datasets` 只读加载。仓库和安装包只包含裁剪后的聚合转移计数；生成器不保存曲名、作者、曲目标识或逐首和弦序列。

| 来源 | 本地文件 | 许可和用途 |
| --- | --- | --- |
| Chordonomicon v2（Kantarelis 等） | `chordonomicon/chordonomicon_v2.csv` | CC BY-NC 4.0，非商用。 [论文](https://doi.org/10.48550/arXiv.2410.22046) · [上游](https://github.com/spyroskantarelis/chordonomicon) |
| JazzStandards，来自 iReal Pro 社区谱 | `jazzstandards/JazzStandards.json` | 本项目限非商用自用。下载版 README 未提供明确的数据许可证，非商用用途本身不授予再分发权。 [iReal Pro 曲单](https://www.irealpro.com/main-playlists) |
| Jazz Harmony Treebank（Harasim 等） | `jht/treebank.json` | CC BY-NC-SA 4.0，非商用、相同方式共享。 [论文与数据](https://doi.org/10.5281/zenodo.4245406) · [上游](https://github.com/DCMLab/JazzHarmonyTreebank) |

聚合统计文件 `ui/src/lib/chordStats.ts` 按 CC BY-NC-SA 4.0 处理。若将功能改为商用，须换用有相应授权的来源和重新生成的统计。JazzStandards 来源的授权范围仍需在对外分发前确认。 [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/)

## 生成方法

在通道 worktree 根目录运行以下命令。生成器依赖 Python 标准库，使用隔离模式把曲库内容作为 CSV 和 JSON 数据读取。报告参数输出本页末尾的统计表。

```powershell
python -I -B -X utf8 tools/chord-stats/build_chord_stats.py --datasets ../../.runtime/datasets --report .runtime/chord-stats-generated.md
python -I -B -X utf8 ui/tests/chord-stats-fixture.py
```

- Chordonomicon 的段落标签划分上下文。JazzStandards 按段落解析小节和拍内和弦，将最后一套结尾接到主段，其余结尾单独计数，括号中的可选和弦跳过。JHT 使用已排序的 `chords` 数组。显式休止和未识别符号会截断上下文。
- 已标注的调优先使用。缺调时对各段的根音分布拟合大小调轮廓，用主和弦品质、段首尾、五度解决加权，平分时从最后一个根音按相对音级取最近的候选主音。全曲使用一个估计调性，局部转调留给规则引擎处理。须至少有一个含两枚不同连续 token 的段落才计为样本。
- 归一 token 为距主音的 0–11 半音数和 19 种现有 `QUALITIES` 之一，按大调和小调分别统计。解析器识别 `Fs7`、`A/Cs`、`Amin` 以及 `maj7/^7`、`m7b5/ø/%7`、`dim7/o7/07` 等同义写法。斜线低音经校验并单独计数，统计时并入同根音同品质的 token。原位和转位的拼写与推荐仍由引擎负责。折叠段内连续相同 token 后累加 1–3 阶转移。
- 1／2／3 阶分别保留次数至少 3／5／8 的边。每个桶和调式内最多保留 144／112／72 个上下文，按达到阈值的出边总次数排序。每个上下文分别保留 10／8／6 条出边。相同计数按 token 数值排序。生成器在超出 1,500,000 字节时失败。
- 样本可同时进入多个风格桶。词表 token 是剪枝后两种调式的上下文与后继的并集，曲目和出现次数来自剪枝前。解析及归并比例涵盖匹配风格的 Chordonomicon 曲目及两份爵士语料。

| 桶 | 分桶依据 |
| --- | --- |
| `pop` | Chordonomicon 的 pop、pop rock |
| `rock` | rock、pop rock、punk、metal 和带 rock 标签的 alternative |
| `rnb` | soul 主流派、soul／R&B 或 Neo-soul 标签 |
| `ballad` | ballad、acoustic pop、piano rock、soft rock 标签。后几种是抒情风格的近似 |
| `film` | soundtrack、film score、cinematic 标签 |
| `jazz` | Chordonomicon 的 jazz 主流派和 Swing／Bossa 子桶，两份爵士语料全部纳入 |
| `swing` | JazzStandards 的 Swing 节奏及 Chordonomicon 的 bebop、hard bop、swing jazz |
| `bossa` | JazzStandards 的 Bossa／Latin／Samba 和 Chordonomicon 的 bossa nova、latin jazz、samba jazz |
| `ballad_jazz` | JazzStandards 的 Ballad |
| `waltz` | JazzStandards 的 Waltz 和 JHT 的 3/4。用可复现的爵士华尔兹子集满足爵士细分需求，现有来源缺少可靠的调式标签 |
| `neosoul` | Chordonomicon 的 Neo-soul 别名 |
| `gospel` | Chordonomicon 的 gospel 标签，含非灵魂乐系的福音子流派 |

## 引擎接入

模型在独立的动态导入数据块中。页面加载完成后空闲预载，若此前首次查询有历史的曲库风格，也会启动导入。首次使用某个风格和调式时才解析对应表，随后命中缓存。推荐和续写保留同步接口，数据块加载期间可直接返回规则结果。调用方可等待 `loadChordStats()` 后刷新同一请求。空历史推荐与古典风格使用规则路径。每个后缀阶数的权重按该行保留次数调整，缺行时自然回退到有数据的低阶。

推荐概率指剪枝后的和弦 token，转位共享概率。规则保留功能、拼写、类别和理由，并与语料概率合并排序。冒险度提高时，推荐给已观察的低频转移更高相对权重，续写提高采样温度。续写使用 `length` 作为含历史的总长度，拒绝新加入的、重复出现的四和弦固定循环。对整个草稿或追加部分恰好构成的固定进行，用移调和循环等价判重。用户已经写下的历史始终原样保留。

## 实测统计


生成的 TypeScript 模型为 348,931 字节，gzip（级别 9）为 122,318 字节。

| 来源 | 读取曲目 | 纳入统计 | 估调曲目 | 已解析和弦 | 未识别符号 | 斜线低音 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| chordonomicon | 679,807 | 255,139 | 255,139 | 20,229,711 | 544 | 541,671 |
| jazzstandards | 1,382 | 1,379 | 233 | 54,828 | 212 | 2,277 |
| jht | 1,170 | 1,170 | 0 | 59,150 | 0 | 0 |

| 桶 | 大调曲目 | 小调曲目 | 大调 token | 小调 token | 词表 token | 保留转移 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| pop | 91,572 | 33,129 | 7,255,852 | 2,653,263 | 165 | 5,528 |
| rock | 109,181 | 39,175 | 8,560,984 | 3,199,575 | 165 | 5,534 |
| rnb | 7,148 | 4,283 | 534,548 | 350,089 | 169 | 5,230 |
| ballad | 14,699 | 3,540 | 1,263,170 | 302,778 | 171 | 5,258 |
| film | 610 | 376 | 43,240 | 26,193 | 133 | 2,540 |
| jazz | 7,113 | 2,744 | 442,894 | 186,516 | 197 | 5,281 |
| swing | 744 | 222 | 28,443 | 8,737 | 137 | 1,771 |
| bossa | 297 | 271 | 18,251 | 16,521 | 174 | 2,188 |
| ballad_jazz | 222 | 51 | 10,015 | 2,210 | 100 | 852 |
| waltz | 110 | 56 | 4,108 | 1,648 | 92 | 678 |
| neosoul | 622 | 477 | 50,364 | 36,169 | 159 | 3,067 |
| gospel | 3,442 | 305 | 224,188 | 22,001 | 152 | 3,164 |

占比以三个来源已解析的和弦符号总数为分母。等价写法不计入有损归并。

| 符号族 | 归并到 | 次数 | 占比 |
| --- | --- | ---: | ---: |
| 带扩展音的 sus2 | `sus2` | 7,023 | 0.0345% |
| sus / 带扩展音的 sus4 | `sus4` | 29,779 | 0.1464% |
| 省略三音 | `power` | 423,155 | 2.0800% |
| 小大九／十一／十三 | `minor_major7` | 149 | 0.0007% |
| 大九变音／大十一／大十三 | `major9` | 5,071 | 0.0249% |
| 大七加变音 | `major7` | 470 | 0.0023% |
| 小九变音／小十一／小十三 | `minor9` | 9,122 | 0.0448% |
| 小三和弦加音或变音 | `minor` | 26,066 | 0.1281% |
| 大三和弦加十一／十三 | `add9` | 89,451 | 0.4397% |
| 大六加九 | `sixth` | 120 | 0.0006% |
| 增三和弦加大七或扩展音 | `augmented` | 2,142 | 0.0105% |
| 减三和弦加音或变音 | `diminished` | 363 | 0.0018% |
| 属七变音／7alt | `dominant7` | 7,198 | 0.0354% |
| 属九变音／属十一／属十三 | `dominant9` | 16,898 | 0.0831% |
| 合计 | | 617,007 | 3.0329% |
