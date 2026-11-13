# 发布 MIDI 计数与音轨分离提速收尾 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. 本会话直接执行，沿用用户已接受的前轮门槛；全部通过后按逻辑提交。

**Goal:** 修正宿主内部 MIDI 的分类，严格保持实体输入/输出为零，完成默认发布冒烟并提交全部提速改动。

**Architecture:** 沿用输入 DeviceType 分类；通过与现有输入接口对称的 Tracktion RTTI 查询识别内部托管输出。只排除已知软件和托管类型，实体对象即使 disabled 仍计入硬件。测试层共用原来的隔离断言，并用假快照模拟实体端口，绝不打开真实设备。

**Tech Stack:** C++20 / 固定 Tracktion、JUCE / MSVC / CMake / Python unittest。

---

### Task 1: 固定证据与分类依据

**Files:** `.runtime/stem-final7/audit.py`、`.runtime/stem-final7/initial-audit.json`。

- [x] 运行 `python .runtime/stem-final7/audit.py`，HEAD 134ff25、发布哈希 ea89fd07、84 个 UI 源文件与前轮相同。
- [x] 核查 all_midi_in、托管输入/输出类型及物理扫描开关；旧发布隔离诊断实测硬件输入 0、输出 1、策略 false，快照保存为 `old-midi-counts.json`。

### Task 2: 严格 guard 与计数修复

**Files:** Modify `tests/test_v3.py`, `src/CommandsRecording.cpp`, `CMakeLists.txt`; Create `tests/test_midi_device_guard.py`, `cmake/tracktion-hosted-midi-classification.patch`。

- [x] 单元回归覆盖虚拟计数非零、实体输入/输出分别为 1、disabled、伪装内部名称、策略允许与缺失字段。
- [x] 新增 helper 前导入失败，预期 red 日志保存为 `midi-guard-red.log`。
- [x] 在 test_v3 中抽出原断言并保持普通 native_host 调用：

```python
def assert_hardware_midi_isolated(devices):
    assert devices.get('hardwareMidiAllowed') is False, devices
    assert devices['hardwareMidiInputs'] == devices['hardwareMidiOutputs'] == 0, devices
```

- [x] Tracktion 补丁在 `HostedAudioDeviceInterface` 声明并实现：

```cpp
static bool isHostedMidiOutputDevice (const MidiOutputDevice&);

bool HostedAudioDeviceInterface::isHostedMidiOutputDevice (const MidiOutputDevice& d)
{
    return dynamic_cast<const HostedMidiOutputDevice*> (&d) != nullptr;
}
```

- [x] 补丁已接入 CMake；audio.devices 分别返回硬件与虚拟计数和逐设备分类，不按环境、名称或 enabled 过滤硬件对象。
- [x] 7 项 MIDI guard 回归通过；含既有指标读取、续跑和资源门槛的合计 20 项单元测试通过。

### Task 3: 默认发布和短任务/观测/MIDI guard

**Files:** Create `tests/test_release_smoke.py`; evidence `.runtime/stem-final7-resumed/`。

- [x] 发布冒烟 4/4 通过。10 份前后设备快照实体输入/输出均为 0/0，托管会话虚拟输入/输出为 2/1。
- [x] 三秒 DirectML 完整任务耗时 7.895392 秒，重建误差 1.4901161193847656e-08，revision、单步 undo 与 no_scratch 通过。
- [x] 私有观测 guard 与发布 MIDI guard 通过，普通入口六种测试方法及三组私有启动标志均按预期拒绝。
- [x] 默认 Release 构建 442.672 秒通过，`-SkipUI`；最终 exe SHA-256 为 `d83f23bee6caa3c0467b0c2d6156a6edec493690748c82a1cafc5fd4c3403950`。
- [x] 启动器接入 `.tools/python`，与仓库测试共用 Python 3.12 和本地 NumPy 2.5.4。两个独立测试入口也使用既有 site.addsitedir 方式加载依赖。
- [x] 新构建发布注入排除通过，应用与 SCNet 对象三项标记的 ASCII/UTF-16 计数均为 0。

### Task 4: 验证、留档、清理与逻辑提交

**Files:** `DEVELOPMENT.md`, `docs/stem-performance-attempt.md`, `.runtime/codex-briefs/stems-perf9.result.md`, `.runtime/stem-final7-resumed/verified-final.json`。

- [x] 已重读第六轮 P1 44/1/0、专项 10/10、四分钟 4/4、性能和来源哈希。src 目录本轮变更限 CommandsRecording.cpp 的 MIDI 观测分类。
- [x] 20 项单元测试再次通过，Tracktion 补丁可反向检查，84 个 UI 源文件哈希一致、34 个部署资源与 dist 相符。
- [ ] 保存中文报告与证据，归档本轮工程/波形/发布构建并校验 CRC/SHA-256。清理清单只含本轮创建的临时项，不含任何证据/报告目录；PowerShell 删除前验证绝对路径位于工作区、无重解析点。只清理自己进程。
- [ ] `git diff --check`，要求退出 0；按运行库、原生流水线、MIDI 分类与发布验证、测试/界面/文档的责任分组提交。每次提交前运行 `git diff --cached --check`，不 push，不改写历史，不更新便携版。
- [ ] 重新读取提交哈希、工作区和进程审计；中文总结 MIDI 结论、提交哈希、最终性能表、测试及未验证项。

**环境准备记录**

首次发布验证因 NumPy 搜索路径缺失而在导入阶段退出。用户明确将其归为环境配置问题，
授权修正路径后继续。原始错误保留于 `.runtime/stem-final7/`。
续验使用相同新构建，完整通过 MIDI 计数、guard、注入排除和短任务。
源码、构建与宿主工程归档及四组提交记录放在 `.runtime/stem-final7-resumed/`。
