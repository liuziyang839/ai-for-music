# 分层并行回归测试基础设施

本文档说明统一回归入口 `tests/run_regressions.py`（兼容旧入口 `tests/run_p1_regressions.py`）、套件与用例清单、私有工作区隔离、跨 worktree 实时锁 `tests/realtime_lock.py`、实时偶发失败自动判定 `tests/regression_flakiness.py` 以及前端构建内容哈希缓存 `scripts/ui-build-cache.ps1`。

---

## 1. 快速上手与命令行接口

### 构建推荐参数

在多通道（multi-worktree）并行开发环境中（8 物理核 / 16 线程处理器），建议将单通道构建并行度控制在 `-Jobs 4` 或 `-Jobs 5`（也可设置环境变量 `CMAKE_BUILD_PARALLEL_LEVEL`）：

```powershell
# 开发与完整回归所需的全部测试夹具与开关
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Jobs 4 -TestMidi -BuiltinTests -AnalysisTests -PitchTests -AraTests -StemTests
```

- 单通道独占机器：`-Jobs 8`；
- 两条开发通道并行：`-Jobs 4`–`5`；
- 三条通道同时构建或测试：`-Jobs 3`–`4`。

### 回归运行入口

```powershell
# 快速回归（45 个 P1 套件核心用例 + P2 stems 核心用例，共 46 个套件，目标 ≤ 20 分钟）
python tests/run_regressions.py --tier quick --jobs 3 --stage infra-quick

# 完整回归（与冻结 P1 串行清单 100% 一致的 45 个套件及全部默认用例，目标 ≤ 串行墙钟时间的 50%）
python tests/run_regressions.py --tier full --jobs 4 --stage infra-full

# 按套件过滤、跳过或指定外部便携版 / 发布版可执行文件
python tests/run_regressions.py --tier quick --only ara,fader,stems
python tests/run_regressions.py --tier full --skip sync_ui
python tests/run_regressions.py --tier quick --exe "E:\Portable\AIForMusic\AIForMusic.exe"

# 提供基线可执行文件，以在实时用例失败时自动执行“同构建 10 次 + 基线交替 10 次”判定
python tests/run_regressions.py --tier full --baseline-exe "E:\Baseline\AIForMusic.exe" --stage pre-merge

# 仅打印分层调度组与展开命令，不实际运行
python tests/run_regressions.py --tier full --list
python tests/run_regressions.py --tier quick --list

# 从同一可执行文件、同一分层的已接受前缀断点续跑
python tests/run_regressions.py --tier full --stage resumed --resume-from vst2 --prior-report .runtime/p1-infra-full-regressions.json
```

`tests/run_p1_regressions.py` 保留为向后兼容入口，直接转发至 `run_regressions.py`（默认 `--tier full`），并保留 `resume_prefix()` 供历史脚本与单元测试调用。

### 输出与证据路径

- 汇总报告固定写入 `.runtime/regressions-<tier>.json`（`regressions-quick.json` 或 `regressions-full.json`）；
- 传入 `--stage <name>` 时，同时保留原串行运行器的全部兼容路径：
  - `.runtime/p1-<stage>-regressions.json`
  - `.runtime/p1-<stage>-regression-<suite>.log`
  - `.runtime/p1-<stage>-<artifact>`（及对应 `.zip` 证据包）
- 每次运行的私有工作区日志、分片原始报告、合并报告与偶发判定证据完整归档于 `.runtime/regression-runs/<timestamp>-<id>/`。

---

## 2. 分层设计与并行隔离架构

### 2.1 `--tier full` 与 `--tier quick`

