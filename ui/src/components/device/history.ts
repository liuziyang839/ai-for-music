// Shared by the dynamics and mixing panels.
import { useEffect, useRef, useState } from "react";
import type { BuiltinTelemetry } from "../../bridge/types";

/** Rolling buffer of the latest telemetry values for history displays. */
export function useHistory(value: number, length = 160) {
  const buffer = useRef<number[]>([]);
  const [, tick] = useState(0);
  useEffect(() => {
    buffer.current.push(value);
    if (buffer.current.length > length) buffer.current.splice(0, buffer.current.length - length);
    tick((n) => n + 1);
  }, [value]);
  return buffer.current;
}

export const latencyText = (telemetry: BuiltinTelemetry | null) => {
  const samples = telemetry?.latencySamples ?? 0;
  return samples ? `延迟 ${samples} 样本 · ${(samples / (telemetry?.sampleRate || 48000) * 1000).toFixed(2)} ms` : "零延迟";
};
