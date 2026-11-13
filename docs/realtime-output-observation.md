# 实时推子与 VCA 的音频观测

`test_vca.py:realtime` 与推子共用输出检查及内部时钟采集，把右声道信号轨的音量交给 VCA。左声道保留同相、同幅的参考信号。音频来自私有托管设备，不打开声卡或 MIDI 硬件。下面保留 P1 的原始失败与审阅结论；P2 的调查见文末。

## 原因和原始失败证据

原检查每 480 样本（48 kHz 下 10 ms）计算一次左右声道 RMS 比，再要求每次请求在 40 ms 内找到误差小于 0.3 dB 的块。发送端按固定墙钟期限追赶 60 Hz 请求；调度停顿后，多次更新可以集中到一个音频块中。15 ms 平滑器仍连续经过中间电平，但相邻块的 RMS 平均值可能分别落在目标两侧，导致有效响应被漏掉。

上一轮失败的原始捕获仍保存在 `.runtime/v3-inputs-b6c80b69/.runtime/test-output.blocks`，SHA-256 为 `fec2df08ff1dd9e2a1ae391c58e19b49f78228615540f4cb76f0b9c24a03ee93`。对应请求：

- 目标 `-21.931034482758623 dB`；请求前/后坐标 `106492 / 107009`。
- 最近块 RMS 仍相差 `0.441618 dB`，所以旧检查失败。
- 样本 `107099` 已在 0.3 dB 范围内：距请求前 `12.645833 ms`。
- 样本 `107173` 与目标仅差 `0.001302 dB`：距请求前 `14.1875 ms`。
- 捕获溢出和回调超时均为 `0`，VCA 增益处理器初始化次数为 `1`。

这证明原失败来自观测方法，未发现需要据此修改程序实时路径的证据。B 未配置 MCU 时不启动回传定时器。旧失败报告没有保留全部请求时点，不能据此确定那一次集中变化的具体调度原因；下面的受控实验验证了固定期限追赶这一触发机制。块 RMS 漏值结论则由原始音频直接证明。

## A/B 对照

在独立 worktree 从 `7be80b5` 构建 A，独立复制 Tracktion/JUCE 依赖。冻结 B 草稿，交替顺序运行两版相同的原 `realtime` 函数各十次。下面的匹配分布为每版 1200 次更新，单位为 ms。

| 原检查，自然运行 | 失败率 | 最小值 | 中位数 | p95 | 最大值 | 拟合延迟中位数 |
|---|---:|---:|---:|---:|---:|---:|
| A (`8826222a…`) | 0/10 | 0 | 13.208 | 23.125 | 26.813 | 13.0 |
| B (`bddec6eb…`) | 0/10 | 0 | 13.292 | 22.521 | 26.333 | 12.75 |

自然运行十次没有复现不能单独排除不稳定。再在第 54 次发送前仅让发送端多睡 60 ms，保留原断言、程序和后续追赶逻辑，两版各十次，旧检查分别失败 `6/10`、`3/10`。所有漏值窗口的原始样本均已在 40 ms 内匹配。该实验触发的是 A 中已有的观测问题，不是 B 的 MCU 回传回归。

完整请求、音频块、电平分布和失败窗口保存在 `.runtime/midi-vca-before.json`、`.runtime/midi-vca-sender-stall-60.json`、`.runtime/midi-vca-sender-stall-60-diagnosis.json` 和 `.runtime/midi-vca-original-failure-diagnosis.json`；不把受控停顿失败率混入自然运行统计。

## 修正与保留的门槛

只把逐次请求的截止时间检查改为读取同一捕获音频中的逐样本信号/参考幅度比，跳过参考信号零点附近的样本。误差仍须小于 `0.3 dB`，截止时间仍为请求返回坐标加 `1920` 样本（`40 ms`），原来的一个块时钟不确定度和向前搜索边界不变。

独立的块 RMS 延迟拟合（不超过 40 ms）、均值/最大残差（小于 0.8/2 dB）、相邻样本跳变（小于 0.004）、回调超时、丢块和捕获溢出检查全部保留。逐样本检查还避免旧算法把截止时间之后、但同处一个块中的音频算作及时响应。

