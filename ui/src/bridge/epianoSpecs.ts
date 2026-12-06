// Generated from the C++ parameter table (src/EPianoDSP.cpp) with
//   AFMBuiltinDSPTest {"type": "afm_epiano", "mode": "specs"} and {"mode": "presets"}
// Browser preview only: the native host reports these specs itself. Regenerate when the table changes.
export type EPianoSpec = [id: string, name: string, min: number, max: number, initial: number, step?: number, unit?: string, choices?: string];
export const EPIANO_SPECS: EPianoSpec[] = [
  ["model", "模型", 0, 1, 0, 1, "", "音叉|簧片"],
  ["voicing", "拾音偏移", 0, 100, 40, 0, "%"],
  ["bark", "拾音驱动", 0, 100, 30, 0, "%"],
  ["bell", "钟声泛音", -60, 0, -20, 0, "dB"],
  ["bellDecay", "钟声衰减", 20, 3000, 300, 0, "ms"],
  ["decay", "延音", 0.5, 30, 9, 0, "s"],
  ["release", "制音", 10, 2000, 160, 0, "ms"],
  ["velocity", "力度灵敏度", 0, 3, 1.5, 0, "×"],
  ["bass", "低音", -12, 12, 0, 0, "dB"],
  ["treble", "高音", -12, 12, 0, 0, "dB"],
  ["drive", "功放推动", 0, 24, 0, 0, "dB"],
  ["gain", "总音量", -48, 12, -15, 0, "dB"],
  ["tremRate", "颤音速度", 0.5, 10, 4.5, 0, "Hz"],
  ["tremDepth", "颤音深度", 0, 100, 0, 0, "%"],
  ["tremMode", "颤音方式", 0, 1, 0, 1, "", "声像|音量"],
  ["tune", "微调", -100, 100, 0, 0, "cent"],
];
/** The two models and the keyboard of the instrument each follows (tine like a Rhodes Stage 73, reed like a Wurlitzer 200A). */
export const EPIANO_MODELS = [
  { name: "音叉", latin: "TINE", low: 28, high: 100 },
  { name: "簧片", latin: "REED", low: 33, high: 96 },
] as const;
export const EPIANO_BELL_RATIO = 6.267;
/** Factory sounds: [category, name]. */
export const EPIANO_PRESETS: [string, string][] = [
  ["音叉", "舞台经典"], ["音叉", "柔和抒情"], ["音叉", "Suitcase 立体声"], ["音叉", "放克咆哮"], ["音叉", "水晶钟声"], ["音叉", "空心八度"],
  ["音叉", "过载舞台"], ["簧片", "簧片经典"], ["簧片", "簧片颤音"], ["簧片", "簧片咆哮"],
];
