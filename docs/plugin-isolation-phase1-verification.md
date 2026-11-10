# 插件隔离阶段 1：功能与兼容性验证

2026-11-10。先完成并提交真实引擎门槛，再实现产品功能。门槛原始数据和对应可执行文件哈希保持不变；本报告中的产品功能使用后续构建，二者不混用。

## 门槛

八组各运行 600 秒，48 kHz，真实 Tracktion 音频图和按块节奏运行的 MMCSS 托管测试设备，不打开实体声卡。工程 A 为 35 轨×3 效果器，B 为 100 轨×1 效果器。

| 工程／块长 | 主进程 p99.9 | 隔离 p99.9 | 半块上限 | 两种模式回调超时 |
|---|---:|---:|---:|---:|
| A／256 | 942.2 μs | 1310.0 μs | 2666.7 μs | 0／0 |
| A／512 | 1276.5 μs | 881.8 μs | 5333.3 μs | 0／0 |
| B／256 | 821.3 μs | 935.3 μs | 2666.7 μs | 0／0 |
| B／512 | 1125.1 μs | 1235.2 μs | 5333.3 μs | 0／0 |

四个组合均通过两条门槛。交流输入、交流输出、全部插件调用和丢失周期检查均通过；有效八组的回退、静音和检测到的不连续均为零。完整的中位数、p99、最大值、CPU 计数、进程周期与内存见 [门槛报告](plugin-isolation-phase1-gate.md) 和 [原始 JSON](../.runtime/isolation-phase1-gate.json)。`GetProcessTimes` 的 CPU 数字存在计账异常，不能当作可靠的实际利用率；保留了周期计数。该长测结论对应门槛构建，不冒充扩展后的产品代理重新做过八组长测。

## 实现范围