- **`--tier full`**：默认运行冻结自 `0cd6852` 的 **45 个 P1 套件**，机器可读基准保存在 `tests/fixtures/regressions-full.json`，并由 `tests/test_regression_infra.py` 逐套件、逐命令、逐用例强校验，不减少任何一个子用例，不放宽任何数值或延迟门槛。验收标准维持 **44 通过 + 1 待验证（本机无商业 ARA2 插件）+ 0 失败**（`accepted = true`）。此外可通过 `--only stems` 显式运行 P2 音轨分离完整集成套件。
- **`--tier quick`**：默认覆盖全部 **45 个 P1 套件 + P2 `stems` 音轨分离集成套件（共 46 个套件）**。对耗时较长的多用例套件通过 `--only` 选取代表核心链路的子集（涵盖宿主桥接、DSP/推理核心、撤销/持久化、隔离宿主、实时路径与真实插件待验证状态），单命令套件保持整套件运行，确保所有功能域在 20 分钟内完成回归。

### 2.2 `parallel` 与 `realtime` 分片调度

`tests/regression_suites.py` 中的 `REALTIME` 表精确标注了每个套件对系统调度与实时时钟敏感的子用例：

1. **细粒度分片（Case Sharding）**：对于同时包含确定性离线检查与实时计时检查的套件（如 `pitch_edit`、`analysis`、`fader`、`vca`、`midi_learn`、`mcu`、`builtin_dynamics`、`builtin_eq_meters`、`sampler_drums`、`stems`），调度器自动将其拆分为两个独立执行组：
   - `parallel` 组：所有非实时用例，在 `ThreadPoolExecutor(max_workers=jobs)` 中并发运行（`jobs` 默认取 `physical_jobs()`，即物理核心数的一半）；
   - `realtime` 组：仅含实时延迟、播放回调零超时、CPU 微基准或嵌套阶段重放用例。
2. **先排空并行队列、再串行执行实时组**：调度器必须等待当前运行的所有 `parallel` 工作线程全部退出后，才会依次获取全局 `RealtimeLock` 串行运行 `realtime` 组。运行实时组期间，本 runner 绝不启动任何其他并发宿主进程，避免 CPU/磁盘竞争污染毫秒级计时。
3. **分片报告无损合并（`merge_reports`）**：当同一套件的 `parallel` 与 `realtime` 组分片完成后，`run_regressions.py` 按套件原生容器路径（如 `cases`、`acceptance`、`stageB.acceptance`、`stageC.acceptance`、`stageA.cases`、`groups`）合并子用例结果、日志与 `.zip` 证据包，并校验用例集合无遗漏、无重复（`midi_learn` 与 `mcu` 共用 `midi-learn.json` 的 `stageA` / `stageB` 亦自动合并）。

### 2.3 私有工作区 `SuiteWorkspace` 与进程树清理

`tests/regression_worker.py` 为每一次套件组执行分配独立的短路径私有工作根目录 `.runtime/w/<6位hex>/`（规避 Windows Win32 `MAX_PATH = 260` 对深层 VST3 bundle 与分轨导出路径的限制），并在执行结束后将日志、原始分片报告及 `.zip` 证据归档至 `.runtime/regression-runs/<run>/<suite>/<group>/`：

- **源码与脚本快照**：按 `git ls-files` 复制受控源码、测试脚本与夹具数据；
- **只读共享联接**：`.tools`、`.deps`、`build`、`ui/node_modules` 通过目录联接（Windows Junction / POSIX symlink）指向工作区，避免重复编译和安装；
- **私有可变负载**：将 `--exe` 指定的可执行文件、DLL、`models/`、`ui/`、`inference/`、`licenses/` 独立复制到私有 `app/`、`models/`、`ui/dist/`（防止模型篡改完整性测试互相干扰，且结束后校验私有 `app/AIForMusic.exe` SHA-256 未被意外篡改）；
- **环境与设备隔离**：
  - 私有 `TEMP` / `TMP`（`<suite_root>/.runtime/temp`）与宿主 `--settings-dir` 隔离，TCP 控制端口由宿主动态分配写入私有 `.runtime/session.json`，无固定端口冲突；
  - 强制注入 `AFM_DISABLE_HARDWARE_MIDI=1`（确保非 `--test-inputs` 启动绝不打开实体声卡如 UR22C 或实体 MIDI 端口）、`PYTHONPATH=<suite_root>/.tools/python` 以及 `OPENBLAS_NUM_THREADS=1`、`OMP_NUM_THREADS=1`、`MKL_NUM_THREADS=1`（由外层 `--jobs` 统一管理 CPU 预算，防止多进程下 OpenBLAS 线程缓冲耗尽提交内存）；
