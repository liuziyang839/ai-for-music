# 音轨分离提速与降内存实施计划

## 第五轮：revision 根因与剩余验收（当前执行）

沿用 writing-plans、executing-plans、verification-before-completion，在当前会话执行。
保留全部未提交实现，通过所有门槛后按逻辑提交。新证据放在 `.runtime/stem-final5/`。

- [x] 在 `tests/stem_performance_gate.py` 增加 `revision` 阶段，实际运行短分离任务，
  记录每次状态读取的工程 revision、进度、自动保存和撤销栈，跨最终发布保留旧 revision
  请求的响应。核对 `src/StemSeparation.cpp`、`src/Jobs.cpp`、`src/StateSync.cpp`、
  `src/Session.cpp` 的 revision 更新路径，确定测试或产品根因。
- [x] 回归中分离运行期间完成推子、VCA、宏各 200 次完整实时手势和 200 次普通编辑，
  每步校验 revision 增量，最终逐步撤销用户动作和唯一的 `stems.separate` 发布动作。
  若运行期出现额外 revision 或撤销步骤，修复产品后验证。
- [x] 若证实最终发布使旧测试 revision 失效，将内部时钟的 VCA 输入长度改为与推子
  相同的四分钟，保留两轮各十组、每组 120 更新、原节奏、全部原始记录及原延迟门槛。
  每组持久保存任务和 revision 诊断，结束后验证只有一次最终发布的 revision 增量。
- [x] `python tests/stem_performance_gate.py --stage latency --evidence-directory .runtime/stem-final5`。
- [ ] `python tests/run_p1_regressions.py --stage stem-final5 --fail-fast`，要求
  44 通过、1 待验证、0 失败。
- [ ] 从已保留冻结归档恢复专项所需语料并核验 CRC/SHA-256，运行
  `python tests/test_stem_integration.py --evidence-directory .runtime/stem-final5 --report .runtime/stem-final5/integration.json`。
- [ ] `python tests/stem_performance_gate.py --stage four-minutes --evidence-directory .runtime/stem-final5`。
- [ ] `scripts/build.ps1 -SkipUI` 构建默认发布，运行 `--stage release-isolation`，检查
  应用和 SCNet 对象的全部注入标记缺失、两个开关 OFF，再运行短任务和发布观测入口冒烟。
  完整 P1 需要受控 MIDI 注入，先在同一测试候选上完成全部专项，再恢复默认发布。
- [ ] 更新中文报告、DEVELOPMENT 和结果文件，核对 UI 源码哈希、默认发布入口和进程，
  归档并核验新波形后清理自有临时数据。运行 `git diff --check`，重新检查全部结果后提交。

性能、质量、50 轮资源和回退沿用用户已接受结果，只有受本轮修改影响时复验。
当前 `.runtime/stem-final4/` 整个目录缺失，已向用户询问证据归档位置，
`.runtime/codex-briefs/stems-perf5.result.md` 和原中文文档已保留。
实际验收不通过即停止后续验收和提交，诊断阶段的预期旧 revision 拒绝单独记录。

原两分钟 VCA 诊断在第二轮第九组第 2192 次更新复现相同报错。
任务已成功发布，工程 revision 从 16 变为 17，撤销栈顶部为 `stems.separate`。
短任务 108 次观测中运行期工程 revision 固定，自动保存和独立同步版本变化均不影响它。
2000 个并发操作请求全部成功，工程只有 800 个用户提交和一个发布的增量。
逐项检查全部 648 个保留用户撤销项与唯一发布项。既有 Tracktion 容量机制淘汰最早 152 项。
首次新回归错误地要求保留全部 800 项，误报和源码预算证据保留，已修正容量假设。

**第五轮停止记录**

