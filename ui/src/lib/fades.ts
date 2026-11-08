import type { Clip, FadeCurve } from "../bridge/types";

export type FadeSide = "in" | "out";

export const fadeNames: Record<FadeCurve, string> = {
  linear: "线性", equal_power: "正弦", smooth: "S 形", slow: "缓起",
};

export function fadeGain(curve: FadeCurve | undefined, phase: number): number {
  const angle = phase * Math.PI / 2;
  switch (curve) {
    case "equal_power": return Math.sin(angle);
    case "slow": return 1 - Math.cos(angle);
    case "smooth": return (1 - phase) * (1 - Math.cos(angle)) + phase * Math.sin(angle);
    default: return phase;
  }
}

export function fadeBoundary(clip: Clip, side: FadeSide) {
  const end = clip.startBeat + clip.lengthBeats;
  const beatsPerMs = clip.lengthSeconds ? clip.lengthBeats / (clip.lengthSeconds * 1000) : 0;
  if (side === "in") return clip.fadeInEndBeat ?? clip.startBeat + (clip.fadeInMs ?? 0) * beatsPerMs;
  return clip.fadeOutStartBeat ?? end - (clip.fadeOutMs ?? 0) * beatsPerMs;
}