- **Windows Job Object 进程树回收**：`ProcessTree` 使用带 `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` 的 Win32 Job Object 绑定子进程树，套件结束、超时或取消时只精准回收该套件派生的后代进程，绝不按进程名误杀全局 `AIForMusic.exe`。清理阶段先逐一移除目录联接（`rmdir`），确认联接全部解除后再移除短路径临时工作目录，绝不递归穿透源目录联接。

---

## 3. 跨 Worktree 实时全局锁 `realtime.lock`

`tests/realtime_lock.py` 提供仓库级互斥租约，默认路径通过 `git rev-parse --git-common-dir` 解析到主仓库共享目录：

`E:\Workplace\AI for music\AIForMusic-Dev\.runtime\locks\realtime.lock`（可通过 `AFM_REALTIME_LOCK_PATH` 覆盖）。

### 锁协议与崩溃恢复

1. **OS 级元数据守卫**：创建与清理锁文件前，先对旁路 `realtime.guard` 获取内核文件字节锁（Windows `msvcrt.locking` / POSIX `fcntl.flock`），进程崩溃由操作系统立即释放守卫锁。
2. **独占创建与身份防重用**：以 `open('x')` 独占创建 `realtime.lock`，写入 `lane`、`pid`、`processIdentity`（Win32 `GetProcessTimes` 进程创建时间戳 / Linux `/proc/<pid>/stat` starttime）、`hostname`、`token` 与 `createdAt`。即使操作系统复用了已退出进程的 PID，`processIdentity` 变化也会立即识别为陈旧锁并回收。
3. **跨通道格式兼容**：其他并行开发通道（如 `lane/smart-tempo` 或主工作区）若按通道规则仅写入 `{"lane": "...", "pid": 12345}`（不含 `processIdentity` / `token`）或纯文本 `<lane> <pid>`，`RealtimeLock` 会提取 PID 并检查 `process_identity(pid)`：只要该进程仍然存活就视为有效持有者并每 `poll=30s` 礼貌等待（直到 `timeout=7200s`），仅在该 PID 已退出或空损坏文件超过 30 秒时安全清理接管。
4. **嵌套子进程租约继承**：持有锁的父进程导出 `AFM_REALTIME_LOCK_PATH` 与 `AFM_REALTIME_LOCK_TOKEN`。被 `@realtime_suite(...)` 装饰的独立测试脚本（包括 `sampler_drums` 重放 `builtin_eq_meters` 等嵌套子进程）在同一存活父进程及匹配的 `token` 下自动标记 `inherited=True` 直接重入，退出时不提前删锁；独立手动运行单个测试脚本时则自动获取并释放全局锁。

---

## 4. 实时偶发失败自动判定器

当 `realtime` 组中的子用例失败时，`run_regressions.py` 在持有 `RealtimeLock` 期间自动调用 `tests/regression_flakiness.py`（严格执行 `builtin-continue.md` 既有规则，不修改任何阈值）：

