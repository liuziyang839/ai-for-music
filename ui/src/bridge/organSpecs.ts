// Generated from the C++ parameter table (src/OrganDSP.cpp) with
//   AFMBuiltinDSPTest {"type": "afm_organ", "mode": "specs"} and {"mode": "presets"}
// Browser preview only: the native host reports these specs itself. Regenerate when the table changes.
export type OrganSpec = [id: string, name: string, min: number, max: number, initial: number, step?: number, unit?: string, choices?: string];
export const ORGAN_SPECS: OrganSpec[] = [
  ["db16", "拉杆 16'", 0, 8, 8, 1, ""],
  ["db513", "拉杆 5⅓'", 0, 8, 8, 1, ""],
  ["db8", "拉杆 8'", 0, 8, 8, 1, ""],
  ["db4", "拉杆 4'", 0, 8, 0, 1, ""],
  ["db223", "拉杆 2⅔'", 0, 8, 0, 1, ""],
  ["db2", "拉杆 2'", 0, 8, 0, 1, ""],
  ["db135", "拉杆 1⅗'", 0, 8, 0, 1, ""],
  ["db113", "拉杆 1⅓'", 0, 8, 0, 1, ""],
  ["db1", "拉杆 1'", 0, 8, 0, 1, ""],
  ["perc", "打击泛音", 0, 1, 0, 1, "", "关|开"],
  ["percHarmonic", "打击泛音音高", 0, 1, 1, 1, "", "二次|三次"],
  ["percDecay", "打击衰减", 100, 3000, 500, 0, "ms"],
  ["percLevel", "打击音量", -24, 6, 0, 0, "dB"],
  ["click", "键击声", 0, 100, 50, 0, "%"],
  ["vibrato", "颤音/合唱", 0, 6, 0, 1, "", "关|V1|V2|V3|C1|C2|C3"],
  ["leakage", "音轮串音", -100, -40, -70, 0, "dB"],
  ["drive", "箱体推动", 0, 24, 0, 0, "dB"],
  ["leslie", "Leslie", 0, 2, 1, 1, "", "关|慢|快"],
  ["hornRamp", "号角加速", 0.2, 10, 0.9, 0, "s"],
  ["drumRamp", "低音转筒加速", 0.5, 15, 5.5, 0, "s"],
  ["width", "话筒宽度", 0, 180, 120, 0, "°"],
  ["gain", "总音量", -48, 12, -18, 0, "dB"],
  ["tune", "微调", -100, 100, 0, 0, "cent"],
];
/** The nine drawbars in console order with their footage and pitch above the key (semitones). */
export const ORGAN_DRAWBARS = [
  { id: "db16", footage: "16'", semitones: -12, tip: "brown" },
  { id: "db513", footage: "5⅓'", semitones: 7, tip: "brown" },
  { id: "db8", footage: "8'", semitones: 0, tip: "white" },
  { id: "db4", footage: "4'", semitones: 12, tip: "white" },
  { id: "db223", footage: "2⅔'", semitones: 19, tip: "black" },
  { id: "db2", footage: "2'", semitones: 24, tip: "white" },
  { id: "db135", footage: "1⅗'", semitones: 28, tip: "black" },
  { id: "db113", footage: "1⅓'", semitones: 31, tip: "black" },
  { id: "db1", footage: "1'", semitones: 36, tip: "white" },
] as const;
/** Wheel frequencies 1..91 (Hz) at the nominal motor speed, from the gear ratios. */
export const ORGAN_WHEELS: number[] = [32.692308, 34.634146, 36.712329, 38.888889, 41.2, 43.636364, 46.25, 49, 51.891892, 55, 58.26087, 61.714286, 65.384615, 69.268293, 73.424658, 77.777778, 82.4, 87.272727, 92.5, 98, 103.783784, 110, 116.521739, 123.428571, 130.769231, 138.536585, 146.849315, 155.555556, 164.8, 174.545455, 185, 196, 207.567568, 220, 233.043478, 246.857143, 261.538462, 277.073171, 293.69863, 311.111111, 329.6, 349.090909, 370, 392, 415.135135, 440, 466.086957, 493.714286, 523.076923, 554.146341, 587.39726, 622.222222, 659.2, 698.181818, 740, 784, 830.27027, 880, 932.173913, 987.428571, 1046.153846, 1108.292683, 1174.794521, 1244.444444, 1318.4, 1396.363636, 1480, 1568, 1660.540541, 1760, 1864.347826, 1974.857143, 2092.307692, 2216.585366, 2349.589041, 2488.888889, 2636.8, 2792.727273, 2960, 3136, 3321.081081, 3520, 3728.695652, 3949.714286, 4189.090909, 4440, 4704, 4981.621622, 5280, 5593.043478, 5924.571429];
export const ORGAN_LOWEST_NOTE = 36, ORGAN_KEY_COUNT = 61;
/** Factory registrations: [category, name]; their drawbar settings below. */
export const ORGAN_PRESETS: [string, string][] = [["爵士", "爵士 888 打击"], ["爵士", "爵士二次打击"], ["灵魂乐", "灵魂乐 886"], ["福音", "福音全开"], ["摇滚", "摇滚咆哮"], ["摇滚", "过载全开"], ["抒情", "柔和抒情"], ["抒情", "长笛"], ["雷鬼", "雷鬼跳音"], ["氛围", "空灵高低"]];
export const ORGAN_REGISTRATIONS: Record<string, string> = {"爵士 888 打击": "888000000", "爵士二次打击": "888000000", "灵魂乐 886": "886000000", "福音全开": "888888888", "摇滚咆哮": "888800000", "过载全开": "888888888", "柔和抒情": "008600000", "长笛": "008000000", "雷鬼跳音": "008800000", "空灵高低": "800000008"};
