# 原生 VST2 接入与迁移验收

仅支持 Windows x64。阶段 A 功能门槛通过后实现了阶段 B 的显式迁移。
报告：`.runtime/vst2-verification.json`、`.runtime/vst2-migration.json`、
`.runtime/vst2-delivery-tests.json`。原始失败保留在 `.runtime/vst2-blockers-first-pass.json`。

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

## 架构与边界

主端及 --plugin-host 均启用 VST2。保存身份仍是原始 VST、DLL 路径及 UID，API 展示 VST2。
VST2 默认 per_instance，VST3 默认 in_process，显式工程设置优先。预设使用独立 vst2: 身份。
参数、手势、播放头、状态、延迟及窗口沿用既有隔离协议；juce-vst2-idle.patch 持续调用 effIdle。
隔离仅传主立体声；多输出及外部侧链仍需主进程。窗口只验证子进程开关，真实 owner、文本焦点、
连续播放开窗听感及长期运行未验收。扫描每 DLL 90 秒，默认目录及 shell 枚举不变；非 x64 不执行。
没有其他位数宿主或测试目标，没有改便携版、原工程或系统插件，没有打开实体声卡。

## 阻断项与证据

1. Room：其余 8 款 Valhalla（Delay、FreqEcho、Plate、Shimmer、SpaceModulator、Supermassive、
   UberMod、VintageVerb）均扫描、加载并处理通过。Room 1.5.1.0 的 DLL SHA-256：
   b3f230cc3154ed4321cfc48fde2fae607fc6993183d923e187c3ff502a89e59e。
   Windows 事件及独立 ctypes 探针均定位到 DLL +0x2537。仅回答 audioMasterVersion=2400 后、
   任何 effOpen 之前，它写入只读的 Windows/Globalization/Sorting/SortDefault.nls 映射
   （PAGE_READONLY=2）。探针未使用 FST 或 JUCE，故不是本宿主 ABI 或 dispatcher 顺序造成。
   未修改内存保护掩盖该安装二进制问题，也不推广到其他版本。原门槛允许选用另一款 Valhalla，
   本轮使用 Plate。复现：`python scripts/probe-vst2-entry.py "C:/Program Files/VSTPlugins/ValhallaRoom_x64.dll"`。
   证据：.runtime/valhallaroom-entry.log、valhalla-baseline.json、valhalla-family.json。
2. 去重：兼容 CID 优先于规范化厂家/名称，支持 JUCE replacement CID 与 moduleinfo Compatibility。
   VST3 行有 otherFormats，VST2 行有 preferredPluginId；默认隐藏对应 VST2，设置及 MCP 可显示全部。
   不改变 plugin.load 或已保存的 VST2 身份。未实现额外 IPluginCompatibility 动态查询；其余情况退到名称。
3. 损坏状态：JUCE VST2 dispatch 吞掉 effSetChunk 异常，使验证子进程误接受损坏状态。
   juce-vst2-state-rejection.patch 仅对此 opcode 重新抛出异常，进入 native_state_rejected，保留已接受恢复点。
   五项故障及恢复增益检查通过。
4. Chunk：三个插件同一实例连续保存均相同，并非每次 GetChunk 都随机。AGML2 重开两字节变化，
   是 T-Sync Toggle 与 Strok Noise Tog 从 1 到 0；主进程也完全相同。Serum 解压差异包括噪声文件
   路径分隔符、一个标志及 8 个未识别字节。固定 RandPhase、Noise Level 和 A Phase 并预热后，
   两款在主进程及隔离下重开波形均逐采样一致；仅证明受测输入，不声称所有隐藏设置不变。
   Omnisphere 在重开之前的重复渲染就不同，主进程也一样；隐藏状态连续性仍未验证。

## 显式迁移

菜单与 MCP 执行 plugin.convert_to_vst2；不会自动改写 Ildaeil 工程。解析 VST3 二进制 XML 的
IComponent、DPF project 状态及单个 CARLA-PROJECT Plugin，按 DLL 路径和 UID 查找已扫描 VST2。
Carla RFC base64 chunk 转成 FXB bank；也接受完整、索引唯一且归一化到 0..1 的参数状态。
先在隔离候选恢复验证，再原位替换，保留实例 ID、轨道及插槽位置、宿主旁路、wet/dry 曲线和控制器引用。
原生自动化仅在名称唯一匹配且参数 ID 不变时保留；不猜测外壳参数索引。转换进入一个撤销动作，
撤销恢复外壳的实时状态，重做恢复 VST2。缺失 DLL、未扫描身份、多个内部插件、未知状态、自定义 Carla 数据、
不可映射的混音、路由或自动化均返回原因并保留原插件。

