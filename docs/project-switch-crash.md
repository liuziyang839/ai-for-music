# 工程切换崩溃分析（2026-11-10）

## 版本比较

使用同一个 `tests/test_commands_v2.py` 和本机 FabFilter Pro-Q 3 VST3：

| 生命周期代码版本 | 测试次数 | 失败次数 | 失败率 |
| --- | ---: | ---: | ---: |
| `15cedd282b5420a8b7e2e90141220c2be478f8a1` | 10 | 2 | 20% |
| `1fb1b9a04ad05e982c4d26371ca083a81c5a15d3` | 10 | 2 | 20% |

四次失败均为 `project.open` 时宿主退出，客户端出现 Windows 10054。旧版本在本仓库下独立 detached worktree 中构建，使用独立 Tracktion/JUCE 源码，仅编译工具及 WebView2 SDK 使用目录联接。测试结束后删除此次 worktree，保留既有 worktree。

旧版二进制 SHA-256：`d452d28b28b7895ed1206de8234dc087df5b3350bb58c5548859940186c27666`。
HEAD 原有开发二进制 SHA-256：`3a6d514bf4bca0b77f0007c7dac87ff7bb8ba4ced2498bde0ad285cbd7c87d3b`。

这是推子手势提交之前就存在的问题。十次样本不能用于断言两版本真实失败概率相同，或排除失败概率的变化。

每次退出码和耗时保存在 `.runtime/save-open-investigation/{old,head}-results.json`，完整输出为同目录的 `{old,head}-NN.log`；原二进制也保留在该目录，未更新便携版。

## 崩溃证据与生命周期边界

在未修复代码中加入显式诊断开关和 PDB 后，原套件第八次复现。证据：

- `.runtime/save-open-investigation/dumps/host-12492-102284640.{dmp,txt}`。
- 快速压力测试第一轮重开也复现同一插件偏移：`.runtime/save-open-investigation/stress-dumps/host-5280-102565812.{dmp,txt}`。
- 只增加删除队列 drain 的对照版本仍复现：`.runtime/save-open-investigation/drain-dumps/`，及 `drain-experiment-results.json`（20 次中 1 次失败）。

原套件的符号栈关键部分（省略无插件私有符号的中间帧）：

```text
exception=0xc0000005 address=0000000180091D25
exceptionInformation[0]=0x0
exceptionInformation[1]=0x21671d1cd5c
FabFilter Pro-Q 3 + 0x91d25
juce::VST3ComponentHolder::fetchController        juce_VST3PluginFormatImpl.h:1542
juce::VST3PluginInstanceHeadless::initialise       juce_VST3PluginFormatImpl.h:2220
juce::createVST3Instance                          juce_VST3PluginFormatImpl.h:3639
tracktion::engine::ExternalPlugin::startPluginInstanceCreation
tracktion::engine::Edit::initialise
tracktion::engine::loadEditFromFile               tracktion_EditFileOperations.cpp:673
afm::Session::openProject                        src/Session.cpp:315 (before fix)
afm::Session::execute                            src/Commands.cpp:86
afm::Session::request
```

异常为插件内部读访问违例，发生在新控制器创建阶段。故障指令先从插件对象的 `+0x48` 取出内部指针，再读取该指针的 `+0x7c`，后者地址无效。没有 FabFilter 私有 PDB，因此不把其内部对象命名或释放位置当成已知事实。

宿主可确认的生命周期错误是：`openProject` 先创建整个新 Edit，再销毁旧 Edit；旧 Edit 的插件、播放上下文和监听器此时仍然存活，相关定时器和回调仍可能执行，前轮退出的处理器还可能留在 Tracktion 的 100 ms 延迟删除队列。`newProject` 的 unique_ptr 赋值和自动保存恢复也采用先构造后替换的顺序。插件模块的新建与旧工程实例的生命周期没有明确边界。

