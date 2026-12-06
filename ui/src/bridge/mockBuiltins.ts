// Browser-preview support for the built-in devices. The parameter tables mirror
// src/BuiltinDynamicsDSP.cpp, src/BuiltinAnalysisDSP.cpp and src/SamplerDSP.cpp
// so panels can be designed and tested without the native host.
import type { BuiltinTelemetry } from "./types";
import { SYNTH_SPECS } from "./synthSpecs";
import { MULTISAMPLE_SPECS } from "./multisampleSpecs";
import { DRUMSYNTH_SPECS } from "./drumSynthSpecs";
import { EPIANO_SPECS } from "./epianoSpecs";
import { ORGAN_SPECS } from "./organSpecs";
import { PHYSMOD_SPECS } from "./physmodSpecs";
import { GRANULAR_SPECS } from "./granularSpecs";
import { tableFrame, warpedShape } from "../components/device/synthShapes";

type Spec = [id: string, name: string, min: number, max: number, initial: number, step?: number, unit?: string, choices?: string];

const limiter: Spec[] = [
  ["ceiling", "天花板", -24, 0, -1, 0, "dB"], ["gain", "增益", -24, 36, 0, 0, "dB"],
  ["release", "释放", 5, 2000, 100, 0, "ms"], ["autoRelease", "自动释放", 0, 1, 1, 1, "", "关闭|开启"],
  ["lookahead", "前瞻", .5, 5, .5, 0, "ms"], ["truePeak", "真峰值", 0, 1, 0, 1, "", "关闭|4 倍检测"],
  ["link", "立体声联动", 0, 1, 1],
];
const gate: Spec[] = [
  ["threshold", "阈值", -90, 0, -36, 0, "dB"], ["hysteresis", "回差", 0, 36, 6, 0, "dB"],
  ["attack", "启动", 0, 200, 1, 0, "ms"], ["hold", "保持", 0, 2000, 50, 0, "ms"],
  ["release", "释放", 0, 3000, 100, 0, "ms"], ["range", "衰减深度", 0, 120, 80, 0, "dB"],
  ["lookahead", "前瞻", 0, 5, 0, 0, "ms"], ["highpass", "侧链高通", 20, 20000, 20, 0, "Hz"],
  ["lowpass", "侧链低通", 20, 20000, 20000, 0, "Hz"], ["listen", "监听侧链", 0, 1, 0, 1, "", "关闭|开启"],
  ["duck", "翻转", 0, 1, 0, 1, "", "门限|闪避"],
];
const saturator: Spec[] = [
  ["curve", "曲线", 0, 4, 0, 1, "", "软削波|硬削波|磁带|电子管|波形折叠"], ["drive", "驱动", 0, 36, 6, 0, "dB"],
  ["bias", "偏置", -1, 1, 0], ["mix", "干湿比", 0, 1, 1], ["output", "输出", -36, 12, 0, 0, "dB"],
  ["autoGain", "自动增益", 0, 1, 1, 1, "", "关闭|开启"], ["oversampling", "过采样", 0, 2, 1, 1, "", "关闭|2 倍|4 倍"],
];
const compressor: Spec[] = [
  ["threshold", "阈值", -60, 0, -18, 0, "dB"], ["ratio", "比率", 1, 20, 4], ["knee", "拐点", 0, 24, 6, 0, "dB"],
  ["attack", "启动", .05, 250, 10, 0, "ms"], ["release", "释放", 5, 2500, 120, 0, "ms"],
  ["autoRelease", "自动释放", 0, 1, 0, 1, "", "关闭|开启"], ["makeup", "补偿增益", -12, 36, 0, 0, "dB"],
  ["autoMakeup", "自动补偿", 0, 1, 0, 1, "", "关闭|开启"], ["detector", "检测方式", 0, 1, 0, 1, "", "峰值|RMS"],
  ["highpass", "侧链高通", 20, 2000, 20, 0, "Hz"], ["link", "立体声联动", 0, 1, 1], ["mix", "干湿比", 0, 1, 1],
  ["listen", "监听侧链", 0, 1, 0, 1, "", "关闭|开启"],
];
const deesser: Spec[] = [
  ["frequency", "频率", 2000, 16000, 6000, 0, "Hz"], ["threshold", "阈值", -60, 0, -30, 0, "dB"],
  ["range", "最大衰减", 0, 24, 8, 0, "dB"], ["release", "释放", 10, 500, 60, 0, "ms"],
  ["mode", "模式", 0, 1, 0, 1, "", "分频|全频"], ["listen", "监听齿音", 0, 1, 0, 1, "", "关闭|开启"],
];
const transient: Spec[] = [["attack", "起音", -100, 100, 0, 0, "%"], ["sustain", "延音", -100, 100, 0, 0, "%"], ["output", "输出", -24, 12, 0, 0, "dB"]];
const imager: Spec[] = [["width", "宽度", 0, 200, 100, 0, "%"], ["monoBelow", "低频单声道", 20, 500, 20, 0, "Hz"], ["output", "输出", -24, 12, 0, 0, "dB"]];
const reverb: Spec[] = [
  ["predelay", "预延迟", 0, 250, 20, 0, "ms"], ["size", "空间大小", 0, 1, .5], ["decay", "衰减时间", .1, 20, 2, 0, "s"],
  ["damping", "高频衰减", 0, 1, .5], ["lowCut", "湿声低切", 20, 1000, 100, 0, "Hz"], ["highCut", "湿声高切", 1000, 20000, 12000, 0, "Hz"],
  ["modulation", "调制", 0, 1, .3], ["width", "宽度", 0, 1, 1], ["mix", "干湿比", 0, 1, .25],
  ["type", "空间类型", 0, 3, 0, 1, "", "大厅|房间|混响室|板式"], ["early", "早期反射", 0, 1, 0], ["diffusion", "扩散", 0, 1, .8],
  ["bassMultiplier", "低频倍率", .5, 2.5, 1, 0, "x"], ["crossover", "低频分频", 80, 1000, 300, 0, "Hz"],
  ["freeze", "冻结", 0, 1, 0, 1, "", "关闭|开启"], ["duck", "闪避", 0, 24, 0, 0, "dB"],
];
const delay: Spec[] = [
  ["time", "时间", 1, 2000, 375, 0, "ms"], ["sync", "同步速度", 0, 1, 1, 1, "", "关闭|开启"],
  ["division", "音符", 0, 11, 6, 1, "", "1/32|1/16T|1/16|1/16D|1/8T|1/8|1/8D|1/4T|1/4|1/4D|1/2|1/1"],
  ["feedback", "反馈", 0, 95, 35, 0, "%"], ["pingPong", "乒乓", 0, 1, 0, 1, "", "关闭|开启"],
  ["lowCut", "反馈低切", 20, 2000, 120, 0, "Hz"], ["highCut", "反馈高切", 1000, 20000, 8000, 0, "Hz"],
  ["modDepth", "调制深度", 0, 1, 0], ["modRate", "调制速度", .05, 5, .5, 0, "Hz"], ["duck", "闪避", 0, 24, 0, 0, "dB"],
  ["width", "宽度", 0, 1, 1], ["mix", "干湿比", 0, 1, .3],
];
const modulation: Spec[] = [
  ["mode", "模式", 0, 2, 0, 1, "", "合唱|镶边|移相"], ["rate", "速度", .01, 10, .8, 0, "Hz"], ["depth", "深度", 0, 1, .5],
  ["delay", "基础延迟", .1, 30, 7, 0, "ms"], ["feedback", "反馈", -95, 95, 0, 0, "%"], ["stages", "级数", 0, 4, 1, 1, "", "2|4|6|8|12"],
  ["voices", "声部", 1, 4, 2, 1], ["spread", "立体声相位差", 0, 180, 90, 0, "°"], ["mix", "干湿比", 0, 1, .5],
];
const utility: Spec[] = [
  ["gain", "增益", -60, 24, 0, 0, "dB"], ["pan", "平衡", -100, 100, 0, 0, "%"],
  ["invertLeft", "左声道反相", 0, 1, 0, 1, "", "关闭|开启"], ["invertRight", "右声道反相", 0, 1, 0, 1, "", "关闭|开启"],
  ["channels", "声道", 0, 4, 0, 1, "", "立体声|只用左|只用右|左右互换|单声道"], ["dcBlock", "去直流", 0, 1, 0, 1, "", "关闭|开启"],
];
const deqLabels = ["一段", "二段", "三段", "四段"], deqFrequencies = [120, 500, 3000, 7000];
const dynamicEq: Spec[] = [
  ...deqLabels.flatMap((label, i): Spec[] => [
    [`b${i + 1}.enabled`, `${label}启用`, 0, 1, i === 1 || i === 2 ? 1 : 0, 1, "", "关闭|启用"],
    [`b${i + 1}.type`, `${label}类型`, 0, 2, 0, 1, "", "钟形|低架|高架"],
    [`b${i + 1}.frequency`, `${label}频率`, 20, 20000, deqFrequencies[i], 0, "Hz"], [`b${i + 1}.q`, `${label}Q`, .1, 18, 1],
    [`b${i + 1}.gain`, `${label}静态增益`, -24, 24, i === 1 ? -2 : 0, 0, "dB"], [`b${i + 1}.threshold`, `${label}阈值`, -60, 0, -24, 0, "dB"],
    [`b${i + 1}.ratio`, `${label}比率`, 1, 20, 4], [`b${i + 1}.range`, `${label}动态范围`, -24, 24, -6, 0, "dB"],
  ]),
  ["attack", "启动", .1, 200, 5, 0, "ms"], ["release", "释放", 5, 2000, 120, 0, "ms"], ["output", "输出", -24, 12, 0, 0, "dB"],
];
const convolution: Spec[] = [
  ["source", "脉冲响应", 0, 4, 2, 1, "", "载入的文件|小房间|中厅|大厅|板式"], ["length", "长度", 10, 100, 100, 0, "%"],
  ["reverse", "反向", 0, 1, 0, 1, "", "关闭|开启"], ["predelay", "预延迟", 0, 250, 0, 0, "ms"],
  ["lowCut", "湿声低切", 20, 1000, 20, 0, "Hz"], ["highCut", "湿声高切", 1000, 20000, 20000, 0, "Hz"],
  ["width", "宽度", 0, 1, 1], ["gain", "湿声增益", -24, 12, 0, 0, "dB"], ["mix", "干湿比", 0, 1, .25],
];
const amp: Spec[] = [
  ["model", "前级", 0, 2, 1, 1, "", "清音|轻失真|高增益"], ["gain", "增益", 0, 48, 18, 0, "dB"], ["bass", "低音", -12, 12, 0, 0, "dB"],
  ["mid", "中音", -12, 12, 0, 0, "dB"], ["treble", "高音", -12, 12, 0, 0, "dB"], ["presence", "临场感", 0, 12, 3, 0, "dB"],
  ["cabinet", "箱体", 0, 3, 2, 1, "", "关闭|1x12 开背|2x12|4x12"], ["output", "输出", -36, 12, -6, 0, "dB"], ["mix", "干湿比", 0, 1, 1],
];
const tape: Spec[] = [
  ["mode", "类型", 0, 1, 0, 1, "", "磁带|黑胶"], ["drive", "驱动", 0, 24, 6, 0, "dB"], ["speed", "带速", 0, 2, 1, 1, "", "7.5 ips|15 ips|30 ips"],
  ["wow", "抖晃（慢）", 0, 1, .2], ["flutter", "抖晃（快）", 0, 1, .2], ["noise", "底噪", -96, -30, -72, 0, "dB"],
  ["crackle", "爆豆", 0, 1, .3], ["wear", "磨损", 0, 1, .3], ["seed", "随机种子", 0, 999, 1, 1],
  ["output", "输出", -24, 12, 0, 0, "dB"], ["mix", "干湿比", 0, 1, 1],
];
const autoFilter: Spec[] = [
  ["type", "类型", 0, 3, 0, 1, "", "低通|高通|带通|陷波"], ["cutoff", "截止频率", 20, 20000, 1000, 0, "Hz"],
  ["resonance", "共振 Q", .5, 12, .7071], ["drive", "驱动", 0, 24, 0, 0, "dB"], ["rate", "LFO 速度", .01, 20, 1, 0, "Hz"],
  ["sync", "LFO 同步", 0, 1, 0, 1, "", "关闭|开启"], ["division", "LFO 音符", 0, 11, 8, 1, "", "1/32|1/16T|1/16|1/16D|1/8T|1/8|1/8D|1/4T|1/4|1/4D|1/2|1/1"],
  ["shape", "LFO 波形", 0, 3, 0, 1, "", "正弦|三角|方波|随机阶梯"], ["depth", "LFO 深度", 0, 4, 1, 0, "oct"],
  ["spread", "立体声相位差", 0, 180, 0, 0, "°"], ["envelope", "包络量", -4, 4, 0, 0, "oct"],
  ["attack", "包络启动", .1, 100, 5, 0, "ms"], ["release", "包络释放", 5, 1000, 150, 0, "ms"], ["mix", "干湿比", 0, 1, 1],
];
const tremolo: Spec[] = [
  ["mode", "模式", 0, 1, 0, 1, "", "颤音|自动声像"], ["rate", "速度", .05, 20, 4, 0, "Hz"], ["sync", "同步速度", 0, 1, 0, 1, "", "关闭|开启"],
  ["division", "音符", 0, 11, 5, 1, "", "1/32|1/16T|1/16|1/16D|1/8T|1/8|1/8D|1/4T|1/4|1/4D|1/2|1/1"], ["depth", "深度", 0, 1, .5],
  ["shape", "波形", 0, 2, 0, 1, "", "正弦|三角|方波"], ["spread", "立体声相位差", 0, 180, 0, 0, "°"],
];
const lofi: Spec[] = [
  ["bits", "位深", 1, 24, 8, 0, "bit"], ["rate", "采样率", 500, 48000, 11025, 0, "Hz"], ["antiAlias", "抗混叠", 0, 1, 0, 1, "", "关闭|开启"],
  ["drive", "驱动", 0, 24, 0, 0, "dB"], ["output", "输出", -24, 12, 0, 0, "dB"], ["mix", "干湿比", 0, 1, 1],
];
const bandLabels = ["一段", "二段", "三段", "四段"];
const multiband: Spec[] = [
  ["bands", "频段数", 3, 4, 3, 1], ["crossover1", "低分频", 20, 20000, 120, 0, "Hz"],
  ["crossover2", "中分频", 20, 20000, 2500, 0, "Hz"], ["crossover3", "高分频", 20, 20000, 8000, 0, "Hz"],
  ...bandLabels.flatMap((label, i): Spec[] => [
    [`b${i + 1}.downThreshold`, label + "下压阈值", -80, 0, -18, 0, "dB"], [`b${i + 1}.downRatio`, label + "下压比率", 1, 20, 1],
    [`b${i + 1}.upThreshold`, label + "上压阈值", -80, 0, -42, 0, "dB"], [`b${i + 1}.upRatio`, label + "上压比率", 1, 20, 1],
    [`b${i + 1}.attack`, label + "启动", .1, 200, 10, 0, "ms"], [`b${i + 1}.release`, label + "释放", 1, 2000, 100, 0, "ms"],
    [`b${i + 1}.gain`, label + "增益", -24, 24, 0, 0, "dB"], [`b${i + 1}.solo`, label + "独奏", 0, 1, 0, 1, "", "关闭|开启"],
    [`b${i + 1}.bypass`, label + "旁路", 0, 1, 0, 1, "", "关闭|开启"],
  ]),
];
const analysis = (source: number): Spec[] => [
  ["fftSize", "FFT 大小", 0, 4, 2, 1, "", "1024|2048|4096|8192|16384"], ["averageMs", "平均时间", 50, 5000, 500, 0, "ms"],
  ["slope", "显示斜率", 0, 6, 4.5, 0, "dB/oct"], ["channelMode", "分析声道", 0, 1, 0, 1, "", "立体声|M/S"],
  ["freeze", "冻结频谱", 0, 1, 0, 1, "", "实时|冻结"], ["source", "频谱来源", 0, 2, source, 1, "", "输入前|输出后|两者"],
  ["peakHold", "峰值保持", 0, 1, 1, 1, "", "关闭|保持"],
];
const eqDefaults = [60, 120, 250, 500, 1000, 2500, 6000, 12000];
const spectralEq: Spec[] = [
  ...eqDefaults.flatMap((f, i): Spec[] => {
    const n = i + 1;
    return [
      [`b${n}.enabled`, `第 ${n} 段启用`, 0, 1, 0, 1, "", "关闭|启用"],
      [`b${n}.type`, `第 ${n} 段类型`, 0, 7, 0, 1, "", "钟形|低架|高架|低切|高切|带阻|带通|倾斜"],
      [`b${n}.frequency`, `第 ${n} 段频率`, 20, 24000, f, 0, "Hz"], [`b${n}.gain`, `第 ${n} 段增益`, -24, 24, 0, 0, "dB"],
      [`b${n}.q`, `第 ${n} 段 Q`, .1, 18, .70710678], [`b${n}.slope`, `第 ${n} 段斜率`, 6, 96, 12, 6, "dB/oct"],
      [`b${n}.channel`, `第 ${n} 段声道`, 0, 4, 0, 1, "", "立体声|Mid|Side|只左|只右"],
      [`b${n}.solo`, `第 ${n} 段独奏`, 0, 1, 0, 1, "", "关闭|独奏"],
    ];
  }),
  ...analysis(2),
  ["phase", "相位模式", 0, 1, 0, 1, "", "最小相位|线性相位"], ["output", "输出增益", -24, 24, 0, 0, "dB"],
];
const loudness: Spec[] = [["target", "目标响度", -30, 0, -14, 0, "LUFS"], ["running", "积分测量", 0, 1, 1, 1, "", "暂停|测量"]];
const samplerSlot: Spec[] = [
  ["mode", "模式", 0, 2, 0, 1, "", "经典|单次触发|切片"], ["root", "根音", 0, 127, 60, 1],
  ["keyTrack", "键盘跟踪", 0, 1, 1, 1, "", "关闭|开启"], ["tune", "音高", -48, 48, 0, 0, "st"],
  ["start", "起点", 0, 30, 0, 0, "s"], ["end", "终点", 0, 30, 2.4, 0, "s"], ["loop", "循环", 0, 1, 0, 1, "", "关闭|开启"],
  ["loopStart", "循环起点", 0, 30, .6, 0, "s"], ["loopEnd", "循环终点", 0, 30, 1.8, 0, "s"],
  ["crossfade", "循环交叉淡化", 0, 1000, 5, 0, "ms"], ["attack", "音量启动", 0, 5000, 4, 0, "ms"],
  ["decay", "音量衰减", 0, 5000, 400, 0, "ms"], ["sustain", "音量持续", 0, 1, .7], ["release", "音量释放", 0, 10000, 250, 0, "ms"],
  ["filter", "滤波器", 0, 3, 1, 1, "", "关闭|低通|高通|带通"], ["cutoff", "截止频率", 20, 20000, 6000, 0, "Hz"],
  ["resonance", "谐振", .1, 10, .70710678], ["filterAttack", "滤波启动", 0, 5000, 0, 0, "ms"],
  ["filterDecay", "滤波衰减", 0, 5000, 300, 0, "ms"], ["filterSustain", "滤波持续", 0, 1, 0],
  ["filterRelease", "滤波释放", 0, 10000, 50, 0, "ms"], ["filterAmount", "滤波包络深度", -8, 8, 0, 0, "oct"],
  ["velocity", "力度灵敏度", 0, 1, 1], ["gain", "音量", -60, 12, 0, 0, "dB"], ["pan", "声像", -1, 1, 0],
  ["choke", "静音组", 0, 16, 0, 1], ["muted", "静音", 0, 1, 0, 1, "", "关闭|开启"], ["output", "输出总线", 0, 31, 0, 1],
];
const samplerGlobals: Spec[] = [["polyphony", "复音数", 1, 64, 16, 1], ["mono", "单音", 0, 1, 0, 1, "", "复音|单音"], ["glide", "滑音", 0, 2000, 0, 0, "ms"]];
const slots = (count: number, label: (i: number) => string) => Array.from({ length: count }, (_, i) =>
  samplerSlot.map(([id, name, ...rest]): Spec => [`p${i + 1}.${id}`, `${label(i)}${name}`, ...rest]));