`python tests/test_realtime_observation.py -v` 覆盖确定性平滑漏值、恰好 40 ms 接受、40 ms 后一个样本拒绝、静音参考不能匹配。旧算法在漏值和超时拒绝两个反例上失败，修正后四项均通过。该脚本已加入完整 MIDI 回归。

修正后，最终 B 构建自然运行 10/10、同样的受控停顿运行 10/10 通过。自然运行的 1200 次逐样本匹配最小/中位/p95/最大值为 `0 / 8.156 / 20.250 / 27.917 ms`；停顿实验为 `0 / 12.292 / 21.875 / 28.000 ms`。这是更换观测粒度后的数据，不能据此声称程序延迟比旧 RMS 结果改善。程序二进制未因观测修正而改变。

最终构建验收和全部回归见 `.runtime/midi-learn.json`。真实硬件延迟和物理回环仍未验证。

## 阶段 C 接受时的已知比较问题

阶段 C 的采样器与鼓机已获审阅接受。原通用 MIDI／推子比较用 Python 发起时点到输出电平的端到端拟合值判断 1 ms 差异，包含发送进程、管道、操作系统调度和独立时钟映射噪声。交替十次的当前构建通过 7/10，`c622ce8` 基线通过 5/10；完整子轮次的 MIDI 中位数分别为 13.75 ms、13.0 ms（差 0.75 ms），p95 均为 17.5 ms。证据为 `.runtime/builtin-C-midi-original-comparison.json`，原始失败保留，不将失败改记为通过。

基线本身的失败率说明这项端到端比较不能可靠判断 1 ms 级差异；本轮按明确审阅决定提交阶段 C。随后将精细比较移到宿主内部的共同高精度时钟，保留既有 40 ms 输出跟随上限及其他音频断言，不放宽门槛。

## 两层测量的分工

精细比较使用宿主内部观测。只有启用测试构建 `AFM_ENABLE_MIDI_TESTS=ON`、以 `--headless --test-inputs --test-midi` 启动，并调用 `test.midi.latency_start {trackId}` 后才开始记录。正常启动拒绝诊断命令，未启用时不采集时间戳。每个私有宿主观察一个轨道音量参数，不复用或重置正在写入的记录槽。

- 推子入口是 `Session::executeLiveParameter`，在校验和设置值前记录时间；MIDI 入口是 `MidiMapping::input`，在映射锁和消息解析前记录时间。消息线程回放 MIDI 自动化事件不重复计作推子输入。
- 两条路径的起止点都用 `juce::Time::getHighResolutionTicks`，以同一 `getHighResolutionTicksPerSecond` 换算。Python 的发送调度、管道传输和外部时钟锚定均不参与这项延迟。
- 终点位于 `VolumeAndPanPlugin::applyToBuffer`：处理器已读取本块实际音量、设置平滑目标，正要处理该段首个采样。回调记录所读原生值、应用时刻、托管设备块起始帧、增益缓冲中的 `sampleOffset`、本段长度和工程 `editTimeSeconds`。这是新增益开始影响音频的位置，15 ms 平滑完成时间由输出跟随层检查。
- 4096 个固定槽逐更新保留序号、来源、请求值和入口时刻。音频回调不分配、不加锁、不写文件；状态发布使用 release/acquire。被后续值覆盖的更新标为 `superseded`，未观察到的保留 `pending`，容量不足有独立 `dropped` 计数。测试拒绝缺失、重复、未应用和溢出，不能只挑成功样本计算分布。

`test_midi_learn.py:realtime` 交替顺序配对十轮，每条路径每轮 120 次更新；内部全部更新的中位数要求 MIDI ≤ 推子 +1 ms，p95 要求 MIDI ≤ 推子 +2 ms。p95 使用 nearest rank。正式接受要求连续两次完整运行都通过；同时报告逐轮和全部更新的分布。

内部样本采集等待上一次更新的实际应用确认，再加入确定性的 0–10 ms 相位抖动后发送下一次；不按 Python 墙钟期限追赶。首次把观测器直接接在旧 60 Hz 发送循环时，出现一条应用前被覆盖的记录，证据保留于 `.runtime/internal-latency-first-probe-failure.json`。它没有可定义的新增益首采样，不能删掉后继续计算。单独采集内部比较可逐更新保持完整性，旧 60 Hz 端到端压力循环及全部断言保持原样，每一配对轮仍执行两种路径的输出检查。

