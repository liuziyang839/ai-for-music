# VST2 slow 与音轨分离收尾计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. 当前会话直接执行；用户已授权所有门槛通过后按逻辑提交。

**Goal:** 定位并修复 VST2 slow 录音帧数失败，完成 44 passed / 1 pending / 0 failed 及分离发布验收。

**Architecture:** 先以未修改断言的同一测试对独立 worktree 的 134ff25 Release 与原候选进行十对交替测量。保留原始指标读取、故障状态和录音波形，依据证据选择最小修复；不改变通过门槛。测试代码修复不重建候选产品，未受影响的已通过阶段沿用用户接受的证据。

**Tech Stack:** C++20 / JUCE / Ninja / MSVC，Python 托管设备回归，DirectML。

---

### 1. 固定候选与基线

- [x] `.runtime/stem-final6/` 保存工作区、候选哈希、UI 源码哈希和初始目录；初始工具盘点无原生测试进程，最后另存进程审计。
- [x] `git worktree add --detach .runtime/stem-slow-baseline-src 134ff25`；使用相同固定依赖、独立 build 目录配置 Release，`AFM_ENABLE_MIDI_TESTS=OFF`。不运行旧暂存脚本、不改变当前 app。
- [x] `tests/test_isolation_phase1.py` 的 `faults(exe, fixture, progress=None, only=None)` 仅增加按故障名选择的能力：循环首行 `if only is not None and label not in only: continue`。原 slow 时序和断言保持原样。
- [x] 诊断脚本依次 baseline、candidate，各 10 次，调用 `faults(..., only={'slow'})`；逐次持久保存指标读取（包括读取失败）、原始起点/终点、分类和波形。禁止同时运行推理或其他音频测试。

### 2. 依据证据修复

- [x] 比较失败率、实际录音和指标发布路径；结合 `tests/RecordingTestDevice.cpp` 与 JUCE TemporaryFile 实现确定根因。
- [x] 文件替换竞态使 `Bridge.metrics()` 返回空字典，原断言将其当成零帧。基线 9/10、候选 10/10；基线失败起点 142080，读取报 PermissionError，随后为 218880 帧，实际增加 76800 帧。新增确定性回归旧逻辑失败四项、新逻辑三测试通过，只等待可读快照，停滞计数立即交给原断言失败。
- [x] 修复后相同十对全部通过，最小增量 72000 帧；受控独占读取冲突在两构建各一次通过。完整 VST2 组通过。全部证据保留，未修改产品源码。

### 3. 完成剩余 P1

- [x] `tests/run_p1_regressions.py` 增加 `--resume-from` 和 `--prior-report`，只继承同 exe 哈希且已通过/待验证的前缀；从 `vst2` 开始运行全部剩余组，旧失败不能继承为通过。四项反例校验通过。
- [x] `python tests/run_p1_regressions.py --stage stem-final6 --fail-fast --resume-from vst2 --prior-report .runtime/p1-stem-final5-regressions.json`；548.813 秒完成 18 组，最终 44 passed / 1 pending / 0 failed。原有两项 PDC 动态例外保留，46 项齐全。

### 4. 默认发布、专项与四分钟

- [x] 保存测试候选后 `scripts/build.ps1 -SkipUI`，运行 `python tests/stem_performance_gate.py --stage release-isolation --evidence-directory .runtime/stem-final6`，确认应用和 SCNet 对象注入标记均缺失、两个测试开关 OFF。默认发布 SHA-256 为 `ea89fd075d7ef00534862844ca8fe34ae400a760d7f48b5579d60000725cc07b`。
- [x] 完整分离专项 10/10，260.688 秒通过。从既有冻结归档恢复所需素材并核验 CRC/SHA-256。临时 runpy 启动器首次漏加 tests 路径，在任何用例执行前导入失败；修正启动器后启动完整专项，原始错误日志保留。实际发布版播放一分钟快速/高质量为 36.559805 / 76.094806 秒，峰值 0.731098 / 1.333862 GiB，两项回调超时及捕获溢出均为零。
- [x] 四分钟专项 4/4。高质量停止/播放 260.461287 / 261.410868 秒，快速 116.744824 / 117.209559 秒；所有回调超时与捕获溢出为零，原预算和线程记录检查通过。
- [ ] 默认发布短任务与私有观测入口冒烟：在任务启动前的 MIDI 计数断言失败，已停止，不重试、不修改该断言。84 个 UI 源文件哈希相同，34 个部署资源与 dist 一致。

### 5. 证据、清理与提交

- [x] 更新 `docs/stem-performance-attempt.md`、`DEVELOPMENT.md` 和 `.runtime/codex-briefs/stems-perf7.result.md`，记录根因、最终性能、测试、最后失败和未验证项。
- [x] 2344 个本轮测试文件、基线及发布构建归档，CRC 与逐文件 SHA-256 通过。删除前校验绝对路径、重解析点，安全移除共享依赖 junction 后移除基线 worktree。3017574711 B 自有临时数据清理，另有两个临时字节码和一个已核验空目录因自动审批拒绝保留，清单不含证据/报告目录，自有原生与仓库 WebView 进程为零。
- [ ] 不提交：最后发布冒烟未通过。只完成源码留档、工作区与报告核对及 `git diff --check`；HEAD 保持 134ff25。不 push、不改写历史、不更新便携版。

正式验收任一失败即停止后续验收及提交并报告。根因诊断中的预期失败单独保存。

**第六轮停止记录**：默认发布 `release-smoke.py:16` 的
`hardwareMidiInputs == hardwareMidiOutputs == 0` 失败，前一项 hardwareMidiAllowed=false 通过。
当次计数未保存，工程已被 managed_host 既有 finally 清理。静态发现 HostedMidiOutputDevice
不是 SoftwareMidiOutputDevice，因此会被 hardwareMidiOutputs 条件计入；未再启动探针确认，
未修复或放宽该检查。短分离/撤销和 `test_fader_internal.guard` 尚未执行。
