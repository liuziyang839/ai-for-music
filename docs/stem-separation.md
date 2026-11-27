# SCNet 音轨分离

2026-11-13 第七轮发布续验通过。内部托管 MIDI 输出按类型单独计数，10 份宿主前后
快照的实体输入/输出均为 0/0，托管虚拟输入/输出为 2/1。实体端口打开的反例 guard
通过，发布注入排除、三秒完整分离/撤销、私有观测和 MIDI guard 共 4 项冒烟通过。
发布测试入口使用仓库 `.tools/python` 的 NumPy，环境来源与原始数据保存在
`.runtime/stem-final7-resumed/`。

P1 44 通过 + 1 真实 ARA2 待验证 + 0 失败、分离专项 10/10、四分钟 4/4 沿用第六轮
已接受数据。一分钟快速停止/播放为 36.037/36.560 s/分钟，高质量为 74.657/76.095
s/分钟，峰值工作集为 0.742935/1.383545 GiB，所有播放项回调超时和捕获溢出均为零。
质量、50 轮资源、CPU 字节对照、回退界面和内部时钟继续沿用已接受结果。
完整任务显存、CPU 长任务和真实设备故障仍待验证。完整数据见 [性能记录](stem-performance-attempt.md)。

音频片段右键“分离音轨…”提供四轨（人声、鼓、贝斯、其他）、只提取人声
（人声和伴奏）、去除人声（仅伴奏）。默认快速档使用 SCNet INT8；高质量档使用
SCNet-large INT8。两档均为单模型推理，不使用 shift 平均。模型随应用构建附带，
不在首次操作时联网。本任务只暂存到开发应用，不更新便携版。

任务先在无设备的独立渲染进程中准备可见区域，保留现有速度、循环、Warp 和已固化
处理，绕过轨道和主输出效果；片段增益、声像和淡入淡出在结果片段上继续生效。
快照只含该片段和速度图，不改变直播工程。该准备通道专用 `clip_separation` 渲染标记，
避免默认混音声像律引入的 −3 dB。初始失败和修正后数据均保留。

SCNet 在独立分析工作进程的专用低优先级线程运行。4096 点矩形窗、1024 hop、正交
STFT 与反变换均在 C++；模型只接收复数频谱。固定输入为 `[1,4,2049,476]`，固定输出
`[1,16,2049,476]`，内部顺序鼓、贝斯、其他、人声。每段 485100 样本（44.1 kHz 下
11 秒），步长为段长四分之一，边缘作线性交叉淡化并按权重和归一化；长输入使用反射
上下文。处理前使用全片段单声道均值/标准差归一化，完成后还原尺度。

可用时自动使用 DirectML GPU。当前固定 11 秒窗口在 GTX 1060 上的本地显存需求为
快速档约 **1.7 GiB**、高质量档约 **4.9 GiB**；其他程序占用和驱动预算会影响可用空间。
本版没有显存上限选项。GPU 初始化或推理分配失败时自动释放 GPU 会话并改用 CPU，
分离对话框持续显示“已改用 CPU”。如果已有分段使用 GPU，则从第一段重新生成全部
CPU 输出，避免混合两条计算路径。CPU 回退的耗时和内存不使用 GPU 性能表估算。

内部使用 44.1 kHz。128 抽头 Blackman 窗 sinc 有理重采样按准确源位置对称计算，
无因果延迟需要猜测或裁切；输出回到源采样率和帧数。多声道素材沿用宿主的立体声
渲染，单声道保持单声道。单声道送入模型的两路
相同，输出合并为单声道。输出为 32 位浮点 WAV。

默认无损重建将残差并入“其他”；人声方案的伴奏为原音频减人声。四轨或人声加伴奏
相加的最大误差要求不超过 `1e-6`。“去除人声”输出这一伴奏，当然不包含被移除的人声。
关闭无损时保留模型原始输出，并报告原始四轨的残差 RMS dBFS。

成功时一次发布全部文件到工程 `Assets/Separated-<jobId>/`，创建组织型文件夹和子轨，
逐采样对齐并静音保留原片段。全部工程修改共用一个撤销事务。撤销保留可重做的 Assets。
取消或失败不创建结果轨或成品文件，临时快照/音频/进度目录统一清理。源片段、源文件
大小/时间戳或工程发生变化时拒绝应用。播放和无关编辑可继续；录音期间不开始或发布。

## 固定模型与许可证

