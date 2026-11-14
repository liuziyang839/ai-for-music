# 核心论文与授权证据台账

> 核查日期：2026-11-13。该文件由本机 `.runtime/research-papers/manifest.json` 同源生成；论文编号在五份报告中保持一致。

共 **34 篇**，PDF 合计 **47,234,815 B（45.05 MiB）**。全部通过 `%PDF-`、大于 20 KiB、SHA-256 和全文提取检查。PDF 只供本地研究，不进入 Git；从其他机器克隆文档后，本地链接需要重新建立归档。

`commercial_safe_to_bundle=true` 仅表示在所列具体范围内，已读到明确允许商用和再分发的代码/权重声明。它不代替依赖闭包、训练数据、专利或产品发行审查，也不表示完成 ONNX 导出或本机测试。`false` 包含非商用、GPL 路线不纳入本批、授权不明、没有可分发实现等不同情况，必须看原因。

论文年份优先采用正式发表年份；A01、A03、S03、S05 的预印本更早。A03 采用 IJCAI 2025 正式 PDF，早期预印本为 2023；S04 的期刊出处由作者实验室及 DOI 注册信息交叉核对。2026 的接收状态依作者原始 arXiv 注释标记，未把接收声明写成已出版事实。三篇 DAFx 论文未查得可核实 DOI/arXiv，保留官方论文集 URL，未编造标识。

## 目录

| 主题 | 篇数 | 编号 |
| --- | ---: | --- |
| 混音与母带 | 10 | M01–M10 |
| 编曲与律动 | 7 | A01–A07 |
| 结构、节拍与转录 | 5 | U01–U05 |
| 音色与采样智能 | 5 | S01–S05 |
| 人声与神经效果 | 7 | V01–V07 |

## 逐篇记录

<a id="m01"></a>
### M01 · GRAFX: An Open-Source Library for Audio Processing Graphs in PyTorch