const prefix = (i: number) => `第 ${i + 1} 垫 `;

export const MOCK_BUILTINS: Record<string, { name: string; instrument: boolean; specs: Spec[] }> = {
  afm_limiter: { name: "限制器", instrument: false, specs: limiter },
  afm_gate: { name: "门限", instrument: false, specs: gate },
  afm_saturator: { name: "饱和", instrument: false, specs: saturator },
  afm_multiband: { name: "多段压缩", instrument: false, specs: multiband },
  afm_compressor: { name: "压缩器", instrument: false, specs: compressor },
  afm_deesser: { name: "齿音消除", instrument: false, specs: deesser },
  afm_transient: { name: "瞬态处理", instrument: false, specs: transient },
  afm_imager: { name: "立体声宽度", instrument: false, specs: imager },
  afm_reverb: { name: "混响", instrument: false, specs: reverb },
  afm_delay: { name: "延迟", instrument: false, specs: delay },
  afm_modulation: { name: "调制", instrument: false, specs: modulation },
  afm_utility: { name: "工具", instrument: false, specs: utility },
  afm_dynamic_eq: { name: "动态均衡", instrument: false, specs: dynamicEq },
  afm_convolution: { name: "卷积混响", instrument: false, specs: convolution },
  afm_amp: { name: "吉他箱头", instrument: false, specs: amp },
  afm_tape: { name: "磁带与黑胶", instrument: false, specs: tape },
  afm_auto_filter: { name: "自动滤波", instrument: false, specs: autoFilter },
  afm_tremolo: { name: "颤音与自动声像", instrument: false, specs: tremolo },
  afm_lofi: { name: "Lo-Fi", instrument: false, specs: lofi },
  afm_spectral_eq: { name: "均衡器（频谱）", instrument: false, specs: spectralEq },
  afm_lufs: { name: "响度表", instrument: false, specs: loudness },
  afm_spectrum: { name: "频谱仪", instrument: false, specs: analysis(1) },
  afm_sampler: { name: "采样器", instrument: true, specs: [...samplerGlobals, ...slots(1, prefix).flat()] },
  afm_drum_machine: { name: "鼓机", instrument: true, specs: [...samplerGlobals, ...slots(16, prefix).flat()] },
  afm_synth: { name: "合成器", instrument: true, specs: SYNTH_SPECS },
  afm_multisample: { name: "多采样乐器", instrument: true, specs: MULTISAMPLE_SPECS },
  afm_drumsynth: { name: "鼓合成器", instrument: true, specs: DRUMSYNTH_SPECS },
  afm_epiano: { name: "电钢琴", instrument: true, specs: EPIANO_SPECS },
  afm_organ: { name: "音轮风琴", instrument: true, specs: ORGAN_SPECS },
  afm_physmod: { name: "物理建模", instrument: true, specs: PHYSMOD_SPECS },
  afm_granular: { name: "颗粒纹理", instrument: true, specs: GRANULAR_SPECS },
};

