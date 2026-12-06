// Generated from the C++ parameter table (src/PhysModDSP.cpp) with
//   AFMBuiltinDSPTest {"type": "afm_physmod", "mode": "specs"} and {"mode": "presets"}
// Browser preview only: the native host reports these specs itself. Regenerate when the table changes.
export type PhysModSpec = [id: string, name: string, min: number, max: number, initial: number, step?: number, unit?: string, choices?: string];
export const PHYSMOD_SPECS: PhysModSpec[] = [
  ["model", "模型", 0, 1, 0, 1, "", "拨弦|敲击"],
  ["material", "材质", 0, 3, 0, 1, "", "木琴|金属条|钟|鼓膜"],
  ["decay", "延音", 0.1, 30, 4, 0, "s"],
  ["damping", "高频阻尼", 0, 100, 40, 0, "%"],
  ["hardness", "硬度", 0, 100, 50, 0, "%"],
  ["position", "激励位置", 2, 50, 18, 0, "%"],
  ["body", "共鸣体", 0, 100, 30, 0, "%"],
  ["release", "制音", 10, 3000, 250, 0, "ms"],
  ["velocity", "力度灵敏度", 0, 3, 1, 0, "×"],
  ["tone", "音色", -12, 12, 0, 0, "dB"],
  ["spread", "声像展开", 0, 100, 30, 0, "%"],
  ["gain", "总音量", -48, 12, -18, 0, "dB"],
  ["tune", "微调", -100, 100, 0, 0, "cent"],
];
/** Struck materials: mode [frequency ratio, level] (tuned bar 1:4:10, Euler-Bernoulli free bar, Hemony bell, membrane Bessel zeros). */
export const PHYSMOD_MATERIALS = [
  { name: "木琴", latin: "BAR 1:4:10", modes: [[1, 1], [4, 0.45], [10, 0.2]] },
  { name: "金属条", latin: "FREE BAR", modes: [[1, 1], [2.756, 0.7], [5.404, 0.5], [8.933, 0.35], [13.344, 0.25]] },
  { name: "钟", latin: "BELL", modes: [[0.5, 0.45], [1, 1], [1.2, 0.7], [1.5, 0.5], [2, 0.8], [2.5, 0.35], [3, 0.25]] },
  { name: "鼓膜", latin: "MEMBRANE", modes: [[1, 1], [1.594, 0.8], [2.136, 0.65], [2.296, 0.55], [2.653, 0.45], [2.918, 0.4], [3.156, 0.35]] },
] as const;
/** Body resonances [Hz, Q, weight]. */
export const PHYSMOD_BODY: readonly (readonly [number, number, number])[] = [[98, 12, 2], [204, 10, 1.5], [412, 8, 1]];
export const PHYSMOD_TONE_CORNER = 2000;
/** The window's keyboard: 61 keys C2-C7. */
export const PHYSMOD_LOW = 36, PHYSMOD_HIGH = 96;
/** Factory sounds: [category, name]. */
export const PHYSMOD_PRESETS: [string, string][] = [
  ["拨弦", "尼龙吉他"], ["拨弦", "钢弦吉他"], ["拨弦", "竖琴"], ["拨弦", "大键琴"], ["拨弦", "拨弦贝斯"],
  ["敲击", "马林巴"], ["敲击", "颤音琴"], ["敲击", "钢片琴"], ["敲击", "教堂钟"], ["敲击", "手鼓"],
];
