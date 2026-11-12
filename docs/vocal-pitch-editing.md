# 人声音高编辑与 ARA

阶段 A 专项通过 10/10，完整 P1 回归通过 42/42，功能与验收记录已提交为 81fe9c9、c12da18。
短音转录的前置修复已独立提交为 6c8954a。阶段 B 已接入 ARA 2，六组宿主自动化通过。
本机 Pro 9.1.0.5 的 ARA 1 接口已通过独立 factory 探测确认，旧扫描的名称匹配漏报已修复。
Auto-Tune 和 Melodyne 的四项真实插件门槛均为“待验证”，原因是本机没有暴露 ARA 2 扩展的
目标商业插件。宿主与界面/MCP 已分别提交为 4a7a9f1、cd6f7a7。

## 测量校准

观察器积分各谐波邻域的能量，插值对数幅度，再用固定 6 ms 低倒频率 Hann lifter
重建平滑频谱包络。峰位取自平滑包络并做二次插值。三种引擎共用观察器、频带、时间窗
和输入。测量参数在比较引擎前校准，原来的十二个合成元音全部保留。

| 控制信号 | 十五项校准的结果 |
|---|---:|
| 相同音频的独立副本，零移调 | 最大变化 0% |
| 理想纯移调 +2 半音，包络保持 | 最大表观变化 0.642410% |
| 合成器把共振峰及带宽乘以 1.10 | 测得 9.835270%–10.395221% |

已知 +10% 控制的最大误差为 0.395221 个百分点。校准容差为每个共振峰 1.5 个百分点。
原始音质门槛仍为音高误差 ≤5 音分、共振峰变化严格 <5%。
首次使用 3 ms lifter 时，已知偏移误差最大 3.383884 个百分点，另有一个控制信号的峰消失。
据校准改为 6 ms 并冻结后再做三引擎比较。首次失败和校准复验分别保存在
.runtime/pitch-psola-calibration-first.json、pitch-psola-calibration-second.json。

Signalsmith 在三个原用例中消除了 F1 的平滑包络峰。两项 a 元音的 455–975 Hz、
u 元音的 227.5–490 Hz 频带内没有内部局部极大值。保留这三个失败诊断，并加入三个
可测等效用例，将对应基音从 110 Hz 改为 115 Hz，保留包络、时长、电平和采样率。
九个原可测用例加三个等效用例提供十二项完整可测比较，总覆盖十五项。三引擎都处理
全部十五项。
三个原失败的标识为 a-110.0-48000、u-110.0-48000、a-110-96000。

## 引擎比较

输入完全由脚本合成，覆盖三种元音包络、90/110/147 Hz、44.1/48/96 kHz、颤音和漂移，
以及三个 115 Hz 等效用例。每段 2.4 秒，统一移调 +2 半音，同时保留关闭共振峰保持的对照。

| 引擎 | 最大音高误差 | 最大可测共振峰变化 | 同时通过 | 平均包络 RMSE | 平均耗时 |
|---|---:|---:|---:|---:|---:|
| 本项目 TD-PSOLA | 0.004809 音分 | 3.862303% | 15/15 | 0.493 dB | 0.102 s |
| Rubber Band 4.0.0 R3 | 0.010968 音分 | 8.474915% | 3/15 | 1.037 dB | 0.267 s |
| Signalsmith Stretch 1.3.2 | 21.988469 音分 | 21.199050% | 0/15 | 2.892 dB | 0.038 s |

Signalsmith 共振峰汇总来自十二个可测输出，三个峰消失诊断继续计为失败。包络 RMSE
只去掉全局增益差。完整记录包含每个峰位、音高、输入/输出、观察器和基准的 SHA-256。
数据在 .runtime/pitch-engine-final.json。最初续做和扩展结果分别保存在
.runtime/pitch-psola-comparison-first.json 和 .runtime/pitch-psola-comparison-expanded.json。
上一轮失败及归档仍保留在 .runtime/pitch-engine-comparison-first.json、
.runtime/pitch-ara-evidence.zip。

## 默认处理和检测依据

