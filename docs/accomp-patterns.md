# 伴奏型数据

`ui/src/lib/accompPatterns.ts` 提供 57 个新型，覆盖 19 种风格。源文件 16,154 字节，esbuild 独立压缩 ESM 14,528 字节，gzip 4,644 字节。旧演奏目录的 11 个 ID 继续可用。

## 数据来源和许可

王子宇、陈可等人在 ISMIR 2020 发布的 POP909 是流行钢琴伴奏的来源。本地语料目录仅有和弦及调性标注。本轮用官方公开 ZIP 补齐主版本 MIDI、MIDI 对齐的节拍和和弦标注。ZIP 的 SHA-256 为 `32cedcc22585eff9c090791941a0c4e5e6372daa2a11f7b04bd038f941ac32c6`。[官方数据与处理说明](https://github.com/music-x-lab/POP909-Dataset) · [论文](https://arxiv.org/abs/2008.07142)

上游仓库附 MIT 许可证，歌曲作品权利另计。数据按本项目确认的个人非商用范围用于提炼。本仓库保留跨曲聚合的相对击点与力度，以及手写规则。[上游许可](https://github.com/music-x-lab/POP909-Dataset/blob/master/LICENSE)

## 提炼和演奏

- 读取 909 首主版本的 `PIANO` 轨。由 MIDI tempo map 得到音符时间，用 `beat_midi.txt` 的小节首拍定位，在线性插值的拍网格上取四拍小节。按 `chord_midi.txt` 确定当时的和弦，并将时值裁剪在和弦与小节边界内。
- 攻击和释放量化到十六分音符。低音按当时和弦的低音映射为根位低音、五度或八度。上声部的完整和弦归并成一次柱式击点，其余击点保留最高的和弦内音及其序号。力度按小节内最大攻击力度归一化。
- 57,411 个符合条件的小节参与聚合。每首曲对同一击点、角色和序号组合最多投一票。三组按小节速度区分，低于 95 BPM 为抒情，112 BPM 起为快歌，中间速度用于钢琴弹唱。每组先取支持歌曲数高的候选，之后排除击点和角色重合度过高的候选。每个保留击点使用跨曲时值与力度的中位数。
- POP909 提供 9 个 4/4 型。其余 48 个按乐理规则编写，含 2/4、3/4、6/8、12/8。各型的 `source` 标记为 `POP909` 或 `规则`。

通过 `chordPerform.ts` 的 `loadAccompPatterns()` 按需取目录。将选中的型对象传给 `performChords(voiced, {pattern, chordBeats, ...})`。型对象内的 `meter` 决定循环长度，`at`、`len` 以四分音符为一拍。 `tone` 是从根音开始编号的和弦音序号，可向上跨八度。 `register: "bass"` 把该音放入低音八度。 `swing` 从 0 到 1，1 对应八分音符的三连音摆动比。旧型使用原 ID 和调用方式。

可用 `python tools/accomp-patterns/extract_pop909.py POP909.zip` 复算聚合结果。提炼工具需要 Python 和 `mido`，产品运行时只读 TypeScript 数据。

| 风格 | style | 型数 | 来源 |
| --- | --- | ---: | --- |
| 流行抒情 | `ballad` | 3 | POP909 |
| 流行快歌 | `pop_upbeat` | 3 | POP909 |
| 钢琴弹唱 | `piano_song` | 3 | POP909 |
| 摇滚 | `rock` | 3 | 规则 |
| R&B / Neo Soul | `rnb` | 3 | 规则 |
| Funk | `funk` | 3 | 规则 |
| 爵士 | `jazz` | 3 | 规则 |
| Swing | `swing` | 3 | 规则 |
| 波萨诺瓦 | `bossa_nova` | 3 | 规则 |
| 桑巴 | `samba` | 3 | 规则 |
| 雷鬼 / Ska | `reggae_ska` | 3 | 规则 |
| 拉丁 Montuno | `montuno` | 3 | 规则 |
| 乡村 | `country` | 3 | 规则 |
| 福音 | `gospel` | 3 | 规则 |
| 古典 | `classical` | 3 | 规则 |
| 华尔兹 | `waltz` | 3 | 规则 |
| 电子 | `electronic` | 3 | 规则 |
| Lo-fi | `lofi` | 3 | 规则 |
| 新世纪 / 电影 | `cinematic` | 3 | 规则 |