1. **同构建连续重跑 10 次**：使用当前 `--exe` 对失败子用例单独重跑 10 次，逐轮保存退出码与原始测量数据至 `.runtime/regression-runs/<run>/<suite>/flakiness-<case>.json`。
2. **缺失基线显式标记（`需基线`）**：若未提供 `--baseline-exe`，完成同构建 10 次重跑后停止，分类标记为 **`需基线`**，保留原始失败退出码，**绝不在无基线对照时自动放行为偶发通过**。
3. **当前与基线交替重跑 10 轮（共 20 次）**：提供 `--baseline-exe` 时，按 `[current, baseline]` 顺序交替执行 10 轮，提取内部高精度延迟序列（`internalLatencyMs` / `latencySeriesMs`，按 `midi` / `fader` / `vca` 源严格分列，绝不用端到端输出跟随时间替代）。
4. **分布对比与三态结论**：
   - **`环境偶发`**：同构建 `10/10` 通过、交替轮当前构建 `10/10` 通过，且每个可比延迟指标满足 `|median_current - median_baseline| <= 1.0 ms` 且 `p95_current - p95_baseline <= 2.0 ms`。此时记录 `initialExitCode` 与 `acceptedAfterFlakinessReview = true`，套件记为通过，原始失败与全部 30 次复测报告完整保留。
   - **`回归`**：任意可比指标 `median_current - median_baseline > 1.0 ms` 或 `p95_current - p95_baseline > 2.0 ms`，或基线 `10/10` 通过而当前构建未达 `10/10` 通过。保持失败退出。
   - **`需基线`**：缺少可比延迟序列或当前中位数异常偏离超过 `-1.0 ms` 等不可比情形，保持失败并要求人工核查。

---

## 5. 前端构建内容哈希缓存 `scripts/ui-build-cache.ps1`

`scripts/build.ps1` 通过 `scripts/ui-build-cache.ps1` 判断是否需要执行 `npm run build`：

- **输入哈希（`Get-UiInputHash`）**：遍历 `ui/` 下除 `node_modules`、`dist`、`.git` 外的全部文件，将排序后的相对路径与文件内容 SHA-256 拼接再取总 SHA-256。修改文件内容、新增、删除或重命名任意源文件均会使输入哈希失效；仅改变文件时间戳（mtime）或 `node_modules` 内容不会误触发重编。
- **双端产物校验（`Test-UiBuildCache`）**：对比 `.runtime/build-ui-cache.json` 中记录的 `inputHash` 以及每个构建产物的 SHA-256，要求 `ui/dist/` 与已部署的 `app/ui/` 文件数量一致且逐文件 SHA-256 完全匹配才命中缓存跳过构建；若 `app/ui/` 被篡改、缺失文件或缓存 JSON 损坏，自动回退执行完整 UI 构建并清理替换 `app/ui/`。
- **联接友好**：当 `ui/node_modules` 已存在（例如 worktree 指向主工作区的目录联接）时，跳过 `npm ci`，直接使用现有依赖执行 `npm run build`，避免修改共享依赖目录。

---

## 6. 完整用例清单对照（45 个冻结 P1 套件 + 1 个 P2 扩展套件）

`--tier full` 默认运行序号 **1–45**（与 `0cd6852` 旧串行 `run_p1_regressions.py` 的 45 个套件及默认用例 100% 一致）；`--tier quick` 默认运行序号 **1–46**（额外包含 P2 `stems` 核心用例）。