输出跟随层仍运行原来的音频捕获和端到端拟合，检查 40 ms 上限、逐请求幅度匹配、增益残差、相邻采样差、往返 `<1600` 帧、回调超时及捕获溢出。该层保留 Python／设备时钟映射及其 10 ms 观测不确定度，只用于输出行为上限；不再用端到端拟合值判断 1 ms／2 ms 的 MIDI 相对差异。原始失败和历史统计保留，不能与内部延迟混合计算。

一次旧输出检查出现约 120.52 ms 的逐更新跟随中位数，回调超时为 0，命令往返最大 15.625 ms。按续做规则，同构建重跑 10/10，随后独立基线／当前交替各 10/10；原端到端拟合中位数当前 11.25 ms、基线 13.0 ms，p95 为 15.0／17.5 ms。当前没有变慢；旧端到端 1 ms 绝对差比较甚至会拒绝这个更快的当前值。记录在 `.runtime/realtime-output-repeat.json`、`.runtime/realtime-output-alternating.json` 和 `.runtime/internal-latency-first-output-failure.json`，不改写其失败状态。

输出层现在从托管回调以序列锁发布 `audioClockFrame/audioClockTicks/audioClockFrequency`。Python 用 Windows QPC 校准自身计时原点，按这对回调时刻与样本位置映射，指标文件晚发布不会平移整条输出曲线。只对归档的旧可执行文件保留原出版边沿回退。`test_realtime_latency.py` 的受控反例将指标文件延后 120 ms：原方法把实际 15 ms 响应误判为超过 40 ms，新方法仍测得 15 ms；40 ms 本身及前后一个采样的边界断言保持原值。重复/基线工具的推子与 MIDI 精细分布也统一使用内部观测。

## 内部比较验收

同一当前可执行文件 `10af588b…` 连续两次运行均通过，每次十对、每条路径 1200 个完整应用记录。独立 `c622ce8` 基线只接入同一诊断补丁，未合入阶段 C 引擎或界面；引擎和 JUCE 源码独立克隆。基线可执行文件为 `1e3e0776…`。以下均为内部延迟，单位 ms；两次当前运行及基线运行的全部 60 个端到端输出子用例也通过原门槛。

| 构建／运行 | MIDI 中位数 | 推子中位数 | 中位数差 | MIDI p95 | 推子 p95 | p95 差 |
|---|---:|---:|---:|---:|---:|---:|
| 当前第 1 次 | 5.252 | 5.052 | +0.199 | 9.480 | 9.474 | +0.006 |
| 当前第 2 次 | 5.080 | 5.135 | −0.055 | 9.447 | 9.401 | +0.046 |
| `c622ce8` 基线 | 4.894 | 5.203 | −0.308 | 9.345 | 9.498 | −0.153 |

完整逐更新记录在 `.runtime/internal-latency.json` 及其 `current-1/current-2/baseline-pairs.json` 文件；来源、构建哈希和诊断补丁哈希记录在 `.runtime/realtime-baseline-build.json`。原始失败文件保持失败状态。跨版本交替验证使用 `.runtime/realtime-output-internal-alternating-final.json`，只以内部延迟比较 1 ms／2 ms 分布，仍独立记录端到端 40 ms 及往返失败。基线的某次输出失败不会被跳过或改记成功，其后仍独立采集内部观测。

最终交替复验为当前 10/10、基线 10/10。当前／基线推子内部中位数为 5.389／5.054 ms（差 +0.334 ms），p95 为 9.586／9.568 ms（差 +0.017 ms），满足原 +1／+2 ms 分布边界；两版端到端拟合中位数均为 14.5 ms，全部逐请求输出跟随满足原 40 ms 上限。此前基线有一次往返超过 1600 帧的交替尝试保留在 `.runtime/realtime-output-internal-alternating.json`。

完整 P1 首轮完成 35 组，34 组通过。唯一未通过组是采样器／鼓机内的生产界面闭频谱推子：第一条请求往返 3110 帧（64.792 ms），宿主设置耗时 46 μs，音频回调超时 0。原报告分别归档为 `.runtime/p1-realtime-internal-first-regressions.json`、`.runtime/p1-realtime-internal-sampler-drums-first.json` 和 `.runtime/realtime-production-initial-failure.json`。

