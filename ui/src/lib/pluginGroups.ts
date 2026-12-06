import type { AvailablePlugin } from "../bridge/types";
import type { PluginChoice } from "../plugins";
import type { PluginGrouping } from "./preferences";

export interface CatalogPlugin extends PluginChoice {
  key: string;
  format?: string;
  otherFormats?: AvailablePlugin['otherFormats'];
  manufacturer: string;
  category: string;
}

const BUILTINS: CatalogPlugin[] = [
  { key: "builtin:afm_synth", builtin: "afm_synth", name: "合成器", manufacturer: "内置", category: "合成器", instrument: true },
  { key: "builtin:afm_multisample", builtin: "afm_multisample", name: "多采样乐器", manufacturer: "内置", category: "采样音源", instrument: true },
  { key: "builtin:afm_drumsynth", builtin: "afm_drumsynth", name: "鼓合成器", manufacturer: "内置", category: "鼓与打击乐", instrument: true },
  { key: "builtin:afm_epiano", builtin: "afm_epiano", name: "电钢琴", manufacturer: "内置", category: "键盘乐器", instrument: true },
  { key: "builtin:afm_organ", builtin: "afm_organ", name: "音轮风琴", manufacturer: "内置", category: "键盘乐器", instrument: true },
  { key: "builtin:afm_physmod", builtin: "afm_physmod", name: "物理建模", manufacturer: "内置", category: "合成器", instrument: true },
  { key: "builtin:afm_granular", builtin: "afm_granular", name: "颗粒纹理", manufacturer: "内置", category: "合成器", instrument: true },
  { key: "builtin:4osc", builtin: "4osc", name: "4OSC 合成器", manufacturer: "内置", category: "合成器", instrument: true },
  { key: "builtin:drum_rack", builtin: "drum_rack", name: "鼓组采样器", manufacturer: "内置", category: "鼓与打击乐", instrument: true },
  { key: "builtin:afm_sampler", builtin: "afm_sampler", name: "采样器", manufacturer: "内置", category: "采样音源", instrument: true },
  { key: "builtin:afm_drum_machine", builtin: "afm_drum_machine", name: "鼓机", manufacturer: "内置", category: "鼓与打击乐", instrument: true },
  { key: "builtin:afm_limiter", builtin: "afm_limiter", name: "限制器", manufacturer: "内置", category: "限制与削波", instrument: false },
  { key: "builtin:afm_gate", builtin: "afm_gate", name: "门限", manufacturer: "内置", category: "门限与齿音", instrument: false },
  { key: "builtin:afm_saturator", builtin: "afm_saturator", name: "饱和", manufacturer: "内置", category: "失真与饱和", instrument: false },
  { key: "builtin:afm_multiband", builtin: "afm_multiband", name: "多段压缩", manufacturer: "内置", category: "动态处理", instrument: false },
  { key: "builtin:afm_compressor", builtin: "afm_compressor", name: "压缩器", manufacturer: "内置", category: "压缩", instrument: false },
  { key: "builtin:afm_deesser", builtin: "afm_deesser", name: "齿音消除", manufacturer: "内置", category: "门限与齿音", instrument: false },
  { key: "builtin:afm_transient", builtin: "afm_transient", name: "瞬态处理", manufacturer: "内置", category: "动态处理", instrument: false },
  { key: "builtin:afm_imager", builtin: "afm_imager", name: "立体声宽度", manufacturer: "内置", category: "立体声与空间", instrument: false },
  { key: "builtin:afm_reverb", builtin: "afm_reverb", name: "混响", manufacturer: "内置", category: "混响", instrument: false },
  { key: "builtin:afm_delay", builtin: "afm_delay", name: "延迟", manufacturer: "内置", category: "延迟", instrument: false },
  { key: "builtin:afm_modulation", builtin: "afm_modulation", name: "合唱 / 镶边 / 移相", manufacturer: "内置", category: "调制", instrument: false },
  { key: "builtin:afm_utility", builtin: "afm_utility", name: "工具", manufacturer: "内置", category: "分析与测量", instrument: false },
  { key: "builtin:afm_dynamic_eq", builtin: "afm_dynamic_eq", name: "动态均衡", manufacturer: "内置", category: "均衡与滤波", instrument: false },
  { key: "builtin:afm_convolution", builtin: "afm_convolution", name: "卷积混响", manufacturer: "内置", category: "混响", instrument: false },
  { key: "builtin:afm_amp", builtin: "afm_amp", name: "吉他箱头", manufacturer: "内置", category: "吉他与箱体", instrument: false },
  { key: "builtin:afm_tape", builtin: "afm_tape", name: "磁带与黑胶", manufacturer: "内置", category: "失真与饱和", instrument: false },
  { key: "builtin:afm_auto_filter", builtin: "afm_auto_filter", name: "自动滤波", manufacturer: "内置", category: "均衡与滤波", instrument: false },
  { key: "builtin:afm_tremolo", builtin: "afm_tremolo", name: "颤音与自动声像", manufacturer: "内置", category: "调制", instrument: false },
  { key: "builtin:afm_lofi", builtin: "afm_lofi", name: "Lo-Fi", manufacturer: "内置", category: "失真与饱和", instrument: false },
  { key: "builtin:afm_pitch_tune", builtin: "afm_pitch_tune", name: "音高修正", manufacturer: "内置", category: "音高校正与检测", instrument: false },
  { key: "builtin:afm_spectral_eq", builtin: "afm_spectral_eq", name: "均衡器（频谱）", manufacturer: "内置", category: "均衡与滤波", instrument: false },
  { key: "builtin:afm_lufs", builtin: "afm_lufs", name: "LUFS 响度表", manufacturer: "内置", category: "分析与测量", instrument: false },
  { key: "builtin:afm_spectrum", builtin: "afm_spectrum", name: "频谱仪", manufacturer: "内置", category: "分析与测量", instrument: false },
  { key: "builtin:eq", builtin: "eq", name: "均衡器", manufacturer: "内置", category: "经典", instrument: false },
  { key: "builtin:compressor", builtin: "compressor", name: "压缩器（经典）", manufacturer: "内置", category: "经典", instrument: false },
  { key: "builtin:reverb", builtin: "reverb", name: "混响（经典）", manufacturer: "内置", category: "经典", instrument: false },
  { key: "builtin:delay", builtin: "delay", name: "延迟（经典）", manufacturer: "内置", category: "经典", instrument: false },
  { key: "builtin:chorus", builtin: "chorus", name: "合唱（经典）", manufacturer: "内置", category: "经典", instrument: false },
];

