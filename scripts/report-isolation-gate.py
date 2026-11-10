"""Format real gate measurements; never runs or alters the experiment."""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    path = ROOT / '.runtime/isolation-phase1-gate.json'
    data = json.loads(path.read_text(encoding='utf-8'))
    assert data['status'] == 'complete' and len(data['rows']) == 8
    passed = data['gate']['passed']
    lines = [
        '# 插件崩溃隔离：阶段 1 真实引擎门槛', '',
        f"**门槛：{'通过' if passed else '未通过'}。** "
        + ('该结论放行第二步，产品功能及验收另行记录。' if passed else '依照阶段门槛要求，停止在第一步，未进入第二步。'), '',
        '本报告由 `scripts/report-isolation-gate.py` 读取 '
        '`.runtime/isolation-phase1-gate.json` 生成。JSON 随本次报告显式提交；'
        '逐次运行的工程、输入 WAV 和配置保留在开发仓库 `.runtime/isolation-gate-*`。', '',
        '## 方法', '',
        '### 测量器修正与无效记录', '',
        '首轮在 App::initialise 内立即启动播放和音频线程，早于 JUCE 消息循环处理托管设备的待处理初始化。'
        '效果器虽被调用，却只处理零输入并产生 DC；原有幅度检查错误地把 DC 视为有效音频。'
        '只读共享槽检查发现 A/512 输入两个声道的样本范围均为 0。'
        '该轮在完成四组后停止，保留为 `.runtime/isolation-phase1-gate-rejected-silent-input.json`，'
        '不作为通过证据、不与修正构建合并。', '',
        '修正为消息循环运行并处理设备更新后，释放、重建播放上下文再启动播放。'
        '下表来自修正构建的重新测量；每次效果器调用都核对双声道输入 AC 范围，'
        '每个输出块核对 AC 范围，禁止 DC 冒充有效输入。', '',
        '- 使用开发版 `AIForMusic.exe --headless --test-inputs --isolation-gate <config>`；'
        '私有 workspace/settings，未打开实体声卡，未读取用户工程。',
        '- 48 kHz，A=35 轨×3 个立体声效果器，B=100 轨×1 个效果器；'
        '每轨播放相同的确定性双声道 220 Hz WAV。处理器由 Tracktion 的 '
        '`PluginManager::createPluginInstance` 创建，经过 ExternalPlugin 和正常播放图，'
        '不是阶段 0 的并行图模拟。指定描述符为 `AFM_DEVELOPMENT_ISOLATION_COMPUTE`，'
        '计算与阶段 0 相同：每声道每样本 16 次串行乘加；本轮没有使用商业插件。',
        '- 四个工程/块长组合分别跑本地和隔离，八组顺序执行；每组预热 3 秒，'
        '记录 600 秒音频量（256 帧为 112500 回调，512 帧为 56250 回调）。'
        '专用 MMCSS Pro Audio 驱动线程按 QPC 绝对时间推进，使用高精度等待计时器，'
        '节奏尾部 100 μs 自旋；严重晚起时丢弃节奏积压，不用紧密补跑伪装设备节奏。'
        'wallSeconds 另列，能反映调度延误。',
        '- 计时仅包围 HostedAudioDeviceInterface::processBlock 的整个真实图回调；'
        '包括图调度和插件同步。中位数、p99、p99.9 使用最近秩，不删除异常值。'
        'overruns 是回调耗时大于完整块时长；lateStarts 是开始时间比计划晚超过一块，另计。',
        '- 每实例一个子进程、每子进程一条 MMCSS 工作线程（小于 8 的上限）。'
        '两端先自旋 5 μs 后等待事件；整个回调所有链共用一个绝对截止时间。'
        '观察预算设为块时长 90%，以免人为把分布截在 50% 门槛内；'
        '最后 150 μs 转自旋。一次请求超时就废弃该 generation，不重用共享槽。'
        '发生回退的测量不能作为完整 DSP 图通过的证据。',
        '- CPU 为 GetProcessTimes 的进程内核+用户时间/测量墙钟记账值，100%=一个逻辑核；子端为所有子进程之和。'
        '短暂唤醒/自旋的 CPU 时间记账与周期计数显著不相称，不能据此宣称 IPC 的实际 CPU 成本很低。'
        '另保存 QueryProcessCycleTime 的两端 CPU 周期增量作交叉诊断，未将变频周期擅自换算为时间。'
        '内存为每 1000 回调及结束时采样的工作集峰值（子端为同一采样时刻之和），'
        '不是完整生命周期的绝对峰值。资源采样在计时区外进行。',
        '- 爆音指标是输出不连续检测：左声道相邻样本跳变 >0.025 或非有限样本，'
        '同时统计输出幅度 <0.0001 的静音块；左右源相同。它是自动检测指标，'
        '没有进行人耳听音，也不能排除低于阈值的所有音质问题。', '',
        f"可执行文件 SHA-256：`{data['executableSha256']}`。", '',
        '复现命令（完整测量约 80 分钟，另加启动和预热）：', '',
        '```powershell',
        'powershell -ExecutionPolicy Bypass -File scripts/build.ps1',
        'python scripts/measure-isolation-gate.py --smoke',
        'python scripts/measure-isolation-gate.py',
        'python tests/test_isolation_phase1_gate.py',
        'python scripts/report-isolation-gate.py',
        '```', '',
        '中断后可加 `--resume`，只允许继续同一可执行文件哈希。'
        '八组全完成之前不能判定通过。子进程由每实例 KILL_ON_JOB_CLOSE 作业对象持有，'
        '每组父进程退出时回收自己的子进程。子进程工作集求和会重复计入共享映像页，'
        '不能把该总数直接解释为系统新增物理内存。', '',
        '## 回调结果', '',
        '| 工程 | 帧 | 模式 | 中位 μs | p99 μs | p99.9 μs | 最大 μs | 超时 | 晚起 | 不连续 | 静音块 | 回退 |',
        '|---|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|',
    ]
    for r in data['rows']:
        c = r['config']
        lines.append(f"| {'A' if c['tracks']==35 else 'B'} | {c['frames']} | "
                     f"{'隔离' if c['remote'] else '主进程'} | "
                     + ' | '.join(f'{r[k]:.1f}' for k in ['medianUs','p99Us','p999Us','maxUs'])
                     + ' | ' + ' | '.join(str(r[k]) for k in ['overruns','lateStarts','discontinuities','silentBlocks','totalFallbacks']) + ' |')
    lines += ['', '## CPU、内存与测量完整性', '',
              '| 工程 | 帧 | 模式 | 主 CPU % | 子 CPU % | 主工作集 MiB | 子工作集 MiB | 回调数 | 处理调用数 | 墙钟秒 |',
              '|---|---:|---|---:|---:|---:|---:|---:|---:|---:|']
    for r in data['rows']:
        c=r['config']
        lines.append(f"| {'A' if c['tracks']==35 else 'B'} | {c['frames']} | {'隔离' if c['remote'] else '主进程'} | "
                     f"{r['hostCpuPercent']:.2f} | {r['childCpuPercent']:.2f} | "
                     f"{r['peakHostWorkingSetBytes']/2**20:.1f} | {r['peakChildWorkingSetBytes']/2**20:.1f} | "
                     f"{r['callbacks']} | {r['calls']} | {r['wallSeconds']:.3f} |")
    lines += ['', 'CPU 周期计数（QueryProcessCycleTime，保留原始增量于 JSON）：', '',
              '| 工程 | 帧 | 模式 | 主端 Gcycle/s | 子端 Gcycle/s | 输入 AC 异常调用 | 输出 AC 异常块 | 丢弃节奏周期 |',
              '|---|---:|---|---:|---:|---:|---:|---:|']
    for r in data['rows']:
        c=r['config']
        lines.append(f"| {'A' if c['tracks']==35 else 'B'} | {c['frames']} | {'隔离' if c['remote'] else '主进程'} | "
                     f"{r['hostCpuCycles']/r['wallSeconds']/1e9:.3f} | {r['childCpuCycles']/r['wallSeconds']/1e9:.3f} | "
                     f"{r['missingInputCalls']} | {r['missingAcOutputBlocks']} | {r['droppedPeriods']} |")
    lines += ['', '周期数没有换算为真实 CPU 时间或整机利用率；处理器变频会影响这种换算。'
              'GetProcessTimes 百分比在本轮短暂唤醒负载下的精度未获得独立验证。', '']
    lines += ['', '## 逐组合判定', '',
              '| 工程 | 帧 | 数据完整且无回退 | p99.9 ≤ 50% | 隔离超时 ≤ 本地 |',
              '|---|---:|---|---|---|']
    for p in data['gate']['pairs']:
        lines.append(f"| {'A' if p['tracks']==35 else 'B'} | {p['frames']} | "
                     + ' | '.join('通过' if p[k] else '未通过' for k in ['valid','latencyPass','overrunPass']) + ' |')
    lines += ['', '256/512 帧的 50% 门槛分别为 2666.7/5333.3 μs。'
              '完整性要求每一回调处理全部效果器、MMCSS 注册成功、实例进程数量正确、无退出/回退/静音，'
              '并且逐调用双声道 AC 输入检查、逐块 AC 输出检查通过，未丢弃设备节奏周期。'
              '该要求防止已失效或被旁路的插件令性能数据看起来通过。', '',
              '## 隔离等待诊断', '']
    for r in data['rows']:
        if r['config']['remote']:
            d=r['remoteDiagnosticsIncludingWarmup']; c=r['config']
            lines.append(f"- {'A' if c['tracks']==35 else 'B'}/{c['frames']}："
                         f"单代理最大等待 {d['maxRemoteWaitUs']:.1f} μs，"
                         f"废弃 generation {d['quarantinedGenerations']}，"
                         f"子进程 {d['children']}；这些诊断包含预热。")
    lines += ['', '## 验证及范围', '',
              '- 构建和最终版本八组 5 秒冒烟通过，调用数符合拓扑，无回退、MMCSS 失败或输出不连续。',
              '- `test_isolation_phase1_gate.py`：6 项判定回归通过，覆盖缺测、短测、DSP 旁路、回退、超时、边界值。',
              '- `test_commands_v2.py`、`integration.py`、`test_sync_native.py`、`test_autosave_p0.py` 通过；'
              '`test_presets.py --instrument Serum --effect Pro-Q 3` 36 项通过。'
              '后者修正了本机扫描名称为 FabFilter Pro-Q 3 的测试查找兼容。',
              '- 上述现有回归在正式压力测量开始前运行；不是第二步的隔离产品功能验收。', '',
              '本次门槛未包含真实插件隔离验收；第二步结果另行记录：', '',
              '| 插件 | 本轮隔离验收 |', '|---|---|',
              '| Serum | 未验证；仅现有主进程预设回归通过 |',
              '| Pro-Q 3 | 未验证；仅现有主进程预设回归通过 |',
              '| Kontakt | 未验证 |', '| Omnisphere | 未验证 |', '| Nexus | 未验证 |',
              '| Ildaeil + AGML2 | 未验证 |', '',
              '门槛测量时的代理只支持指定计算效果器的立体声音频。参数、MIDI、播放头、状态缓存、'
              '延迟变化、编辑器、模式切换/持久化、故障 UI/MCP、CrashTest 插件、录音连续性和'
              '商业插件逐采样一致性都属于第二步，不由本次门槛证明；后续进展见 DEVELOPMENT.md。'
              '没有更新便携版，没有操作用户程序或用户工程，没有 push 或改写历史。', '']
    (ROOT / 'docs/plugin-isolation-phase1-gate.md').write_text('\n'.join(lines), encoding='utf-8')


if __name__ == '__main__':
    main()