内部时钟阶段 528.156 秒通过，4800 条记录完整，40 组的最大中位数为 6.05365 ms，
最大 p95 为 9.678 ms，两个负载任务的回调超时与捕获溢出均为零。
P1 执行 2227.578 秒后在 VST2 的 `slow` 故障用例退出 1。
已完成 28 组，26 通过、真实 ARA2 1 待验证、VST2 1 失败，剩余 17 组未运行。
失败断言位于 `tests/test_isolation_phase1.py:262`，持续录音的帧计数未满足
`frames > start + 48000`。失败工程中的正式 `test-inputs.json` 缺失，两个临时指标文件
分别保存 214080、218880 帧；起始帧数没有保存，根因保持待定位。
按用户要求停止后续分离专项、四分钟专项、默认发布构建与注入排除验收。
提交数量为零，HEAD 保持 `134ff25`。后续只做证据归档、报告与本轮临时数据清理。
360 个本轮 P1 目录的 20495 个文件已归档，CRC 和逐文件 SHA-256 全部核验。
清理前核对全部绝对路径、文件数、字节数与重解析点，362 个自有临时目标共
13384360508 B 已全部删除，剩余零项。受保护 UI 哈希一致，全部测试进程已退出。

## 第四轮：50 轮资源判定与最终验收（历史）

用户已明确继续当前工作区并在全部通过后按逻辑提交；直接执行，不使用 computer use，
不 push、不改写历史、不更新便携版，保留前三轮证据。新证据放在 `.runtime/stem-final4/`。

- [x] `tests/SCNetInferenceTest.cpp` 将 `resourceCycles` 上限从 8 改为 50，
  每轮销毁后持久保存句柄与 DXGI 快照，便于审查长时间运行的进度。
- [x] `tests/stem_performance_gate.py` 请求连续 50 轮并要求恰好 50 条记录，
  判定末 20 轮恒定或 `max(handles[30:]) <= max(handles[:30])`；每轮 CPU 完成和销毁后的本地、
  非本地显存均等于第一轮初始化前的值。单独验证不足 50 轮、持续增长及显存未归还会失败。
- [x] 重建原生探针；核对测试应用注入字符串和 UI 源码哈希，恢复冻结语料与临时评分环境。
- [x] `--stage oom`：两档六项完整 WAV 与 CPU 逐字节比较、四组各 50 轮资源、
  工作进程退出、生产分离界面持续提示“已改用 CPU”。
- [x] 同一测试候选运行 `--stage performance`（停止/播放两档各三次取最大值）。
- [x] 同一测试候选运行 `--stage numerical`、`--stage fallback`，门槛保持原值。
- [ ] `--stage latency`：VCA 第二轮第九组更新发生修订号冲突，已停止。
- [ ] `--stage four-minutes`：未运行。
- [ ] `python tests/test_stem_integration.py --evidence-directory .runtime/stem-final4 --report .runtime/stem-final4/integration.json`。
- [ ] `python tests/run_p1_regressions.py --stage stem-final4 --fail-fast`，要求
  44 通过、1 真实 ARA2 待验证、0 失败。
- [ ] `scripts/build.ps1 -SkipUI` 恢复默认发布；`--stage release-isolation` 检查
  应用与 SCNet 对象 ASCII/UTF-16 注入标记均缺失，测试开关均 OFF；短完整任务冒烟。
- [ ] 更新 `docs/stem-performance-attempt.md`、`DEVELOPMENT.md` 和中文结果：
  新旧性能/工作集/显存、回退、质量、测试、提交和未验证部分。
- [ ] 归档并核验新波形、测试/发布候选和源码；核对受保护 UI，清理本轮进程与临时数据；
  重新读取全部验收结果并运行 `git diff --check`，全部通过后按逻辑提交。

任何实际验收失败立即停止后续验收及提交，报告原始数据。50 轮中若持续增长，
保存完整生命周期记录用于定位；不将三轮上下 ±1 的样本认定为泄漏。