/** Preview of plugin.telemetry {"wavetable": n}: frames of a built-in table. */
export function mockSynthWavetable(table: number, frames = 12, points = 96) {
  return { table, frames: Array.from({ length: frames }, (_, f) => tableFrame(table, f / Math.max(1, frames - 1), points)) };
}

export function mockBuiltinParameters(type: string, values: Record<string, number>) {
  const info = MOCK_BUILTINS[type];
  if (!info) return null;
  return info.specs.map(([id, name, minimum, maximum, initial, step = 0, unit = "", choices = ""]) => {
    const normalized = values[id] ?? (initial - minimum) / (maximum - minimum);
    const value = minimum + normalized * (maximum - minimum);
    const options = choices ? choices.split("|") : undefined;
    const text = options ? options[Math.round(value)] ?? "" : `${value.toFixed(step >= 1 ? 0 : 2)}${unit ? " " + unit : ""}`;
    return { id, name, label: unit, normalized, text, minimum, maximum, defaultValue: initial, step, unit, choices: options };
  });
}

export function mockBuiltinText(type: string, id: string, normalized: number) {
  return mockBuiltinParameters(type, { [id]: normalized })?.find((p) => p.id === id)?.text ?? "";
}

// Synthetic, slowly moving telemetry so meters and curves animate in preview.
const pink = (f: number, t: number, tilt = 0) => -46 - 3 * Math.log2(f / 1000) + tilt
  + 6 * Math.exp(-((Math.log2(f / 110)) ** 2) * 2) + 4 * Math.exp(-((Math.log2(f / 2600)) ** 2) * 3)
  + 2 * Math.sin(t * 1.7 + Math.log2(f) * 2.3);