测试使用 Dev 的 Project-4-01 中 Ildaeil/AGML2（原 ID 3681）状态及五个 MIDI 音符的私有工程副本。
原文件 SHA-256 前后相同。转换、撤销、保存重开各比较 384000 个交错采样，均无差异。
这是聚焦 AGML2 的工程副本，未验收大型原工程完整混音。参数形式迁移、其他厂商 Carla 状态、
跨索引自动化及其他采样率尚无真实插件验收。

## 真实插件验收表

| 插件 | 扫描名称 / 厂家 | 加载 / 发声 | 重开状态 | 窗口 | 隔离 / 重载 |
|---|---|---|---|---|---|
| AGML2 | Ample Guitar M II Lite / Ample Sound | 通过 / 通过 | 两模式波形一致，内部开关变化见上 | 通过 | 通过 / 通过 |
| OTT_x64 | OTT / Xfer Records | 通过 / 通过 | chunk、波形一致 | 通过 | 通过 / 通过 |
| ValhallaRoom_x64 | 入口未返回 | 当前二进制入口崩溃 | 未验证 | 未验证 | 未验证 |
| ValhallaPlate_x64 | ValhallaPlate / Valhalla DSP, LLC | 通过 / 通过 | chunk、波形一致 | 通过 | 通过 / 通过 |
| Serum_x64 | Serum / Xfer Records | 通过 / 通过 | 固定相位后波形一致，chunk 有变化 | 通过 | 通过 / 通过 |
| CamelCrusher | CamelCrusher / Camel Audio | 通过 / 通过 | chunk、波形一致 | 通过 | 通过 / 通过 |
| Sausage Fattener x64 | SAUSAGE FATTENER / DADA LIFE | 通过 / 通过 | chunk、波形一致 | 通过 | 通过 / 通过 |
| WaveShell1-VST 11.0_x64 | 未取得子插件 | 无可加载类型，不能归因于授权 | 未验证 | 未验证 | 未验证 |
| Kontakt VST2 | Kontakt / Native Instruments GmbH | 通过 / 默认空音色无声 | 发声恢复未验证 | 通过 | 通过 / 未验证 |
| Omnisphere VST2 | Omnisphere / Spectrasonics | 通过 / 通过 | 重开前重复渲染即不同，连续性未验证 | 通过 | 通过 / 本轮未完成 |

商业插件不注入故障；显式重载不等于商业插件崩溃恢复验收。参数回调录制、参数状态 fallback、
VST2 专项播放头/动态延迟仍需验收。完整门槛、各构建哈希及最终回归退出码见上述 JSON。

## 复现与旧 MCP 对照

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1
python tests/test_vst2.py --only scan,agml2,ott,valhalla,serum,preference,fixture --editors
python tests/test_vst2_state_modes.py
python tests/test_vst2_migration.py
python tests/run_isolation_regressions.py
python tests/test_isolation_phase1.py --only basic
python tests/test_pdc.py
python tests/test_presets.py
python tests/test_vst2_mcp.py
python ai/test_mcp_tools.py
```

ed750e9 的独立 worktree 复现旧 MCP 的 4 失败、5 错误，仅适配本地依赖路径。
原因是陈旧的工具数量、渲染默认参数预期，以及 mock 作业缺少格式字段；已更新测试契约，当前 105 项通过。
基线日志 .runtime/mcp-ed750e9.log。测试出现过两次连接端口 WinError 10055，AGML2 和 PDC instrument_freeze
已分别复测通过。主进程预热测试修正了重开后设备帧计数重置的问题，没有放宽波形或 PDC 采样断言。
动态 PDC 的两项既有问题保留，最终整套结果以 vst2-delivery-tests.json 为准。


## 最终回归记录

| 检查 | 结果 |
|---|---|
| 原生 / UI 构建 | 通过 |
| VST2 阶段 A 门槛及五种故障 | 通过；Valhalla 使用 Plate，Room 安装版本例外见上 |
| AGML2 迁移、撤销、重做、重开、位置、旁路 | 通过；三次波形比较均为零差异 |
| run_isolation_regressions.py | 5/5，通过，含 Serum/Pro-Q 预设链 |
| isolation basic / test_presets.py | 通过 / 24 项通过 |
| test_pdc.py | 29/31 对齐，仅 dynamic 与 isolated_dynamic 原有失败 |
| ai/test_mcp_tools.py / test_vst2_mcp.py | 105 项通过 / 6 项通过 |
| UI TypeScript/Vite、isolation.mjs | 通过 |

完整回归构建为 863bdd48…；最终仅增加迁移输入/映射拒绝检查的构建为 4c44aca8…。
后者重新通过 A、B 门槛、MCP 和 UI；完整命令、退出码及各构建完整哈希分别保存在
`.runtime/vst2-delivery-tests.json`、`.runtime/vst2-followup-tests.json`。
主进程状态对照为 `.runtime/vst2-state-modes-combined.json`。
最终进程清单没有遗留 AIForMusic 或 Carla/Ildaeil 子进程。