**本轮停止：** `latency` 在 398.782 秒后退出码 1，VCA 第二轮第九组的
`parameter.live` 更新报 `Project changed; read state again`。推子两轮和 VCA 前十八组
已完成延迟均达标，但 VCA 两轮未完成，不能放行。未保存当时工程修订号及任务状态，
修订号变化的具体操作尚未确认；没有修改测量窗口或重试。
四组 50 轮资源、六项完整文件 CPU 对照、实际界面提示、十二次完整性能、十段质量和旧四项回退通过。
后续完整 P1、分离专项、四分钟专项、默认发布构建及注入排除检查均未继续，未提交。
中文报告、测试候选和 48 份新波形已留档并核验。原生进程为零，84 个 UI 源文件未变，
34 个当前部署资源哈希一致。自动审批审查拒绝本轮临时数据删除（`blocked by policy`），
十个入口共 1,801,969,705 B 仍保留，清单为 `.runtime/stem-final4/cleanup-plan.json`。

## 第三轮：注入接线与完整验收（历史）

使用 writing-plans / executing-plans / verification-before-completion，在现有功能分支直接执行；
原有未提交实现和历史失败证据全部保留。用户已授权通过后提交，无需另行选择执行方式。

### 1. 独立测试开关

修改 `CMakeLists.txt`、`scripts/build.ps1`、`src/SCNetInference.cpp`：

```cmake
option(AFM_ENABLE_STEM_TESTS "Enable guarded SCNet allocation failure injection" OFF)
set_property(SOURCE src/SCNetInference.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,AIForMusic>:AFM_STEMS_TESTS=$<BOOL:${AFM_ENABLE_STEM_TESTS}>>")
```

`-StemTests` 显式设置该选项；SCNet 仅用 `#if AFM_STEMS_TESTS` 保护注入。
原生探针保留 `AFM_STEMS_TESTS=1`。发布构建不开启 `-StemTests`。

- [x] 修复独立开关和构建参数。
- [x] 测试应用中检查 `AFM_STEMS_TEST_GPU_OOM`、注入错误字符串存在。
- [ ] 默认发布应用和 SCNet 对象文件检查上述 ASCII / UTF-16 字符串全部缺失，保留哈希及构建命令证据。

### 2. 显存失败与资源验收

修改 `tests/SCNetInferenceTest.cpp`，增加 DXGI/句柄快照及同进程三轮模型生命周期。
修改 `tests/stem_performance_gate.py` 的 `oom` 阶段：

- [x] 两档纯 CPU 完整 12 秒任务作为逐文件基准。
- [x] 两档分别模拟初始化、首段、第二段分配失败，要求 CPU 完整 WAV 字节一致、GPU 后续段全任务重启。
- [ ] 验证工作进程全部退出；同进程三轮资源探针要求回退后及析构后本地/非本地显存均为零，预热后句柄稳定。
- [ ] 生产界面工作流验证持续显示“已改用 CPU”。

命令：`python tests/stem_performance_gate.py --stage oom --evidence-directory .runtime/stem-final`。
历史失败位于 `.runtime/stem-finish/oom-gate.json`，不覆盖。

### 3. 同一候选完整验收

- [ ] `--stage performance`：两档、停止/播放各独立三次，取耗时/峰值最大值，原门槛不变。
- [ ] `--stage numerical`：十段冻结素材，对照独立官方输出、SDR、CPU/GPU、对齐。
- [ ] `--stage fallback`：旧四项回退回归。
- [ ] `--stage latency`：推子/VCA 两轮各十组，每组 120 更新，原内部 QPC 绝对门槛。
- [ ] `--stage four-minutes`：两档停止/播放各一次四分钟完整任务。
- [ ] `python tests/test_stem_integration.py --evidence-directory .runtime/stem-final --report .runtime/stem-final/integration.json`：完整十组专项。
- [ ] `python tests/run_p1_regressions.py --stage stem-final --fail-fast`：44 通过 + 1 真实 ARA2 待验证 + 0 失败。

### 4. 文档、发布与收尾