| 档位 | 模型固定版本 | 大小 | SHA-256 |
|---|---|---:|---|
| 快速（默认） | audiojs/scnet `e71bcdb42bce1d62b7fae25ba90fcbcf90f73f46` | 12,900,277 B | `98228931494151762a1c4ab1ec7899a894b1f81fd4a509921a9d2f9bacc50845` |
| 高质量 | audiojs/scnet-large `95f22d9e68f6cab78aef358f1a0de248d4edf805` | 45,082,486 B | `b2dc586a1e0e6c0afe4915e9057ea29111397b7bbf589edc3d85de91de79cd72` |

下载 URL 和加载验证信息在 [manifest](../models/manifest.json)；下载后已核验本地字节和
SHA-256。加载前再次验证模型及 ORT 1.23.2 DLL 的大小、SHA-256 和运行库版本；两档
保留长度的单字节篡改均拒绝加载，原文件仍能加载。INT8 指压缩存储；图中权重展开为
float32 计算，不能将文件大小当运行内存。

权重作者明确授予 MIT，包含原检查点和 ONNX 格式转换版本的再分发，
[授权原文](https://github.com/starrytong/SCNet/issues/35#issuecomment-4999873539)。
权重 MIT 全文、版权、转换者 NOTICE、固定 URL 和哈希保留在
[third_party/scnet](../third_party/scnet/)。转换项目 audiojs/neural 固定为
`3ef9c0469766ddf98592a80338435ac8f4a693a9`，
[许可证](https://github.com/audiojs/neural/blob/3ef9c0469766ddf98592a80338435ac8f4a693a9/LICENSE)
包含 MIT 正文，并明确说明前置附言不改变其许可条款。

模型卡指定的作者检查点由 ZFTurbo/Music-Source-Separation-Training 发布：small 为
`v.1.0.6/scnet_checkpoint_musdb18.ckpt`，SHA-256
`1bc0d1abb20bfdf966dcd07637bafd03e4bc13653d09ef18bc9b3e342eafe2aa`；large 为
`v1.0.9/SCNet-large_starrytong_fixed.ckpt`，SHA-256
`65900dfa07d6b6e5d784c0f143920200a4bd281d6e78a806c549d0b912d5885e`。
原始推理对照使用它们配套的 `models/scnet/SCNet.forward`，源码固定在
`84b1eac0887756b4f1a9d7a1ff49105939749ed2`（MIT），未修改 forward，不使用 ONNX
作为参考。作者早期仓库 `5d95bf...` 的额外频谱归一化与该已修正检查点实现不同，
因此没有混用那个不同实现。原始检查点、参考依赖只用于临时 `.runtime/` venv。

训练数据 [MUSDB18-HQ](https://zenodo.org/records/3338373) 有研究/教育用途及商用许可
限制。权重本身由作者明确授予 MIT；没有将数据集许可当作权重许可，亦没有代替训练
数据权利人授权。本轮未下载或分发任何数据集。第三方声明和应用关于面板均注明区别。

## 首次接入的数值与验收留档

十段各 11 秒素材在读取模型输出前冻结种子和真值：本机 808/909 合成鼓、FourOsc
贝斯、衰减/非谐波钢琴类和声，以及 P1 共振峰合成元音、颤音和辅音噪声。无数据集。
SDR 使用 fast-bss-eval 0.1.4、512 抽头失真滤波器、固定分轨对应、不允许交换标签，
立体声串接、float64 评分。纯增益、已知 20 dB 噪声及错误交换分轨三类控制通过。
数值是合成素材的均值，不能当作真实歌曲或 MUSDB18 的质量成绩。

| 平均 SDR（dB） | 人声（≥7） | 鼓（≥7） | 贝斯（≥5） | 其他（≥3） | 逐段最大官方差异（<0.5） |
|---|---:|---:|---:|---:|---:|
| SCNet INT8 | 22.260 | 26.210 | 32.478 | 17.908 | 0.135514 |
| SCNet-large INT8 | 26.172 | 27.234 | 33.819 | 22.703 | 0.140721 |

全部 80 个“模型×片段×分轨”官方差异通过；原生/参考互相关偏移全部为 0。
残差重建的最大误差分别为 `2.933666e-8`、`1.490116e-8`。逐段 SDR、官方 SDR、
差值、波形 SNR、混音基线、残差、原始性能数据及输入 SHA-256 见
`.runtime/scnet-evidence/numerical-gate.json`；最终工程/回归验收统一汇总到
`.runtime/stems.json`，早期失败不改记成功。

完整任务性能（每档实测一分钟 48 kHz 音频，i7-10700KF，8 核/16 线程，16 GiB RAM，ORT 两线程）：

| 档位 | 完整任务秒/分钟音频 | 分段数 | 峰值工作集 | 播放回调超时 |
|---|---:|---:|---:|---:|
| 快速 | 171.359 | 25 | 2,544,668,672 B（2.37 GiB） | 0 |
| 高质量 | 459.457 | 25 | 6,739,013,632 B（6.28 GiB） | 0 |

包含准备渲染、75% 重叠、反射上下文、重采样、写文件和工程发布。每档从任务开始到结果发布后的整个过程持续循环播放，并执行 80 次无关编辑；播放持续推进，回调超时和捕获溢出均为 0。INT8 压缩文件大小不代表运行内存。

独立 11 秒窗口的核心数据（十段共 110 秒，含 STFT/iSTFT 和写出，不含长文件重叠与工程准备）：

| 档位 | 核心处理秒/分钟音频 | 其中 ONNX 秒/分钟 | 峰值工作集 |
|---|---:|---:|---:|---:|
| scnet | 25.814 | 17.646 | 2,213,167,104 B |
| scnet-large | 89.639 | 81.424 | 6,436,761,600 B |

不得把单窗口核心数据替代完整任务耗时。最终编码修正前后 20 份原生波形逐位相同，控制证据为 `.runtime/scnet-evidence/utf8-dsp-bitwise-control.json`。

工程、界面与回归：9 组专项通过，包含单步撤销/重做/重开、裁剪与淡入淡出、单声道 96 kHz、分数采样起点、实际推理中取消和源变化拒绝、篡改拒绝、生产 UI 和真实 MCP。工程专项最大重建误差为 `2.980232e-8`；淡入淡出和分数起点的完整渲染最大误差为 `1.490116e-8`，偏移为 0。完整 P1 在同一构建中为 **44 通过、1 待验证、0 失败**；真实商业 ARA2 按用户决定保持待验证。UI 全套、MCP 135 项通过，PDC 完成 46 项，仅原有 `dynamic`、`isolated_dynamic` 两项例外。

## 复验

### 2026-11-19 A/B 通道复验

在 `9643d8f` 的独立工作树重构建后，以一分钟 48 kHz 素材测量了两档的完整分离与工程发布。
全程持续播放，执行 80 次编辑。实际后端均为 GTX 1060 上的 DirectML。

| 现有档位 | 完整任务墙钟（秒） | 秒/分钟音频 | 峰值工作集 | 播放回调超时 / 捕获溢出 |
|---|---:|---:|---:|---:|
| 快速 SCNet | 44.219 | 43.534 | 784,326,656 B | 0 / 0 |
| 高质量 SCNet-large | 108.782 | 108.147 | 2,304,552,960 B | 0 / 0 |

真实曲目先导试验、候选权重大小及来源见 [M2-1 A/B 报告](research/stem-ab-2026-11.md)。
用户自用研究评测中的用途限制见 [第三方声明](../THIRD_PARTY_NOTICES.md#stem-separation-research)。
当前真实曲集覆盖、候选 DirectML 和逐段量化对照仍待验收。

### 三档模型与下载

`stems.separate` 可显式设置 `tier: "fast" | "quality" | "vocals"`。快速档继续使用 SCNet，
高质量档继续使用 SCNet-large。16 首 MUSDB18-HQ 的四轨候选最高仅领先 SCNet-large
0.26 dB，未达到 0.5 dB 更换门槛。人声专用档使用 Kim Mel-Band RoFormer。
它只预测人声，伴奏由同采样率的对齐输入减去人声得到。输出可选人声加伴奏或仅伴奏。
[A/B 报告](research/stem-ab-2026-11.md)

Kim 的按需资产为 464,050,097 B 的 FP16 权重 ONNX，模型以 FP32 进行运算。
SHA-256 为 `adcbbb826f12453fbb86652b503242d565a9c81cdef1bca2fe0e54752eba91ef`。
模型文件位于 `<workspace>/Models`，可跨工程使用，宿主更新时也独立保留。
`stems.models_status` 提供档位和体积，`stems.model_download {id}` 由用户显式发起，
支持进度、取消和中断续传。完整文件通过哈希校验后才发布。推理进程在每次载入前再次校验。
[桥接协议](bridge-protocol.md#native-audio-stem-separation) ·
[固定转换资产](https://huggingface.co/audiojs/mel-roformer/tree/c1aba02c00a0bee852d6754fe6ede8164f90a4b3)

人声档默认在工作进程内使用 ORT CPU。本机 GTX 1060 的 DirectML 初始化在默认配置和
关闭内存池时均触发 8 GiB 系统提交内存保护。显式请求 DirectML 时仍可回退到 CPU。
模型输入为 8 秒、44.1 kHz
立体声的复数谱，STFT 和 iSTFT 在 C++ 执行，频带索引、重叠 Mel 频带投影和掩码
由图中的训练参数决定。分段间隔 4 秒，采用 0.8 秒淡化。模型路径复用现有的撤销、
取消、源变化拒绝和 GPU 回退机制。
[Kim 的模型图约定](https://huggingface.co/audiojs/mel-roformer/blob/c1aba02c00a0bee852d6754fe6ede8164f90a4b3/README.md#graph)

### 命令

```powershell
$env:AFM_DISABLE_HARDWARE_MIDI='1'
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI -TestMidi -AnalysisTests -PitchTests -AraTests
# 以已有依赖在 ui/ 执行 npm.cmd run build，暂存当前 dist 到 app/ui。
python tests/test_stems.py --separation --stage integration
python tests/test_stems.py --separation --stage model-download
python tests/test_stems.py --separation --stage vocals --model $model
python tests/test_stems.py --separation --stage vocals --model $model --fallback-only
python -m unittest discover -s ai -p 'test_*.py'
python tests/run_p1_regressions.py --stage scnet-stems
```

数值门槛需先在 `.runtime/` 临时 venv 安装 `tests/stem_reference_requirements.txt`
（torch CPU 使用官方 CPU wheel 源），分别执行 test_stems 的 `prepare`、`native`、
`reference`、`scorer-controls`、`integrity`、`score` 阶段。参考只获取固定官方代码和
检查点。所有普通测试宿主必须遵守 DEVELOPMENT 的硬件隔离约定；不使用实体声卡或
MIDI，不使用 computer use。最终清理保留报告与压缩证据，移除参考 venv、检查点和原始
临时目录。真实歌曲、人工听感与实体设备仍不在自动化验收范围内。

`$model` 指向已校验的 Kim ONNX 文件。下载模拟和 GPU 故障注入使用 `-StemTests` 构建。
播放中人声测试包含一分钟 48 kHz 音频、80 次无关编辑和工程发布，并记录重建误差、
任务墙钟、峰值工作集和回调计数。

### 一分钟播放中分离实测

三档均使用 60 秒、48 kHz 合成素材和宿主测试音频设备。耗时包含准备、推理、
写出和工程发布，峰值工作集来自各自的分离进程。

| 档位 | 后端 | 完整任务（秒） | 峰值工作集（GiB） | 回调超时 | 捕获溢出 |
|---|---|---:|---:|---:|---:|
| fast | DirectML | 38.29 | 0.74 | 0 | 0 |
| quality | DirectML | 79.16 | 2.12 | 0 | 0 |
| vocals | CPU | 253.85 | 2.95 | 0 | 0 |

人声档的逐采样最大重建误差为 `1.77e-8`。单步撤销移除分离文件夹轨并解除原片段静音。
注入 DirectML 初始化失败后，CPU 完成了仅伴奏输出。以同一批十段合成素材对照 PyTorch，
FP16 ONNX 的最大 SDR 差为 `0.00555 dB`，原生 CPU 的最大差为 `0.00548 dB`。
两者分别通过 `0.2 dB` 量化门槛及 `0.5 dB` 原生移植门槛。

### 上一轮两档验收归档

最终恢复默认 Release（`AFM_ENABLE_MIDI_TESTS=OFF`），两档分离、重建、许可证显示及
无实体 MIDI/音频设备打开的专项冒烟通过。完整 P1/分离验收构建已按 SHA-256 归档，
与恢复后的默认构建分开记录。参考 venv、检查点、原始合成语料及本轮测试工作区共
412 个目录已清理，失败 0；语料/推理输出、参考源码和 P1 工作区证据压缩包均经过
CRC 和 SHA-256 校验。最终汇总为 `.runtime/stems.json`，中文交付报告为
`.runtime/codex-briefs/scnet-stems.result.md`。核心与接入提交分别为 `cdc23dd`、`9b5f30e`。
