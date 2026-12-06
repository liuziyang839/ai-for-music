// Generated from the C++ parameter table (src/GranularDSP.cpp) with
//   AFMBuiltinDSPTest {"type": "afm_granular", "mode": "specs"} and {"mode": "presets"}
// Browser preview only: the native host reports these specs itself. Regenerate when the table changes.
export type GranularSpec = [id: string, name: string, min: number, max: number, initial: number, step?: number, unit?: string, choices?: string];
export const GRANULAR_SPECS: GranularSpec[] = [
  ["source", "音源", 0, 6, 2, 1, "", "正弦|扫频|弦乐|人声|钟|风|导入"],
  ["position", "位置", 0, 100, 30, 0, "%"],
  ["scan", "扫描速度", -100, 100, 0, 0, "%/s"],
  ["spray", "随机位置", 0, 100, 10, 0, "%"],
  ["size", "颗粒长度", 5, 1000, 120, 0, "ms"],
  ["density", "密度", 1, 200, 24, 0, "/s"],
  ["jitter", "时间抖动", 0, 100, 30, 0, "%"],
  ["shape", "窗形", 0, 100, 100, 0, "%"],
  ["pitch", "移调", -24, 24, 0, 0, "st"],
  ["detune", "随机音高", 0, 100, 10, 0, "cent"],
  ["spread", "声像展开", 0, 100, 50, 0, "%"],
  ["attack", "起音", 1, 5000, 300, 0, "ms"],
  ["release", "释放", 10, 10000, 1500, 0, "ms"],
  ["velocity", "力度灵敏度", 0, 3, 1, 0, "×"],
  ["tone", "音色", -12, 12, 0, 0, "dB"],
  ["gain", "总音量", -48, 12, -12, 0, "dB"],
];
export const GRANULAR_SOURCES = ["正弦", "扫频", "弦乐", "人声", "钟", "风", "导入"] as const;
export const GRANULAR_LATIN = ["SINE", "SWEEP", "STRINGS", "VOICE", "BELL", "WIND", "FILE"] as const;
export const GRANULAR_ROOT_HZ = 261.6255653005986, GRANULAR_SWEEP_LOW = 130.8127826502993, GRANULAR_SWEEP_RATIO = 8;
export const GRANULAR_POLYPHONY = 16, GRANULAR_MAX_GRAINS = 768;
export const GRANULAR_LOW = 36, GRANULAR_HIGH = 96;
/** Factory sounds: [category, name]. */
export const GRANULAR_PRESETS: [string, string][] = [
  ["纹理", "弦乐云"], ["纹理", "冻结人声"], ["纹理", "元音漂移"], ["闪烁", "钟声尘埃"], ["闪烁", "玻璃颗粒"],
  ["氛围", "风声"], ["氛围", "扫频上升"], ["氛围", "低频冥想"], ["节奏", "卡顿"], ["节奏", "稀疏点描"],
];