增加人工 200 ms 间隔能让该压力场景暂时通过，移除间隔后第一轮重开即可复现；仅 drain 队列仍失败。修复因此同时消除新旧 Edit 重叠，并在旧 Edit 销毁后完成延迟处理器删除。调用栈证明插件创建时的故障位置，对照测试和修复验证支持上述生命周期归因；不能从闭源插件的无符号帧进一步断言其内部实现。

## 修复

`Session::replaceEdit` 统一负责打开、新建、另存切换及自动保存恢复：

1. 保留当前工程状态副本作为加载失败的恢复来源。
2. 暂停托管测试设备的高精度回调，停止旧传输并释放播放上下文。
3. 取消活动手势，解除 ValueTree、Selectable、UndoManager 和设备监听器，释放恢复导出 pin，清空待恢复参数。
4. 释放事务抑制器及旧 Edit，再调用锁定引擎现有的 `deleteQueuedPlugins()` 完成处理器销毁。
5. 创建新 Edit 并重建会话监听/缓存；创建失败则从之前的状态重建旧工程。成功后才更新新建工程的路径、ID 和恢复对象。

测试设备的消息线程计时器也在请求活动期间跳过访问 Edit；高精度计时器在替换期间停用，避免测试捕获线程读取正在释放的 Edit/播放上下文。生产音频通过引擎播放上下文的释放完成停止。

新增 `--crash-dump-dir` 仅显式启用本地 Windows dbghelp 诊断，保留原生插件崩溃归因过滤器的调用链。Release 构建仍优化，同时生成、复制匹配的 PDB。强制终止不会被记录为真实异常。

## 最终验证

全部正式验证使用同一最终二进制，SHA-256 为 `934b8beefd105350d71e7507a4d7650d8a35809a3f316aad15efde3acb2d2df9`。构建命令为 `powershell -ExecutionPolicy Bypass -File scripts/build.ps1`，构建及 UI 生成成功。

| 验证 | 结果 |
| --- | --- |
| `test_commands_v2.py --plugin <Pro-Q 3>` 连续 20 次 | 20/20 通过，0 次宿主退出 |
| `test_project_switch.py` | `save_as`、`open`、`new` 各 20 次，共 60/60；无人工切换间隔，宿主正常 |
| 原生崩溃归因测试加 `--crash-dump-dir` | 通过；故意触发的 AV 生成有效 dump、带源码符号的栈；强制终止不生成 dump，崩溃历史只计一次 |
| `run_isolation_regressions.py` | 五个套件全部通过（commands、integration、sync、autosave、presets） |
| `python tests/test_fader_live.py` | 五组全部通过，含实时与 50 轨/100 插件 benchmark |
| `node ui/tests/fader-live.mjs` | 通过 |
| `test_webhost.py` | 通过 |
| `test_isolation_phase1.py --only basic` | 通过 |
| `test_vst2.py --only ott,serum,preference,fixture` | 四组通过，故障 fixture 五种场景通过 |
| `test_pdc.py` | 31 项中 29 项对齐；仅已知 `dynamic`、`isolated_dynamic` 为 `misaligned`，退出码 1；无额外失败 |

汇总及逐条断言结果保存在 `.runtime/save-open-investigation/final-verification.json`，各命令退出码和日志路径在同目录 `regressions.json`。正式报告已复制为 `final-*.json`，避免日后重新运行测试覆盖本轮证据。压力测试前后的两份独立日志分别为 `stress-serialized.log` 和 `stress-final.log`，两轮均完成 60 次操作。

仅使用私有工程、设置和托管测试音频设备。没有打开实体声卡、安装调试器、操作桌面、关闭用户程序、更新便携版或 push；没有改动用户工程原件。对照 worktree 已删除，最终检查没有残留的 `AIForMusic.exe` 测试进程。

实现提交：`8268381`（显式启用的崩溃诊断与 PDB），`d3e7f88`（工程替换生命周期与压力回归）。