按既定规则，同一构建的闭频谱子用例重跑 10/10，1200 次请求往返中位数 1.302 ms、p95 11.458 ms、最大 22.646 ms；独立基线交替各 10/10，中位数差 0 ms、p95 差 −1.125 ms。随后完整生产界面关闭／开启 20 轮及同一宿主共享时钟十对全部通过，保留原 1600 帧、40 ms、4 ms UI 推送占用和原分布门槛。证据为 `.runtime/realtime-production-closed-repeat.json`、`.runtime/realtime-production-closed-alternating.json`、`.runtime/realtime-production-fader-final.json` 和 `.runtime/builtin-C-fader-shared-clock.json`。

据此记为环境偶发，最终接受报告 `.runtime/p1-realtime-internal-final-regressions.json` 达到 35/35 门槛，明确链接首次失败和复验；C 的 20/20 功能合并证据为 `.runtime/builtin-C-accepted-with-internal-timing.json`。PDC 完成 46 项，44 项对齐，仅保留获准的 `dynamic`、`isolated_dynamic`。所有结果使用同一 `10af588b…` 可执行文件，未修改门槛或把原始失败报告改为通过。

## ARA 收尾的已知测量方法局限

2026-11-12 用户转达 Claude 的决定：本轮推子端到端往返的约 1 ms / 11 ms 两簇记为
“已知测量方法局限”。审阅结论是更新落在音频块边界前后影响端到端观测，独立基线也有
同类波动；ARA 本轮改动未涉及推子路径。各轮原始采样率、块大小和逐更新数据以报告为准。
本次完成已验证 ARA 宿主的收尾；后续 P2 独立任务已接入推子与 VCA 的宿主内部时钟，见文末。

原始失败和判定保持原值，包括往返严格 `<1600` 帧、输出跟随 `40 ms`、比较程序采用的
绝对中位数差 `≤1 ms`、p95 不超过基线 `+2 ms`。本次记录没有改变这些门槛。
最终推子比较的 `qualifiedEnvironmentalFlake=false` 仍保留；验收汇总单独记录用户决定和
`acceptedAsKnownMeasurementLimitation=true`，因此可以追溯本次宿主收尾接受的依据。

本轮应用 SHA-256 为 `320d084bdbea2f75d6438b3e393ef817c5f18a12cd5aea872b10af6f4efdf6ac`。
独立 `c12da18` 基线为 `e019c5ae8470bcc9429c250a9346bc877b88d612fb8974740bb8d94cb345cfd8`，
使用冻结的 Tracktion/JUCE 本地源码快照单独构建。下表差值均为当前减基线；失败轮次包含在
完整分布内。报告位于 `.runtime/`，临时捕获另归档到本轮证据包。