| # | 套件名 | 入口脚本 / 命令 | `full` 用例集合（共 100% 保留） | `quick` 核心子集 | 调度分组（`full`） | 产物报告 |
|---|---|---|---|---|---|---|
| 1 | `ara` | `tests/test_ara.py` | `sdk`, `ordinary`, `reference_audio`, `reference_regions_history`, `reference_persistence`, `reference_render_edit_stress`, `production_ui`, `real_plugins` (8) | `sdk`, `ordinary`, `reference_audio`, `real_plugins` (4) | `parallel(8)` | `p1-ara-acceptance.json` |
| 2 | `pitch_engines` | `tests/test_pitch_engines.py` | `{a,e,u}-{90.0,110.0,147.0}-48000`, `a-110-44100`, `a-110-96000`, `a-110-vibrato-drift`, `a-115-equivalent-48000`, `u-115-equivalent-48000`, `a-115-equivalent-96000` × 3 引擎 × 2 共振峰开关 (15 语料 / 90 渲染) | `a-115-equivalent-48000` (1 语料 / 6 渲染) | `realtime(15)` | `p1-pitch-engine-acceptance.json` |
| 3 | `pitch_edit` | `tests/test_pitch_edit.py` | `detection_edits`, `quantization`, `modulation_formants`, `routing_consonants`, `time`, `rubberband_curves`, `host`, `cache_recovery`, `realtime`, `production_ui` (10) | `detection_edits`, `host` (2) | `parallel(9)` + `realtime(1)` | `p1-pitch-edit-acceptance.json` |
| 4 | `analysis` | `tests/test_analysis.py --stage all --require-reference` | `contracts`, `melody`, `rhythm`, `key`, `foundation`, `application`, `stretch`, `polyphony`, `poly_application`, `sensitivity`, `ui` (11) | `contracts`, `melody`, `poly_application` (3) | `parallel(10)` + `realtime(1)` | `p1-analysis-acceptance.json` |
| 5 | `polyphony_short` | `tests/test_polyphony_short.py` | 冻结留出集 `0`..`31` (32) | `0`, `8`, `16`, `24` (4) | `parallel(32)` | `p1-polyphony-short-acceptance.json` |
| 6 | `polyphony_short_metrics` | `unittest test_polyphony_short_metrics.py` | 全部 6 项独立评分反例单元测试 | 整套件 (6) | `parallel` | — |
| 7 | `basic_pitch_decoder` | `AFMBasicPitchTest.exe` | 原生 Basic Pitch 解码回归可执行夹具 | 整套件 | `parallel` | — |
| 8 | `isolation` | `tests/run_isolation_regressions.py` | `test_commands_v2.py`, `integration.py`, `test_sync_native.py`, `test_autosave_p0.py`, `test_presets.py` (5 套外部 VST3 隔离回归) | `integration.py` (1) | `parallel` | `isolation-phase1-product-regressions.json` |
| 9 | `sync` | `tests/test_sync_native.py` | 原生增量状态同步全套检查 | 整套件 | `parallel` | `sync-native-verification.json` |
| 10 | `commands` | `tests/test_commands_v2.py` | 命令协议 v2 全套检查 | 整套件 | `parallel` | `commands-v2.json` |
| 11 | `webhost` | `tests/test_webhost.py` | WebHost 桥接与消息帧计时验证 | 整套件 | `realtime` | `webhost-verification.json` |
| 12 | `fader` | `tests/test_fader_live.py` | `undo`, `realtime`, `automation`, `targets`, `benchmark` (5) | `undo`, `realtime` (2) | `parallel(2)` + `realtime(3)` | `fader-live.json` |
| 13 | `realtime_observation` | `tests/test_realtime_observation.py` | 确定性音频输出观测器回归 | 整套件 | `parallel` | — |
| 14 | `realtime_latency` | `tests/test_realtime_latency.py` | 宿主内部高精度延迟探针单元验证 | 整套件 | `parallel` | — |
| 15 | `fader_ui` | `node ui/tests/fader-live.mjs` | 前端 60 Hz 推子实时手势节流与背压测试 | 整套件 | `parallel` | — |
| 16 | `automation` | `tests/test_automation_modes.py` | `contract`, `off`, `read`, `touch`, `latch`, `write`, `loop`, `audio`, `vst3`, `vst2`, `in_process_vst3`, `in_process_vst2`, `quality`, `targets`, `restrictions`, `short`, `delayed_vst3`, `delayed_vst2`, `stop_vst3`, `stop_vst2`, `fixture_trigger` (21) | `contract`, `touch`, `audio` (3) | `realtime(21)` | `automation-modes.json` |
| 17 | `write_same_value` | `tests/test_write_same_value.py` | 相同参数值写入与撤销幂等验证 | 整套件 | `parallel` | — |
| 18 | `folders` | `tests/test_folders.py` | 轨道文件夹嵌套、编组与路由全套检查 | 整套件 | `parallel` | `folders.json` |
| 19 | `vca` | `tests/test_vca.py` | `nested`, `membership`, `modes`, `edges`, `positive`, `sends`, `positive_live`, `render_edges`, `realtime` (9) | `nested`, `membership`, `realtime` (3) | `parallel(7)` + `realtime(2)` | `vca.json` |
| 20 | `midi_learn` | `tests/test_midi_learn.py` | `guard`, `learn`, `resolution`, `pickup`, `focus_persistence`, `automation`, `plugins`, `recording`, `callback_direct`, `latency_contract`, `realtime` (11) | `guard`, `learn`, `callback_direct`, `latency_contract` (4) | `parallel(9)` + `realtime(2)` | `midi-learn.json` |
| 21 | `mcu` | `tests/test_mcu.py` | `templates`, `knob_template`, `controls_feedback`, `touch_automation`, `two_units`, `persistence_validation`, `meters`, `recording_restrictions`, `pending_shutdown` (9) | `templates`, `controls_feedback` (2) | `parallel(8)` + `realtime(1)` | `midi-learn.json` |
| 22 | `midi_tools` | `tests/test_midi_tools.py` | `quantize`, `scales`, `merge`, `tools`, `arp`, `mcp` (6) | `quantize`, `arp`, `mcp` (3) | `parallel(6)` | `midi-tools.json` |
| 23 | `builtin_dynamics` | `tests/test_builtin_dynamics.py` | `limiter`, `limiter_music`, `gate`, `saturation`, `wet_alignment`, `multiband`, `cpu`, `wrapper_cpu`, `latency_switches`, `host`, `automation`, `midi`, `mcp` (13) | `limiter`, `host`, `latency_switches` (3) | `parallel(10)` + `realtime(3)` | `p1-dynamics-acceptance.json` |
| 24 | `builtin_eq_meters` | `tests/test_builtin_eq_meters.py` | `eq`, `loudness`, `lra`, `true_peak`, `spectrum`, `host`, `automation`, `midi`, `realtime`, `wrapper_cpu`, `mcp`, `grouped_gestures`, `webview`, `dynamics_regression` (14) | `eq`, `host`, `realtime` (3) | `parallel(11)` + `realtime(3)` | `p1-eq-meters-acceptance.json` |
| 25 | `sampler_drums` | `tests/test_sampler_drums.py` | `root_pitch`, `loop_envelopes`, `voices_filters`, `live_waveform_controls`, `host_assets`, `uploads`, `slice_zones`, `drum_patterns_kits`, `outputs_sends`, `presets`, `legacy`, `realtime`, `wrapper_cpu`, `mcp`, `webview`, `production_ui`, `spectrum_fader`, `automation`, `midi`, `previous_stages` (20) | `root_pitch`, `host_assets`, `drum_patterns_kits`, `realtime` (4) | `parallel(16)` + `realtime(4)` | `p1-sampler-drums-acceptance.json` |
| 26 | `presets` | `tests/test_presets.py` | 用户与出厂预设保存/加载/收藏验证 | 整套件 | `parallel` | `presets-verification.json` |
| 27 | `basic` | `tests/test_isolation_phase1.py --only basic` | `basic` (1) | `basic` (1) | `parallel(1)` | `isolation-phase1-verification.json` |
| 28 | `vst2` | `tests/test_vst2.py --only ott,serum,preference,fixture` | `ott`, `serum`, `preference`, `fixture` (4) | `preference`, `fixture` (2) | `parallel(4)` | `vst2-verification.json` |
| 29 | `pdc` | `tests/test_pdc.py` | 7 组 `insert_*`、常规/编组/发送/侧链/多输出/MIDI/自动化/录音/渲染/冻结、7 组 `isolated_*` 及 15 组 `builtin_*` (共 46 项，仅允许既有 `dynamic` 与 `isolated_dynamic` 两项动态例外) | `insert_37`, `serial`, `renders`, `isolated_insert` (4) | `parallel(46)` | `pdc-verification.json` |
| 30 | `sync_store` | `node tests/test_sync_store.mjs` | 前端增量状态 reducer 纯函数验证 | 整套件 | `parallel` | — |
| 31 | `sync_ui` | `tests/test_sync_ui.py --synthetic` | 大型合成工程 UI 状态同步与帧率计时验证 | 整套件 | `realtime` | `sync-large-ui-verification.json` |
| 32 | `mcp` | `unittest discover -s ai -p test_*.py` | 全部 MCP 工具模型与协议单元测试（135 项） | 整套件 | `parallel` | — |
| 33 | `ui_ara` | `node ui/tests/ara.mjs` | ARA 前端状态与区域面板单测 | 整套件 | `parallel` | — |
| 34 | `ui_automation-modes` | `node ui/tests/automation-modes.mjs` | 自动化五模式前端交互单测 | 整套件 | `parallel` | — |
| 35 | `ui_builtin-dynamics` | `node ui/tests/builtin-dynamics.mjs` | 自带动态插件面板单测 | 整套件 | `parallel` | — |
| 36 | `ui_builtin-eq-meters` | `node ui/tests/builtin-eq-meters.mjs` | 频谱 EQ 与响度表面板单测 | 整套件 | `parallel` | — |
| 37 | `ui_device-kit` | `node ui/tests/device-kit.mjs` | 设备链与通用控件套件单测 | 整套件 | `parallel` | — |
| 38 | `ui_folders` | `node ui/tests/folders.mjs` | 文件夹轨道前端视图单测 | 整套件 | `parallel` | — |
| 39 | `ui_isolation` | `node ui/tests/isolation.mjs` | 插件隔离状态与故障恢复前端单测 | 整套件 | `parallel` | — |
| 40 | `ui_midi-controllers` | `node ui/tests/midi-controllers.mjs` | MCU / MIDI 控制器前端配置单测 | 整套件 | `parallel` | — |
| 41 | `ui_midi-mapping` | `node ui/tests/midi-mapping.mjs` | MIDI Learn 映射列表与焦点前端单测 | 整套件 | `parallel` | — |
| 42 | `ui_midi-tools` | `node ui/tests/midi-tools.mjs` | 量化/音阶/琶音器前端面板单测 | 整套件 | `parallel` | — |
| 43 | `ui_pitch-edit` | `node ui/tests/pitch-edit.mjs` | 人声音高编辑画布与曲线前端单测 | 整套件 | `parallel` | — |
| 44 | `ui_sampler-drums` | `node ui/tests/sampler-drums.mjs` | 采样器波形手势与鼓机垫前端单测 | 整套件 | `parallel` | — |
| 45 | `ui_vca` | `node ui/tests/vca.mjs` | VCA 编组推子前端单测 | 整套件 | `parallel` | — |
| 46 | `stems` *(P2 扩展)* | `tests/test_stems.py --separation --stage integration` | `folders_undo_reopen`, `fades_alignment`, `modes_mono_high`, `cancel_stale`, `pipeline_reference`, `tamper_mcp`, `fractional_alignment`, `progress_replacement`, `performance`, `ui` (10) | `folders_undo_reopen`, `fades_alignment`, `cancel_stale`, `tamper_mcp` (4) | `parallel(9)` + `realtime(1)` | `stems-integration.json` |