export function mockBuiltinTelemetry(type: string, instanceId: string, values: Record<string, number>): BuiltinTelemetry {
  const t = performance.now() / 1000;
  const base: BuiltinTelemetry = { instanceId, type, latencySamples: type === "afm_limiter" ? 24 : 0, sampleRate: 48000 };
  const wobble = (k: number) => 0.5 + 0.5 * Math.sin(t * (1.3 + k * 0.37) + k);
  if (type === "afm_limiter") return { ...base, gainReductionDb: [Math.max(0, 7 * wobble(0) ** 3 - .4 + .8 * Math.sin(t * 9) ** 8)] };
  if (type === "afm_gate") return { ...base, gainReductionDb: [Math.sin(t * 2.1) > .3 ? 0 : 80 * Math.min(1, (.3 - Math.sin(t * 2.1)) * 4)] };
  if (type === "afm_multiband") return { ...base, gainReductionDb: [0, 1, 2, 3].map((k) => 8 * wobble(k) ** 2), upwardGainDb: [0, 1, 2, 3].map((k) => 3 * wobble(k + 4)) };
  if (type === "afm_reverb") {
    const spec = reverb.find((x) => x[0] === "duck")!;
    const duck = (values.duck ?? 0) * spec[3];
    return { ...base, gainReductionDb: [duck * Math.max(0, Math.sin(t * 1.1)) ** 2] };
  }
  if (type === "afm_saturator" || type === "afm_modulation" || type === "afm_utility"
    || type === "afm_amp" || type === "afm_tape" || type === "afm_lofi") return base;
  if (type === "afm_convolution") return { ...base, latencySamples: 256, impulseSeconds: 2.1,
    impulseEnvelopeDb: Array.from({ length: 200 }, (_, i) => Math.max(-90, -i * .42 - 2 * Math.abs(Math.sin(i * 1.7)))) } as BuiltinTelemetry;
  if (type === "afm_auto_filter") return { ...base, upwardGainDb: [Math.sin(t * 2 * Math.PI * .5)], tempoBpm: 120 } as BuiltinTelemetry;
  if (type === "afm_tremolo") return { ...base, tempoBpm: 120 } as BuiltinTelemetry;
  if (type === "afm_delay") return { ...base, gainReductionDb: [Math.max(0, 9 * Math.sin(t * 1.4)) ** 1.5 / 3], tempoBpm: 120 } as BuiltinTelemetry;
  if (type === "afm_dynamic_eq") return { ...base, gainReductionDb: [0, 0, 5 * wobble(3) ** 3, 0], upwardGainDb: [0, 0, 0, 0] };
  if (type === "afm_compressor") return { ...base, gainReductionDb: [6 * wobble(1) ** 2], autoMakeupDb: 6.75 };
  if (type === "afm_deesser") return { ...base, gainReductionDb: [Math.max(0, 8 * Math.sin(t * 3.1) ** 6)] };
  if (type === "afm_transient") return { ...base, gainReductionDb: [3 * wobble(2) ** 4], upwardGainDb: [6 * Math.max(0, Math.sin(t * 7)) ** 8] };
  if (type === "afm_imager") return { ...base, correlation: .55 + .35 * Math.sin(t * .8) };
  if (type === "afm_synth") {
    const spec = (id: string) => SYNTH_SPECS.find((s) => s[0] === id)!;
    const value = (id: string) => { const [, , min, max, initial] = spec(id); return min + (values[id] ?? (initial - min) / (max - min)) * (max - min); };
    const shapes = ["a", "b", "c"].map((k) => warpedShape(Math.round(value(`${k}.table`)), value(`${k}.position`), Math.round(value(`${k}.warp`)),
      value(`${k}.warpAmount`), 128));
    const phases = [0, 1, 2, 3, 4, 5].map((i) => (t * value(`lfo${i + 1}.rate`)) % 1);
    // A note played every two seconds: envelope stages and times, a swept wavetable position and cutoff, an arp step.
    const cycle = t % 2, stage = cycle < .05 ? 1 : cycle < 1.4 ? 4 : 5, stageTime = stage === 1 ? cycle : stage === 4 ? cycle - .05 : cycle - 1.4;
    const swing = .5 + .5 * Math.sin(t * 1.7);
    return { ...base, voices: 3, peak: .35 + .1 * Math.sin(t * 2), envelopes: [.8 + .1 * Math.sin(t), wobble(1), wobble(2), wobble(3)],
      envelopeStages: [stage, stage, stage, stage], envelopeTimes: [stageTime, stageTime, stageTime, stageTime],
      oscillatorPositions: ["a", "b", "c"].map((k) => value(`${k}.on`) >= .5 ? Math.max(0, Math.min(1, value(`${k}.position`) * .6 + swing * .4)) : -1),
      filterCutoffs: [1, 2].map((f) => value(`f${f}.on`) >= .5 ? Math.min(20000, value(`f${f}.cutoff`) * (.25 + .5 * swing)) : 0),
      arpNote: value("arp.on") >= .5 ? 60 + [0, 4, 7, 12][Math.floor(t * 4) % 4] : -1,
      lfos: phases.map((phase) => Math.sin(phase * Math.PI * 2)), lfoPhases: phases, oscillatorShapes: shapes,
      // Two cycles of oscillator A, breathing a little, stand in for the engine's live output.
      scope: Array.from({ length: 192 }, (_, i) => (.45 + .12 * Math.sin(t * 1.3)) * shapes[0][Math.floor((i / 96) % 1 * 128)]), scopeHz: 220 };
  }
  const frequenciesHz = Array.from({ length: 256 }, (_, i) => 20 * Math.pow(1000, i / 255));
  const spectrum = {
    fftSize: 4096, binWidthHz: 11.7, frequenciesHz, slopeDbPerOctave: 4.5, channelMode: "stereo",
    channels: [{ name: "输出", averageDb: frequenciesHz.map((f) => pink(f, t)), peakHoldDb: frequenciesHz.map((f) => pink(f, 0) + 6),
      peakFrequencyHz: 110, peakLevelDbFS: -9.4 }],
  };
  if (type === "afm_spectrum") return { ...base, fftFrames: Math.floor(t * 30), spectrum };
  if (type === "afm_spectral_eq") {
    const responseHz = Array.from({ length: 200 }, (_, i) => 20 * Math.pow(1200, i / 199));
    const bands = Array.from({ length: 8 }, (_, i) => {
      const get = (name: string, min: number, max: number, fallback: number) => min + (values[`b${i + 1}.${name}`] ?? (fallback - min) / (max - min)) * (max - min);
      return { enabled: get("enabled", 0, 1, 0), type: get("type", 0, 7, 0), frequency: get("frequency", 20, 24000, eqDefaults[i]),
        gain: get("gain", -24, 24, 0), q: get("q", .1, 18, .70710678), slope: get("slope", 6, 96, 12), channel: get("channel", 0, 4, 0), solo: get("solo", 0, 1, 0) };
    });
    const shape = (f: number) => bands.reduce((sum, b) => {
      if (b.enabled < .5) return sum;
      const octaves = Math.log2(f / b.frequency), width = 1 / Math.max(.1, b.q);
      const kind = Math.round(b.type);
      if (kind === 1) return sum + b.gain / (1 + Math.exp(octaves * 4));
      if (kind === 2) return sum + b.gain / (1 + Math.exp(-octaves * 4));
      if (kind === 3) return sum + (octaves < 0 ? octaves * b.slope : 0);
      if (kind === 4) return sum + (octaves > 0 ? -octaves * b.slope : 0);
      return sum + b.gain * Math.exp(-((octaves / width) ** 2) * 2);
    }, 0);
    const curve = responseHz.map(shape);
    const response = { frequenciesHz: responseHz, leftDb: curve, rightDb: curve, midDb: curve, sideDb: curve.map(() => 0),
      bands: bands as unknown as Record<string, number>[] };
    const outputDb = -24 + (values.output ?? .5) * 48;
    return { ...base, fftFrames: Math.floor(t * 30), response, outputPeakDb: -9 + outputDb + 3 * Math.sin(t * 2.3), spectrum: { ...spectrum, channels: [
      { ...spectrum.channels[0], name: "输入前", averageDb: frequenciesHz.map((f) => pink(f, t, -2)) },
      { ...spectrum.channels[0], name: "输出后" }] } };
  }
  if (type === "afm_lufs") {
    const target = -30 + (values.target ?? 16 / 30) * 30;
    const history = Array.from({ length: 120 }, (_, i) => [i, -16 + 3 * Math.sin(i / 9 + t * .2), -15 + 1.5 * Math.sin(i / 17)]);
    return { ...base, targetLUFS: target, loudness: { seconds: 63.2, momentary: -13.1 + 2 * Math.sin(t), shortTerm: -14.4 + Math.sin(t / 3),
      integrated: -14.9, lra: 5.2, truePeakDbTP: -1.3, maximumMomentary: -9.8, maximumShortTerm: -11.6, history } };
  }
  return base;
}