| 轮次 | 保留的结果 | 中位数差 / p95 差（ms） | 原始报告 |
|---|---|---:|---|
| 首次完整回归尝试 | MIDI 底层推子最大 7239 帧 / 150.8125 ms，失败 | — | [初始失败](../.runtime/ara-review-initial-failures.json) |
| 首次同构建十次 | 推子 7/10 | — | [current-ten](../.runtime/ara-review-current-ten.json) |
| 首次交替十次 | 推子当前 10/10、基线 10/10 | −0.114583 / +0.041667 | [alternating](../.runtime/ara-review-alternating.json) |
| 后续同构建十次 | 推子 3/10，最大 204.041667 ms | — | [fader-current-ten](../.runtime/ara-review-fader-current-ten.json) |
| 全部 44 组原始重放 | 39 通过、1 待验证、4 失败；VCA 最大 4251 帧，MIDI 底层推子最大 4858 帧 | — | [完整原始重放](../.runtime/p1-ara-host-reviewed-final-regressions.json)、[失败实际值](../.runtime/ara-review-final-realtime-failures.json) |
| 第二轮同构建十次 | 推子 9/10，VCA 10/10 | — | [final-current-ten](../.runtime/ara-review-final-current-ten.json) |
| 第二轮交替十次 | 推子当前 9/10、基线 9/10；最大 74.645833 / 114.291667 ms | −0.041667 / −0.270833 | [final-alternating](../.runtime/ara-review-final-alternating.json) |
| 第二轮交替十次 | VCA 当前 9/10、基线 8/10；最大 145.020833 / 132.375 ms | 0 / −0.145833 | [final-alternating](../.runtime/ara-review-final-alternating.json) |
| 推子确认十次 | 当前 10/10 | — | [fader-confirmation-current-ten](../.runtime/ara-review-fader-confirmation-current-ten.json) |
| 推子确认交替十次 | 当前 9/10、基线 10/10；中位数 10.708333 / 1.083333 ms | +9.625 / −0.083333 | [fader-confirmation-alternating](../.runtime/ara-review-fader-confirmation-alternating.json) |
| VCA 最后交替十次 | 当前 10/10、基线 10/10，达到原比较规则 | +0.020833 / +0.041667 | [vca-confirmation-alternating](../.runtime/ara-review-vca-confirmation-alternating.json) |
| 推子最后交替十次 | 当前 10/10、基线 10/10；中位数 1.093750 / 2.270833 ms，绝对差判定仍失败 | −1.177083 / −0.041667 | [fader-final-alternating](../.runtime/ara-review-fader-final-alternating.json) |
| 频谱面板首次开/关 | 20/20 单轮通过，开/关中位数差 +1.010417 ms 的集合比较失败 | — | [spectrum-initial](../.runtime/ara-review-spectrum-initial.json) |
| 频谱面板复测 | 18/20；交替当前与基线各 10/10，仍未满足全部复测条件 | −0.010417 / −1.333333 | [spectrum-current-ten](../.runtime/ara-review-spectrum-current-ten.json)、[spectrum-alternating](../.runtime/ara-review-spectrum-alternating.json) |
| 频谱面板最终确认 | 完整开/关 20/20、共享时钟 10 对通过；交替当前/基线各 10/10，达到原规则 | −0.802083 / +0.208333 | [确认十次](../.runtime/ara-review-spectrum-confirmation-current-ten.json)、[共享时钟](../.runtime/ara-review-spectrum-confirmation-shared-clock.json)、[最终交替](../.runtime/ara-review-spectrum-confirmation-alternating.json) |

完整重放中的动态处理器空捕获窗口通过等待已落盘的 `capturedFrames` 覆盖观察区间修复，
200 ms 稳定窗口及原采样差/延迟门槛保留。旧鼓机工程从上轮归档恢复并随测试保存，冻结
PCM SHA-256 仍为 `e8cd43c93f40f8448104edd84f2124b04d9f369c7653829788724989fdd0d47b`，
渲染逐采样一致。完整套件重放在 [suite-rechecks](../.runtime/ara-review-suite-rechecks.json) 和
[sampler-recheck](../.runtime/ara-review-sampler-recheck.json)；最终完整计数在
[验收汇总](../.runtime/p1-ara-host-reviewed-verification.json)，为 **43 通过、1 待验证**。
待验证的是 Auto-Tune/Melodyne 的真实 ARA2 插件门槛，原因是本机没有暴露 ARA2 扩展的目标插件。

## P2 前置：发布版诊断与绝对延迟

2026-11-12 在 `277fd13` 起点复验；每种二进制固定哈希，每轮 120 次原 60 Hz 更新，
保留原输出与严格 `<1600` 帧往返门槛。发布版与带 `-BuiltinTests -TestMidi` 的构建各十次
均通过，四个指定历史发布节点也各十次通过。没有得到可二分的失败区间，不能指定首个变差
提交。原生构建使用 `-SkipUI` 复用已构建的生产资源，MIDI 宏与默认发布构建相同。
历史依赖为锁定提交的独立本地克隆；测试间不并行编译。

| 二进制 | 通过 | 往返中位数 / p95 / 最大值（帧） |
|---|---:|---:|
| 起点发布版 | 10/10 | 43 / 541 / 709 |
| 起点测试版 | 10/10 | 48 / 545 / 847 |
| `1577ce0` 发布版 | 10/10 | 50.5 / 546 / 786 |
| `3960906` 发布版 | 10/10 | 65 / 548 / 829 |
| `82adf0b` 发布版 | 10/10 | 50 / 545 / 807 |
| `c622ce8` 发布版 | 10/10 | 49 / 545 / 758 |

原始报告和完整哈希在 `.runtime/p2-realtime-gate/head-{release,test}-vca-summary.json`
及 `historical-releases.json`。所有本轮证据均在同一目录。

