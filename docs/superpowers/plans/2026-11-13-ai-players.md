# AI 演奏员实施计划

目标是在原生乐器轨上提供可联动、可撤销、可转换为普通 MIDI 的鼓手、贝斯和键盘片段。

架构沿用 Harmony 的片段元数据与原生 MIDI 序列。独立 C++ 规则引擎接收不可变的小节、和弦、段落和律动输入，在工作线程生成。宿主按小节比较依赖，仅替换失效小节的音符。界面复用 device.css 与 kit 组件，新编辑器放在独立文件中。

技术栈为 C++20、JUCE、Tracktion、React、TypeScript、Python 和现有 MCP SDK。

## A 引擎与三种演奏员

- [x] 新建 `src/AiPlayerEngine.h`、`src/AiPlayerEngine.cpp`，提供八种风格、固定整数散列、网格与摇摆、单调复杂度、能量力度、段末填充、贝斯和弦约束、键盘声部进行和音区约束。
- [x] 新建 `tests/AiPlayersTest.cpp`，通过逐行 JSON 调用同一个原生生成器，返回逐音符结果与工作线程计时。
- [x] 在 `CMakeLists.txt` 和 `scripts/build.ps1` 增加生成器夹具目标及 `-PlayersTests` 开关。
- [x] 新建 `tests/test_ai_players.py`，`--stage A` 检验 100 组重复生成与换种子、全部八种风格的鼓手指标、贝斯强拍及跟随、键盘和弦音与声部移动、边界拍号、音区与 8 小节 50 ms 门槛。报告保留在 `.runtime/ai-players.json`。
- [x] 运行 `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI -PlayersTests`，再运行 `python tests/test_ai_players.py --stage A`。通过后执行 `git diff --check` 并提交 A。

## B 片段、跟随与界面

- [x] 新建 `src/AiPlayers.h`、`src/AiPlayers.cpp`，注册 `players.create/set/regenerate/convert/list/generate`。校验完整参数后修改工程，默认创建鼓机加合成套件、FourOsc 贝斯或键盘。
- [x] 在 `src/Session.*`、`src/Commands.cpp`、`src/StateSync.cpp`、`src/Snapshot.cpp` 接入生命周期、命令事务和快照。工作线程仅接收值对象，原生树变更在消息线程发布。
- [x] 使用 `Harmony` 的和弦音与 `project.key`，为已应用的和声音频分析保留检测来源。默认进行按工程调式生成。使用 SongMap 段落提高副歌能量并在段末安排填充。
- [x] 使用 `Groove` 的模板与 MIDI／音频捕捉流程跟随参考轨，贝斯可读取鼓手或普通鼓 MIDI 的底鼓起音。依赖变更、移动、裁剪、拆分、复制、版本切换和撤销重做进入刷新流程。
- [x] 二维板采用 begin/update/end/cancel 手势，播放中更新生成音符，一次拖动形成一个撤销项。保存、工程切换和结束手势保持状态一致。
- [x] 新建 `ui/src/components/AiPlayers.tsx` 与独立 CSS，通过 `App.tsx`、`Arranger.tsx` 和 `store.ts` 追加入口、片段纹理和底部编辑器。受保护的组件保持原文件内容。
- [x] `tests/test_ai_players.py --stage B` 检查增量更新、转换一致、参数手势、撤销重做、保存重开、冻结、分轨、复制和播放中拖动。`ui/tests/ai-players.mjs` 检查实际组件与手势队列。
- [x] 运行 B 专项、UI 构建及全部 UI 测试，通过后执行 `git diff --check` 并提交 B（`2c1f783`）。

## C MCP、试听与回归

- [x] 在 `ai/mcp_server.py` 与 `ai/tool_models.py` 注册和界面相同的参数与五个必需工具，并提供生成到所选片段的命令。新建工具单测并同步 `ai/README.md`、`docs/bridge-protocol.md`、`DEVELOPMENT.md` 和 README。
- [x] 用实际宿主音源为八种风格的三种声部各渲染 8 小节 WAV，保存于 `.runtime/ai-players-demos/`，记录帧数、峰值、哈希和音符。
- [ ] 运行 `python tests/test_ai_players.py --stage C`、完整 MCP、UI、音轨分离专项和 `python tests/run_p1_regressions.py --stage ai-players --fail-fast`。完整 P1 接受条件为 44 通过、真实 ARA2 1 待验证、0 失败，加上新增 UI 套件。
- [ ] 实时偶发断言遵守 builtin-continue 中的十次复跑及独立 HEAD 十次交替对照，保留原失败和全部分布。
- [ ] 最后用两个测试注入开关关闭的 Release 重新构建，并核验生产入口、MIDI 隔离和生产资源。清理仅限本任务进程与临时工程，证据目录保留。
- [x] 阶段 C 代码、24 段试听示例与文档完成并经 `git diff --check` 后提交；合并测试基础设施与 Smart Tempo 后统一执行默认 Release 构建与回归收尾。

每个阶段在正式验收前完成开发测试与修正。正式阶段门槛失败即停止后续阶段与提交，按实际证据报告。

## 执行记录

A 门槛 8/8，通过后提交 `0cd6852`。B 修复 XML 属性类型恢复、同拍音符排序与冻结片段 ID 序列化后提交 `2c1f783`（受保护界面差异为 0）。C 完成 6 项 MCP 工具（138/138 单测及实机桥接通过）与 24 段 8 小节 WAV 试听示例（`.runtime/ai-players-demos/`），`--stage C --skip-webview` 21/21 组通过；隔离桌面（`WinSta0\exebox-*`）下的嵌入 WebView2 窗口检查保留默认门槛供交互桌面复核。报告为 `.runtime/ai-players.json`。
