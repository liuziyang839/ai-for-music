"""Regenerate the phase 0 report from the measured JSON (no experiments)."""
from pathlib import Path
import json
import statistics

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / '.runtime/isolation-phase0.json'
REPORT = ROOT / 'docs/plugin-isolation-phase0.md'

def main():
    d = json.loads(DATA.read_text(encoding='utf-8'))
    rows = d['matrix']
    assert len(rows) == 432 and all('error' not in r for r in rows), 'complete the matrix first'
    gate = lambda r: r['config']['frames'] * 1e6 / 48000 * .2
    failed = [r for r in rows if r['roundtrip']['p999_us'] > gate(r)]
    graph_failed = [r for r in rows if r['graph']['p999_us'] > gate(r)]
    worst = max(rows, key=lambda r: r['roundtrip']['p999_us'] / gate(r))
    faults = d['faults']
    mm_errors = sum(any(r['child_mmcss_errors']) or any(r['parent_mmcss_errors']) for r in rows)
    proq, serum = d['plugins']
    det = serum['deterministic_validation']
    configs = lambda r: '/'.join(str(r['config'][k]) for k in ('frames', 'instances', 'organization', 'spin_us', 'load', 'stress'))
    lines = [f'''# 插件崩溃隔离：阶段 0 可行性测量

测量日期：2026-11-10。本报告由 `scripts/report-isolation.py` 从 `.runtime/isolation-phase0.json` 生成。原始 JSON 不提交（仓库忽略 `.runtime/`）；原型可执行文件、配置、中间结果和日志留在 `build/`。

## 结论

**本机本次原型的 p99.9 ≤ 块时长 20% 门槛：{'通过' if not failed else '不通过'}。** 共 432 个完整组合，{len(failed)} 个单次往返组合超门槛；整张并行图的 p99.9 有 {len(graph_failed)} 个组合超同一门槛。MMCSS 注册异常组合为 {mm_errors}；一秒实验看门狗失败总数为 {sum(r['watchdog_failures'] for r in rows)}。

最差的归一化单次往返组合为 `{configs(worst)}`（块长/实例数/组织/自旋μs/计算负载/额外负载）：p99.9 {worst['roundtrip']['p999_us']:.1f} μs，门槛 {gate(worst):.1f} μs，占块时长 {worst['roundtrip']['p999_us']/gate(worst)*20:.2f}%。全矩阵单次往返最大值为 {max(r['roundtrip']['max_us'] for r in rows):.1f} μs；p99.9 门槛并不保证每块都准时。

这只判定本原型和本次机器状态；无间歇提交与实际声卡回调节奏不同，真实插件多实例图、长时压力和真实工程仍是阶段 1 前的验证项。没有接入 `PluginManager::createPluginInstance`，没有修改宿主实时路径。

## 测量方法与复现

机器：{d['machine']['processor']}，{d['logical_cpus']} 逻辑线程；{d['machine']['system']} {d['machine']['release']}，系统版本 `{d['machine']['version']}`。本次人工查询的商业型号为 Intel Core i7-10700KF（8 核）。未修改电源策略、MMCSS 注册表、系统计时分辨率或其他用户程序。未创建 AudioDeviceManager，未打开 UR22C 或其他实体声卡，未打开用户工程，也未更新便携版。

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-isolation-probe.ps1
python scripts/measure-isolation.py --smoke
python scripts/measure-isolation.py --windows
python tests/test_isolation_phase0.py
python tests/test_isolation_checkpoint.py
python scripts/report-isolation.py
```

断点续跑矩阵：`python scripts/measure-isolation.py --only matrix --resume`。单测插件或故障：`--only plugins` / `--only faults`；插件窗口默认不打开，只有 `--windows` 才打开一次 Pro-Q 原厂编辑器。续跑核对可执行文件 SHA-256，禁止混合不同构建。生成器不运行实验。

采用独立 `AFMIsolationProbe.exe`：复用锁定 JUCE 的 VST3 宿主能力，Win32 transport 不依赖 Tracktion。阶段 0 无须进入宿主引擎初始化、用户偏好、声卡和 WebView 生命周期；阶段 1 可把相同 transport/协议迁到 `AIForMusic.exe --plugin-host`，无需把测试逻辑挂进实时实例创建函数。原型目标默认 OFF，构建目录之外不打包测试程序。

- 全矩阵：48 kHz、立体声 float32、64/128/256/512 帧，1/16/64 个逻辑实例，空处理或每样本 16 次串行乘加。每实例至少 30 秒音频量，分别为 22500/11250/5625/2813 块（512 帧为 30.0053 秒）。每组另预热 64 块。
- 主进程最多 8 个 MMCSS `Pro Audio` 工作线程，静态分派独立分支并行往返，主控屏障模拟图的每块完成。与 Tracktion 的并行图相似，但没有复刻其工作窃取和实际依赖拓扑。单次往返不含排队等待前一个分支的时间；`graph` 记录包括屏障和分支排队的整块完成时间。主控线程只是普通优先级实验驱动，没有加入 MMCSS，因此 graph 还混入其调度和标准库屏障开销，不能当成真实 Tracktion 音频回调的实测。
- `per_instance`：N 个进程、N 个槽位；`grouped`：1 个进程、N 个槽位、最多 8 个音频工作线程；`chain8`：每条最多 8 个串行实例位于同一进程、一次 IPC，N=16/64 分别 2/8 条链，N=1 是只有 1 个实例的退化链。64 个逻辑实例始终是 64 个处理器，不是 64 条八实例链。空链只需一次共享缓冲拷贝，计算链执行全部实例的乘加负载。
- 自旋 0/5/20 μs：两端均先检查发布序号，可选 `_mm_pause` 有界自旋，再用自动复位事件等待。父端还等待子进程句柄和预分配高精度等待计时器。每槽只允许一个 in-flight 序号，Interlocked 发布/读取；事件是唤醒提示，不承担数据一致性。
- 计时包含主端有效帧输入复制、请求发布、唤醒、子端处理、完成通知、主端有效帧输出复制；空处理子端复制完整 512 帧容量（两个声道），因此小块有轻微保守开销。没有减去基线或删去异常值。QPC 取最近秩分位数 `ceil(p*N)-1`；每组合的原始数据含 1 μs 向下取整直方图、未量化的各分位数/最大值和最慢 32 个样本，未保留全部逐块顺序。
- 无间歇运行全部块，满足音频量要求，**不按墙钟 30 秒节奏发起**。它持续施加调度压力，但无法证明带空闲间隔的唤醒尾部不会更坏；没有统计置信区间，也没有多次独立重复。
- 常态测量不关闭现有程序；压力测量额外启动 4 个单线程、普通优先级 CPU 忙循环进程（约 4 个逻辑核，非整机 100%）。每个自行限时 60 秒，每组结束立即 terminate/wait；原始记录确认组末仍存活 4 个。两轮各随机但同序遍历 216 组，种子 20261110。
- CPU 为实际测量窗口内 GetProcessTimes 内核+用户时间 / 墙钟时间，**100%=一个逻辑核**，整机百分比需除 16；包括 64 个预热块，排除进程启动和结果序列化。原始 JSON 同时保留每个子进程 CPU。这里的 CPU 数字属于无间歇压测，不是实际播放 30 秒的占用率；部分单实例测量墙钟不足 0.1 秒，进程 CPU 记账粒度会使数值粗糙、甚至为零，不能解释为零成本。

实现中的一秒看门狗只为取得未截断的完整分布，并不冒充实时预算；20%/50% 超预算次数从未截断分布直接计算。阶段 1 的超时回退另见故障实验。

Win32 机制参考：[MMCSS / Pro Audio](https://learn.microsoft.com/en-us/windows/win32/procthread/multimedia-class-scheduler-service)、[高精度等待计时器](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-createwaitabletimerexw)。检查点发布针对 Windows 的文件共享冲突有限重试约 5 秒，持锁回归测试覆盖该路径；重试不会重新运行已完成测量。

### 预算

| 块长 | 块时长 μs | 20% μs | 50% μs |
|---:|---:|---:|---:|
''']
    for f in [64, 128, 256, 512]:
        lines.append(f'| {f} | {f/48000*1e6:.1f} | {f/48000*2e5:.1f} | {f/48000*5e5:.1f} |')
    lines.append('''
### 唤醒与进程组织比较

每行包含四种块长、三种实例数和两种计算负载（24 个组合）。p99.9/20% 的中位数与最大值用于比较不同块长；均小于等于 1 才代表本行全部单次往返通过。CPU 是这些组合的占用中位数，并非相同 DSP 工作量下的严格基准。

| 组织 | 自旋 μs | 额外负载 | p99.9/20% 中位 | 最大 | 超门槛组 | CPU主/子 % |
|---|---:|---|---:|---:|---:|---:|''')
    for org, spin, stress in itertools_product():
        group = [r for r in rows if (r['config']['organization'],r['config']['spin_us'],r['config']['stress'])==(org,spin,stress)]
        ratios = [r['roundtrip']['p999_us']/gate(r) for r in group]
        lines.append(f"| {org} | {spin} | {'有' if stress else '无'} | {statistics.median(ratios):.3f} | {max(ratios):.3f} | {sum(x>1 for x in ratios)} | {statistics.median(r['parent_cpu_one_core_percent'] for r in group):.1f}/{statistics.median(r['children_cpu_one_core_percent'] for r in group):.1f} |")
    lines.append('''
推荐优先评估 **5 μs 自旋后事件等待**，纯事件作为低 CPU 选项，20 μs 不作为默认：平均唤醒收益不能替代尾部和 CPU 的联合判断。此为工程起点，不从 432 个单次运行中宣称某策略统计显著更优；应使用下表和实际设备回调重测选择。

进程组织优先支持**每实例进程（故障域清楚）与按轨道整链处理（减少同步往返）**。多实例进程必须使用有上限的工作池，不应每插件开一条 MMCSS 线程；厂家分组是否适合作默认，还需要商业插件内存、跨实例通信和故障影响范围测试。

首轮错误结构使用 grouped 每实例一线程，64 个线程中恰好 32 个 AvSetMmThreadCharacteristics 失败，Win32=565（ERROR_TOO_MANY_THREADS）。该轮保存在 `.runtime/isolation-phase0-rejected-thread-per-instance.json`，未混入正式 432 组。改为最多 8 条子端 MMCSS 工作线程后重跑全部矩阵。没有通过改注册表掩盖限制。

## 状态、参数与真实音频

VST3 只在专用测试进程中载入。每块 256 帧、48 kHz；输入为确定性双路正弦，MIDI 音符 C4 在第 0 块 note-on、第 300 块 note-off，共 384 块/196608 个样本。直载主端也加入 Pro Audio。对照包括两个直接实例，均从同一个子端状态块恢复。Pro-Q 启用 Band 1、增益设为归一化 0.65，确认输出不是直通；Serum 使用本机初始状态，再单独关闭 A/B/Noise RandPhase 并将 Noise Level 设为 0。

原型实证了 VST3 控制器参数的延迟提交：设值后立即 getState 可能仍是旧状态；另有状态恢复后的参数平滑瞬态。控制修改/恢复后通过一个音频处理屏障，再取状态；正式比较前双方各做 512 个静音块（2.731 秒）预热。不应把无预热的不一致直接归因于 IPC，也不应承诺任意瞬间状态能逐采样恢复随机数和 DSP 历史。

| 插件/设置 | 版本 | 状态字节 | 不同样本/总数 | 最大差 | 两个直接实例不同样本 | 输出RMS |
|---|---|---:|---:|---:|---:|---:|''')
    for label, r in [('Pro-Q 3 带EQ',proq),('Serum 默认随机相位',serum),('Serum 固定相位+预热',det)]:
        lines.append(f"| {label} | {r['metadata']['version']} | {r['state_bytes']} | {r['unequal_samples']}/{r['samples']} | {r['max_abs_difference']:.9g} | {r['direct_vs_direct_unequal_samples']} | {r['remote_rms']:.6f} |")
    lines.append('''
参数读写使用归一化 0.37（主端请求）和 0.61（子端控制器触发）；AudioProcessorListener 的 index/value/count 返回主端，读回符合 float 精度，恢复状态后参数回到原值。完整列表保存 native parameter ID、名称、默认值、步数和自动化标记；总线名称/方向/启用状态/声道布局与延迟/尾音均写进原始数据。双向这里是子端控制器调用产生的真实 JUCE 回调，没有假称已验证用户拖动插件 GUI 的自动化录制。

两个固定设置的比较逐采样一致；Serum 默认随机相位的直接对照本身也不一致。未验证所有预设、版本、动态延迟变化、侧链/多输出实际处理、插件 MIDI 输出、传输时间线与 PPQ、样本精确自动化，也未验证商业插件的批量并行加载。

## 故障、预算与退出检测

每个块长分别测访问冲突、无限循环、每块增加 100 μs 的忙计算；比较 5 μs 自旋+高精度计时器与全预算有界自旋。每项一次，共 24 项，不宣称故障尾部分布。50% 块时长作为等待预算。故障 onset 指发生 AV/循环或最后一块变慢的子端入口，不是渐慢序列最初开始时刻；原始 `calls` 保留渐慢全过程的每次等待时间。

超时后主端立即隔离槽位，后续块不重用或等待该槽位，后台 supervisor 负责 TerminateProcess/reap；下一模拟块以非阻塞句柄/退出码检查退出。无限循环不会自行退出，“下一块退出”包含后台终止；不能把它写成自然退出检测。TerminateProcess、join、内核对象释放都不在音频回退分支执行。原型只测本地静音回退占位，效果器直通、其他轨道继续录音属于未接入实时路径的阶段 1 验收。

| 块长 | 等待策略 | 故障 | 预算 μs | onset→判定 μs | 等待超支 μs | onset→后台回收 μs | 下一块退出 |
|---:|---|---|---:|---:|---:|---:|---|''')
    names = {1:'访问冲突',2:'无限循环',3:'逐渐变慢'}
    for r in faults:
        lines.append(f"| {r['frames']} | {r['policy']} | {names[r['fault']]} | {r['budget_us']:.1f} | {r['onset_to_detection_us']:.1f} | {r['calls'][-1]['overshoot_us']:.1f} | {r['onset_to_supervisor_reaped_us']:.1f} | {'是' if r['exited_next_block'] else '否'} |")
    timer = max(r['calls'][-1]['overshoot_us'] for r in faults if r['policy']=='spin5_timer')
    spin = max(r['calls'][-1]['overshoot_us'] for r in faults if r['policy']=='bounded_spin')
    lines.append(f'''
事件计时器策略最大超支 {timer:.1f} μs，有界自旋最大超支 {spin:.1f} μs。**严格“到预算就一定返回”没有获得保证**：Windows 调度可能推迟计时器唤醒，自旋线程也可能被抢占。本次有界自旋把超支压到微秒量级，但消耗 CPU。阶段 1 需按整个图剩余期限预留调度/回退余量，预算不能从多个串行代理各自重新算满。

## 窗口实验

使用 Win32 创建专用测试主窗口，子进程打开 Pro-Q 原厂编辑器，以 GWLP_HWNDPARENT 设置跨进程 owner，不操作用户现有宿主窗口。首次实验在跨进程窗口操作中挂起，未取调用栈定位具体 Win32 调用；结束本测试进程关闭窗口后，改成父子等待控制消息时均泵送 JUCE 消息，再次打开一次，全部查询通过并立即关闭。由修复前后的表现推断为窗口消息和阻塞管道的相互等待。总计 2 次窗口实验，没有 computer use 或桌面点击。

- GetWindow(GW_OWNER) 符合指定 owner；设置错误码 0；遍历 z-order 确认编辑器在 owner 之上。
- owner 最小化后编辑器 IsWindowVisible=false；恢复后 true。子窗口本身 IsIconic=false，这是 owned popup 被隐藏，不是它自行最小化。
- GetGUIThreadInfo 确认焦点进入编辑器窗口树；原生框架收到 PostMessage 的 WM_KEYDOWN 与 WM_CHAR 两条键盘消息；关闭后 IsWindow=false。
- **未验证**真实键盘在插件输入框中的编辑、快捷键语义、鼠标交互、生产 WebView 主窗口的焦点切换。未试 SetParent，也未打开 Serum 编辑器，避免增加用户桌面干扰。这些限制不影响 ownership 查询结论。

窗口记录沿用音频处理屏障/预热调整前、相同窗口实现的已通过实验，单独保存在原始 JSON 的 `window_experiments` 并记录该可执行文件 SHA-256；正式音频/矩阵/故障数据共享最终构建 SHA-256 `{d['exe_sha256']}`，没有冒称窗口记录来自最终音频重测。

## 协议草案

### 阶段 0 已实现

音频共享块：magic=0x304d4641、version=1、bytes、frames、request/complete/entered（64 位 Interlocked）、stop、MMCSS 错误、stages/load/fault、故障 QPC、立体声 input/output[512]、MIDI 测试音符。布局固定、最大块长 512，创建者 placement-initialize，子端先检查 magic/version/bytes。每次输入发布 request，子端写完输出发布 complete，再通知事件。槽位一旦超时就隔离，绝不与晚到写入共用下一代缓冲。

独立非实时命名管道采用 byte stream，4 字节小端无符号 payload 长度（1..16 MiB），其后 UTF-8 JSON，循环处理短读/短写：

```json
{{"version":1,"id":42,"type":"set_parameter","payload":{{"index":2,"value":0.37}}}}
{{"version":1,"id":42,"ok":true,"payload":{{"value":0.37,"callback_count":1}}}}
```

消息：describe（参数/总线/延迟）、get_parameter、set_parameter、child_parameter（测试子端回调）、get_state、set_state（JUCE MemoryBlock Base64）、open_editor、pump_editor、focus_editor、close_editor、shutdown。响应校验版本、id、ok；未知类型、非法参数索引或状态 Base64 返回错误。控制操作只在没有 in-flight 音频时进行，修改后处理屏障提交；真实在线并发的锁与状态暂停协议尚未实现。

共享内存和管道使用 Local 名字空间/随机 UUID，不向生产工程发布地址。测试器外层给每项控制实验 120 秒进程级 watchdog，原生父进程用 KILL_ON_JOB_CLOSE 管理自己的子进程。控制读写自身尚无逐帧截止/对等 PID 验证，不能直接作为生产协议。GUI 等待无新消息时泵送消息；阶段 1 应用 overlapped I/O 工作线程把完整已校验帧投递到消息线程，彻底避免半帧或大状态传输卡住 GUI。

### 阶段 1 需要扩展的帧与错误处理

建议共享头显式定义 little-endian 固定宽度字段与偏移、major/minor、总字节数、instanceId、generation、sequence、flags、frames、输入/输出/侧链声道偏移、MIDI/参数队列长度、samplePosition/PPQ/tempo/拍号、status、reportedLatency。协商最大帧数、声道数、队列容量和支持特性；接收者在进入音频循环之前验证所有偏移、对齐、长度及版本。跨进程不能共享裸指针、STL/JUCE 对象或依赖编译器不固定的 ABI。

控制头建议：magic(4)、major(2)、minor(2)、headerBytes(4)、payloadBytes(4)、requestId(8)、instanceId(8)、generation(8)、messageType(4)、status(4)，再接有大小上限的 JSON/二进制 payload。大状态用二进制块和长度/校验和，避免 Base64 放大。major 不符直接拒绝，minor 通过 capability 协商；响应必须匹配请求与进程代次，旧进程的迟到应答丢弃。

| 类别 | 消息/语义 |
|---|---|
| 生命周期 | Hello/Capabilities、Create/DestroyInstance、Prepare/Reconfigure、Suspend/Resume、Shutdown；prepare 确认后才开放音频槽 |
| 元数据 | ParameterList（native ID）、BusLayoutQuery/Set、LatencyChanged、TailChanged、ProgramList |
| 参数 | SetParameter/GetParameter（非实时）、Begin/EndGesture、ParameterChanged；实时用预分配双向队列并带样本偏移/序号，明确溢出规则 |
| 状态 | GetState/SetState、音频屏障与参数快照、暂停确认、校验和与状态缓存 generation；不得在实时线程等待状态或序列化 |
| 窗口 | Open/CloseEditor、SetOwner、OwnerVisibilityChanged、EditorClosed；UI消息线程不阻塞于控制I/O |
| 故障 | Error（unsupported/bad-frame/oversized/invalid-id/busy/plugin-error）、Heartbeat（诊断用）、ProcessExited、Timeout、ReloadFromCachedState |

实时超时按全图剩余预算判定，不在音频线程 join/kill/分配内存/访问迟到输出；效果器用本地输入直通或静音，音源用本地静音。独立 supervisor 判定进程退出、升级无响应、终止、回收，再异步通知 UI；重载使用新 generation 和新槽，保存最近已确认状态及原生参数快照。心跳不能证明音频线程健康。管道应验证同一用户、预期 PID、帧大小与身份，生产 ACL 需明确限制。

## 对原方案阶段 1 的调整

1. 将“每插件一条子端音频线程”改为有上限的 MMCSS 工作池，检查注册返回码并向诊断面暴露；同厂家 64 实例也不能假设 64 条线程全部进入 Pro Audio。
2. 保留每实例隔离的简单故障域，同时让按轨道整链成为可独立评估的接入单位；整个图/整条链共用截止时间，不能把 50% 预算沿串行实例叠加。厂家分组默认策略等内存、跨实例通信和故障半径实测后决定。
3. 正确区分未截断延迟分布与有截止的音频回退。计时器晚醒是实测现象；必要时对截止前的剩余小窗口自旋，并为调度留余量；不能宣称 Windows 事件保证精确到预算返回。
4. 超时即隔离当前 generation，不把一个槽立即改序号再次使用；回退必须使用宿主保留的本地输入。后台终止/reap 后才能回收内存。处理超时与进程退出是不同状态。
5. 状态缓存要联合原生参数快照与处理屏障；停止时尚未 process 的 VST3 控制器修改可能尚未进入 getState。区分持久状态、随机数和 DSP 平滑/历史，预设恢复一致性验收需固定随机源并注明预热。
6. 控制通道采用异步 I/O/独立线程，JUCE 消息线程持续泵送；跨进程 owner 实验在阻塞 I/O 时挂起，持续泵送消息后现象消失。第一版保持 owned 顶层窗口；真实键盘、输入框与 WebView 焦点需后续人工验收。
7. 接入前补按实际块节奏的长时间测量、真实插件多实例/多轨图、侧链/多输出、动态延迟、PPQ/MIDI/自动化和崩溃后其他轨道录音/导出完整性。本阶段没有声卡或真实工程的数据，不能据此宣布产品隔离已经可用。

## 完整矩阵

所有耗时为 μs；CPU 百分比按一个逻辑核计（主/所有子进程之和）。`链8` 的一条往返包括最多八个处理器。图 p99.9 另列，避免只看单代理而忽略排队。20%/50% 是单次往返次数；原始 JSON 的 graph 也有两种超预算次数。

| 组织 | 实例 | 帧 | 自旋 | 乘加 | 压力 | 中位 | p99 | p99.9 | 最大 | >20% | >50% | CPU主/子 | 图p99.9 |
|---|---:|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|
''')
    for r in sorted(rows, key=lambda r: tuple(r['config'][k] for k in ('organization','instances','frames','spin_us','load','stress'))):
        c, v = r['config'], r['roundtrip']
        lines.append(f"| {c['organization']} | {c['instances']} | {c['frames']} | {c['spin_us']} | {c['load']} | {'有' if c['stress'] else '无'} | {v['median_us']:.1f} | {v['p99_us']:.1f} | {v['p999_us']:.1f} | {v['max_us']:.1f} | {v['over20']} | {v['over50']} | {r['parent_cpu_one_core_percent']:.1f}/{r['children_cpu_one_core_percent']:.1f} | {r['graph']['p999_us']:.1f} |")
    REPORT.write_text('\n'.join(part.rstrip('\n') for part in lines) + '\n', encoding='utf-8')
    print(REPORT)

def itertools_product():
    import itertools
    return itertools.product(['per_instance','grouped','chain8'], [0,5,20], [False,True])

if __name__ == '__main__':
    main()