/** Preview-only sample content: synthetic waveforms named like the generated 808 kit. */
export function mockSamplerContent(type: string, instanceId: string) {
  const names = type === "afm_drum_machine"
    ? ["底鼓", "军鼓", "拍手", "闭镲", "开镲", "低通鼓", "中通鼓", "牛铃", "边击", "沙锤", "高通鼓", "镲片"]
    : ["钢琴 C3"];
  const wave = (kind: number) => Array.from({ length: 220 }, (_, i) => {
    const t = i / 220;
    const decay = Math.exp(-t * (kind === 0 ? 6 : kind < 3 ? 12 : 22 + kind));
    return Math.min(1, decay * (kind === 0 ? .95 : .7 + .3 * Math.abs(Math.sin(i * 1.7 + kind))));
  });
  return { instanceId, type, pads: names.map((name, slot) => ({
    slot, note: type === "afm_drum_machine" ? 36 + slot : 60, name, file: `${name}.wav`, missing: false,
    seconds: type === "afm_drum_machine" ? .4 + (slot % 4) * .15 : 2.4, sampleRate: 48000, waveform: wave(type === "afm_drum_machine" ? slot : 1),
    detectedRoot: 60, gainDb: 0, pan: 0, tune: 0, choke: slot === 3 || slot === 4 ? 1 : 0, startSeconds: 0, endSeconds: 0, muted: false, gated: false,
  })) };
}
