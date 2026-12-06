// Master metering helpers (pure, unit-tested in ui/tests/master-meters.mjs): K-System scales, phase correlation
// wording and the loudness history window.

export type KScale = 20 | 14 | 12;
export const K_SCALES: { scale: KScale; label: string; note: string }[] = [
  { scale: 20, label: "K-20", note: "影视、古典、动态大的音乐（0 = −20 dBFS RMS）" },
  { scale: 14, label: "K-14", note: "大多数流行、摇滚、电子（0 = −14 dBFS RMS）" },
  { scale: 12, label: "K-12", note: "广播、响度很大的音乐（0 = −12 dBFS RMS）" },
];

/** K-System reading for a sine-calibrated RMS level: 0 at −K dBFS, scale from −24 to +K−… clamped to the meter range. */
export function kReading(rmsDbfs: number | undefined, scale: KScale): number | null {
  if (rmsDbfs === undefined || !Number.isFinite(rmsDbfs) || rmsDbfs <= -119) return null;
  return Math.round((rmsDbfs + scale) * 10) / 10;
}

/** Zone of a K-System reading: green up to 0, amber to +4, red above (Katz). */
export function kZone(reading: number | null): "low" | "ok" | "hot" | "over" {
  if (reading === null) return "low";
  if (reading > 4) return "over";
  if (reading > 0) return "hot";
  return reading >= -20 ? "ok" : "low";
}

/** Position 0…1 of a K reading on a −24…+K meter (the top of a K meter is 0 dBFS). */
export function kPosition(reading: number | null, scale: KScale): number {
  if (reading === null) return 0;
  return Math.max(0, Math.min(1, (reading + 24) / (24 + scale)));
}

/** Plain-language reading of the phase correlation. */
export function correlationText(value: number | undefined, silent: boolean): { label: string; tone: "ok" | "warn" | "over" | "idle" } {
  if (value === undefined || silent) return { label: "—", tone: "idle" };
  if (value < -.2) return { label: "反相：单声道会抵消", tone: "over" };
  if (value < .2) return { label: "很宽：注意单声道兼容", tone: "warn" };
  if (value > .95) return { label: "接近单声道", tone: "ok" };
  return { label: "立体声正常", tone: "ok" };
}

/** The last `seconds` of the analyser's history rows ([time, momentary, shortTerm, integrated]), oldest first. */
export function historyWindow(rows: number[][] | undefined, seconds: number): number[][] {
  if (!rows?.length) return [];
  const end = rows[rows.length - 1][0];
  return rows.filter((row) => row[0] >= end - seconds);
}

export const levelText = (value: number | undefined, unit = "") =>
  value === undefined || !Number.isFinite(value) || value <= -69 ? "—" : `${value.toFixed(1)}${unit}`;