- [x] `docs/stem-separation.md` 说明 GPU 显存约 1.7 / 4.9 GiB、显存不足自动 CPU，无显存上限选项。
- [ ] 默认发布构建、注入排除证据及短任务冒烟。
- [ ] 更新中文报告、性能表、质量、未验证项；核对受保护 UI 哈希。
- [ ] 归档新波形、候选构建、源码与失败证据；只删除已核验位于仓库内的本轮临时目录，清理自己的进程。
- [ ] 重新读取最终验收 JSON、`git diff --check` 后，按运行库/原生流水线/界面与测试文档的逻辑提交。

任何验收门槛失败立即停止后续验收与提交，记录实际数据并清理。

**本轮停止：** `oom` 运行 308.766 秒后，因高质量初始化资源探针的销毁后句柄
218/217/218 未满足稳定断言而失败。六项完整输出字节对照及工作进程退出已通过；
三个已运行资源探针的所有回退后/析构后 DXGI 本地和非本地用量均为零。
没有进一步运行高质量第二段资源、生产 UI 或后续完整验收，没有放宽断言或重试放行。
发布版默认关闭开关已接入源码，实际发布二进制排除证据尚未生成。无新增提交。
候选构建、源码和输出已归档并核验 CRC/SHA-256。自动审批审查两次拒绝临时数据
删除（`blocked by policy`），九个入口共 1,352,286,107 B 仍保留；没有绕过拒绝。

## 线程边界与显存回退收尾

本次使用 executing-plans 技能在当前会话执行。保留上一轮全部未提交改动和失败证据，全部验收通过后再按逻辑提交。

- [x] 在 `src/StemSeparation.cpp` 给走带策略加修订号，在 `src/StemWorker.cpp` 记录每段实际采用的策略、线程数、优先级及宿主发布时间。通过 `src/Jobs.cpp` 暴露当前段和持久记录，消除进度文本与分段状态的异步判定。
- [x] 在 `src/SCNetInference.cpp` 让 GPU 和 CPU 会话都采用请求的线程数。会话重建失败沿用 GPU 自动回退。`tests/stem_performance_gate.py --stage policies` 验证两条路径各连续十轮开始播放、停止、开始录音、停止，每次严格校验内部记录的下一分段号。
- [ ] 在原生测试构建加入受控 `E_OUTOFMEMORY` 注入，覆盖 GPU 初始化、第一段和后续段。后续段回退时清空 GPU 累加与临时输出，从头用 CPU 生成完整任务。两档都逐文件字节比较纯 CPU，分离对话框持续显示“已改用 CPU”。
- [x] 用 `tests/SCNetInferenceTest.cpp` 的 DXGI 采样复测显存并评估低显存设置。记录固定输入形状和 DirectML 分配器选项的限制，只有性能、内存和质量均达标的配置可进入最终构建。
- [ ] 同一最终构建依次执行线程策略、显存回退、三次两档停止及播放性能、质量对照、推子/VCA 内部时钟、四分钟任务、完整分离专项和完整 P1。P1 要求 44 通过、1 真实 ARA2 待验证、0 失败。任一最终验收失败即停止并报告。
- [ ] 更新中文结果、性能/内存/显存表、质量和未验证项，清理本次进程与临时目录，核对构建和源码后按逻辑提交。

本次在 `oom` 首项停止。测试宏接入有误，CMake 只向 `MidiMapping.cpp` 传递
`AFM_ENABLE_MIDI_TESTS`，SCNet 的注入分支被编译掉。两段完整任务继续使用 GPU，
CPU 回退断言失败。全部原始证据保存在 `.runtime/stem-finish/`，后续验收和提交均停止。
中文报告、候选与输出归档已完成。九个临时目录或文件入口已清理，共 1,210,202,573 B，
结束时原生应用和探针进程计数为零。

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. 本会话直接执行，先测量再确定实现；用户要求所有门槛通过后才提交。