- 作者：Lee, Sungho; Martínez-Ramírez, Marco; Liao, Wei-Hsiang; Uhlich, Stefan; Fabbro, Giorgio; Lee, Kyogu; Mitsufuji, Yuki。
- 年份 / 出处：2024；DAFx 2024 (demo)。 预印本日期：2024/08/06。
- 标识：arXiv:2408.03204；[原始页面](https://arxiv.org/abs/2408.03204) · [在线 PDF](https://arxiv.org/pdf/2408.03204) · [本地 PDF](<../../../../.runtime/research-papers/01-mixing-mastering/M01-grafx.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\01-mixing-mastering\M01-grafx.pdf`。
- 文件：369,089 B；4 页；SHA-256：`1e61683d5fcdc60a5522cff8cf42174cf7199772f6afa8720a998e7ead7bc9a3`。
- 方法：以有向音频处理图表示处理器，按节点类型与依赖调度 GPU 批处理，并提供可微处理器。
- 对本项目的价值：借鉴图、参数和渲染的分离；离线拟合后只向宿主写入明确参数。
- 证据与局限：这是 PyTorch 研究库，不是已经可用的 C++/ONNX 混音模型；部分并行化近似不能直接代替宿主实时 DSP。
- 代码许可：**Apache-2.0**；权重许可：**N/A: library, no required checkpoint**。
- 商用打包字段：`true`；范围 / 原因：仅 GRAFX 库代码；并非可直接部署的自动混音模型。
- [代码仓库](https://github.com/sh-lee97/grafx)；已核查 revision：`723b363db481903c61ce3535a73e437e5104ad9a`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/sh-lee97/grafx/723b363db481903c61ce3535a73e437e5104ad9a/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="m02"></a>
### M02 · Diff-MST: Differentiable Mixing Style Transfer

- 作者：Vanka, Soumya Sai; Steinmetz, Christian; Rolland, Jean-Baptiste; Reiss, Joshua; Fazekas, George。
- 年份 / 出处：2024；ISMIR 2024。 预印本日期：2024/07/11。
- 标识：arXiv:2407.08889；[原始页面](https://arxiv.org/abs/2407.08889) · [在线 PDF](https://arxiv.org/pdf/2407.08889) · [本地 PDF](<../../../../.runtime/research-papers/01-mixing-mastering/M02-diff-mst.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\01-mixing-mastering\M02-diff-mst.pdf`。
- 文件：435,629 B；8 页；SHA-256：`688debaa3bc2889bda7b8ff78c51caaaea2bf1cdab35e3adea96ee95c357c330`。
- 方法：Diff-MST 用共享音频编码器及 Transformer 根据分轨与参考曲预测 gain、EQ、压缩、声像和母线参数。
- 对本项目的价值：适合作为 P2-3 可编辑参数输出的架构参考；音频特征损失用于跨内容风格匹配。
- 证据与局限：论文主要是静态设置；客观特征接近不等于听感更好；代码为 CC-BY-NC-SA，不能直接随商用产品打包。
- 代码许可：**CC-BY-NC-SA-4.0**；权重许可：**CC-BY-NC-SA-4.0 repository; no separate permissive weight grant**。
- 商用打包字段：`false`；范围 / 原因：源码已含非商用限制。
- [代码仓库](https://github.com/sai-soum/Diff-MST)；已核查 revision：`3b90ef838272b827c86610cf25b510a23a4147fd`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/sai-soum/Diff-MST/3b90ef838272b827c86610cf25b510a23a4147fd/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="m03"></a>
### M03 · ST-ITO: Controlling Audio Effects for Style Transfer with Inference-Time Optimization

- 作者：Steinmetz, Christian J.; Singh, Shubhr; Comunità, Marco; Ibnyahya, Ilias; Yuan, Shanxin; Benetos, Emmanouil; Reiss, Joshua D.。
- 年份 / 出处：2024；ISMIR 2024。 预印本日期：2024/10/28。
- 标识：arXiv:2410.21233；[原始页面](https://arxiv.org/abs/2410.21233) · [在线 PDF](https://arxiv.org/pdf/2410.21233) · [本地 PDF](<../../../../.runtime/research-papers/01-mixing-mastering/M03-st-ito.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\01-mixing-mastering\M03-st-ito.pdf`。
- 文件：457,493 B；8 页；SHA-256：`0d189726bfba637f31e0be3950a290e18c4fc5fa11afae00c0b5b5f5e982c6d8`。
- 方法：ST-ITO 用学习到的制作风格表示和无梯度 CMA-ES，在推理时搜索任意效果链参数。
- 对本项目的价值：可给现有 C++ 效果链做受限离线搜索；应先优化少量高价值参数。
- 证据与局限：论文设置为种群 64、最多 25 步，推理约分钟级；需要预先指定效果链，不是低延迟控制器。
- 代码许可：**Apache-2.0**；权重许可：**not independently verified**。
- 商用打包字段：`false`；范围 / 原因：AFx-Rep 检查点缺少独立核实的权重许可。
- [代码仓库](https://github.com/csteinmetz1/st-ito)；已核查 revision：`ec50e0cc647cc3637d0cbbfc01d059c682c9fb27`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/csteinmetz1/st-ito/ec50e0cc647cc3637d0cbbfc01d059c682c9fb27/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="m04"></a>
### M04 · Searching For Music Mixing Graphs: A Pruning Approach

- 作者：Lee, Sungho; Martínez-Ramírez, Marco A.; Liao, Wei-Hsiang; Uhlich, Stefan; Fabbro, Giorgio; Lee, Kyogu; Mitsufuji, Yuki。
- 年份 / 出处：2024；DAFx 2024。 预印本日期：2024/06/03。
- 标识：arXiv:2406.01049；[原始页面](https://arxiv.org/abs/2406.01049) · [在线 PDF](https://arxiv.org/pdf/2406.01049) · [本地 PDF](<../../../../.runtime/research-papers/01-mixing-mastering/M04-mixing-graph-pruning.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\01-mixing-mastering\M04-mixing-graph-pruning.pdf`。
- 文件：6,045,723 B；19 页；SHA-256：`384ef92d077d72fe3938d81b20cfdd705ef1f4d6344cf8194727906a532625d0`。
- 方法：先拟合完整可微混音图，再交替删除冗余处理器和重新优化，得到稀疏可解释图。
- 对本项目的价值：为每项 EQ/压缩建议计算关闭它后的增量收益，删除没有实际贡献的处理。
- 证据与局限：需要干轨与目标混音来做重建，不能据此认定找到了原工程的真实路由；仓库未见明确许可证。
- 代码许可：**no explicit license found**；权重许可：**not verified**。
- 商用打包字段：`false`；范围 / 原因：公开可读不等于获得代码或权重再分发许可。
- [代码仓库](https://github.com/sh-lee97/grafx-prune)；已核查 revision：`dd3e87114ab61a9ba85f7995317c2c9cbc81a36d`。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="m05"></a>
### M05 · ITO-Master: Inference-Time Optimization for Audio Effects Modeling of Music Mastering Processors

- 作者：Koo, Junghyun; Martínez-Ramírez, Marco A.; Liao, Wei-Hsiang; Fabbro, Giorgio; Mancusi, Michele; Mitsufuji, Yuki。
- 年份 / 出处：2025；ISMIR 2025。 预印本日期：2025/06/20。
- 标识：arXiv:2506.16889；[原始页面](https://arxiv.org/abs/2506.16889) · [在线 PDF](https://arxiv.org/pdf/2506.16889) · [本地 PDF](<../../../../.runtime/research-papers/01-mixing-mastering/M05-ito-master.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\01-mixing-mastering\M05-ito-master.pdf`。
- 文件：897,071 B；8 页；SHA-256：`65ad45a78a02d7ddb2fca6c8c206a9ba4c35be5313ee01632cd0bc43fc493177`。
- 方法：ITO-Master 在参考嵌入上执行推理时优化，再由白盒或黑盒母带处理器产生结果。
- 对本项目的价值：参考嵌入优化与直接旋钮优化是两条不同路线；本项目先采用可解释 DSP 特征目标。
- 证据与局限：依赖已训练风格模型，文中优化对象主要是参考嵌入；代码为 CC-BY-NC，非商用可分发候选。
- 代码许可：**CC-BY-NC-4.0**；权重许可：**not separately verified; repository is non-commercial**。
- 商用打包字段：`false`；范围 / 原因：源码已含非商用限制。
- [代码仓库](https://github.com/SonyResearch/ITO-Master)；已核查 revision：`f8e7b819eca252a17825dc6ea9a15ff21f49b70f`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/SonyResearch/ITO-Master/f8e7b819eca252a17825dc6ea9a15ff21f49b70f/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="m06"></a>
### M06 · Diff2Mix: Controllable Music Mixing via Diffusion Models and Differentiable Audio Effects

- 作者：Zong, Yisu; Shi, Jinjie; Reiss, Joshua。
- 年份 / 出处：2026；ISMIR 2026 (accepted, per arXiv author comments)。 预印本日期：2026/08/05。
- 标识：arXiv:2608.05442；[原始页面](https://arxiv.org/abs/2608.05442) · [在线 PDF](https://arxiv.org/pdf/2608.05442) · [本地 PDF](<../../../../.runtime/research-papers/01-mixing-mastering/M06-diff2mix.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\01-mixing-mastering\M06-diff2mix.pdf`。
- 文件：1,185,300 B；8 页；SHA-256：`06ba7e8711d0e87170e77cbe526eea98d3af75490832386b370387cb23577d16`。
- 方法：Diff2Mix 以条件扩散产生效果嵌入，由解码器映射到可微混音台的具体设置。
- 对本项目的价值：证明风格多样性与参数可编辑可以同时建模；可供 P3 候选多样性设计参考。
- 证据与局限：未核实发布权重或完整许可证；扩散迭代与外部音频编码器需要另做 Windows 部署验证。
- 代码许可：**no explicit license found**；权重许可：**not verified**。
- 商用打包字段：`false`；范围 / 原因：仅找到 README，未见完整 LICENSE/权重许可。
- [代码仓库](https://github.com/zys711/Diff2Mix)；已核查 revision：`5f84ef0b0806f0aa7f89421a761c90b220dae054`。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="m07"></a>
### M07 · StemFX: Learning Mixing Style Representations via Autoregressive FX Chain Prediction on Source-Separated Stems

- 作者：Cheng, Yuan-Chiao; Wu, Jui-Te; Chen, Brian; Yeh, Yen-Tung; Chen, Yu-Hua; Yang, Yi-Hsuan。
- 年份 / 出处：2026；ISMIR 2026 (accepted, per arXiv author comments)。 预印本日期：2026/07/17。
- 标识：arXiv:2607.15634；[原始页面](https://arxiv.org/abs/2607.15634) · [在线 PDF](https://arxiv.org/pdf/2607.15634) · [本地 PDF](<../../../../.runtime/research-papers/01-mixing-mastering/M07-stemfx.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\01-mixing-mastering\M07-stemfx.pdf`。
- 文件：414,609 B；8 页；SHA-256：`eac6a996e9c52bad37655f9dbef6fca8f0825930699b30de7ec52052d6403cec`。
- 方法：StemFX 以分离后的分轨预测可变长度效果链，学习制作风格表示；数据来自约 105K 首歌曲的伪分轨。
- 对本项目的价值：可研究效果链检索和候选参数排序；模型输出需映射为宿主支持的效果。
- 证据与局限：编码器/bsfilm 权重有 MIT 声明，但 MultiAFx 汇集多种第三方效果库，不能将根许可证当作整套依赖的许可。
- 代码许可：**MIT**；权重许可：**MIT: barry-mir/stemfx-bsfilm model card**。
- 商用打包字段：`true`；范围 / 原因：仅原始编码器及该 bsfilm 检查点；不包含 MultiAFx 及其效果依赖。
- [代码仓库](https://github.com/barry-mir/stemfx)；已核查 revision：`4d7c1b145ced902a77d28d3f390b553378ded8ad`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/barry-mir/stemfx/4d7c1b145ced902a77d28d3f390b553378ded8ad/LICENSE)；[README.md](https://huggingface.co/barry-mir/stemfx-bsfilm/raw/89d0125497871e7fbf83b26ab266a81ab43b94b3/README.md)。
- 权重卡固定版本：`barry-mir/stemfx-bsfilm@89d0125497871e7fbf83b26ab266a81ab43b94b3`。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="m08"></a>
### M08 · Neural-Driven Multi-Band Processing for Automatic Equalization and Style Transfer

- 作者：Parakrant Sarkar; Permagnus Lindborg。
- 年份 / 出处：2025；DAFx 2025。
- 标识：无已核实 DOI/arXiv，以官方论文集定位；[原始页面](https://dafx.de/paper-archive/details/AvUulq3fVM5yMf35-alPvQ) · [在线 PDF](https://dafx.de/paper-archive/2025/DAFx25_paper_81.pdf) · [本地 PDF](<../../../../.runtime/research-papers/01-mixing-mastering/M08-neural-multiband.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\01-mixing-mastering\M08-neural-multiband.pdf`。
- 文件：639,976 B；8 页；SHA-256：`c6f69a40e40d076e6d1e82314c99dabe6460035d264ab2d57d3281114a47ef05`。
- 方法：NDMP 将六段参数 EQ 与逐段动态处理联合训练，兼顾自动均衡和参考风格迁移。
- 对本项目的价值：支持内容相关参数预测；启发逐频段动态衰减与参数平滑设计。
- 证据与局限：论文描述的滤波器和压缩器顺序作用于全带信号，不能直接等同真正的频带抽取式动态 EQ；未找到可核实的代码/权重许可。
- 代码许可：**not located / not verified**；权重许可：**not located / not verified**。
- 商用打包字段：`false`；范围 / 原因：保留论文算法参考，未获得可打包实现。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="m09"></a>
### M09 · Adaptive Filtering for Multi-Track Audio Based on Time–Frequency-Based Masking Detection

- 作者：Wenhan Zhao; Fernando Pérez-Cota。
- 年份 / 出处：2024；Signals 5(4), 633–641。
- 标识：10.3390/signals5040035；[原始页面](https://www.mdpi.com/2624-6120/5/4/35) · [在线 PDF](https://mdpi-res.com/d_attachment/signals/signals-05-00035/article_deploy/signals-05-00035.pdf) · [本地 PDF](<../../../../.runtime/research-papers/01-mixing-mastering/M09-adaptive-masking.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\01-mixing-mastering\M09-adaptive-masking.pdf`。
- 文件：2,265,106 B；9 页；SHA-256：`77c84426e053411ac1c9c8ddabe4b4df859b16eb2e6356692ddd40986c6f8d54`。
- 方法：以 STFT 幅度的乘积及差构造有方向的轨间遮蔽矩阵，再据此设计适应性滤波。
- 对本项目的价值：可实现无需权重的遮蔽提示及保守 sidechain EQ；保留谁是目标声部的人工控制。
- 证据与局限：论文使用 180 ms 窗及 90 ms 步长，属于较慢分析；幅度遮蔽不描述低频相位，也不是完整心理声学模型。
- 代码许可：**no verified implementation**；权重许可：**N/A: proposed DSP implementation needs no weights**。
- 商用打包字段：`false`；范围 / 原因：没有第三方实现可授权打包；可据论文独立实现并另做技术权利核查。
- [正式出版 / DOI](https://doi.org/10.3390/signals5040035)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="m10"></a>
### M10 · Agentic Music Post-Production

- 作者：Koo, Jaywon; Koo, Junghyun; Martinez-Ramirez, Marco A.; Liao, Wei-Hsiang; Doh, Seungheon; Wu, Qiyu; Ordonez, Vicente; Mitsufuji, Yuki。
- 年份 / 出处：2026；arXiv preprint。 预印本日期：2026/10/21。
- 标识：arXiv:2610.29093；[原始页面](https://arxiv.org/abs/2610.29093) · [在线 PDF](https://arxiv.org/pdf/2610.29093) · [本地 PDF](<../../../../.runtime/research-papers/01-mixing-mastering/M10-mixagent.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\01-mixing-mastering\M10-mixagent.pdf`。
- 文件：923,538 B；22 页；SHA-256：`98d292e293bd51d415cb2bcfe0ee1f039c8ad7513ed98524d41c1afcf41825a7`。
- 方法：MixAgent 将分组、效果规划、检测与学习到的数值修正拆开；构造 MixCritic 修正数据。
- 对本项目的价值：P2-3 应让测量与确定性规则约束语言规划，并保留方案、预览和回滚。
- 证据与局限：作者指出直接让多模态模型反复听改可能使混音变差；链接仓库在核查时为空（HTTP 409），模型不可复现打包。
- 代码许可：**repository empty at review**；权重许可：**not released / not verified**。
- 商用打包字段：`false`；范围 / 原因：作者链接仓库 HTTP 409，无法核实代码及权重。
- [代码仓库](https://github.com/SonyResearch/Agentic_Music_Post-Production)；没有可核查的有效 revision。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="a01"></a>
### A01 · Anticipatory Music Transformer

- 作者：Thickstun, John; Hall, David; Donahue, Chris; Liang, Percy。
- 年份 / 出处：2024；TMLR 2024 (preprint 2023)。 预印本日期：2023/06/14。
- 标识：arXiv:2306.08620；[原始页面](https://arxiv.org/abs/2306.08620) · [在线 PDF](https://arxiv.org/pdf/2306.08620) · [本地 PDF](<../../../../.runtime/research-papers/02-arrangement-groove/A01-anticipatory-transformer.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\02-arrangement-groove\A01-anticipatory-transformer.pdf`。
- 文件：2,928,102 B；36 页；SHA-256：`522cd5aeea3aaae35b2aec1a36b0b2a2180b46dac63fc5cff4920f70916cf44a`。
- 方法：将提前到达的控制事件与待生成事件交错编码，支持任意固定音符条件下的补全。
- 对本项目的价值：适合伴奏与局部填空；已核实 small-800k 的代码和权重 Apache-2.0 声明。
- 证据与局限：模型卡约 1024 token 上下文，不显式输出拍号、速度和调号，不能承担整曲结构；Lakh 含版权音乐，授权文本不替代训练数据权利判断。
- 代码许可：**Apache-2.0**；权重许可：**Apache-2.0: stanford-crfm/music-small-800k**。
- 商用打包字段：`true`；范围 / 原因：仅该 128M 检查点；训练数据版权与输出复现风险仍单列，非整曲结构模型。
- [代码仓库](https://github.com/jthickstun/anticipation)；已核查 revision：`af37397922665a0fb8d474d7988b0f3755a38d45`。
- 固定版本许可 / 模型卡：[LICENSE.txt](https://raw.githubusercontent.com/jthickstun/anticipation/af37397922665a0fb8d474d7988b0f3755a38d45/LICENSE.txt)；[README.md](https://huggingface.co/stanford-crfm/music-small-800k/raw/fa800530aa1126dd6b58b38f3bdb8fcec9c9d4f5/README.md)。
- 权重卡固定版本：`stanford-crfm/music-small-800k@fa800530aa1126dd6b58b38f3bdb8fcec9c9d4f5`。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="a02"></a>
### A02 · MuseCoco: Generating Symbolic Music from Text

- 作者：Lu, Peiling; Xu, Xin; Kang, Chenfei; Yu, Botao; Xing, Chengyi; Tan, Xu; Bian, Jiang。
- 年份 / 出处：2023；arXiv preprint。 预印本日期：2023/05/31。
- 标识：arXiv:2306.00110；[原始页面](https://arxiv.org/abs/2306.00110) · [在线 PDF](https://arxiv.org/pdf/2306.00110) · [本地 PDF](<../../../../.runtime/research-papers/02-arrangement-groove/A02-musecoco.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\02-arrangement-groove\A02-musecoco.pdf`。
- 文件：1,393,553 B；18 页；SHA-256：`a203a761ab51f500d327131997390877d515ea85ca575b330c1d026c2392debe`。
- 方法：MuseCoco 将自然语言转成音乐属性，再按属性生成可编辑的符号音乐。
- 对本项目的价值：自然语言先转成结构化密度、乐器、音域和张力目标，可复用现有规则引擎。
- 证据与局限：仅核实属性到音乐这一 HF 检查点的 Apache-2.0 声明；完整文本阶段和 1.2B 推理均未验证。
- 代码许可：**MIT**；权重许可：**Apache-2.0: XinXuNLPer/MuseCoco_attribute2music**。
- 商用打包字段：`true`；范围 / 原因：仅属性到音乐阶段；不包含未核实的文本属性模型与外部服务。
- [代码仓库](https://github.com/microsoft/muzic)；已核查 revision：`2b8739671ba06f819f31f568b8a79da581aaf6f9`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/microsoft/muzic/2b8739671ba06f819f31f568b8a79da581aaf6f9/LICENSE)；[README.md](https://huggingface.co/XinXuNLPer/MuseCoco_attribute2music/raw/8d9df584e3e09da88601546e7980323221f12644/README.md)。
- 权重卡固定版本：`XinXuNLPer/MuseCoco_attribute2music@8d9df584e3e09da88601546e7980323221f12644`。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="a03"></a>
### A03 · GETMusic: Generating Music Tracks with a Unified Representation and Diffusion Framework

- 作者：Lv, Ang; Tan, Xu; Lu, Peiling; Ye, Wei; Zhang, Shikun; Bian, Jiang; Yan, Rui。
- 年份 / 出处：2025；IJCAI 2025, AI, Arts & Creativity, pp. 10144–10152 (preprint 2023)。 预印本日期：2023/05/18。
- 标识：10.24963/ijcai.2025/1127；[原始页面](https://ijcai.org/proceedings/2025/1127) · [在线 PDF](https://ijcai.org/proceedings/2025/1127.pdf) · [本地 PDF](<../../../../.runtime/research-papers/02-arrangement-groove/A03-getmusic.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\02-arrangement-groove\A03-getmusic.pdf`。
- 文件：626,085 B；9 页；SHA-256：`d6e6a371dd17f8b19b095d807f98c12b030e3459032d00d5160962e9c0463b7d`。
- 方法：GETMusic 将声部和时间组织为二维 GETScore，通过掩码扩散生成任意源/目标声部组合。
- 对本项目的价值：借鉴对已有声部的硬保护及跨声部条件；优先 2/4 小节局部补全。
- 证据与局限：代码 MIT 不自动说明外链检查点授权；固定声部表示、量化和扩散开销需与本项目 MIDI 表达另行对齐。
- 代码许可：**MIT**；权重许可：**not independently verified**。
- 商用打包字段：`false`；范围 / 原因：外链预训练检查点许可未核实。
- [代码仓库](https://github.com/microsoft/muzic)；已核查 revision：`2b8739671ba06f819f31f568b8a79da581aaf6f9`。
- [正式出版 / DOI](https://doi.org/10.24963/ijcai.2025/1127)。
- [补充版本 / 预印本](https://arxiv.org/abs/2305.10841)。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/microsoft/muzic/2b8739671ba06f819f31f568b8a79da581aaf6f9/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="a04"></a>
### A04 · Composer's Assistant 2: Interactive Multi-Track MIDI Infilling with Fine-Grained User Control

- 作者：Malandro, Martin E.。
- 年份 / 出处：2024；ISMIR 2024。 预印本日期：2024/07/19。
- 标识：arXiv:2407.14700；[原始页面](https://arxiv.org/abs/2407.14700) · [在线 PDF](https://arxiv.org/pdf/2407.14700) · [本地 PDF](<../../../../.runtime/research-papers/02-arrangement-groove/A04-composers-assistant-2.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\02-arrangement-groove\A04-composers-assistant-2.pdf`。
- 文件：388,466 B；8 页；SHA-256：`237025270811239ab1b7e32e8d5f89caef23dd79cf72e73bcf480a66e7f07625`。
- 方法：Composer’s Assistant 2 在 REAPER 中做轨道/小节级填空，提供节奏、水平/垂直密度、音域和跳进控制。
- 对本项目的价值：是最贴近可编辑 DAW 补全工作流的参考；输出仍需独立音域和和声校验。
- 证据与局限：代码 MIT；README 指向发行包中的模型许可，本轮未下载发行包和权重，不能把源码许可推定为权重许可。
- 代码许可：**MIT**；权重许可：**release-bundle license not inspected**。
- 商用打包字段：`false`；范围 / 原因：发行包要求另读模型许可；本轮未下载该包，不推定为 MIT。
- [代码仓库](https://github.com/m-malandro/composers-assistant-REAPER)；已核查 revision：`5bfe5ea735360165446dfe0da23074a1a0cc8b0a`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/m-malandro/composers-assistant-REAPER/5bfe5ea735360165446dfe0da23074a1a0cc8b0a/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="a05"></a>
### A05 · MIDI-GPT: A Controllable Generative Model for Computer-Assisted Multitrack Music Composition

- 作者：Pasquier, Philippe; Ens, Jeff; Fradet, Nathan; Triana, Paul; Rizzotti, Davide; Rolland, Jean-Baptiste; Safi, Maryam。
- 年份 / 出处：2025；AAAI 2025。 预印本日期：2025/01/28。
- 标识：arXiv:2501.17011；[原始页面](https://arxiv.org/abs/2501.17011) · [在线 PDF](https://arxiv.org/pdf/2501.17011) · [本地 PDF](<../../../../.runtime/research-papers/02-arrangement-groove/A05-midi-gpt.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\02-arrangement-groove\A05-midi-gpt.pdf`。
- 文件：527,992 B；9 页；SHA-256：`1b01fa21e4dae697f7805d9f756992a03885be95da5605a32650c8148a7ec4c7`。
- 方法：MIDI-GPT 以逐轨串接和 bar-fill 表示支持小节补全及乐器、密度、复音和时长控制。
- 对本项目的价值：可采用轨道/小节补全协议和语法约束，不必采用原始检查点。
- 证据与局限：论文与当前发行版不可混同；当前代码 MIT，权重页面/专门条款均限制非商用，且标签与专门条款表述不完全一致。
- 代码许可：**MIT**；权重许可：**Metacreation Non-Commercial Research License; HF card tag CC-BY-NC-4.0**。
- 商用打包字段：`false`；范围 / 原因：专门权重条款与 HF 标签均限制非商用；两者表述差异仍记录。
- [代码仓库](https://github.com/Metacreation-Lab/MIDI-GPT)；已核查 revision：`e8516c280c002e924479ffc099c910e2679a9a75`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/Metacreation-Lab/MIDI-GPT/e8516c280c002e924479ffc099c910e2679a9a75/LICENSE)。
- 权重卡固定版本：`Metacreation/MIDI-GPT@9a21a3976ce4fbd78e607171c679d7b85f8b8625`。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="a06"></a>
### A06 · Explicit Tonal Tension Conditioning via Dual-Level Beam Search for Symbolic Music Generation

- 作者：Ebrahimzadeh, Maral; Bernardes, Gilberto; Stober, Sebastian。
- 年份 / 出处：2025；CMMR 2025 (accepted, per arXiv author comments)。 预印本日期：2025/11/24。
- 标识：arXiv:2511.19342；[原始页面](https://arxiv.org/abs/2511.19342) · [在线 PDF](https://arxiv.org/pdf/2511.19342) · [本地 PDF](<../../../../.runtime/research-papers/02-arrangement-groove/A06-tonal-tension-search.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\02-arrangement-groove\A06-tonal-tension-search.pdf`。
- 文件：1,247,555 B；12 页；SHA-256：`7fbad0c43ccd67b984cf36fa064fc35ef8017a38f1cec281077e3822161ce4bd`。
- 方法：双层 beam search 在 token 层处理概率和多样性，在小节边界按 TIV 张力曲线重新排序。
- 对本项目的价值：可直接为规则候选或小模型候选加张力评分；平坦曲线用绝对误差而非相关系数。
- 证据与局限：所用张力是调性计算指标，不能解释全部情绪、配器或能量；代码 MIT，未核实可分发模型权重。
- 代码许可：**MIT**；权重许可：**not verified / no selected checkpoint**。
- 商用打包字段：`false`；范围 / 原因：可复用已授权代码，但没有已核实的整套生成模型。
- [代码仓库](https://github.com/MaraalE/tension-beamsearch)；已核查 revision：`c711cc9d2d2524f0e986069c2ac569d45bcf0091`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/MaraalE/tension-beamsearch/c711cc9d2d2524f0e986069c2ac569d45bcf0091/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="a07"></a>
### A07 · GrooveTransformer: A Generative Drum Sequencer Eurorack Module

- 作者：Nicholas Evans; Behzad Haki; Sergi Jordà。
- 年份 / 出处：2024；NIME 2024。
- 标识：10.5281/zenodo.13904848；[原始页面](https://groovetransformer.github.io/) · [在线 PDF](https://behzadhaki.com/assets/pdf/NIME_2024_GrooveTransformer.pdf) · [本地 PDF](<../../../../.runtime/research-papers/02-arrangement-groove/A07-groove-transformer.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\02-arrangement-groove\A07-groove-transformer.pdf`。
- 文件：1,964,998 B；5 页；SHA-256：`09fb1b8b09d39ef73448ec53abd382e50e72cbbc339c0c656f72b13ba646b505`。
- 方法：GrooveTransformer 以 VAE 与交互控制产生鼓组模式，并展示 Eurorack 部署及 CV 输出。
- 对本项目的价值：将节奏骨架、力度和微时值分开控制；人性化应保持条件依赖而非独立随机偏移。
- 证据与局限：这是特定演奏系统的部署论文，不能据硬件演示推算本机延迟；仓库缺少明确许可证，模型许可也未核实。
- 代码许可：**no explicit license found**；权重许可：**not verified**。
- 商用打包字段：`false`；范围 / 原因：未找到明确源码/权重授权。
- [代码仓库](https://github.com/behzadhaki/GrooveTransformer)；已核查 revision：`eb2ee23e3d5d572269ce9a24d51fc0881ce64bbd`。
- [正式出版 / DOI](https://doi.org/10.5281/zenodo.13904848)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="u01"></a>
### U01 · All-In-One Metrical And Functional Structure Analysis With Neighborhood Attentions on Demixed Audio

- 作者：Kim, Taejun; Nam, Juhan。
- 年份 / 出处：2023；IEEE WASPAA 2023。 预印本日期：2023/07/31。
- 标识：arXiv:2307.16425；[原始页面](https://arxiv.org/abs/2307.16425) · [在线 PDF](https://arxiv.org/pdf/2307.16425) · [本地 PDF](<../../../../.runtime/research-papers/03-mir-structure-tempo/U01-all-in-one.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\03-mir-structure-tempo\U01-all-in-one.pdf`。
- 文件：1,364,556 B；5 页；SHA-256：`eec5398bb0dfe5375a91f040b2e634b64e19238b2c8cac909963ff3dac465291`。
- 方法：All-In-One 在分离音频特征上用邻域注意力联合预测拍、强拍、段落边界与功能标签。
- 对本项目的价值：输出先进入 SongMap 候选预览，不直接覆盖已有速度图或人工段落。
- 证据与局限：NATTEN、自带分离流程和集成模型是移植难点；MIT 源码没有单独明确说明检查点授权。
- 代码许可：**MIT**；权重许可：**not explicitly scoped separately**。
- 商用打包字段：`false`；范围 / 原因：源码许可已核实，检查点与分离/注意力依赖须另核实。
- [代码仓库](https://github.com/mir-aidj/all-in-one)；已核查 revision：`18e78903c0365147a2c5d4e5e57ebf88cb7d800e`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/mir-aidj/all-in-one/18e78903c0365147a2c5d4e5e57ebf88cb7d800e/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="u02"></a>
### U02 · Beat this! Accurate beat tracking without DBN postprocessing

- 作者：Foscarin, Francesco; Schlüter, Jan; Widmer, Gerhard。
- 年份 / 出处：2024；ISMIR 2024。 预印本日期：2024/07/31。
- 标识：arXiv:2407.21658；[原始页面](https://arxiv.org/abs/2407.21658) · [在线 PDF](https://arxiv.org/pdf/2407.21658) · [本地 PDF](<../../../../.runtime/research-papers/03-mir-structure-tempo/U02-beat-this.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\03-mir-structure-tempo\U02-beat-this.pdf`。
- 文件：398,543 B；8 页；SHA-256：`cee6ea7b31165e6d722a34160e70d7bd35f5c8678b8e6a19bad7c09daa6a0407`。
- 方法：Beat This! 交替使用时间/频率建模与时移容忍 BCE，直接峰值提取拍与强拍，避免必须使用 DBN。
- 对本项目的价值：small0 适合优先做离线 Smart Tempo 候选；保留半速/倍速及人工锚点。
- 证据与局限：较高 F1 与较好的连续性不等价，论文明确讨论 CMLt/AMLt 的下降；small0 的 ONNX/DirectML 仍待实测。
- 代码许可：**MIT**；权重许可：**MIT: published weights expressly included by README**。
- 商用打包字段：`true`；范围 / 原因：small0/final0 等官方已发布权重；本轮未下载权重或验证 ONNX。
- [代码仓库](https://github.com/CPJKU/beat_this)；已核查 revision：`b95c8ab0c58c2d9fcfd40508ae8dffbc05ac4f5c`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/CPJKU/beat_this/b95c8ab0c58c2d9fcfd40508ae8dffbc05ac4f5c/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="u03"></a>
### U03 · YourMT3+: Multi-instrument Music Transcription with Enhanced Transformer Architectures and Cross-dataset Stem Augmentation

- 作者：Chang, Sungkyun; Benetos, Emmanouil; Kirchhoff, Holger; Dixon, Simon。
- 年份 / 出处：2024；IEEE MLSP 2024。 预印本日期：2024/07/05。
- 标识：arXiv:2407.04822；[原始页面](https://arxiv.org/abs/2407.04822) · [在线 PDF](https://arxiv.org/pdf/2407.04822) · [本地 PDF](<../../../../.runtime/research-papers/03-mir-structure-tempo/U03-yourmt3-plus.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\03-mir-structure-tempo\U03-yourmt3-plus.pdf`。
- 文件：579,525 B；15 页；SHA-256：`3deb043b284186b9f8d9b2cc375a190d0ebd3308d398b0524f43846f188bd2c0`。
- 方法：YourMT3+ 将 MT3/PerceiverTF、谱交叉注意力、MoE 和跨数据集分轨增强结合做多乐器转录。
- 对本项目的价值：作为复杂混音转录的研究上界；保留现有 Basic Pitch 作为部署基线。
- 证据与局限：GPL-3.0 代码及多源训练数据需要单独审查；转录音符不等于逐音 pitch-bend/MPE。
- 代码许可：**GPL-3.0**；权重许可：**not independently verified**。
- 商用打包字段：`false`；范围 / 原因：GPL 实现不纳入本任务的宽松许可打包集合；权重亦未核实。
- [代码仓库](https://github.com/mimbres/YourMT3)；已核查 revision：`8a4fbcabdf660f9f06bcb6f12bbf00d9b3139b98`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/mimbres/YourMT3/8a4fbcabdf660f9f06bcb6f12bbf00d9b3139b98/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="u04"></a>
### U04 · Automatic Piano Transcription with Hierarchical Frequency-Time Transformer

- 作者：Toyama, Keisuke; Akama, Taketo; Ikemiya, Yukara; Takida, Yuhta; Liao, Wei-Hsiang; Mitsufuji, Yuki。
- 年份 / 出处：2023；ISMIR 2023。 预印本日期：2023/07/10。
- 标识：arXiv:2307.04305；[原始页面](https://arxiv.org/abs/2307.04305) · [在线 PDF](https://arxiv.org/pdf/2307.04305) · [本地 PDF](<../../../../.runtime/research-papers/03-mir-structure-tempo/U04-hft-transformer.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\03-mir-structure-tempo\U04-hft-transformer.pdf`。
- 文件：546,239 B；8 页；SHA-256：`5bb7a2e0b52cab55f5e8f611accbe69b086a5d501954aabb8345b74fe37315e2`。
- 方法：hFT-Transformer 先沿频率再沿时间建模，联合估计钢琴音符起止、帧和力度。
- 对本项目的价值：钢琴专项可作研究比较；可以独立实现其事件后处理思想。
- 证据与局限：源代码 MIT，但明确的检查点许可为 CC-BY-NC-SA-4.0；仅钢琴评估不能外推到所有乐器。
- 代码许可：**MIT**；权重许可：**CC-BY-NC-SA-4.0: LICENSE-CHECKPOINTS.md**。
- 商用打包字段：`false`；范围 / 原因：检查点明确非商用。
- [代码仓库](https://github.com/sony/hFT-Transformer)；已核查 revision：`226992b071b379b29232cd3df99c9b263cc8c312`。
- 固定版本许可 / 模型卡：[LICENSE-CHECKPOINTS.md](https://raw.githubusercontent.com/sony/hFT-Transformer/226992b071b379b29232cd3df99c9b263cc8c312/LICENSE-CHECKPOINTS.md)；[LICENSE-CODE](https://raw.githubusercontent.com/sony/hFT-Transformer/226992b071b379b29232cd3df99c9b263cc8c312/LICENSE-CODE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="u05"></a>
### U05 · BeatNet+: Real-Time Rhythm Analysis for Diverse Music Audio

- 作者：Mojtaba Heydari; Zhiyao Duan。
- 年份 / 出处：2024；Transactions of the International Society for Music Information Retrieval 7(1), 274–287。
- 标识：10.5334/tismir.198；[原始页面](https://doi.org/10.5334/tismir.198) · [在线 PDF](https://transactions.ismir.net/articles/198/files/6752db4c37a7f.pdf) · [本地 PDF](<../../../../.runtime/research-papers/03-mir-structure-tempo/U05-beatnet-plus.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\03-mir-structure-tempo\U05-beatnet-plus.pdf`。
- 文件：629,742 B；14 页；SHA-256：`818d41243ea657de7f967c5fdfd84aa801e98a18f3b3aa3c8a3fd416c23d6489`。
- 方法：BeatNet+ 用有鼓/去鼓双分支辅助训练获得较稳健表示，并用在线节奏状态估计处理多种音频。
- 对本项目的价值：为无鼓、独唱及在线跟随提供对照，说明离线与因果节拍任务应分开。
- 证据与局限：已找到 BeatNet 代码 CC-BY-4.0，但未核实该仓库中与本文完全匹配的 + 检查点；依赖和权重范围不清，保留研究。
- 代码许可：**CC-BY-4.0: linked BeatNet repository**；权重许可：**paper-matched BeatNet+ checkpoint not verified**。
- 商用打包字段：`false`；范围 / 原因：本文对应 + 检查点及依赖闭包未核实；不能把 BeatNet 当作已复现 BeatNet+。
- [代码仓库](https://github.com/mjhydri/BeatNet)；已核查 revision：`81cedd4beeb7235262db80969a0c9ce9a48a0ed4`。
- [正式出版 / DOI](https://doi.org/10.5334/tismir.198)。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/mjhydri/BeatNet/81cedd4beeb7235262db80969a0c9ce9a48a0ed4/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="s01"></a>
### S01 · DiffMoog: a Differentiable Modular Synthesizer for Sound Matching

- 作者：Uzrad, Noy; Barkan, Oren; Elharar, Almog; Shvartzman, Shlomi; Laufer, Moshe; Wolf, Lior; Koenigstein, Noam。
- 年份 / 出处：2024；arXiv preprint。 预印本日期：2024/01/23。
- 标识：arXiv:2401.12570；[原始页面](https://arxiv.org/abs/2401.12570) · [在线 PDF](https://arxiv.org/pdf/2401.12570) · [本地 PDF](<../../../../.runtime/research-papers/04-sound-design-samples/S01-diffmoog.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\04-sound-design-samples\S01-diffmoog.pdf`。
- 文件：2,065,133 B；5 页；SHA-256：`4215ae7e2eef20e31225912df2818e0b58a2861177e9be38fa2f2f35292b8432`。
- 方法：DiffMoog 提供可微模块合成器及声音匹配框架，涵盖振荡、FM/AM、LFO、滤波和包络。
- 对本项目的价值：先为自有 FourOsc 定义小参数空间，使用自生成、可授权训练对及听觉损失。
- 证据与局限：目标声音可能有多个等价参数解；强 FM/复杂调制使损失非凸，原框架不能替代 Serum/Nexus 完整预设转换。
- 代码许可：**MIT**；权重许可：**not verified / no selected checkpoint**。
- 商用打包字段：`false`；范围 / 原因：合成器代码可用，但没有已核实的声音反演成品权重。
- [代码仓库](https://github.com/aisynth/diffmoog)；已核查 revision：`f3a367a044225c0f9bc25e024bdf869638a25e79`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/aisynth/diffmoog/f3a367a044225c0f9bc25e024bdf869638a25e79/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="s02"></a>
### S02 · Synthesizer Sound Matching Using Audio Spectrogram Transformers

- 作者：Bruford, Fred; Blang, Frederik; Nercessian, Shahan。
- 年份 / 出处：2024；DAFx 2024 (LBR)。 预印本日期：2024/07/23。
- 标识：arXiv:2407.16643；[原始页面](https://arxiv.org/abs/2407.16643) · [在线 PDF](https://arxiv.org/pdf/2407.16643) · [本地 PDF](<../../../../.runtime/research-papers/04-sound-design-samples/S02-ast-synth-sound-matching.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\04-sound-design-samples\S02-ast-synth-sound-matching.pdf`。
- 文件：408,713 B；4 页；SHA-256：`f9032555fcda751cdd408914b2f5be75eab5895af8fac37d6310258c84044077`。
- 方法：以 Audio Spectrogram Transformer 回归 Massive 的 16 个参数，并比较参数误差与音频重建。
- 对本项目的价值：分开音高识别和音色匹配，按音频相似性评价候选而非只比较旋钮数值。
- 证据与局限：只在受限参数空间训练，论文讨论了振荡器失谐失败；未核实可用源码和权重，不代表任意插件反演。
- 代码许可：**not located / not verified**；权重许可：**not located / not verified**。
- 商用打包字段：`false`；范围 / 原因：仅有论文与演示，不推定商用许可。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="s03"></a>
### S03 · Large-scale Contrastive Language-Audio Pretraining with Feature Fusion and Keyword-to-Caption Augmentation

- 作者：Wu, Yusong; Chen, Ke; Zhang, Tianyu; Hui, Yuchen; Nezhurina, Marianna; Berg-Kirkpatrick, Taylor; Dubnov, Shlomo。
- 年份 / 出处：2023；IEEE ICASSP 2023 (preprint 2022)。 预印本日期：2022/11/12。
- 标识：arXiv:2211.06687；[原始页面](https://arxiv.org/abs/2211.06687) · [在线 PDF](https://arxiv.org/pdf/2211.06687) · [本地 PDF](<../../../../.runtime/research-papers/04-sound-design-samples/S03-laion-clap.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\04-sound-design-samples\S03-laion-clap.pdf`。
- 文件：695,271 B；10 页；SHA-256：`c223105503d6f5c173479b84bcc6648c0df9f12a8493492617616c75049e7d31`。
- 方法：LAION-CLAP 以对比学习对齐音频与文本，使用特征融合及关键词到描述的增强。
- 对本项目的价值：用已核实 Apache-2.0 的 unfused 检查点建立本地音频/文本样本检索，并以声学特征重排。
- 证据与局限：原库 CC0 与指定 HF 权重 Apache-2.0 应分别保留；语义近不保证起音、调性、响度或混音兼容。
- 代码许可：**CC0-1.0: LAION-AI/CLAP**；权重许可：**Apache-2.0: laion/clap-htsat-unfused**。
- 商用打包字段：`true`；范围 / 原因：只覆盖所列官方 HF 检查点；large music-and-speech 另有同类授权快照。
- [代码仓库](https://github.com/LAION-AI/CLAP)；已核查 revision：`1fd4c37df5ffbfcfbad5415c170bc66cf94c9994`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/LAION-AI/CLAP/1fd4c37df5ffbfcfbad5415c170bc66cf94c9994/LICENSE)；[README.md](https://huggingface.co/laion/clap-htsat-unfused/raw/8fa0f1c6d0433df6e97c127f64b2a1d6c0dcda8a/README.md)；[README.md](https://huggingface.co/laion/larger_clap_music_and_speech/raw/195c3a3e68faebb3e2088b9a79e79b43ddbda76b/README.md)。
- 权重卡固定版本：`laion/clap-htsat-unfused@8fa0f1c6d0433df6e97c127f64b2a1d6c0dcda8a`；`laion/larger_clap_music_and_speech@195c3a3e68faebb3e2088b9a79e79b43ddbda76b`。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="s04"></a>
### S04 · MuQ: Self-Supervised Music Representation Learning with Mel Residual Vector Quantization

- 作者：Zhu, Haina; Zhou, Yizhi; Chen, Hangting; Yu, Jianwei; Ma, Ziyang; Gu, Rongzhi; Luo, Yi; Tan, Wei; Chen, Xie。
- 年份 / 出处：2025；IEEE Transactions on Audio, Speech and Language Processing 33, 3653–3664 (2025)。 预印本日期：2025/01/02。
- 标识：arXiv:2501.01108；[原始页面](https://arxiv.org/abs/2501.01108) · [在线 PDF](https://arxiv.org/pdf/2501.01108) · [本地 PDF](<../../../../.runtime/research-papers/04-sound-design-samples/S04-muq.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\04-sound-design-samples\S04-muq.pdf`。
- 文件：5,165,873 B；11 页；SHA-256：`8222f4bdb759d68718c26c693c0f728b40ff44ab3dbc04fd1746fd73286e71b0`。
- 方法：MuQ 预测 Mel-RVQ 量化目标；MuQ-MuLan 进一步连接音乐与文本表示。
- 对本项目的价值：可作非商用实验的音乐相似度上界和层选择对照。
- 证据与局限：源码 MIT，而 MuQ-large-msd-iter 与 MuQ-MuLan-large 权重明确 CC-BY-NC-4.0，转换格式不会消除限制。
- 代码许可：**MIT**；权重许可：**CC-BY-NC-4.0**。
- 商用打包字段：`false`；范围 / 原因：LICENSE_weights 明确非商用。
- [代码仓库](https://github.com/tencent-ailab/MuQ)；已核查 revision：`28847ea50cd31ac4b8b6a7dacc051ad7d1c7606a`。
- [正式出版 / DOI](https://doi.org/10.1109/TASLPRO.2025.3602320)。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/tencent-ailab/MuQ/28847ea50cd31ac4b8b6a7dacc051ad7d1c7606a/LICENSE)；[LICENSE_weights](https://raw.githubusercontent.com/tencent-ailab/MuQ/28847ea50cd31ac4b8b6a7dacc051ad7d1c7606a/LICENSE_weights)；[README.md](https://huggingface.co/OpenMuQ/MuQ-large-msd-iter/raw/0562a57814f6f8bbd9fdea0a25921a2fce1a841a/README.md)；[README.md](https://huggingface.co/OpenMuQ/MuQ-MuLan-large/raw/2e01c796b71dca71b45251384c04cd7b237c9020/README.md)。
- 权重卡固定版本：`OpenMuQ/MuQ-large-msd-iter@0562a57814f6f8bbd9fdea0a25921a2fce1a841a`；`OpenMuQ/MuQ-MuLan-large@2e01c796b71dca71b45251384c04cd7b237c9020`。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="s05"></a>
### S05 · MERT: Acoustic Music Understanding Model with Large-Scale Self-supervised Training

- 作者：Li, Yizhi; Yuan, Ruibin; Zhang, Ge; Ma, Yinghao; Chen, Xingran; Yin, Hanzhi; Xiao, Chenghao; Lin, Chenghua; Ragni, Anton; Benetos, Emmanouil; Gyenge, Norbert; Dannenberg, Roger; Liu, Ruibo; Chen, Wenhu; Xia, Gus; Shi, Yemin; Huang, Wenhao; Wang, Zili; Guo, Yike; Fu, Jie。
- 年份 / 出处：2024；ICLR 2024 (preprint 2023)。 预印本日期：2023/05/31。
- 标识：arXiv:2306.00107；[原始页面](https://arxiv.org/abs/2306.00107) · [在线 PDF](https://arxiv.org/pdf/2306.00107) · [本地 PDF](<../../../../.runtime/research-papers/04-sound-design-samples/S05-mert.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\04-sound-design-samples\S05-mert.pdf`。
- 文件：967,653 B；23 页；SHA-256：`ec4988b39b21b63b3b2f372c14718c86ee4f4678dd1ea1c886501e8e82798c5b`。
- 方法：MERT 联合 RVQ-VAE 声学教师和 CQT 音乐教师，提供 95M/330M 音乐表示。
- 对本项目的价值：可用于研究音色、调性和结构特征的分工，不应以单一向量替代全部样本属性。
- 证据与局限：源码 Apache-2.0，指定 v1 权重 CC-BY-NC-4.0；短训练上下文限制长结构理解，不能直接商用打包。
- 代码许可：**Apache-2.0**；权重许可：**CC-BY-NC-4.0: MERT-v1-95M and MERT-v1-330M**。
- 商用打包字段：`false`；范围 / 原因：模型卡明确非商用。
- [代码仓库](https://github.com/yizhilll/MERT)；已核查 revision：`391062e4c384aaad4e5a992be339ef70769dbd6f`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/yizhilll/MERT/391062e4c384aaad4e5a992be339ef70769dbd6f/LICENSE)；[README.md](https://huggingface.co/m-a-p/MERT-v1-95M/raw/12af15fef9d0ac838c3f475bfbbf26d2060dd4f5/README.md)；[README.md](https://huggingface.co/m-a-p/MERT-v1-330M/raw/5240c2708a5acaee1007f43fb9735c7dcd0b78c9/README.md)。
- 权重卡固定版本：`m-a-p/MERT-v1-95M@12af15fef9d0ac838c3f475bfbbf26d2060dd4f5`；`m-a-p/MERT-v1-330M@5240c2708a5acaee1007f43fb9735c7dcd0b78c9`。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="v01"></a>
### V01 · MPEcho: A Melody and Phoneme-Aware Generative Framework for Controllable Cover Song Generation

- 作者：Lee, Wei-Jaw; Yeh, Hsuan-Yu; Hu, Ting-Yi; Tan, Chih-Pin; Tsai, Fang-Duo; Yang, Yi-Hsuan。
- 年份 / 出处：2026；ISMIR 2026 (accepted, per arXiv author comments)。 预印本日期：2026/07/29。
- 标识：arXiv:2607.26698；[原始页面](https://arxiv.org/abs/2607.26698) · [在线 PDF](https://arxiv.org/pdf/2607.26698) · [本地 PDF](<../../../../.runtime/research-papers/05-vocal-and-neural-fx/V01-mpecho-phonsa.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\05-vocal-and-neural-fx\V01-mpecho-phonsa.pdf`。
- 文件：2,007,142 B；8 页；SHA-256：`a831b11c8f31287014ba9247640f3b20b81afd95eb74331b84bb4b86100ac2e0`。
- 方法：MPEcho 中的 Phonsa 使用 Whisper 音素预测、CTC/帧级 CE 与呼吸/边界 token，提供歌唱音素边界。
- 对本项目的价值：只研究边界与呼吸标注组件，用于辅助 DTW 锚点；无需引入整套翻唱生成。
- 证据与局限：代码 MIT，但官方权重卡只写 cc，未给出具体 CC 许可证，不能认定有商用或再分发授权。
- 代码许可：**MIT: Phonsa component**；权重许可：**unspecified cc on official model card**。
- 商用打包字段：`false`；范围 / 原因：未指明具体 CC 许可证，不能认定允许商用和再分发。
- [代码仓库](https://github.com/YatingMusic/Phonsa)；已核查 revision：`8c6abaa82a77a71738698bce745243121484654a`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/YatingMusic/Phonsa/8c6abaa82a77a71738698bce745243121484654a/LICENSE)；[README.md](https://huggingface.co/Lonian/Phonsa/raw/cdfcedcaa44d8ba47a659acd29ed7b3b7a46c244/README.md)。
- 权重卡固定版本：`Lonian/Phonsa@cdfcedcaa44d8ba47a659acd29ed7b3b7a46c244`。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="v02"></a>
### V02 · Improving Lyrics-to-Audio Alignment Using Frame-wise Phoneme Labels with Masked Cross Entropy Loss

- 作者：Tian Cheng; Tomoyasu Nakano; Masataka Goto。
- 年份 / 出处：2025；DAFx 2025。
- 标识：无已核实 DOI/arXiv，以官方论文集定位；[原始页面](https://dafx.de/paper-archive/2025/DAFx25_paper_15.pdf) · [在线 PDF](https://dafx.de/paper-archive/2025/DAFx25_paper_15.pdf) · [本地 PDF](<../../../../.runtime/research-papers/05-vocal-and-neural-fx/V02-lyrics-phoneme-alignment.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\05-vocal-and-neural-fx\V02-lyrics-phoneme-alignment.pdf`。
- 文件：1,783,388 B；8 页；SHA-256：`dcc27401ef293a88e95a9af05e4edf79cc8cde6b1a83e30531a2b0561010825f`。
- 方法：以带掩码的逐帧音素 CE 补充 CTC，利用单词起止和静音标注改善歌词对音频时间定位。
- 对本项目的价值：说明对齐不能仅优化转录正确率，应直接验收边界误差并保留人工锚点。
- 证据与局限：论文报告 Jamendo MAE 216 ms、MedAE 41 ms，这是歌词单词对齐而非双轨相位对齐；未核实源码/权重授权。
- 代码许可：**not located / not verified**；权重许可：**not located / not verified**。
- 商用打包字段：`false`；范围 / 原因：论文没有提供已核实可分发实现。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="v03"></a>
### V03 · Comparative Study of State-based Neural Networks for Virtual Analog Audio Effects Modeling

- 作者：Simionato, Riccardo; Fasciani, Stefano。
- 年份 / 出处：2025；EURASIP Journal on Audio, Speech, and Music Processing 2025 (preprint 2024)。 预印本日期：2024/05/07。
- 标识：arXiv:2405.04124；[原始页面](https://arxiv.org/abs/2405.04124) · [在线 PDF](https://arxiv.org/pdf/2405.04124) · [本地 PDF](<../../../../.runtime/research-papers/05-vocal-and-neural-fx/V03-state-based-neural-effects.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\05-vocal-and-neural-fx\V03-state-based-neural-effects.pdf`。
- 文件：1,633,836 B；19 页；SHA-256：`6955a269e43099f52563f3bbe29526cffd7cbfd4eb5981d8f9f3b97b6598baef`。
- 方法：比较 LSTM、编码器解码器、LRU、S4D、S6 等带状态网络在多种模拟效果上的表现。
- 对本项目的价值：按具体效果选择架构，并验收瞬态、包络、长尾和参数变化，而非统一选最大网络。
- 证据与局限：SSM 没有在所有效果上获胜；论文的低延迟动机不构成本机 <2 ms 指标，未核实实现许可。
- 代码许可：**not verified**；权重许可：**not verified**。
- 商用打包字段：`false`；范围 / 原因：不得从开放论文推定源码/权重可打包。
- [正式出版 / DOI](https://doi.org/10.1186/s13636-025-00416-3)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="v04"></a>
### V04 · KLANN: Linearising Long-Term Dynamics in Nonlinear Audio Effects Using Koopman Networks

- 作者：Ville Huhtala; Lauri Juvela; Sebastian J. Schlecht。
- 年份 / 出处：2024；IEEE Signal Processing Letters 31, 1169–1173。
- 标识：10.1109/LSP.2024.3389465；[原始页面](https://acris.aalto.fi/ws/portalfiles/portal/144833167/KLANN_Linearising_Long-Term_Dynamics_in_Nonlinear_Audio_Effects_Using_Koopman_Networks.pdf) · [在线 PDF](https://acris.aalto.fi/ws/portalfiles/portal/144833167/KLANN_Linearising_Long-Term_Dynamics_in_Nonlinear_Audio_Effects_Using_Koopman_Networks.pdf) · [本地 PDF](<../../../../.runtime/research-papers/05-vocal-and-neural-fx/V04-klann.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\05-vocal-and-neural-fx\V04-klann.pdf`。
- 文件：1,023,065 B；6 页；SHA-256：`eb36da361e15919d147e6cdcf36332e17a265dc87766d17f383d40f3aa529cd0`。
- 方法：KLANN 将非线性信号提升到高维近似线性状态空间，以较少参数表示长时动态。
- 对本项目的价值：适合探索压缩器释放等长记忆，与小 TCN/LSTM 作对照。
- 证据与局限：论文明确将连续控制参数条件化留作未来工作；MIT 代码不能自动覆盖外部训练数据与检查点。
- 代码许可：**MIT**；权重许可：**not independently verified**。
- 商用打包字段：`false`；范围 / 原因：外部数据、检查点许可和连续参数支持未核实。
- [代码仓库](https://github.com/ville14/KLANN)；已核查 revision：`8b4cf0d665011099eedc0d32040bdfe95c18b337`。
- [正式出版 / DOI](https://doi.org/10.1109/LSP.2024.3389465)。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/ville14/KLANN/8b4cf0d665011099eedc0d32040bdfe95c18b337/LICENSE)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="v05"></a>
### V05 · Guitar Tone Stack Modeling with a Neural State-Space Filter

- 作者：Tantep Sinjanakhom; Eero-Pekka Damskägg; Stylianos I. Mimilakis; Athanasios Gotsopoulos; Vesa Välimäki。
- 年份 / 出处：2024；DAFx 2024。
- 标识：无已核实 DOI/arXiv，以官方论文集定位；[原始页面](https://www.dafx.de/paper-archive/2024/papers/DAFx24_paper_58.pdf) · [在线 PDF](https://www.dafx.de/paper-archive/2024/papers/DAFx24_paper_58.pdf) · [本地 PDF](<../../../../.runtime/research-papers/05-vocal-and-neural-fx/V05-neural-state-space-tone-stack.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\05-vocal-and-neural-fx\V05-neural-state-space-tone-stack.pdf`。
- 文件：2,816,013 B；6 页；SHA-256：`ef3d23bbbc7ad8e46e780ef01234fcbf20862228931017a854e6ff86caa76845`。
- 方法：由小神经网络按音色旋钮预测耦合形式状态空间滤波器的系数，以约束时变系统稳定性。
- 对本项目的价值：可把参数预测放在控制线程，实时线程运行小型稳定滤波器。
- 证据与局限：研究对象是音色堆栈的线性滤波，不能泛化为任意非线性动态效果；未核实可分发代码和权重。
- 代码许可：**not located / not verified**；权重许可：**not located / not verified**。
- 商用打包字段：`false`；范围 / 原因：论文公开不等于实现/权重公开授权。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="v06"></a>
### V06 · DeepFilterNet: Perceptually Motivated Real-Time Speech Enhancement

- 作者：Schröter, Hendrik; Rosenkranz, Tobias; Escalante-B., Alberto N.; Maier, Andreas。
- 年份 / 出处：2023；Interspeech 2023 (show and tell demo)。 预印本日期：2023/05/14。
- 标识：arXiv:2305.08227；[原始页面](https://arxiv.org/abs/2305.08227) · [在线 PDF](https://arxiv.org/pdf/2305.08227) · [本地 PDF](<../../../../.runtime/research-papers/05-vocal-and-neural-fx/V06-deepfilternet.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\05-vocal-and-neural-fx\V06-deepfilternet.pdf`。
- 文件：1,686,822 B；2 页；SHA-256：`32bbbf4e14b7fae53b6dac3f5b57a56dc06623877dc52ac2daa3f39249e2938a`。
- 方法：DeepFilterNet 在 48 kHz 上用 ERB 增益和低频复数深滤波做低复杂度语音增强。
- 对本项目的价值：可作为离线降噪实验候选，源码和仓库内权重明确 MIT/Apache-2.0 双许可。
- 证据与局限：本文是语音增强而非歌唱去混响；20 ms 窗、10 ms hop、2 帧前视合成 40 ms 延迟，不满足 <2 ms 监听目标。
- 代码许可：**MIT OR Apache-2.0**；权重许可：**MIT OR Apache-2.0: repository weights expressly included**。
- 商用打包字段：`true`；范围 / 原因：仅官方仓库内权重；许可允许不代表适合歌唱或超低延迟。
- [代码仓库](https://github.com/Rikorose/DeepFilterNet)；已核查 revision：`7b14b895fe7fc42cab72b4a4c1e49c982bd6404b`。
- 固定版本许可 / 模型卡：[LICENSE](https://raw.githubusercontent.com/Rikorose/DeepFilterNet/7b14b895fe7fc42cab72b4a4c1e49c982bd6404b/LICENSE)；[LICENSE-APACHE](https://raw.githubusercontent.com/Rikorose/DeepFilterNet/7b14b895fe7fc42cab72b4a4c1e49c982bd6404b/LICENSE-APACHE)；[LICENSE-MIT](https://raw.githubusercontent.com/Rikorose/DeepFilterNet/7b14b895fe7fc42cab72b4a4c1e49c982bd6404b/LICENSE-MIT)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

<a id="v07"></a>
### V07 · Empirical Results for Adjusting Truncated Backpropagation Through Time while Training Neural Audio Effects

- 作者：Yann Bourdin; Pierrick Legrand; Fanny Roche。
- 年份 / 出处：2025；DAFx 2025。
- 标识：arXiv:2512.07393；[原始页面](https://dafx.de/paper-archive/2025/DAFx25_paper_64.pdf) · [在线 PDF](https://dafx.de/paper-archive/2025/DAFx25_paper_64.pdf) · [本地 PDF](<../../../../.runtime/research-papers/05-vocal-and-neural-fx/V07-neural-fx-tbptt.pdf>).
- 本地路径：`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\05-vocal-and-neural-fx\V07-neural-fx-tbptt.pdf`。
- 文件：753,016 B；8 页；SHA-256：`b93a269fbaeabe0b18dc0e9fcfa75bddcc7f184aa87b49209ce97af7017e0738`。
- 方法：系统评估 TBPTT 序列长度、批量及状态预测策略对神经动态效果训练的影响。
- 对本项目的价值：训练小型压缩器模型时，应保留状态预热和长释放段，不把训练重置习惯带入实时推理。
- 证据与局限：训练效率改善不能直接推断实时耗时；仓库未发现明确许可证，权重也未核实。
- 代码许可：**no explicit license found**；权重许可：**not verified**。
- 商用打包字段：`false`；范围 / 原因：未找到明确源码/权重授权。
- [代码仓库](https://github.com/ybourdin/sptmod)；已核查 revision：`fc37e0391631b4a76ae68c0ace06539eb8dbfb4f`。
- [补充版本 / 预印本](https://arxiv.org/abs/2512.07393)。
- 部署状态：本轮只研究；未下载权重、未导出 ONNX、未做目标机器推理基准。

## 补充工程来源与未入选记录

- [RTNeural：BSD-3-Clause](https://github.com/jatinchowdhury18/RTNeural/blob/95c3c0f987a6fe903e7eec71e797405dbed7caf7/LICENSE)，仅推理库授权，不能给用户模型补授权。
- [NeuralAmpModelerCore：MIT](https://github.com/sdatkinson/NeuralAmpModelerCore/blob/d3189ed482ded880c128bf312941266c4fa5ceec/LICENSE)，具体 `.nam` 模型、IR 与录制素材另计。
- [dasp-pytorch：Apache-2.0](https://github.com/csteinmetz1/dasp-pytorch/blob/c9ae0126e1c441979b93995da061503a0abdceff/LICENSE)，可微实验工具，不是既有 C++ DSP 的等价验证。
- 早期 DMC、GrooVAE、Sound2Synth 和 WaveNet 作为背景，不用旧论文充当 2024–2026 新进展，也不计入 34 篇。
- BeatFM 的当前 arXiv 作者注释要求不要引用修订中的早稿，因此未进入核心目录，也未采用其性能数字。
- 没有找到可以据原论文和宽松授权重现 Soothe2/Gullfoss/Vocalign 专有实现的证据。报告给出的是独立 DSP 提案与可验收目标，不宣称复制商业算法。

## 本地复核

在本机运行（只读取归档，不启动 DAW）：

```powershell
python "E:\Workplace\AI for music\AIForMusic-Dev\.runtime\research-papers\research_tools.py" verify
```

检索、下载脚本、原始元数据页、完整提取文本、阅读笔记、许可证原文及模型卡快照均保存在同一归档根目录。完整台账额外保存许可证据 URL、固定 revision、文件哈希和 bundle_scope。
