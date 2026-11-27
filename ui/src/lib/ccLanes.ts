// Controller lanes under the piano roll (Cubase controller lanes / Logic MIDI Draw).
import type { MidiPoint } from "../bridge/types";

export const CC_LANES: { lane: string; label: string }[] = [
  { lane: "cc1", label: "调制轮" },
  { lane: "cc11", label: "表情" },
  { lane: "cc7", label: "音量" },
  { lane: "cc10", label: "声像" },
  { lane: "cc64", label: "延音踏板" },
  { lane: "cc2", label: "气息" },
  { lane: "cc74", label: "亮度 / 滤波" },
  { lane: "pitchbend", label: "弯音" },
  { lane: "chanpressure", label: "通道触后" },
];
export function ccLabel(lane: string) {
  return CC_LANES.find((l) => l.lane === lane)?.label ?? (lane.startsWith("cc") ? `CC ${lane.slice(2)}` : lane === "program" ? "音色切换" : lane);
}
/** Value range of a controller lane: pitch bend is -1..1, everything else 0..127. */
export function laneRange(lane: string): [number, number] {
  return lane === "pitchbend" ? [-1, 1] : [0, 127];
}

export type ExprKind = "pitchbend" | "pressure" | "timbre";
export const EXPR_KINDS: { id: ExprKind; label: string; short: string; note: string; range: [number, number] }[] = [
  { id: "pitchbend", label: "逐音弯音", short: "弯音", note: "单位：半音（±12 显示）", range: [-12, 12] },
  { id: "pressure", label: "逐音压力", short: "压力", note: "0–127", range: [0, 127] },
  { id: "timbre", label: "逐音音色（CC74）", short: "音色", note: "0–127", range: [0, 127] },
];

/** Held-value staircase for drawing: each value lasts until the next point, the last one to the clip end. */
export function stepPoints(points: MidiPoint[], end: number): MidiPoint[] {
  const out: MidiPoint[] = [];
  points.forEach((p, i) => {
    if (i > 0) out.push({ beat: p.beat, value: points[i - 1].value });
    out.push(p);
  });
  if (points.length) out.push({ beat: Math.max(end, points[points.length - 1].beat), value: points[points.length - 1].value });
  return out;
}