**Goal:** 在相同一分钟完整任务和质量测试条件下达到快速 40/90 s、1 GiB，高质量 120/240 s、2 GiB（停止/播放），播放回调超时为零。

**Architecture:** 保留固定权重、11 秒窗口、75% 重叠、反射上下文、全片段归一化、对称重采样和原工程事务。先独立测量 ORT CPU 设置及本机 GTX 1060 的 DirectML，再选择有数据支持的执行路径；将文件读取、重叠累加和写出改为有界流水线，走带状态通过任务目录的控制文件在分段边界生效。

**Tech Stack:** C++20、JUCE、ORT 1.23.2、React/TypeScript、Python 本地测试；全部依赖及临时数据限当前仓库。

---

**上一轮停止记录：** 最后候选 `0692cc90...` 的完整一分钟高质量停止播放测试测得 71.010 s、
2.155407 GiB，超过 2 GiB。按用户要求停止，不提交；播放中最终复验、负载内部时钟、
四分钟峰值和完整 P1 未继续。质量、官方参考、回退和四次策略边界通过，早期较低内存
结果保留但不用于放行。详见 `docs/stem-performance-attempt.md`。以下未勾选项保持未完成。

### Task 1: 固定证据与性能探索（先于生产代码）

### 续做验收计划

- [x] 在 `.runtime/stem-memory/` 保留本轮证据，核验旧构建与冻结素材，按阶段采集工作集、提交量、DXGI 本地/非本地显存以及应用缓冲字节数。
- [x] 检查固定 ORT 1.23.0 DirectML 分配器源码，先用原生探针定位峰值，再调整 `src/SCNetInference.cpp` 的会话/推理内存策略。保留模型、窗口及数值算法。
- [x] 在 `tests/stem_performance_gate.py` 增加独立进程重复测量，完整一分钟高质量至少三次，以最大 `PeakWorkingSetSize` 判断，门槛和全部失败证据保留。
- [ ] 在同一候选构建补完停止/播放两档、分离负载下推子/VCA 内部时钟、四分钟任务、质量/回退/策略和 `tests/test_stem_integration.py` 全专项。
- [ ] 构建 UI 时覆盖 `app/ui` 当前文件，列出残留哈希资源交由 Claude 清理。完整 P1 必须为 44 通过、1 真实 ARA2 待验证、0 失败。
- [ ] 全部通过后更新中文总结与构成分析，清理本轮进程和临时目录，分逻辑提交。验收未通过则停止且不提交。

**本轮停止记录**

候选 `d468d5b7...` 的十二次完整一分钟任务通过，快速停止/播放最大耗时
36.180/35.934 s，高质量 74.537/74.385 s，全轮最大峰值为 0.742279/1.442795 GiB。
数值质量和四项回退通过。随后线程策略复验在第 0 段观测处报 `Missed next boundary`，
观察到的状态已经完成 1 段，CPU 7 线程、普通优先级。根因尚未定位。
按要求停止后续验收，未提交，开发入口保留候选。内部时钟、四分钟任务、完整专项
和完整 P1 保持未完成，旧通过记录不计作本轮结果。

**Files:** `.runtime/stem-opt/`（本轮证据/临时依赖）、`tests/SCNetInferenceTest.cpp`（后续原生探针）。

- [x] 确认 HEAD、工作区、设备隔离和旧报告；记录 CPU、内存和显卡。
- [ ] 从 `.runtime/scnet-evidence/synthetic-and-inference-evidence.zip` 恢复相同的输入与独立官方输出，核验归档 CRC 和输入 SHA-256；保留旧结果不覆盖。
- [ ] 独立进程测试 CPU 2/7 线程、EXTENDED/ALL、arena/pattern 开关、spinning/affinity；记录加载、每段推理和进程峰值。
- [ ] 使用固定版本官方 ORT DirectML 包探索可用性、性能、峰值与相对 CPU 数值。读包内许可证，记录各 DLL 字节与 SHA-256。
- [ ] 根据数据选设置；若没有能达到门槛的可行路径，停止并报告，保持不提交。