// Match specific names first. A category like Dynamics can cover several functions.
const EFFECTS: [string, RegExp, RegExp?][] = [
  ["吉他与箱体", /\b(archetype|amplitube|guitar rig|helix native)\b/i, /\b(amp simulator|guitar)\b/i],
  ["均衡与滤波", /\b(eq|equalizer|pro-q\d*|filter)\b/i, /\b(eq|filter)\b/i],
  ["混响", /\b(reverb\w*|pro-r\d*|valhalla(room|vintageverb|plate|shimmer))\b/i, /\breverb\b/i],
  ["延迟", /\b(delay\w*|echo\w*|timeless|valhalladelay)\b/i, /\b(delay|echo)\b/i],
  ["压缩", /\b(compress(or|ion)?|pro-c\d*|ott|la-?2a|1176)\b/i, /\bcompress(or|ion)?\b/i],
  ["限制与削波", /\b(limiter|maximizer|clipper|pro-l\d*)\b/i, /\b(limiter|clipper)\b/i],
  ["门限与齿音", /\b(gate|de[- ]?esser|pro-g\d*|pro-ds\d*)\b/i, /\b(gate|de[- ]?esser)\b/i],
  ["音高校正与检测", /\b(auto[- ]?tune|auto[- ]?key|pitch shift|melodyne|pitch correction)\b/i, /\b(pitch|tuner)\b/i],
  ["调制", /\b(chorus|flanger|phaser|tremolo|vibrato)\b/i, /\bmodulation\b/i],
  ["失真与饱和", /\b(saturation|distortion|exciter|overdrive|saturn|tape)\b/i, /\b(distortion|saturation)\b/i],
  ["立体声与空间", /\b(imager|stereo widener|panner)\b/i, /\b(spatial|surround)\b/i],
  ["动态处理", /\b(dynamics|spectral shaper)\b/i, /\bdynamics\b/i],
  ["母带处理", /\bmastering\b/i, /\bmastering\b/i],
  ["分析与测量", /\b(analyzer|analyser|metering)\b/i, /\b(analyzer|analyser|metering)\b/i],
  ["降噪与修复", /\b(denoise|de-noise|noise reduction|restoration)\b/i, /\b(restoration|denoise)\b/i],
];

function functionCategory(plugin: AvailablePlugin): string {
  const category = plugin.category ?? "";
  if (plugin.instrument) {
    if (/\b(drum\w*|percussion)\b/i.test(plugin.name + " " + category)) return "鼓与打击乐";
    if (/\b(kontakt|realguitar|realstrat|ample guitar|ample bass)\b/i.test(plugin.name) || /\bsampler?\b/i.test(category))
      return "采样音源";
    if (/\bsynth\b/i.test(category) || /^nexus\b/i.test(plugin.name)) return "合成器";
    return "其他音源";
  }
  const match = EFFECTS.find(([, name]) => name.test(plugin.name))
    ?? EFFECTS.find(([, , tag]) => tag?.test(category));
  return match?.[0] ?? "其他效果器";
}

export function pluginCatalog(plugins: AvailablePlugin[]): CatalogPlugin[] {
  return [...plugins.map((plugin) => ({
    key: plugin.id,
    format: plugin.format,
    otherFormats: plugin.otherFormats,
    id: plugin.id,
    name: plugin.name,
    instrument: plugin.instrument,
    version: plugin.version,
    isolationSuggested: plugin.isolationSuggested,
    previousCrashCount: plugin.previousCrashCount,
    mainProcessReason: plugin.mainProcessReason,
    isolationWarning: plugin.isolationWarning,
    defaultIsolationMode: plugin.defaultIsolationMode,
    manufacturer: plugin.manufacturer?.trim() || "未知厂家",
    category: functionCategory(plugin),
  })), ...BUILTINS];
}

const alphabetical = new Intl.Collator("zh-Hans", { numeric: true, sensitivity: "base" });

export function groupPlugins(plugins: CatalogPlugin[], grouping: PluginGrouping, query = "") {
  const terms = query.trim().toLowerCase().split(/\s+/).filter(Boolean);
  const groups = new Map<string, { label: string; plugins: CatalogPlugin[] }>();
  for (const plugin of plugins) {
    const search = [plugin.name, plugin.manufacturer, plugin.category, plugin.builtin ? "" : plugin.format ?? "VST3"].join(" ").toLowerCase();
    if (!terms.every((term) => search.includes(term))) continue;
    const label = grouping === "manufacturer" ? plugin.manufacturer : plugin.category;
    const key = label.toLowerCase();
    if (!groups.has(key)) groups.set(key, { label, plugins: [] });
    groups.get(key)!.plugins.push(plugin);
  }
  return [...groups.values()].sort((a, b) => alphabetical.compare(a.label, b.label))
    .map((group) => ({ ...group, plugins: group.plugins.sort((a, b) => alphabetical.compare(a.name, b.name)) }));
}
