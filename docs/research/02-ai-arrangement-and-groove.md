# AI 编曲与律动：从可控演奏到小节填空

> 核查截止 2026-11-13。本文区分已有规则引擎、论文能力及拟议扩展。所有新模型性能和目标机器开销都尚未实测。

**优先让鼓、贝斯和键盘围绕同一和声、段落与 Pocket 工作，再接入 2/4 小节神经填空。** 对这类产品，用户锁定的音符、乐器音域和工程时间关系，比一次生成更多音符更重要。整曲结构由 SongMap 和用户控制，不应交给一个短上下文 MIDI 模型自行猜测。

## 1. 核心论文及选择

| 编号 | 方法与年份 | 对本项目的价值 | 原文 / 本地 |
| --- | --- | --- | --- |
| A01 | Anticipatory Music Transformer，TMLR 2024；预印本 2023 | 任意已有事件作为条件的伴奏/补全；异步事件表示有灵活性 | [arXiv](https://arxiv.org/abs/2306.08620) · [PDF](../../../../.runtime/research-papers/02-arrangement-groove/A01-anticipatory-transformer.pdf) |
| A02 | MuseCoco，2023 | 文本 → 音乐属性 → 符号音乐；适合把自然语言变成可审阅控制项 | [arXiv](https://arxiv.org/abs/2306.00110) · [PDF](../../../../.runtime/research-papers/02-arrangement-groove/A02-musecoco.pdf) |
| A03 | GETMusic，IJCAI 2025；预印本 2023 | 二维轨道/时间表示及掩码扩散，支持多种条件声部组合 | [正式 DOI](https://doi.org/10.24963/ijcai.2025/1127) · [arXiv](https://arxiv.org/abs/2305.10841) · [PDF](../../../../.runtime/research-papers/02-arrangement-groove/A03-getmusic.pdf) |
| A04 | Composer’s Assistant 2，ISMIR 2024 | DAW 内轨道/小节填空；节奏、横向/纵向密度、音高范围等控制 | [arXiv](https://arxiv.org/abs/2407.14700) · [PDF](../../../../.runtime/research-papers/02-arrangement-groove/A04-composers-assistant-2.pdf) |
| A05 | MIDI-GPT，AAAI 2025 | 逐轨串接、bar-fill、乐器与音符属性控制；清晰的局部重生成任务定义 | [arXiv](https://arxiv.org/abs/2501.17011) · [PDF](../../../../.runtime/research-papers/02-arrangement-groove/A05-midi-gpt.pdf) |
| A06 | Explicit Tonal Tension Conditioning，CMMR 2025 作者接收版 | token 与小节两级重排，把候选与用户张力曲线对应 | [arXiv](https://arxiv.org/abs/2511.19342) · [PDF](../../../../.runtime/research-papers/02-arrangement-groove/A06-tonal-tension-search.pdf) |
| A07 | GrooveTransformer，NIME 2024 | 鼓组 VAE、微时值/力度与交互式部署的实例 | [DOI](https://doi.org/10.5281/zenodo.13904848) · [PDF](../../../../.runtime/research-papers/02-arrangement-groove/A07-groove-transformer.pdf) |

[GrooVAE](https://magenta.tensorflow.org/groovae) 是 2019 年的重要背景：鼓点骨架与表达性力度/微时值应分开控制。它不属于本轮新进展；A07 说明这些思想可以进入演奏系统，但没有证明其模型、VST 与本项目的 Windows 运行方式等价。

## 2. 当前引擎已经解决了什么

[AiPlayerEngine.h](../../src/AiPlayerEngine.h) 已有 `Parameters`、`Bar`、`Chord`、`Groove` 和 `Note`，以及 `generateBar` / `generate`。参数包括 complexity、energy、fill、swing、humanize、seed、音域和 followKick。每小节可接收和弦、精确底鼓起音、律动与 sectionEnd/energyLift。

已有实现有三项值得保留：按种子与绝对小节的确定性散列；贝斯直接使用底鼓的精确起音；键盘的三声部最小移动搜索。它们让局部重生成可复现，并避免修改一小节改变后面所有随机结果。已有计算测试见[AI 演奏员说明](../ai-players.md)，并非神经模型或整套产品延迟测试。

目前鼓手核心以 1/16 网格及风格节拍为基础，段末填充主要是通鼓；和弦跟随不等于理解旋律、奏法和整曲张力。后续应增加可测试的上下文规则，而不是把 `humanize` 范围单纯放大。

## 3. 多层条件控制，而非一个模糊提示词

拟议控制层分为：

| 层次 | 输入 | 输出 / 硬边界 |
| --- | --- | --- |
| 整曲意图 | SongMap、段落角色、用户目标 | 每段能量/密度/张力目标及乐器进入/退出，不直接生成全部音符 |
| 声部计划 | 旋律、和弦、拍号、风格与可用乐器 | 鼓/贝斯/键盘/装饰声部职责、音域与节奏骨架 |
| 小节候选 | 固定声部、左右上下文、被遮蔽的小节 | 只修改掩码内目标声部，保留其他事件 |
| 表达与奏法 | Groove、重音、音色起音特性 | 力度、微时值、时长、踏板或支持的奏法控制 |
| 应用 | 工程版本、用户选择的候选 | 预览、另存编配版本或一次撤销事务 |

MuseCoco 的可借鉴点是属性桥接；不必先部署 1.2B 模型才能实现。“第二遍副歌更开阔，贝斯贴底鼓，钢琴少一点”应先形成结构化候选：段落目标、密度上限、followKick、键盘织体、音域和装饰数量。用户能查看这些控制后再生成，避免用语言模型的语气代替控制精度。

**能量、密度与调性张力是三个维度。** 增加镲片和力度提高能量，增大音符数量提高密度，副属和弦或延迟解决提高调性张力；三者可以有意反向变化。SongMap 的段落边界也不是每四小节自动插一个 fill 的理由。

## 4. 2/4 小节 infilling 的实际协议

以下字段是提案，不是当前 MCP 的既有接口：

```json
{
  "targetRole": "bass",
  "targetBars": [8, 9],
  "contextBarsBefore": 2,
  "contextBarsAfter": 2,
  "preserveTrackIds": ["lead", "drums"],
  "preserveNoteIds": ["user-note-17"],
  "followKick": true,
  "seed": 731,
  "candidateCount": 4
}
```

工程端另带项目 revision、源片段/和弦/律动指纹以及小节到绝对拍的映射。`targetBars` 的编号语义必须明确为内部零基或 UI 一基；不能把 UI 数字直接透传给模型。混合拍号下使用实际小节边界，不能用 `bar * 4` 还原时间。

1. 读取前后文及其他声部，固定用户音符；需要重写的只是一组“声部 × 小节”区域。
2. 先生成节奏候选，再选择和弦音/经过音和音域，或让支持这些条件的模型生成候选；两条路线使用同样的后验约束。
3. 处理区间边界的持续音：跨入目标区的用户长音不可被截断，跨出区间的生成音需有明确归属；保留 tie、休止与片段循环语义。
4. 语法层拒绝非法 pitch、零时长、负时间、超范围力度和爆炸密度；音乐层检查音域、声部交叉、和弦时点、底鼓锁定及换和弦处的低音。
5. 计算与左/右边界的旋律、节奏和声部连接代价，保留多种真正不同的候选，不能仅改变随机种子却返回相同音符。
6. 预览 MIDI 和试听；应用只影响掩码区域，保留原片段或编配版本，一个撤销完整恢复。

Anticipatory 的异步固定事件控制适合任意音符补全；MIDI-GPT 和 CA2 的小节/轨道掩码更贴近编辑区。GETMusic 的二维声部表示方便条件组合，但仍需转换量化、音区、持续音和不同拍号。统一宿主协议后，模型可以替换，而项目数据不被某一种 tokenizer 锁定。

### 小模型与规则回退

第一阶段使用现有生成器，加左右边界代价、动机复用和候选重排。第二阶段才测试 A01 small-800k 或授权完全核实后的其他小模型。A01 官方模型卡说明约 1024 token 上下文、331 个事件，不显式建模拍号/速度/调号，也不支持自主整曲结构；密集四小节与稀疏四小节的 token 成本不同。[作者模型卡](https://johnthickstun.com/assets/pdf/music-modelcard.pdf)

预览时必须说明哪些上下文因为预算被裁剪。模型超时、生成非法或授权未完成时，退回规则候选；不静默改动受保护音符。缓存 key 包含模型/代码版本、前后文指纹、种子与全部条件，不能只按 prompt 文本缓存。

## 5. Pocket、微时值与乐器化 voicing

### 5.1 不使用独立白噪声式人性化

音乐性的微时值含周期模板、声部相关性及重复小节的一致性。可用如下工程分解：

$$
\Delta t_{r,n}=\alpha\,g_{s(n)}+\beta\,u_{\mathrm{bar}(n)}+b_r+\epsilon_{r,n}.
$$

$g_s$ 来自 Groove 模板，$u$ 是小节级共享的轻微推拉，$b_r$ 是声部 Pocket 偏移，$\epsilon$ 仅为受限小残差。拍点偏移存为拍，试听时经速度图转换成秒；毫秒上限可随速度和音符间隔缩放。别把固定 20 ms 当成所有 BPM 的统一风格。

贝斯的 followKick 事件直接继承底鼓最终起音；不能在后处理中再独立随机化一次。开放镲与闭镲的互斥关系、通鼓的可演奏顺序、鼓手双手可达到的密度，都需要乐器规则。力度模式应与重拍、ghost note 和过门角色关联，而非所有音符同分布抽样。

### 5.2 贝斯与键盘的不同约束

| 声部 | 优先规则 | 容易失真的做法 |
| --- | --- | --- |
| Bass / 808 | 强拍根音或斜线低音，和弦边界明确，短经过音有去向；门长按底鼓与音色包络选择 | 每个和弦都重启同一根音；不考虑前一个长音与低频拥挤 |
| 键盘 / Neo-Soul | 固定声部数与音域，尽量保留共同音，允许省根音及 7/9 色彩；先检查旋律占用 | 每个和弦都根位、所有延伸音全部叠入、低区拥挤 |
| 吉他类纹理 | 受限弦组、跨度、可达和弦形、扫弦先后顺序 | 把钢琴十指密集和弦直接交给吉他音源 |
| 弦乐 / Pad | 长时值与平滑连接，按段落呼吸，低音与主旋律留空间 | 每 1/16 重触发铺底，制造不必要起音 |

现有三声部最小移动搜索可以扩成受约束的多声部动态规划。拟议代价：

$$
C(V_t,V_{t-1})=\sum_i w_i\lvert v_{t,i}-v_{t-1,i}\rvert
+\lambda_{\rm cross}N_{\rm cross}+\lambda_{\rm range}N_{\rm out}
+\lambda_{\rm mel}N_{\rm clash}.
$$

对超音域或不允许的声部交叉设硬拒绝，其他项用于候选排序。不同声部数时匹配不能机械地按数组位置相减；可用有界匹配，并保留新增/消失声部的代价。平行五度等约束应随风格启用，不宜全局禁止流行音乐常见写法。

## 6. 和弦建议、再和声与张力曲线

现有 [Harmony.cpp](../../src/Harmony.cpp) 已有 maj/min、sus、6、7、9 类和弦，转位、斜线低音与调式；`audition_chord` 可复用。候选扩展应区分和弦的 pitch-class 集、拼写/功能标签、音区 voicing 与实际奏法。

先构造可解释的局部变化，再按旋律和上下文筛选：

- **Secondary dominant：** 在 Dm7 前插入 A7，并解释为 V/ii；旋律在该时点与 C♯ 的关系需要检查。
- **Tritone substitution：** C 调 G7 → Cmaj7 可给 Db7 → Cmaj7 候选，展示共同导向音和半音低音，不宣称任何旋律都适配。
- **Modal interchange：** 用 Fm6 → Cmaj7 借用平行小调色彩，保留旋律关键长音；不要把所有调外音都记为错误。
- **Neo-Soul：** 先用已有 Cmaj9–Am9–Dm9–G9 的转位/省音和延迟解决提供多种 voicing。13、altered 等超出现有质量目录的名称，必须先定义音集与映射，不能只改 UI 文案。

张力可组合 TIV 的 tonal distance、和弦不协和/延伸、低音移动与解决倾向，但必须标成计算代理。A06 在小节层以目标张力曲线重排，目标近常数时改用绝对误差，避免相关系数分母接近零。

拟议候选评分为：

$$
S=\log p(z\mid c)-\lambda_T\sum_b\lvert T(z_b)-T_b^*\rvert
-\lambda_V C_{\rm voice}-\lambda_R C_{\rm rhythm}-\lambda_D C_{\rm duplicate}.
$$

对规则候选，$\log p$ 可由风格先验分数替代；不要伪称存在已训练概率模型。调性张力高不一定听起来更激烈，低音 register、音色与节奏可以改变感受。界面应同时展示和弦功能、旋律冲突和张力曲线，让用户通过试听选择。

## 7. SongMap、Transition 与 Ear Candy

SongMap 给出段落边界与角色；编配计划在边界附近安排 pickup、过门、留白、反向尾音或 riser。应把它们作为有明确时间范围的候选事件，与相邻段落的能量差和已有旋律关联。

例如副歌前两小节：减少 pad 起音 → 留出最后半拍 → 给鼓手一个有限过门 → 副歌首拍可选 crash。若主唱有 pickup，装饰让出其起音；若 SongMap 置信度低，不自动批量插入过门。音频 ear candy 的素材权利、采样路径与渲染方式独立于 MIDI 编配模型。

事件时间由工程速度图决定；音频装饰需要源时间、warp 和尾音策略，不能把 MIDI 模型生成的某个 token 直接解释成已对齐的音频片段。全部结果保留原始版本和单步撤销。

## 8. 数据与授权：代码开源不意味着音乐可训练/分发

| 数据 / 资产 | 已核实信息 | 对本项目的决定 |
| --- | --- | --- |
| Lakh MIDI | A01 官方模型卡明确包含大量版权音乐，并讨论模型和输出的权利不确定性 | 不把数据收集方的发布许可当作所有乐曲的授权；优先自有/获得训练授权的 MIDI，检查生成片段复现 |
| Aria-MIDI | 官方数据卡标注 **CC-BY-NC-SA-4.0**，以转录的独奏钢琴为主 | 研究对照，不放入商用训练/分发默认流程；也不能当作多轨编配数据 |
| POP909 | 仓库根 LICENSE 为 MIT | 仍分开核实代码、MIDI 编配、原作品与未公开音频的范围，不能把根 LICENSE 扩展成全部歌曲权利清除 |
| GMD / Groove 模板 | 只采用权利与归属明确的来源，记录具体文件与许可 | 可先由本项目录制并授权鼓手演奏，形成小而可控的 Pocket 测试集 |
| 用户的商业 MIDI / 样本包 | 购买使用权不必然包括模型训练、再分发或蒸馏许可 | 用户导入和项目本地处理，与收集进训练集/随安装包分发分开 |

数据来源：[Aria-MIDI 官方数据卡](https://huggingface.co/datasets/loubb/aria-midi)、[POP909 LICENSE](https://github.com/music-x-lab/POP909-Dataset/blob/master/LICENSE)、[A01 作者模型卡](https://johnthickstun.com/assets/pdf/music-modelcard.pdf)。本轮没有下载这些数据集。

源码与权重方面，A01 small-800k 和 A02 指定属性模型有明确 Apache-2.0 声明；A03 外链权重未核实；A04 模型发行包内许可未读取；A05 当前权重已明确限制非商用；A07 源码/权重授权不清。不能因论文提到商业合作或源码 MIT，就推断所有检查点可随产品打包。[逐项证据](papers-catalog.md#a01)

## 9. 目标机器部署与验收

128M FP32 参数本身约 488 MiB，360M 约 1.34 GiB，1.2B 约 4.47 GiB；KV cache、激活、运行时和显卡显示占用另计。1.2B FP32 不是 GTX 1060 6GB 的舒适默认项；量化是否有效以及 DirectML 算子支持都要实测。先用 CPU/小模型、固定 batch=1、短上下文和后台任务，不在实时线程逐 token 解码。

| 测试 | 判据提案 |
| --- | --- |
| 保护范围 | 掩码外每个原始事件逐字段不变；锁定音符、持续音和非目标声部不被覆盖 |
| 时间与确定性 | 同输入/种子/版本逐事件一致；局部重生成不改变外部小节；变速/变拍号后时值正确 |
| 演奏性 | 音域、密度、鼓件互斥、voice crossing、和弦边界、底鼓跟随均独立统计 |
| 控制有效性 | 增大密度/复杂度后，不以明显违反音乐规则的额外音符伪造单调性；张力、能量和密度分别验证 |
| 多样性与复现 | 候选间按音高/起音/节奏距离去重；与训练片段做长度敏感的近邻检查，不把“不完全相同”写成无复现风险 |
| 听测 | 用相同音源渲染，比较现有规则、约束增强、模型候选；随机顺序，允许选择不改 |
| 性能与工程 | 记录 token 数、首个候选与全部候选耗时、峰值 RAM/VRAM、取消、过期工程拒绝和保存重开 |

**P2 后续优先：** Pocket、乐器化 voicing、和弦候选、段落能量与局部重生成协议。**P3：** 选定小模型、补齐授权与部署、双侧条件 infilling、候选偏好学习。真实音乐质量应由可编辑性与试听偏好共同判定，不能用音符数或单一张力相关系数替代。