---

## 7. 实测墙钟时间对比

<!-- BENCHMARK_TABLE_START -->
实测可执行文件：`app/AIForMusic.exe`（SHA-256：`6169ebbc07a40a77614ac0d8fa33746e4bff348fde6dc3bef64194c7394aee2a`，构建参数：`-Jobs 4 -TestMidi -BuiltinTests -AnalysisTests -PitchTests -AraTests -StemTests`）。

| 运行层级 / 对照基准 | 套件范围 | 并发度 | 子套件累计耗时 `sum(seconds)` | 实测墙钟时间 `wallSeconds` | 结果统计 | 证据报告 |
|---|---|---:|---:|---:|---|---|
| 旧串行基线（历史完整 P1，`p1-scnet-stems`） | 45 套完整 P1（其中 38 套纯无头/Node 占 `1447.091 s`） | 1（串行） | `2705.934 s` | `2705.934 s`（45.10 分钟） | 44 通过 / 1 待验证 / 0 失败 | 主工作区 `.runtime/p1-scnet-stems-regressions.json` |
| 旧串行基线（历史完整 P1，`p1-ara-handles-midi-isolated`） | 45 套完整 P1（其中 38 套纯无头/Node 占 `1266.129 s`） | 1（串行） | `2493.770 s` | `2493.770 s`（41.56 分钟） | 44 通过 / 1 待验证 / 0 失败 | 主工作区 `.runtime/p1-ara-handles-midi-isolated-regressions.json` |
| **`--tier quick`（本机无头 + Node 全量）** | **44 / 46 套**（跳过受 `exebox` 隔离桌面限制的 `webhost`、`sync_ui`） | `--jobs 3` | `610.175 s`（并行组 `477.519 s` + 实时组 `132.656 s`） | **`379.109 s`（6.32 分钟，满足 ≤ 20 分钟）** | **43 通过 / 1 待验证（`ara`）/ 0 失败**（`accepted=true`） | `.runtime/p1-infra-quick-regressions.json` |
| **`--tier full`（38 套纯无头 / 原生 / Node 完整 P1）** | **38 / 45 套**（跳过含原生 WebView2 嵌入的 7 套） | `--jobs 4` | `1411.716 s`（并行组 `1041.372 s` + 实时组 `370.344 s`） | **`881.750 s`（14.70 分钟，相对同批累计耗时缩减 37.5%）** | **38 通过 / 0 待验证 / 0 失败**（`accepted=true`） | `.runtime/p1-infra-full-headless-regressions.json` |
| UI 构建内容哈希缓存（`scripts/build.ps1`） | 34 个生产前端产物（`ui/dist` ↔ `app/ui`） | `-Jobs 4` | — | 首次冷构建 `44.25 s` → 缓存命中 **`6.73 s`** | 输入与双端产物 SHA-256 逐文件匹配 | `.runtime/build-ui-cache.json` |

