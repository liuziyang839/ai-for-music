# 原生 VST2 接入与验收

本次仅接入 Windows 64 位 VST2。阶段 A 的真实插件门槛未通过前，不进入阶段 B，
不提供 Ildaeil 自动改写或手动迁移。最终逐项结果见 `.runtime/vst2-verification.json`。

## 兼容头文件

选用 [FST](https://git.iem.at/zmoelnig/FST) 0.177.0，提交
`647af068765b75867e3a28b4dd8991ab9ed47f7c`，GPL-3.0-or-later。
它有独立逆向过程记录，涵盖 JUCE 所用的大多数接口名称。
但上游还含未知编号和不完整结构，不能直接作为完整 ABI 使用。
本地以公开 [LMMS VeSTige 定义](https://github.com/LMMS/lmms/blob/f2a4cd24de5ab61c12d706d8d8fed0b731963467/include/aeffectx.h)
交叉核对并修正 MIDI、时间信息、回调编号、保留空间和数组容量。
适配入口增加指针宽度、结构尺寸和关键偏移的编译期断言。

比较：VeSTige（GPL-2.0-or-later）提供常用回调和核心结构，但 LMMS 头文件
未覆盖 JUCE 所需的全部符号、总线和双精度接口；FST 更接近 JUCE 的接口表面，
因此保留 FST 基础并明确记录补正。重新独立编写全部定义可以减少未知常量，
但会重复既有逆向工作并增加 ABI 验证范围，本次不采用。
具体版本、原始哈希和改动说明见 [第三方声明](../third_party/fst/README.md) 与
[仓库第三方声明](../THIRD_PARTY_NOTICES.md)。这是开源兼容层，**非 Steinberg SDK**，
没有下载或打包 Steinberg 原版 VST2 SDK。

## 架构

主进程与同一可执行文件的 `--plugin-host` 子进程均启用 `JUCE_PLUGINHOST_VST`，
以便菜单可切回主进程。工程和目录保留 JUCE 的原格式 `VST`、原 DLL 路径与 UID；
API 展示格式为 `VST2`。仅创建请求使用临时格式名 `AFM Per Instance VST2`。

`AFM_ISOLATION_MODE` 缺省值按原格式解析：VST2 为 `per_instance`，VST3 为
`in_process`；显式保存值优先。已有 Ildaeil VST3 工程仍按原壳加载，声音与状态
不自动转换。隔离代理沿用双向参数及手势、播放头、状态缓存、故障历史、前两次
自动重载及第三次停止自动重载的既有路径。

`Presets.cpp` 使用独立 `vst2:<UID>:<vendor>:<name>` 身份；原 `vst3:` 身份不变。
原生参数 ID 来自 JUCE 的索引参数，状态使用 JUCE 的 FXB/chunk 或参数序列化，
工程快照仍通过 `captureNativeParameterState`。不同格式的预设不互换。

VST2 特有回调由锁定 JUCE 的 VST 实现负责：`audioMasterGetTime` 读取已有播放头，
Automate/BeginEdit/EndEdit 进入 `AudioProcessorListener`，IOChanged 更新
`initialDelay`，SizeWindow 调整编辑器，GetChunk/SetChunk 与参数路径由 JUCE 选择。
`canDo` 沿用 JUCE 公开列表（事件、MIDI、时间、idle、窗口等），不声称支持隔离
协议尚未传回主端的 MIDI 输出。`cmake/juce-vst2-idle.patch` 保持消息线程每 50 ms
调用 `effIdle`；可见编辑器的 `effEditIdle` 继续由 JUCE 编辑器计时器负责。

VST2 原厂窗口构建/销毁会持有部分插件的 DSP 锁。此控制操作使用该实例的处理
屏障，避免窗口初始化被误判为 DSP 卡死；期间效果器走已有直通、音源走静音。
未做连续播放中开窗的主观听感验收。VST3 窗口路径保持原实现。

隔离仍只传主立体声。辅助声道留在子端预分配缓冲；Kontakt 等多输出音源的其他
输出不会成为宿主输出。需要额外输出或外部侧链时切回主进程。PDC 的动态切换
已知限制不因这次接入而解决，见 [延迟补偿](latency-compensation.md)。

## 扫描与设置

扫描仍在独立子进程中进行，每个 DLL 90 秒上限，崩溃/超时列入 `failed` 后继续。
JUCE 的 shell 扫描通过 category 与 ShellGetNextPlugin 枚举子插件，每个描述保留 UID。
加载前读取 PE 文件头；只有 AMD64/PE32+ 可执行。识别到 PE32/x86 只记录
“32 位插件不受支持”，也列入文件夹扫描的 `unsupported`，不执行 DLL。
没有其他位数的宿主、桥接进程、构建目标或测试插件。

默认路径为 `C:\Program Files\Common Files\VST3`、`C:\Program Files\VSTPlugins`、
`C:\Program Files\Steinberg\VstPlugins`、`C:\Program Files\Common Files\VST2`。
设置页面可以增删路径，保存到引擎设置目录，不写入工程、版本或撤销历史。
完整去重、显示全部格式偏好及 Ildaeil 迁移属于尚未通过门槛的阶段 B。

## 重复验证

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-crash-test.ps1
python tests/test_vst2.py --editors
python tests/run_isolation_regressions.py
python tests/test_isolation_phase1.py --only basic
python tests/test_pdc.py
python tests/test_presets.py
```

新增测试使用 `--headless --test-inputs` 和私有设置目录。商业插件故障恢复通过
安全的显式重载观察，故障注入仅使用开发测试插件。编辑器验收短暂打开后立即关闭，
没有桌面鼠标/键盘操作。默认音色静音、授权失败或状态连续性不足均记为未验证。
阶段 B 的原工程迁移、撤销及确定性逐采样比较尚未进行。

## 2026-11-10 真实插件门槛

受测宿主 SHA-256：`f1925c6267e4d05709a6ee69cf9338294c89b669e58f41babdac4ece63c3a44e`。
阶段 A **未通过**，阶段 B **未开始**。主要阻断是 ValhallaRoom 扫描访问冲突、
Serum 默认目录仍同时显示两种格式，以及 VST2 夹具的损坏状态未按预期归类为
`native_state_rejected`。这些失败没有改成跳过或放宽断言。

| DLL/插件 | 扫描名称 / 厂家 | 加载 / 发声 | 保存重开 | 原厂窗口 | 默认隔离 / 手动重载 |
|---|---|---|---|---|---|
| AGML2 | Ample Guitar M II Lite / Ample Sound | 通过 / 通过 | 参数及 RMS 一致* | 开关通过 | 通过 / 通过 |
| OTT_x64 | OTT / Xfer Records | 通过 / 通过 | chunk 一致 | 开关通过 | 通过 / 通过 |
| ValhallaRoom_x64 | 未取得 | 扫描子进程 `0xc0000005` | 未验证 | 未验证 | 未验证 |
| Serum_x64 | Serum / Xfer Records | 通过 / 通过 | 参数及 RMS 一致* | 开关通过 | 通过 / 通过 |
| CamelCrusher | CamelCrusher / Camel Audio | 通过 / 通过 | chunk 一致 | 开关通过 | 通过 / 通过 |
| Sausage Fattener x64 | SAUSAGE FATTENER / DADA LIFE | 通过 / 通过 | chunk 一致 | 开关通过 | 通过 / 通过 |
| WaveShell1-VST 11.0_x64 | 未取得子插件 | 无可加载类型 | 未验证 | 未验证 | 未验证 |
| Kontakt VST2 | Kontakt / Native Instruments GmbH | 通过 / 默认空音色静音 | 公开参数一致；发声恢复未验证 | 开关通过 | 通过 / 未验证 |
| Omnisphere VST2 | Omnisphere / Spectrasonics | 通过 / 主立体声通过 | 参数及 RMS 连续* | 开关通过 | 通过 / 通过 |

`*` 本轮脚本沿用隔离阶段 1 的状态连续性诊断：chunk 字节相同，或公开参数 ID/值
相同且重开前后 RMS 差小于 0.5 dB。AGML2 和 Serum 的 RMS 差为 0 dB，Omnisphere
约 −0.00297 dB；但三者 chunk 字节有变化，原因尚未定位，不能据此声称全部隐藏状态
或波形逐采样一致。Serum 的 chunk 为 6447 → 6441 字节，AGML2 均为 21475 字节，
Omnisphere 为 366742 → 368086 字节。厂商版本来自 VST2 报告，不用 VST3 版本代替。

表中的手动重载只证明无故障状态下的重载命令可用，没有给商业插件注入崩溃。
窗口在 headless 宿主的子进程打开后关闭，没有验证真实主窗口 owner、键盘或文本焦点。
Kontakt 没有操作原厂窗口载入 NKI。WaveShell 的失败不能归因于授权，未绕过授权。
Kontakt/Omnisphere 额外输出未通过 IPC 提供，目录和载入 UI 对多输出 VST2 提示主立体声限制。

开发夹具已验证默认隔离、模式切换/撤销重做、VST2 预设和两种模式的自动化渲染：
384000 个交错采样全部一致。访问冲突、无限循环、慢处理和受控内存增长四项故障下
宿主存活、其他轨持续录音、未受影响分轨逐采样一致。三次故障后停止自动重载、
仍允许手动重载的检查通过。第五项损坏状态检测/归类失败，整体夹具验收为未通过。
参数回调的自动化录制、参数形式状态 fallback、VST2 播放头/动态延迟专项、长时间运行
及真实 owner 仍需补测。既有 PDC 回归使用 VST3 夹具，不能代替这些 VST2 专项。

## 最终回归记录

所有下列原生测试的宿主哈希均与上表一致。命令、退出码、耗时和日志保存于
`.runtime/vst2-regressions.json`，真实插件及故障细项在 `.runtime/vst2-verification.json`。

| 检查 | 结果 |
|---|---|
| `scripts/build.ps1` | 原生及 UI 构建通过 |
| `scripts/build-crash-test.ps1 -MultiOut` | x64 VST2/VST3 故障夹具及 VST3 多输出夹具构建通过 |
| `test_vst2.py --editors` | 退出 1，门槛阻断如上；保留真实失败 |
| `run_isolation_regressions.py` | 5/5，通过；含真实 Serum/Pro-Q 预设回归 |
| `test_isolation_phase1.py --only basic` | 通过 |
| `test_pdc.py` | 29/31 对齐，仅 `dynamic`、`isolated_dynamic` 原有失败；无新增失败 |
| `test_presets.py` | 24 项通过 |
| `test_vst2_mcp.py` | 4/4 通过 |
| `node ui/tests/isolation.mjs`、UI TypeScript/Vite | 通过 |
| 额外 `ai/test_mcp_tools.py` | 105 项中 4 失败、5 错误；HEAD 私有源码副本同样的 9 项失败，未混称全绿 |

MCP 旧套件的对照保存在 `.runtime/vst2-mcp-comparison.json`。基线仅为适应私有目录
调整依赖引入位置，没有修改工具行为。验证结束后进程清单中没有遗留的
`AIForMusic.exe`；没有打开实体声卡，没有改便携版、用户工程原件或系统软件。