默认采用混合策略，单音分支使用通过门槛的 TD-PSOLA，复音或较强噪声分支使用 R3，
界面显示“复音素材，音质可能下降”。R3 的门槛失败保留在比较结果中。

检测复用 pYIN 的 beta 阈值分布、voiced/unvoiced Viterbi 路径和稳定音符分段。
分析采样率 22050 Hz，步长 220 样本。活动帧中，有声帧至少 65%，且单一基音谐波
网格的功率占比至少 85%，才选择单音分支。谐波邻域半宽为 max(12 Hz, 0.1*F0)，
使用 4096 点 Hann 频谱，每三帧观察一次。每个实际渲染区间独立路由，回退警告随工程保存。
八度重合复音等谐波歧义仍可能被归为单音，真实素材的分类仍待验证。

PSOLA 用 pYIN 周期引导同极性波形峰定位，亚采样标记和两周期频率估计细化连续基音，
避免原 pYIN 92 ms 时间窗削弱颤音幅度。原离散路径继续决定分段。既有旋律转录仍复用
原始跟踪结果，由分析回归检查兼容性。分析粒使用两个基音周期的 Hann 窗，合成标记保留
小数采样位置。粒间距控制音高，粒内三次插值重采样控制共振峰。多声道共享标记，分析
混音发生明显相消时用能量最高声道定位。