### `exebox` 隔离桌面下的原生 WebView2 限制说明（待在交互式 `WinSta0\Default` 桌面补跑）

在代理沙箱（`WinSta0\exebox-*` 隔离桌面 + 内置 `Administrator` 高完整性令牌）中调用 `CreateCoreWebView2EnvironmentWithOptions` 时，`WebView2Loader.dll` 会通过运行在 `WinSta0\Default` 桌面的 `explorer.exe` COM 代理启动 `msedgewebview2.exe`，导致 Win32 无法跨桌面挂载子窗口 `HWND`（无渲染器子进程连接）。因此以下嵌入原生 JUCE `WebBrowserComponent`（WebView2）的套件/子用例未在沙箱内放宽任何断言，保留原始门禁并在普通交互式 `WinSta0\Default` 终端下一键补跑完整 45 套 `--tier full`：

- **`--tier quick` 中受影响的套件（2 套）**：`webhost`、`sync_ui`（其余 44 套全部在 `exebox` 内实测通过/待验证）；
- **`--tier full` 中含原生 WebView2 子用例的套件（共 7 套 P1 + 1 套 P2 扩展）**：
  1. `webhost`（整套件）
  2. `sync_ui`（整套件）
  3. `ara`（仅 `production_ui` 子用例；其余 `sdk`、`ordinary`、`reference_audio`、`real_plugins` 已在 `quick` 验证）
  4. `pitch_edit`（仅 `production_ui` 子用例；核心 `detection_edits`、`host` 已验证）
  5. `analysis`（仅 `ui` 子用例；核心 `contracts`、`melody`、`poly_application` 已验证）
  6. `builtin_eq_meters`（仅 `webview` 子用例；核心 `eq`、`host`、`realtime` 已验证）
  7. `sampler_drums`（`webview`、`production_ui`、`spectrum_fader` 及重放 `builtin_eq_meters` 的 `previous_stages`；核心 `root_pitch`、`host_assets`、`drum_patterns_kits`、`realtime` 已验证）
  8. `stems` *(P2 扩展)*（仅 `ui` 子用例；核心 `folders_undo_reopen`、`fades_alignment`、`cancel_stale`、`tamper_mcp` 已验证）
<!-- BENCHMARK_TABLE_END -->