### Task 2: 原生会话与分段执行策略

**Files:** `src/SCNetInference.h`、`src/SCNetInference.cpp`、`src/StemSeparation.cpp`、`src/Commands.h`（必要的数据字段）、`src/AnalysisWorker.cpp`、`src/Jobs.cpp`（以实际文件位置为准）。

- [ ] 以 Task 1 的设置实现单会话资源管理。停止时使用最多物理核数减一；播放/录音使用实测安全线程数和低进程优先级。控制文件只在下一段读取；旧会话先销毁再重建，避免双份内存。
- [ ] 若 GPU 达到质量和性能门槛，独立目录装载 DML 运行库，先检查硬件与完整性，初始化或执行失败自动销毁 GPU 会话并在同段重试 CPU，保持累加不重复。
- [ ] 原生探针输出执行提供程序、线程数、设置和时序；用相同输入逐段对比 CPU/官方/GPU，CPU-GPU 的 SDR 差严格小于 0.1 dB。

### Task 3: 有界文件流水线

**Files:** `src/StemWorker.cpp`、`src/StemWorker.h`，必要时新增职责单一的重采样/环形累加实现文件。

- [ ] 用两遍流式读取得到原算法的全片段均值和样本标准差；保留相同归一化数学含义。
- [ ] 每次只读取当前窗口所需反射上下文；重采样按绝对样本位置选择原来的 128 抽头相位滤波器，保持对齐。
- [ ] 以覆盖窗口长度的 double 环形累加和权重缓存处理重叠；某段结束后将不会再改变的前缀流式写入临时分轨文件。
- [ ] 按有界块流式执行回采样、原音频残差重建、伴奏组合和浮点 WAV 写出；任务失败/取消沿用整个临时目录清理。
- [ ] 检查一分钟与四分钟的峰值，以及裁剪、单声道 96 kHz、分数起点、增益/淡入淡出、撤销/重做/重开。

### Task 4: 分离对话框与分发

**Files:** `ui/src/components/StemSeparation.tsx`、`ui/src/components/stem-separation.css`、`tests/stem_separation_ui_harness.ts`；引入 DML 时更新 `models/manifest.json`、`scripts/fetch-inference.ps1`、`CMakeLists.txt`、`THIRD_PARTY_NOTICES.md` 和对应第三方许可证。

- [ ] 仅修改分离对话框的 UI；显示实际 CPU/GPU、使用本机完整任务实测的默认估时，并用已完成分段的速度更新剩余时间。
- [ ] 增加对线程切换、CPU 回退、取消/清理与估时的必要行为验证；运行已有 UI 套件并构建/暂存资源。

### Task 5: 最终门槛与提交条件

**Files:** `tests/test_stem_integration.py`、本轮专项测试、`docs/stem-separation.md`、`DEVELOPMENT.md`、`.runtime/codex-briefs/stem-performance.result.md`。

- [ ] 在相同 48 kHz 一分钟输入、完整准备/推理/重采样/落盘/工程发布口径下分别测停止和持续播放两种模式、两档质量；播放时保持原 80 次无关编辑，回调超时/捕获溢出为 0。
- [ ] 对十段冻结素材重跑原生输出、独立官方参考比较与 SDR 评分；所有原质量、重建与对齐门槛不变。
- [ ] 在分离负载下验证推子和 VCA 内部时钟门槛，复验走带切换在下一段生效。
- [ ] 使用同一构建运行 `python tests/run_p1_regressions.py --stage stem-performance`，要求 44 通过、1 真实 ARA2 待验证、0 失败，外加音轨分离专项。
- [ ] 保留全部失败和最终数据；清理本轮进程与已核验归属的临时目录。恢复默认发布构建并冒烟。
- [ ] 只有全部门槛通过才 `git add` 本轮文件并提交；任一门槛未达则保留可审阅修改，不提交，中文报告实际数据和未验证项。