清音内部在时长不变时逐采样复制，清浊边界使用 10 ms 掩码过渡，音符替换边缘使用 5 ms
交叉过渡。清音的时间编辑只改变其时间映射。本项目没有下载 PSOLA 源码，算法参考原始研究。
[Moulines 与 Charpentier](https://www.sciencedirect.com/science/article/pii/016763939090021Z)
[pYIN](https://ieeexplore.ieee.org/abstract/document/6853678)

R3 的常量音高与共振峰曲线在构造时设置，使用离线 study/process。变化曲线使用 R3 的实时处理 API，
运行位置仍为后台缓存进程。按 getPreferredStartPad/getStartDelay 补齐并裁剪，发布后的长度和播放位置与源一致。
补查 API 发现旧适配器在离线 study 后修改移调量，实际回退曲线会保持原调。新增噪声回退用例先复现约
200 音分误差，修复后常量和变化曲线的最大误差分别为 0.000352 和 0.000623 音分。
失败与复验保存于 .runtime/pitch-r3-curves-first.json 和 .runtime/pitch-r3-curves-second.json。

## 编辑、保存和播放

音频片段右键“编辑人声音高”进入底部编辑页。显示音符块与连续音高曲线。纵向拖动按
半音吸附，Alt 自由音分，Shift 横向移动，右边缘伸缩，Ctrl+Shift 多选。拖动使用 pointer
capture，释放提交一个原生命令。取消、失焦或卸载清除预览。提供工程调式量化 0–100%、
拉直漂移、颤音 0–200%、共振峰偏移/保持、切开、粘合、所选/全部重置及固化。

曲线和时间锚点使用原文件秒数。量化复用 project.key 音阶，关闭调式时使用半音集合，
50% 强度应用原校正量的一半。漂移用居中约 190 ms 均值分离，颤音使用余量。切开/粘合
保留已编辑曲线、共振峰和时间锚点。当前参数范围为音高/共振峰各 ±24 半音，时间比例
0.25–4 倍。目标位于源时长内，目标音符区间互不重叠。

AFM_PITCH_STATE 保存版本化参数，原片段 source 引用和原始音频保持稳定。独立低优先级
原生进程生成 32 位浮点缓存，关闭写入后移入工程 Assets。AFM_PITCH_CACHE 使用相对路径。
后台处理期间播放上一个完整缓存，完成后按版本发布。历史动作共享前一发布记录，前一
后台完成时同步更新其缓存引用，支持连续编辑后的准确撤销/重做。工程/片段身份、源大小、
修改时间和 SHA-256 校验用于拒绝过期结果。

渲染期间保存会保存新参数，重开自动恢复待完成或缺失的缓存。另存工程保留相对资源。
源变化会使缓存失效。取消后保留参数，可用 pitch.render 重试。固化生成新的受管理 WAV，
撤销恢复可编辑状态，旧资源保留以支持非破坏历史。

缓存与原音频帧数、采样率相同，播放增加 0 样本延迟。播放中切换复用输出连续性节点，
短暂平滑覆盖 20 ms，再以 5 ms 恢复，稳态逐采样直通。音频回调只读取完成资源。

## 验收和复现

.runtime/pitch-A-qualified.json 的十组专项通过，输入、输出和请求保存在同名 ZIP。覆盖检测
≤30 ms/≤10 音分、移调、共振峰、量化、调制缩放、清音、路由、时间、逐采样重置/未编辑区、
原文件哈希、单步历史、重开、渲染中保存、缺失缓存、并发、取消重试、另存、源变化、固化、
实际托管设备播放捕获和生产 WebView 操作。

| 专项观察 | 结果 |
|---|---:|
| 音符起止最大误差 | 6 ms |
| 平均中心音高误差 | 0.103 音分 |
| 音符移调 +2 半音误差 | 0.000718 音分 |
| 100% 调式量化最大误差，含原本不在调式内的音 | 0.267017 音分 |
| 50% 校正偏离一半的最大误差 | 0.000357 音分 |
| 漂移/颤音设为 50% 后的标准差比例 | 50.159% / 50.564% |
| 时间移动起点误差 / 音高误差 | 2 ms / 0.001416 音分 |
| 重置、未编辑区、清音内部、缓存/播放渲染、固化 | 逐采样一致 |
| 缓存额外延迟 | 0 样本 |
| 播放中五次编辑最大跳变 | 0.006467 |
| 音频回调超时 / 捕获溢出 | 0 / 0 |

并发测试曾发现撤销恢复了前一参数版本的待完成缓存快照。修复后历史共享发布记录。
原失败在 .runtime/pitch-A-cache-first.json，修复复验在 .runtime/pitch-A-cache-second.json，
完整专项再次覆盖该路径。完整 P1 增加引擎、编辑专项及 UI 测试，修复后的构建通过 42/42。
MCP 129 项全部通过。PDC 46 项保留原有 dynamic、isolated_dynamic 两项例外，其他 44 项通过。
本次完整回归未出现新增实时断言失败，采样器中的生产推子频谱测试通过全部二十轮。
最终报告为 .runtime/p1-pitch-A-final-regressions.json，应用 SHA-256 为
22f2a16a07c0e7f581fa218f84e882ebe0b21b4744f7ddf983e568d38ede418a。
实时偶发失败继续遵守原十次复测、独立 HEAD 交替各十次和分布门槛。

    powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI -TestMidi -AnalysisTests -PitchTests
    python tests/test_pitch_engines.py --calibrate-only --report .runtime/pitch-calibration.json
    python tests/test_pitch_engines.py --report .runtime/pitch-engine-final.json
    python tests/test_pitch_edit.py --report .runtime/pitch-A-final.json
    python tests/run_p1_regressions.py --stage pitch-A-final

## 来源和许可证

Signalsmith 1.3.2 使用现有 Tracktion 提交 a5e44996f5f08dfa6af5f5d02d900fb3cfa37422 的
MIT 副本。Rubber Band 4.0.0 使用官方源码包，408393 字节，SHA-256 为
e664875bd4c34990bce0df20a13bba70b2174ed454804732dcc552e537eb5784，GPL-2.0-or-later。
编译官方 single/RubberBandSingle.cpp，使用内置 FFT/BQ 重采样器。
完整许可证和清单在 third_party/pitch，构建复制到开发应用 licenses，设置“关于”可读取。
[Rubber Band 固定源码](https://github.com/breakfastquay/rubberband/archive/refs/tags/v4.0.0.zip)

## ARA 2 宿主

ARA 通过现有 JUCE 宿主工具和 Tracktion 的文档、共享音频源、音频修改及播放区域接入。
只有扫描报告 ARA 扩展的 VST3 出现在片段选择器中。音频片段右键“ARA 插件…”打开底部面板，
选择后点“启用 ARA”。面板提供停用及插件界面开关，并显示“ARA 插件在主进程中运行”。
实例在创建前标记为主进程运行。跨进程 ARA 同步列入隔离后续阶段。

宿主分别记录真实源读取次数/帧数/失败次数、插件分析回调及内容状态、最后实际提交给插件的
播放区域和修订号。界面每 250 ms 查询活动片段。插件读过源且其声明的内容已可用，或已收到
完成分析的回调，才报告“插件已报告分析完成”。参考插件没有声明内容分析，界面正确保留
“插件尚未报告分析完成”。移动、裁剪、复制和撤销后使用实际提交的区域验证源位置与宿主时间。

工程同时保存 ARA 文档 archive、音频源/修改 ID、处理器不透明状态和原生参数。
复制片段、复制轨道、保存工程和另存工程之前先捕获活动状态，重开及历史恢复时重新绑定。
启用/停用使用一个历史动作。原生参数历史按片段稳定 ID 寻找重新创建的实例。
带 take comp、反转、片段效果、Warp、速度/移调或有效音高缓存的素材需要先固化成可读音源，
这是当前源读取链路的实际限制。普通音频的自动化验收得到逐采样一致结果。

### SDK 和参考插件来源

SDK 固定为 Celemony 官方 ARA SDK 2.3.0，release 为 releases/2.3.0，API 与库采用该提交的
子模块修订。完整 URL、字节数、SHA-256、Apache-2.0 原文和 NOTICE 在 third_party/ara。
fetch-ara.ps1 校验缓存归档及展开后的关键文件，构建复制声明到开发应用的“关于”。

| 部分 | 完整提交 | 归档 SHA-256 |
|---|---|---|
| ARA_SDK | 0005c532bb03eb210e7bb490329fc6d7ba1792c7 | 24b693f89a353ed008e70c18bd934c2520df22ac578ee2236a3f68abf98df2e4 |
| ARA_API | 65ec5c43b943a48cb5446f448a0492db6af8534b | 3729436772bd333ee5859320d7593259ce9572e1b920b60e019061ff8da70615 |
| ARA_Library | d18a6a5e489816316be84a9de0eaf7307bc1abe4 | 1ce49de46dad4f95b62102600183ee03a3dc3187b3be54b5596a88c52aabdc65 |

自动化夹具复用现有 JUCE 提交 7ff644f65d7daa1428c34b9738ebb5c449dc9172 的
examples/Plugins/ARAPluginDemo.h，ISC 声明随包保留。测试包装添加增益参数和瞬时文档编辑控件，
后者修改真实 ARA modification 的 dimmed 状态，专门检查文档 archive 的恢复。
夹具使用 48 kHz 立体声源以满足该 JUCE 示例的声道与采样率要求。真实 Auto-Tune/Melodyne 四项门槛
继续单独记录。[Celemony 官方 SDK](https://github.com/Celemony/ARA_SDK)

### 宿主自动化结果

当前应用 SHA-256 为 320d084bdbea2f75d6438b3e393ef817c5f18a12cd5aea872b10af6f4efdf6ac。
同一构建的 .runtime/ara-host-reviewed-final.json 已完成六组宿主自动化，全部通过。
同名 ZIP 保存源、输出、真实托管设备捕获、工程和日志。覆盖 SDK 哈希、普通片段、无效操作
原子性、真实参考源访问和处理播放、区域/历史、文档与参数跨进程重开、部署版生产 UI。

| 观察 | 结果 |
|---|---:|
| 参考插件离线对 0.5 增益参考的最大采样误差 | 0 |
| 实际托管设备播放峰值，全部采样有限 | 0.00441818 |
| 停用后相对原始信号的最大采样误差 | 0 |
| 移动/裁剪/复制区域与提交值 | 全部一致 |
| 复制片段的源 ID / 修改 ID | 共享源，独立修改 |
| 文档修改与参数经另存、全新宿主重开的最大采样误差 | 1.05e-10 |
| 新进程恢复的增益 | 0.2999999821，目标 0.3 |
| 生产 UI 的菜单、启停、单步历史与状态反馈 | 三组通过 |
| 该专项清理失败 | 0 |

初次接入暴露两处生命周期问题。JUCE 无界面 ARA factory 回调返回后卸载了模块，修复为由
factory 包装持有模块句柄直到 uninitialise 完成。隐藏 ARA 实例的参数构造在撤销回调中创建
MODIFIERASSIGNMENTS 导致嵌套历史损坏，修复为预先创建内部状态并由宿主拥有用户手势。
片段复制还曾漏捕获最新参数，现从引擎复制入口捕获。失败 dump、修复后的重复与完整专项
保留在 .runtime/ara-smoke-*.json、ara-native-first.json、ara-history-second.json 及归档中。

### 原始 VST3 factory 核实

上一轮将 Pro 9.1.0.5 的 hasARAExtension=0 解释成缺少 ARA，该解读有误。
tests/AraFactoryProbe.cpp 直接调用 Win32 LoadLibraryExW、InitDll 和 GetPluginFactory，使用
Steinberg/Celemony SDK 接口枚举全部 class/category，查询 factory 对象及音频组件的三个
ARA 接口，并读取实际 ARAFactory 的 API 范围。组件只构造并查询接口，初始化、音频处理和
编辑器均未调用。每个插件在独立子进程中检查，报告保留返回码、完整类表和二进制 SHA-256。

Pro 9.1.0.5 的二进制 SHA-256 为 0edd25c3f7d71abd594d6e1cb4cddd4b7beef8b1a01ac19fce67300070742057。

| class | category | CID |
|---|---|---|
| Auto-Tune Pro | Audio Module Class | 56535441-5438-3141-7574-6F2D54756E65 |
| Auto-Tune ProARAFactory | ARA Main Factory Class | 11067B7F-B8DB-4306-BA51-32C1631AA19E |

IPluginFactory 对象的 IMainFactory、IPlugInEntryPoint 和 IPlugInEntryPoint2 查询均返回
0x80004002。创建已枚举的 ARA class 后，IMainFactory 成功返回 factoryID
com.Antares.AutoTune.arafactory。音频组件的 IPlugInEntryPoint 查询返回 0，
IPlugInEntryPoint2 返回 0x80004002。factory 的最低和最高 API generation 均为 2，
对应 kARAAPIGeneration_1_0_Final。ARA2 的正式枚举值为 4。

该安装采用平面 .vst3 文件，相邻 moduleinfo.json 和 Auto-Tune.moduleinfo.json 均不存在。
参考夹具也没有 moduleinfo.json，但其原始 factory 暴露三个 class、ARA2 generation 4 和
IPlugInEntryPoint2，阳性对照通过。moduleinfo 缺失已作为元数据事实保留。

JUCE 旧逻辑按 ARA class 名与音频 class 名完全相等匹配。Pro 的类名带 ARAFactory 后缀，
导致漏报。cmake/juce-vst3-ara-detection.patch 增加实际 factory.plugInName 匹配，扫描并保存
araLowestApiGeneration/araHighestApiGeneration，覆盖原始枚举和 moduleinfo 快速路径。
修复后正常扫描得到 Pro 的 ara=true、ara2=false、API 范围 2–2。ARA2 选择器按版本筛选，
尝试把该 ARA1 插件启用为 ARA2 会原子拒绝，工程修订和历史保持一致。

Artist 9.0.0、Access 9.0.0.7 和 EFX 9.0.0 的原始 factory 均只有普通音频/控制器 class，
三个 ARA 接口查询均未成功。默认 VST3 根目录未找到 Melodyne。独立原始报告为
.runtime/ara-factory-verification.json，修复后扫描与独立探测逐项比对保存在
.runtime/ara-host-reviewed-final.json 的 real_plugins.measurements。

### 版本、格式和 Graph Mode

Antares 将 Pro 9.1 列为旧版 ARA，将 Pro X 及以后列为 ARA2。本机 Pro 的 factory 范围与其
版本说明一致。Pro X 10.1 手册已有 ARA2 工作流，10.3.1 发布说明增加 Cubase/Nuendo 支持。
Studio One 的官方 ARA2 工作流明确使用 VST3，Logic 的工作流使用 Audio Units。
Pro 9.1 的官方格式列表包含 VST3、AU 和 AAX。AAX/AU 在本机的运行能力未测试。
[版本兼容表](https://help.antarestech.com/hc/en-us/articles/41108658709268-Auto-Tune-Pro-ARA2-Compatible-Host-DAWs)
[Studio One VST3 工作流](https://help.antarestech.com/hc/en-us/articles/41108899807636-How-to-Use-Auto-Tune-Pro-as-an-ARA2-Plugin-in-Studio-One)
[Logic AU 工作流](https://help.antarestech.com/hc/en-us/articles/41115595800084-How-to-Use-Auto-Tune-Pro-as-an-ARA2-Plug-In-in-Logic-Pro)
[旧版产品格式](https://help.antarestech.com/hc/en-us/articles/41115334630164-Antares-End-Of-Support-Document)
[Pro X 10.3.1 发布说明](https://www.antarestech.com/blog/auto-tune-pro-x-10-3-1-update-released)

Pro X 用户手册说明 ARA 实例默认打开 Graph Mode，音高与时间数据自动传入。
SDK 要求 ARA2 绑定先于 GUI 创建。本次查询在组件初始化和 GUI 之前已经取得明确的 ARA1
范围。结合接口声明和调用顺序可判定，该二进制的 ARA 版本上限由 factory 明确声明为 1.0。
[Pro X 用户手册](https://antares-web-frontend.sfo3.cdn.digitaloceanspaces.com/documentation/pdfs/Auto-Tune_Pro_X_User_Guide_Version_10.1.pdf)
[ARA VST3 接口约定](https://github.com/Celemony/ARA_API/blob/65ec5c43b943a48cb5446f448a0492db6af8534b/ARAVST3.h)

### 商业插件待验证项

待验证原因是本机没有暴露 ARA 2 扩展的 Auto-Tune 或 Melodyne 商业插件。

| 插件 | 源分析 | 处理后播放 | 移动/裁剪/复制 | 保存重开 |
|---|---|---|---|---|
| Auto-Tune | 待验证 | 待验证 | 待验证 | 待验证 |
| Melodyne | 待验证 | 待验证 | 待验证 | 待验证 |

test_ara.py 的 real_plugins 组及每种插件的四项 gate 均记录 pending，passed 为 null，并附原因。
宿主六组为 passed。完整报告分别统计通过、待验证、失败，pending 允许完成本次宿主验收。
无失败时退出 0，全部门槛实际通过后顶层 passed 才为 true。可用 --plugin 指定已安装副本。
--host-only 运行六组宿主检查。--only real_autotune 兼容旧调用并映射到 real_plugins。

完整 P1 用例复验为 43 项通过、1 项待验证，报告为
.runtime/p1-ara-host-reviewed-verification.json。它记录同一 SHA-256 可执行文件上的完整重放，
以及四个失败套件的完整重放。专项状态回归为 6/6，MCP 为 131/131。
上一轮原始退出码 1 和 43/44 结果保留在 .runtime/p1-pitch-B-final-regressions.json。

### 本轮实时复测

首轮回归在 stop_vst3 收到 27 个事件，包含三次 begin 和两次 end，预期为 12 个事件。
独立 HEAD c12da18 交替测试也复现了额外手势。夹具结束手势时自行将触发参数置零，随后
持续有效的自动化曲线重新断言高电平，可能再次触发。现保留高电平，显式归零后重新武装。
新增 fixture_trigger 用例在旧夹具上明确失败，修复后检查两次独立触发的 24 个完整事件，
并与 VST3/VST2 停播用例一起通过。修复提交为 c3f8934，原事件和时序门槛保持原值。

首轮 MIDI Learn 的底层推子往返最大为 7239 帧，超过原定严格小于 1600 帧的门槛。
同构建首次十次为 7/10，交替对照当前与独立 HEAD 各 10/10，中位数差 −0.114583 ms、
p95 差 +0.041667 ms。随后单独十次仅 3/10，仍有往返尖峰，尚未满足偶发放行条件。
初始失败、两轮十次和交替原始结果保存在 .runtime/ara-review-initial-failures.json、
ara-review-current-ten.json、ara-review-fader-current-ten.json 和 ara-review-alternating.json。

完整复跑的原始结果为 39 项通过、1 项待验证、4 项失败，报告为
.runtime/p1-ara-host-reviewed-final-regressions.json。其中 VCA 往返最大 4251 帧，
MIDI Learn 底层推子往返最大 4858 帧，验收上限均为严格小于 1600 帧。

| 实时用例 | 后续同构建十次 | 独立 HEAD 交替当前 / 基线 | 中位数差 | p95 差 |
|---|---:|---:|---:|---:|
| 推子 | 9/10 | 9/10 / 9/10 | −0.041667 ms | −0.270833 ms |
| VCA | 10/10 | 9/10 / 8/10 | 0 ms | −0.145833 ms |

这两项的十次及交替证据为 .runtime/ara-review-final-current-ten.json 和
ara-review-final-alternating.json，该轮未满足十次全部通过的放行条件。

动态处理器的延迟切换先遇到空捕获窗口，现等待 capturedFrames 覆盖完整观察区间，再检查
200 ms 后的稳定数据、精确延迟和采样差。旧鼓机基准工程的临时路径已缺失，从上轮证据包
恢复同一工程与三个合成鼓样本，并将原 PCM 封装到 tests/fixtures/builtin-legacy-golden.zip。
测试逐文件校验，PCM SHA-256 继续使用
e8cd43c93f40f8448104edd84f2124b04d9f369c7653829788724989fdd0d47b。
恢复后的正常渲染逐采样一致，检查数据为 .runtime/ara-review-recovered-checks.json。

采样器完整专项复跑为 20/20。频谱面板曾测得开/关中位数差 1.010417 ms，随后完整开/关
20 轮与共享时钟 10 对均通过。最终独立 HEAD 交替各 10/10，中位数差 −0.802083 ms、
p95 差 +0.208333 ms，达到十次及基线比较规则。证据为
.runtime/ara-review-sampler-recheck.json、ara-review-spectrum-confirmation-current-ten.json、
ara-review-spectrum-confirmation-shared-clock.json 和 ara-review-spectrum-confirmation-alternating.json。

最后的推子同构建十次全部通过。再次交替当前与 HEAD 各 10/10，当前中位数 1.093750 ms、
HEAD 2.270833 ms，中位数差 −1.177083 ms，p95 差 −0.041667 ms。比较程序按绝对差
≤1 ms 判定，该轮原始结果仍为未通过。中间另有一轮中位数差 +9.625 ms，其全部
数据也已保留。VCA 最终当前与 HEAD 各 10/10，中位数差 +0.020833 ms、p95 差
+0.041667 ms，满足规则。最后证据为 .runtime/ara-review-fader-confirmation-current-ten.json、
ara-review-fader-final-alternating.json 和 ara-review-vca-confirmation-alternating.json。
按 2026-11-12 用户转达的 Claude 收尾决定，约 1 ms / 11 ms 的端到端双峰记为
“已知测量方法局限”：更新落在音频块边界前后会改变往返观测，基线也有同类波动。
本轮 ARA 改动未涉及推子路径。原始失败、实际数值及绝对差判定均保留，门槛不改。
完整 P1 用例计数为 43 通过加 1 待验证，本次 ARA 宿主收尾已接受；该决定单独记录，
不把推子的原始 qualifiedEnvironmentalFlake=false 改成 true。
各轮数据见 [实时观测记录](realtime-output-observation.md#ara-收尾的已知测量方法局限)。
推子、VCA 的宿主内部时钟测量由后续独立任务安排。

    powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI -TestMidi -AnalysisTests -PitchTests -AraTests
    python tests/test_ara.py --report .runtime/ara-acceptance.json
    python tests/test_ara.py --plugin "C:\path\Auto-Tune.vst3" --report .runtime/ara-installed-copy.json
    python tests/test_ara.py --plugin "C:\path\Melodyne.vst3" --report .runtime/ara-melodyne.json
    python tests/probe_ara_factory.py --components --plugin "C:\path\Auto-Tune.vst3" --report .runtime/ara-factory-installed.json
    python tests/run_p1_regressions.py --stage ara-host-reviewed-final

## 手动验证清单

1. 在有可用的 ARA2 Auto-Tune 或 Melodyne VST3 后，先运行上述 factory 探测与指定 --plugin 的
   验收命令。确认原始 factory 范围支持 ARA2、音频组件提供 IPlugInEntryPoint2。
   在插件设置重新扫描，plugins.list {showAllFormats:true} 应报告 ara2=true，片段面板显示实际名称和版本。
2. 新建测试工程导入单音人声，启用 ARA，确认主进程提示及“插件已读取音频源”。短暂打开
   插件界面，查看音符/源分析状态。Auto-Tune 在 Graph Mode 建立明确校正，Melodyne 调整一个音符。
   出现授权对话框时记录原文和版本，关闭窗口并保留该项待验。
3. 做一个明确的音高校正，关闭插件界面。比较启用/停用两次播放，记录处理后的音高或波形差异，
   并检查面板“插件已报告分析完成”。仅源读取不足以满足分析门槛。
4. 依次移动、裁剪和复制片段。检查插件中的播放范围与宿主一致，复制片段保留其独立修改。
   用 ara.get 的 diagnostics.regions 核对提交秒数。
5. 保存并关闭测试工程，再重开。检查音高校正、插件参数、播放范围及处理后声音，测试撤销/重做
   和停用后的原音频。完成检查后关闭插件界面。
6. 内置编辑器另用真实人声试听音符边界、清音/辅音、颤音、共振峰偏移和复音回退提示。

## 待完成和未验证

Auto-Tune 和 Melodyne 各四项真实插件门槛均为待验证。用户已授权提交参考插件验证的宿主功能。
真实录音、完整人声音域、人耳音质偏好、真实插件延迟与授权、实体设备尚未验证。

## 上轮证据和清理

.runtime/pitch-ara-continuation-evidence.zip 通过全部 ZIP CRC 和条目数量校验，包含 61862 个
证据文件、逐文件 SHA-256 以及未提交 B 的源文件和补丁。归档大小为 6423558450 字节，
SHA-256 为 0251e0edef1ff2840c92bc43215290ca90374987d227278983be08bba2549697。
随后删除 1137/1137 个自建临时目录，失败 0、遗留自建目录 0。工作区原生测试进程检查为空。
既有 .runtime/mcp-ed750e9 worktree 保留，上轮未新建 worktree。
构建依赖和开发应用继续供复验使用。清单和机器汇总分别为
.runtime/pitch-ara-continuation-cleanup.json、.runtime/pitch-ara-final.json。
报告中的临时绝对路径对应 ZIP 内 temporary/ 的原目录名，归档源文件及文档快照时间在收尾清理前。

## 本轮收尾与清理

宿主、界面/MCP、自动化夹具分别提交为 4a7a9f1、cd6f7a7、c3f8934；捕获等待与持久基准
提交为 82887cb。各次提交前均执行 git diff --check。独立探测驱动、三态验收与文档另作验收提交。

本轮证据包为 .runtime/ara-host-review-evidence.zip，共 19199 个证据文件，2690066833 字节，
SHA-256 为 95ec1bc81457fc46728121ee2471c597b313c640e5aa1e232ba6db9455e45439。
全部 ZIP CRC 与条目数量检查通过，清单逐文件记录 SHA-256，包含原始失败、各轮数据、
音频捕获、工程、独立基线可执行文件与固定依赖快照、探测器和提交补丁。
归档中的源文件及报告是最终清理补记前的快照，最终提交信息以 Git 和机器汇总为准。

随后删除 924/924 个登记的自建临时目录，失败 0、遗留自建目录 0；独立 c12da18 基线
worktree 已移除，保留执行前已有的 69 个目录，以及 .runtime/mcp-ed750e9 和
.worktrees/builtin-ui 两个既有 worktree。收尾进程检查未发现本轮原生测试进程。
清理清单为 .runtime/ara-host-review-cleanup.json，完整中文验收为
.runtime/codex-briefs/pitch-ara.result.md，机器汇总为 .runtime/pitch-ara-final.json。