### 实测卡顿与修复

`AFM_MESSAGE_THREAD_TRACE=1` 在后台写入任务归因，覆盖每个 JUCE 定时器、回调消息和
Windows 消息，以及宿主各子任务；正常启动默认关闭。独立 QPC 阶段追踪把约 1/11 ms
两簇中的额外时间定位到 Python TCP 建连；原生命令处理通常约几十微秒。
这不能解释所有更长尖峰，更不能据此把真实消息线程停顿归为噪声。

生产 React/WebView 关闭频谱十轮中的第 2 轮捕获
`test.metrics_publish=78899.9 μs`，第 10 轮捕获 `test.capture_flush=24077.4 μs`。
其 20 个输出用例全部通过；超 10 ms 周期任务是另外一项失败。根因是
`RecordingTestDevice` 在消息线程同步写捕获、刷盘、编码 JSON 和原子替换指标文件。
替换遇到共享冲突时，JUCE 还会每次睡眠 100 ms、最多重试五次。这些代码早于四个
待查历史节点。初始 Claude 四次失败的具体触发操作仍未证实。

修复把原有音频 SPSC 队列的唯一消费者、文件写入、JSON/原子替换和触发文件轮询移到
专用线程。消息线程只交付不可变快照。写入通过标准流刷新到 OS 缓存后发布
`capturedFrames`；不再为临时测试/诊断数据调用持久化刷盘。回调保持原有有界复制。
正常工程保存/自动保存没有因此改变。实现与启用方式见 [诊断说明](message-thread-diagnostics.md)。

受控反例仅持有自建指标文件 250 ms，拒绝删除共享：原二进制最大 9704 帧，指标发布
204558.6 μs；异步修复版在同样冲突下通过，最大 572 帧，消息定时器最大 31.3 μs，
而后台发布最大 206475 μs。`file-contention-before.json`、`file-contention-after.json`
保留原报告；`test_realtime_file_contention.py` 可对指定前后版本重放。

第一版异步写入仍执行持久化刷盘，首轮十次为 5/10，最大 4701 帧；失败没有删除。
按续做规则，同一构建复测 10/10，随后与独立 `277fd13` 交替：当前 10/10、基线 9/10，
全部请求中位数差 −0.25 ms、p95 差 −0.041667 ms。基线失败为 1629 帧；合并报告
`capture-alternating-head.json` 仍为 `passed=false`。该比较达到原偶发判定条件，未改原门槛。
改用缓存刷新后，`c3cc15a6…` 的推子/VCA 各 10/10，最大 744/702 帧；真实生产界面
开/关各 10/10，全部定时器最大 6384.5 μs、队列丢弃 0。详见
`fixed-release-fader.json`、`same-build-capture-repeat.json`、`cached-final-{fader,vca}.json`
及 `cached-production-{closed,open}.json`。

### 发布版宿主时钟

`--headless --test-inputs --test-latency` 只启用私有观测，不创建 MIDI 注入线程。
`test.realtime.start/get` 观察实际轨道音量或 VCA 成员增益处理器。入口与首次使用新目标值
均来自宿主 QPC；VCA 多处理节点用原子状态认领记录，快照不读取尚未完成的结果字段。
工程替换先停止处理，再释放观测。默认关闭时不收集时间戳。

`test_fader_internal.py` 每次分别十轮、每轮 120 次，连续执行两次。等待应用确认加
确定性 0–10 ms 相位抖动，不追赶发送；全部记录必须恰好应用一次。中位数 ≤ 一个块 +
1 ms，nearest-rank p95 ≤ 两个块，逐轮及集合均检查。48 kHz/480 帧对应 11/20 ms。
`realtime` 另保留原 60 Hz 输出压力检查；`realtime_output` 为历史二进制保留原输出入口。
内部层失败、输出层失败各自归档，不相互覆盖。

首次连续两次验收（`internal-clock-acceptance.json`）如下，每格均含 1200 个有效更新，
无丢弃、合并或回调超时：

| 路径 | 第一次中位数 / p95（ms） | 第二次中位数 / p95（ms） |
|---|---:|---:|
| 推子 | 5.231 / 9.422 | 5.065 / 9.423 |
| VCA | 5.140 / 9.459 | 5.097 / 9.527 |