- 默认主进程；可选每实例一个进程。保存原始 VST3 身份，额外属性 `AFM_ISOLATION_MODE` 只控制本宿主创建路径。旧版忽略该属性按原方式加载。
- 主立体声效果器和音源，MIDI 输入，采样/秒位置、BPM、拍号、PPQ、循环信息；稳定原生参数 ID、双向参数和手势；状态块、延迟及变化。内部必须保持辅助总线的插件可在子端使用预分配暂存区，IPC 仍只有主立体声。
- 整图共享截止，5 μs 自旋后等待事件，末段 150 μs 自旋；每个子进程一个 MMCSS 音频线程。显式离线处理另有看门狗。
- 控制、终止与回收在 supervisor。超时代次不再使用；效果器使用宿主保留的输入，音源静音。进程退出、处理截止超时和原生状态拒绝有不同原因。
- 停止、保存、停止时自动保存、关闭编辑器建立恢复点。源实例只在短处理屏障内取原始状态和参数；状态变化时由未发布的临时子进程单次恢复验证，绝不把候选写回正在运行的实例。保存原始候选字节，不保存验证实例重新序列化的字节。状态未变化时复用已验证结果。任何轨录音时保留旧恢复点，实时自动保存不停止录音或请求新原生状态。
- 子进程拥有原厂顶层编辑器，宿主主窗口为 owner。等待控制结果时持续泵送消息，避免 owner 互调死锁；实际控制 I/O 不放在音频线程。
- 设备链、混音台及轨道插件按钮显示故障、名称、版本和重载。相同插件本次运行第三次故障后停止自动重载；手动重载仍可用。本机记录有界崩溃历史并在下次载入提示隔离。
- MCP：`read_plugin_isolation`、`set_plugin_isolation`、`reload_plugin`；`add_plugin` 支持 `isolation_mode`。命令语义见 [桥接协议](bridge-protocol.md#optional-per-instance-vst3-isolation)。

模式切换是持久的工程设置，进入撤销历史，以便撤销误选；同一个 ExternalPlugin 原地重建，保留 ID 和自动化。重载是运行恢复动作，不增加音乐撤销步骤，也不增加工程版本。初始加载失败而没有代理时，可以停止录音后重试；已有代理的恢复允许其他轨继续录音。

验证实例会增加一次插件载入及临时内存开销；同一代理最多保留运行代次和一个验证或待回收代次。无法创建验证实例时保留先前恢复点，并暴露 `checkpointError`；保存、渲染和导出预设会明确报告未取得新快照，不能悄悄宣称保存了当前状态。停止和自动保存可以保留旧的安全恢复点。导出用不可变快照固定原始状态与原生参数，避免验证期间继续进行的自动化把两者拆成不同时点。

原生插件未处理异常的归属只覆盖实际工厂加载和宿主 DSP 调用，使用预分配线程上下文。强制结束进程不算插件崩溃。插件自建线程或这些作用域之外的界面/状态异常不猜测归属。

## 可重复测试

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-crash-test.ps1
python tests/test_isolation_phase1.py
python tests/test_isolation_phase1.py --only automation-repeat
python tests/test_isolation_first_block_restore.py
python tests/test_isolation_editor.py
python tests/test_isolation_native_history.py
python tests/test_isolation_controller_mappings.py
python tests/test_isolation_real_plugins.py --compare-ildaeil-native --compare-omnisphere-native
python tests/run_isolation_regressions.py
node ui/tests/isolation.mjs
```

所有测试工程、媒体、设置都放在 Dev 的私有 `.runtime` 子目录。Nexus 和 Ildaeil 的现有工程仅作为只读状态来源，复制后操作。没有更新便携版或改用户工程原件。故障 VST3 只构建在 `build/AFMCrashTest_artefacts`。

`test_isolation_phase1.py` 检查动态自动化与模式切换、延迟 0/64/256、保存重开、撤销重做、旧版兼容、真实子端参数回调、MIDI/播放头、反复重载的句柄回收、五类故障与持续录音、其他轨分轨逐采样比较，以及测试插件／Pro-Q／固定随机相位且预热的 Serum 两种模式 WAV 比较。内存增长注入每处理块触碰 1 MiB，夹具上限 256 MiB；这是可控增长验证，不是整机内存耗尽测试。损坏状态在录音中触发，在停止后实际取状态时检查，不能把它说成录音中同步读取了状态。

`test_isolation_editor.py` 短暂打开本测试的真实主窗口与故障插件编辑器，用 HWND 验证跨进程 owner、关闭窗口和请求中关闭宿主；没有鼠标或键盘自动操作。真实键盘输入、原厂文本框及 WebView 焦点仍需人工验收。

## 自动化竞态修复

复现样本只在渲染首个 128 帧块内不同。延迟 64 时，不同的 126 个采样位于输出帧 65–127，两声道比率恒为约 `1.00148624`，恰好对应 `.73 / .7289166667`。`AFM_NATIVE_PARAMETERS` 恢复了停止时的原生 Gain，Tracktion 的自动化参数缓存仍可能保留曲线起点 `.73`。首块自动化也求得 `.73` 时，引擎因缓存值“未变化”跳过原生 setter，插件继续使用停止时的值，下一块曲线变化才恢复正确。原生参数监听器排队异步刷新缓存，渲染在消息线程同步执行，隔离初始化又会泵送消息，因而两种模式是否及时完成刷新取决于时序。

根本修复在直接恢复原生参数后同步调用 Tracktion 原有的 `refreshParameterValues()`，先使自动化缓存与实际处理器值一致，再执行已有的宏映射恢复。首块曲线计算由此能够正常写入起点值，两种模式遵循相同顺序。

同时封住 IPC 中独立存在的覆盖窗口。旧路径先比较 `appliedHostVersion` 与主端版本，随后单独写回值，允许音频线程在比较和写回之间发布的自动化被覆盖。修复将浮点值与主端版本打包为无锁 64 位原子快照，并以匹配版本的 CAS 接纳子端编辑。主端写入只更新确认值，真实插件监听器回调才递增插件编辑版本。

专用 `automation-repeat` 组在延迟 0、64、256 下分别执行两种模式各 10 次渲染，每次先播放不同的中途自动化位置并停止，再从第 0 拍导出。同一延迟的全部 20 份结果与同一个基准逐采样比较，共 60 次渲染。basic 和该组均要求 `differentSamples=0`、`maxDelta=0`，没有修改容差。此前仅连续渲染、没有改变停止时参数的 60 次重复曾通过，不能覆盖这次定位的首块恢复问题。

`test_isolation_first_block_restore.py` 还通过正常 `--render` 入口构造确定性的恢复回归。私有副本保留 Gain 为 `.73` 的原生 chunk 与自动化曲线，仅将 `AFM_NATIVE_PARAMETERS` 中的停止值改为 `.2` 至 `.6`。修复前构建 `83e130b5…` 的原生模式稳定出现 254 个不同采样，隔离模式为零，直接验证了缓存刷新时序的影响。最终构建以两种模式各 10 份结果与同一个黄金渲染逐采样比较。

## 结果

最终结果以带可执行文件 SHA-256 的机器报告为准：

- [产品功能与故障](../.runtime/isolation-phase1-verification.json)
- [连续五次 basic](../.runtime/isolation-basic-repetitions.json)
- [首块恢复回归](../.runtime/isolation-first-block-restore.json)
- [编辑器窗口](../.runtime/isolation-phase1-editor.json)
- [原生崩溃历史](../.runtime/isolation-native-history-verification.json)
- [控制器映射](../.runtime/isolation-controller-mappings-verification.json)
- [真实插件](../.runtime/isolation-phase1-real-plugins.json)
- [五个既有回归套件](../.runtime/isolation-phase1-product-regressions.json)

最终产品可执行文件为 `app/AIForMusic.exe`，SHA-256 为 `a66dd2812635b85288eb7bb71f5ad1d45a861994b43f7095106514969d1fa961`。下表功能、窗口、历史和既有回归均使用此构建。

| 验证 | 结果 | 实测内容 |
|---|---|---|
| basic 连续运行 | 5／5 通过 | 延迟 0／64／256、自动化、保存重开、撤销重做及旧宿主兼容均逐采样一致 |
| `test_isolation_phase1.py` 全组 | 8／8 通过 | basic、automation-repeat、cycles、clock、reload、faults、plugins、mcp |
| automation-repeat | 60／60 通过 | 每个延迟下两模式各 10 次，中途播放停止后重新导出，全部 `differentSamples=0`、`maxDelta=0` |
| 首块原生值恢复回归 | 20／20 通过 | 两模式各 10 次，独立正常渲染入口，停止值与 chunk 不同，全部逐采样一致 |
| 模式与资源循环 | 通过 | 12 次模式循环、4 次撤销重做循环，6 次重载，父进程句柄计数始终为 353 |
| 五类故障 | 5／5 通过 | 访问冲突、无限循环、慢处理、受控内存增长、损坏状态，宿主存活、其他轨持续录音且分轨逐采样一致 |
| 原厂音频对照 | 通过 | Pro-Q 3 3.1.1.0、固定随机相位且预热的 Serum 1.3.6.8，两模式及重开后均逐采样一致 |
| 编辑器窗口 | 通过 | 真实宿主 HWND owner、子端编辑器关闭、控制请求中延迟退出 |
| 原生崩溃历史 | 通过 | 真实 AV 归属、下次载入提示、只导入一次、强制结束不记为插件崩溃 |
| 控制器映射 | 通过 | 导入映射在模式切换、撤销重做、保存重开后保留到实际参数的绑定 |
| 既有回归套件 | 5／5 通过 | commands_v2、integration、sync_native、autosave_p0、presets，全部退出码 0 |
| `node ui/tests/isolation.mjs` | 通过 | 故障／加载错误、原因与主进程建议、重载、模式、录音锁和载入建议 |

门槛可执行文件仍为 `c7331ae92c8cd1368933452b610260bf03a2110c4001347294ade6b630a04613`。本轮沿用提交 `12f3760` 的八组长测记录。

### 六款真实插件

完整六款及两项主进程诊断对照均在上述最终构建顺序运行。隔离验收为 5 款 `supported`、1 款 `not_verified`，脚本因 Kontakt 未完成验收而退出 1。通过判据包括实际发声、保存重开、模式保留及状态连续性。状态连续性使用相同 component 字节，或相同公开参数 ID／值与重开前后 RMS 差小于 0.5 dB；Pro-Q／Serum 的独立逐采样对照另见功能组。

| 插件 | 本机版本 | 隔离验收 | 证据与限制 |
|---|---|---|---|
| Serum | 1.3.6.8 | 通过 | 固定随机相位，参数／模式保留，重开前后 RMS 相同，功能组两模式及重开后逐采样一致 |
| FabFilter Pro-Q 3 | 3.1.1.0 | 通过 | 实际 EQ／输出增益生效，component 状态相同，功能组逐采样一致 |
| Kontakt | 6.6.0 | 未验证 | 子端保留 64 个原生输出声道可载入、保存重开，无故障；默认空音色前后 RMS 均为 0，未完成已知发声音色验收，建议保持在主进程 |
| Omnisphere | 2.8.5c | 通过 | 子端保留 18 个原生输出声道，公开参数 ID／值相同，重开前后 RMS 差约 +0.00435 dB；component 字节有变化，按参数／音频判据验收 |
| Nexus | 4.5.13 | 通过 | 使用已有音色的只读来源副本，component 状态相同，前后 RMS 相同 |
| Ildaeil-Synth ＋ AGML2 | 1.3.0 ＋ 2.3.1 | 通过 | 真实嵌套音源发声，保存重开及三次额外停止保存均无增长、无故障 |

Kontakt 之前的“isolated stereo layout”错误在本轮没有复现。当前子端暂存其内部辅助输出，对外仍只传主立体声；额外输出路由保留在后续范围。工程中没有可由受测 JSON 入口载入的已知发声音色，未操作原厂界面加载 NKI。`plugins.list.mainProcessReason` 对 6.6.0 返回主进程建议，添加插件与批量添加轨道均显示原因，默认选主进程，显式隔离选择仍可用。

Omnisphere 旧错误细化为首次快照的静音 DSP 调用访问冲突 `0xc0000005`，控制阶段 11、音频阶段 2。单独补齐首块停止播放头仍复现。沿用原生 Tracktion 的音源总线启用顺序，保留全部原生输出并以子端预分配暂存区承接辅助声道后，隔离载入、发声、保存重开通过。主进程对照前后均可发声，RMS 差约 −0.00027 dB；但重开后公开参数集合变化、component 字节变化，该对照的状态连续性仍为 `not_verified`。本次证据将原隔离失败定位到音源初始化／DSP 总线路径。

Ildaeil 旧增长内容为嵌套实例追加，旧隔离状态含 64 个 AGML2，来源及旧主进程对照均为 1 个。当前恢复验证只对未发布实例单次恢复，保留源实例原始候选字节。最终隔离和主进程对照的保存、重开及额外三次停止保存，component 状态全部为 **30,321 字节、1 个 AGML2**，增长倍数均为 **1.0**。两种模式均无故障，报告中的状态缓存回退标记为 false。

### 验收边界与清理

尚待人工验收的部分包括 Kontakt 已知音色发声与恢复、原厂编辑器真实键盘／文本框及 WebView 焦点。Omnisphere 主进程诊断的状态连续性保留为未验证。实体声卡、物理回环、人耳听音、长期系统资源耗尽和商业插件大实例数负载均超出本轮验证范围。

测试结束后检查没有遗留的 `AIForMusic.exe` 测试进程。工程、设置、状态副本、媒体和日志均使用 Dev 私有目录，门槛原始数据与可执行文件保持原哈希。

## 边界

当前隔离仅限 VST3 主立体声，外部侧链、额外输出、MIDI 输出、按轨道／厂家分组不包含在内。ARA、跨实例共享内存、外部授权进程、插件自建后台线程、真实硬件和长期系统资源耗尽没有因此获得兼容保证。门槛使用计算效果器，不等于本机每款商业插件在 100 个实例下均通过性能门槛。
