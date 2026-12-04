# Music-JEPA 钢琴扒谱

宿主用 Music-JEPA（Ziyu Wang、Kun Fang、Yann LeCun，《Music-JEPA: Learning a World Model of Sound from Action》，2026；代码 MIT：https://github.com/ZZWaang/music-jepa ，权重：Hugging Face `ZzWaang/music-jepa`）把钢琴独奏录音扒成 MIDI，带力度和延音踏板。

## 用法

MCP 工具 `transcribe_piano(clip_id, piano_preset="Piano")`：对一个音频片段的源文件扒谱，在新轨上导入 MIDI（音符、力度、CC64 踏板曲线），按片段在时间线上的位置对齐，并尝试加载名字含 "Piano" 的音色预设（优先非 TEST/QA 的预设）。

安装：`powershell -ExecutionPolicy Bypass -File scripts/setup-musicjepa.ps1`。PyTorch 环境（`.runtime/torch-cuda`，有 NVIDIA 显卡时用 CUDA 12.6 版本，和 whole-song-gen 评估共用）、官方代码和约 190 MB 的权重都放在仓库的 `.runtime/` 下，不写系统盘缓存。MCP 服务本身不依赖 PyTorch，推理在 `ai/musicjepa_worker.py` 子进程里运行。

## 做法

和官方演示页"Amortized Action Inference"一致，全部模块都冻结：

1. 音频转 16 kHz 单声道，计算对数梅尔频谱：n_fft 2048、hop 160（每秒 100 帧）、229 个 Slaney 梅尔带（0–8000 Hz）、功率 2、相对整首最大值的 dB、80 dB 下限。**直接用 dB 值输入**，和官方数据加载器一样不做逐曲标准化（第一次接入时误做了标准化，模型几乎把所有窗口判成"没有音"）。
2. 每次看 4 秒窗口（上一段 2 秒 + 当前 2 秒）。逆向模型由两段状态和"上一段动作"的表示预测当前 2 秒的动作表示，动作去噪自编码器把它拉回真实动作的分布，动作解码器再按 Kong 等人的峰值方法解出音符（音高、起止、力度）和连续踏板深度。
3. 曲首用 −80 dB 的静音和空白动作作为起点，之后逐段把精修后的动作表示传给下一段。
4. 拼接：在 2 秒边界被切开的同音合并；同一音高 50 毫秒内的重复起音合并（解码器偶尔对一次击键报两次）。踏板每 20 毫秒写一个 CC64 变化。

## 实测（2026-12-03，GTX 1060 6 GB）

- 《哥德堡变奏曲》主题咏叹调，Kimiko Ishizaka《Open Goldberg Variations》录音（CC0，维基共享资源），约 5 分钟：模型加载约 11 秒，推理约 71 秒；得到 1216 个音（合并了 358 个重复起音），95.5% 在 G 大调内，力度 4–86，踏板踩下约占 26% 的时间。开头为 G5 对 G3，随后是第 2 小节的 A5–B5–G5 装饰音。
- 这段录音没有对齐的标准 MIDI，所以没有算准确率；论文表 3 在 MAESTRO 上的结果是帧级 F1 0.838、踏板平均绝对误差 0.122。
- 训练数据只有 MAESTRO 古典钢琴，别的乐器或混音效果未知。

## 测试

`ai/test_musicjepa.py`：环境缺失时的报错，以及对咏叹调前 12 秒的实测（音数、调内比例、开头是 G、力度有变化）。环境或录音不存在时跳过实测。