`e1d4764d…` 第一轮复验 `final-verification.json` 共 27 组，26 组符合要求；
推子十次的第 1 次最大 2072 帧，命令处理 59.1 μs、回调超时 0，汇总仍为失败。
同二进制复测 10/10 后，与独立 `277fd13` 交替双方各 10/10；全部各 1200 条请求中位数
差 +0.041667 ms、p95 差 −0.166667 ms，符合原续做规则。
`release-final-flake-classification.json` 单独记录判定，不改写原始失败。
这一轮生产 UI 开/关各 10/10，全部定时器最大 7008.8 μs、记录丢弃 0；
PDC 46 项仅 `dynamic`、`isolated_dynamic` 失败，原始退出码 1 保留；MCP 131 项、
UI 14 套、TypeScript 和两个观测单元套件通过。

最后增加 VCA 成员确认保护：控制轨自身无音频，不能通过其音量插件提前确认应用；
只由实际成员增益处理器确认。空成员 VCA 的反例保持 pending。
默认发布二进制 SHA-256 为
`d385ec758601250eb05c542ae1f7dada8b73a53753dd366f031570b4fead261a`，
MIDI 测试宏 OFF，构建记录在 `member-final-build-provenance.json`。
其两遍各十轮、每组 1200 条完整应用记录：

| 路径 | 第一次中位数 / p95（ms） | 第二次中位数 / p95（ms） |
|---|---:|---:|
| 推子 | 5.361 / 9.614 | 4.982 / 9.451 |
| VCA | 5.006 / 9.619 | 5.034 / 9.587 |

该二进制复验另写 `member-final-verification.json`，内部原始记录在
`absolute-member-final*.json`，十次原输出在 `member-final-{fader,vca}.json`，
生产 UI 与周期任务在 `member-final-production-{closed,open}.json` 和 `member-final-periodic.json`。
推子原输出 10/10；VCA 为 9/10，第 10 轮最大 1739 帧，命令处理 51.7 μs、
回调超时 0，原始汇总仍为失败。新二进制的生产 UI 开/关各 10/10、全部定时器最大
8193.2 μs、丢弃 0。VCA 的同构建十次及独立 HEAD 交替结果另存
`member-final-vca-flake-classification.json`。原始报告始终保留实际退出码。
VCA 同构建十次及交替当前/基线各十次全部通过；交替的全部请求中位数差
−0.104167 ms、p95 差 −0.0625 ms，符合原规则。
聚合接受记录为 `step0-acceptance.json`，明确引用两份仍为失败的原始汇总及其独立判定。
实体声卡、MIDI/MCU 硬件和真实用户工程不在本次验证范围内。

## P1 重放：生产频谱界面的共同时钟比较

生产频谱界面的独立宿主输出跟随值也包含绝对时钟锚点的偏差。
它的数值门槛比较曾在开/关 20 轮单轮全部通过时，因中位数差
`1.135416667 ms` 失败；原始结果保留在
`.runtime/ara-handles-fix/resumed-production-fader-complete.json`。不把该次失败改记成功。

现在的精细输出比较使用原有 `paired_follow_delay` 中的十对同宿主观测，
开/关两次测量传入同一个 QPC/帧锚点。每对记录两侧的锚点和工作区，
并要求每一侧都有 120 次请求及 120 个逐更新跟随值。这些完整样本仍使用
原中位数 `+1 ms` / p95 `+2 ms` 上限。原独立宿主结果和其分布继续报告；
请求往返是同一锚点下的时间差，固定偏差相消，因而仍参与原独立宿主门槛。
单轮 `40 ms` 跟随、严格 `<1600` 帧往返、UI p95 `<4 ms`、拟合延迟和音频完整性门槛均保留。

`test_production_fader_clock.py` 的受控反例不启动原生宿主：只给独立锚点加 `2 ms`
偏差，同时提供完整、零差的共同时钟观测。`--legacy` 运行 `c7075df`
的原比较函数，确实在该反例失败；修正后通过。其余反例确保真实共同时钟
中位数增量 `1.1 ms`、p95 增量 `3 ms`、不同宿主/锚点和不完整样本仍被拒绝。
五项控制纳入现有 `test_realtime_observation.py`，不改变 P1 组数。原生生产界面
的通过情况需另见对应二进制的完整回归；这些反例不代替集成验证。
