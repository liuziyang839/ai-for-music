// Shared building blocks for the built-in device panels. Everything a built-in
// panel renders comes from here so all of them look and behave the same.
// Kept free of heavy imports: panels that are bundled by the UI tests import it.
import { useState, type ReactNode } from "react";
import type { Plugin } from "../../bridge/types";
import { Knob } from "../Knob";
import { useStore } from "../../store";
import type { Param } from "../Devices";

export type DeviceContext = {
  plugin: Plugin;
  set: (param: Param, normalized: number) => Promise<unknown> | void;
  reload: () => Promise<void> | void;
  /** Opens the parameter's automation / macro / MIDI Learn menu. */
  menu?: (event: React.MouseEvent, param: Param) => void;
};

// ---------- parameter helpers ----------
export const range = (p: Param) => [p.minimum ?? 0, p.maximum ?? 1] as const;
export const valueOf = (p: Param | undefined, fallback = 0) => {
  if (!p) return fallback;
  const [min, max] = range(p);
  return min + p.normalized * (max - min);
};
export const normalize = (p: Param, value: number) => {
  const [min, max] = range(p);
  return Math.max(0, Math.min(1, (value - min) / (max - min || 1)));
};
export const choiceIndex = (p: Param | undefined) => Math.round(valueOf(p));
export const isOn = (p: Param | undefined) => (p?.normalized ?? 0) >= .5;
export function paramMap(params: Param[]) {
  const map = new Map(params.map((p) => [p.id, p]));
  return (id: string) => map.get(id);
}

/** Log position (0..1) of a value for parameters that span decades (Hz, ms). */
export const logPosition = (value: number, min: number, max: number) =>
  Math.log(Math.max(min, value) / min) / Math.log(max / min);
export const logValue = (position: number, min: number, max: number) => min * (max / min) ** Math.max(0, Math.min(1, position));

const trim = (value: number, digits: number) => {
  const text = value.toFixed(digits);
  return text.includes(".") ? text.replace(/\.?0+$/, "") : text;
};
export function formatValue(p: Param, value: number) {
  if (p.choices?.length) return p.choices[Math.max(0, Math.min(p.choices.length - 1, Math.round(value)))];
  const unit = p.unit ?? p.label ?? "";
  if (unit === "Hz") return value >= 1000 ? `${trim(value / 1000, value >= 10000 ? 1 : 2)} kHz` : `${Math.round(value)} Hz`;
  if (unit === "ms") return value >= 1000 ? `${trim(value / 1000, 2)} s` : `${trim(value, value < 10 ? 1 : 0)} ms`;
  if (unit === "dB" || unit === "LUFS") return `${value > 0 && (p.minimum ?? 0) < 0 ? "+" : ""}${value.toFixed(1)} ${unit}`;
  if (!unit && (p.maximum ?? 1) <= 1 && (p.minimum ?? 0) >= -1) return `${Math.round(value * 100)}%`;
  if ((p.step ?? 0) >= 1) return `${Math.round(value)}${unit ? " " + unit : ""}`;
  return `${trim(value, 2)}${unit ? " " + unit : ""}`;
}

// ---------- layout ----------
export function Group({ title, children, className }: { title?: string; children: ReactNode; className?: string }) {
  return <div className={"dev-group" + (className ? " " + className : "")}>
    {title && <span className="dev-group-title">{title}</span>}
    {children}
  </div>;
}

// ---------- knob ----------
const KNOB_SIZE = { s: 26, m: 32, l: 42 } as const;
export function DeviceKnob({ param, ctx, label, scale = "linear", size = "m", bipolar, color, onPreview }: {
  param?: Param; ctx: DeviceContext; label?: string; scale?: "linear" | "log"; size?: keyof typeof KNOB_SIZE;
  bipolar?: boolean; color?: string;
  /** Normalized value while the knob is being turned (null once released), so displays can follow live. */
  onPreview?: (normalized: number | null) => void;
}) {
  const [dragging, setDragging] = useState<number | null>(null);
  const modulated = useStore((s) => param ? s.modulation[`${ctx.plugin.id}:${param.id}`] : undefined);
  if (!param) return null;
  const [min, max] = range(param);
  const log = scale === "log" && min > 0;
  const toPosition = (normalized: number) => log ? logPosition(min + normalized * (max - min), min, max) : normalized;
  const toNormalized = (position: number) => log ? normalize(param, logValue(position, min, max)) : position;
  const position = toPosition(param.normalized);
  const defaultPosition = param.defaultValue === undefined ? undefined : toPosition(normalize(param, param.defaultValue));
  const center = bipolar ? toPosition(normalize(param, min < 0 && max > 0 ? 0 : (min + max) / 2)) : undefined;
  const shown = formatValue(param, dragging !== null ? min + toNormalized(dragging) * (max - min) : valueOf(param));
  const name = label ?? param.name;
  return <div className={"dev-knob" + (size === "s" ? " small" : size === "l" ? " large" : "") + (param.macroId ? " macro" : "")}
    aria-disabled={!!param.macroId || undefined} title={`${param.name}：${shown}（双击恢复默认 · 右键自动化）`}
    onContextMenu={(event) => ctx.menu?.(event, param)}>
    <span className="label">{name}</span>
    <Knob value={position} min={0} max={1} size={KNOB_SIZE[size]} bipolar={bipolar} center={center} color={color}
      defaultValue={defaultPosition} automated={param.automated} disabled={!!param.macroId} title={name}
      modulated={modulated === undefined || dragging !== null ? undefined : toPosition(modulated)}
      live={{ method: "plugin.parameter_set", params: { instanceId: ctx.plugin.id, parameterId: param.id },
        toValue: log ? toNormalized : undefined, onSettled: async () => { setDragging(null); onPreview?.(null); await ctx.reload(); } }}
      onChange={(value) => { setDragging(value); onPreview?.(toNormalized(value)); }}
      onCommit={async (value) => { try { await ctx.set(param, toNormalized(value)); } finally { setDragging(null); onPreview?.(null); } }} />
    <span className="value">{param.macroId ? "宏控" : shown}</span>
  </div>;
}

/** Knob for a plain value that is not a plugin parameter (pads, steps, players).
 *  Same look as DeviceKnob; commits once on release. */
export function ValueKnob({ label, value, min = 0, max = 1, defaultValue, format, onCommit, size = "m", bipolar, disabled, title, color }: {
  label: string; value: number; min?: number; max?: number; defaultValue?: number; format?: (value: number) => string;
  onCommit: (value: number) => unknown; size?: keyof typeof KNOB_SIZE; bipolar?: boolean; disabled?: boolean; title?: string; color?: string;
}) {
  const [dragging, setDragging] = useState<number | null>(null);
  const shownValue = dragging ?? value;
  const shown = format ? format(shownValue) : max <= 1 && min >= -1 ? `${Math.round(shownValue * 100)}%` : String(Math.round(shownValue));
  return <div className={"dev-knob" + (size === "s" ? " small" : size === "l" ? " large" : "")} aria-disabled={disabled || undefined}
    title={`${title ?? label}：${shown}（拖动或滚轮调节 · Shift 微调 · 双击恢复默认）`}>
    <span className="label">{label}</span>
    <Knob value={value} min={min} max={max} size={KNOB_SIZE[size]} bipolar={bipolar} defaultValue={defaultValue} disabled={disabled}
      title={label} color={color} onChange={setDragging}
      onCommit={async (next) => { try { await onCommit(next); } finally { setDragging(null); } }} />
    <span className="value">{shown}</span>
  </div>;
}

// ---------- choices ----------
const midiTarget = (ctx: DeviceContext, param: Param) =>
  JSON.stringify({ method: "plugin.parameter_set", params: { instanceId: ctx.plugin.id, parameterId: param.id } });

export function Segmented({ param, ctx, labels, vertical, ariaLabel }: {
  param?: Param; ctx: DeviceContext; labels?: string[]; vertical?: boolean; ariaLabel?: string;
}) {
  if (!param) return null;
  const options = labels ?? param.choices ?? [];
  const current = choiceIndex(param) - (param.minimum ?? 0);
  const last = Math.max(1, (param.maximum ?? options.length - 1) - (param.minimum ?? 0));
  return <div className={"dev-seg" + (vertical ? " vertical" : "")} role="group" aria-label={ariaLabel ?? param.name}
    data-midi-target={midiTarget(ctx, param)} onContextMenu={(event) => ctx.menu?.(event, param)}>
    {options.map((option, index) => <button key={option + index} type="button" aria-pressed={index === current}
      disabled={!!param.macroId} onClick={() => void ctx.set(param, index / last)}>{option}</button>)}
  </div>;
}

export function Toggle({ param, ctx, label, tone }: { param?: Param; ctx: DeviceContext; label?: string; tone?: "warn" }) {
  if (!param) return null;
  const on = param.normalized >= .5;
  return <button type="button" className={"dev-toggle" + (tone ? " " + tone : "")} aria-pressed={on} disabled={!!param.macroId}
    data-midi-target={midiTarget(ctx, param)} title={`${param.name}：${param.text}`}
    onContextMenu={(event) => ctx.menu?.(event, param)} onClick={() => void ctx.set(param, on ? 0 : 1)}>{label ?? param.name}</button>;
}

// ---------- meters & readouts ----------
export function Readout({ label, value, unit, tone, size }: {
  label: string; value: string; unit?: string; tone?: "ok" | "warn" | "over" | "gr"; size?: "large";
}) {
  return <div className={"dev-readout" + (tone ? " " + tone : "") + (size ? " " + size : "")}>
    <span className="k">{label}</span>
    <output className="v">{value}{unit && <small>{unit}</small>}</output>
  </div>;
}

/** Vertical bar. `gr` draws from the top: gain reduction in dB (0..range). */
export function MeterBar({ value, range: span = 24, gr, label, ariaLabel, height }: {
  value: number; range?: number; gr?: boolean; label?: string; ariaLabel?: string; height?: number;
}) {
  const amount = Math.max(0, Math.min(1, gr ? value / span : 1 + value / span));
  return <div className="dev-meter-col" style={height ? { height } : undefined}>
    <div className={"dev-meter" + (gr ? " gr" : "")} role="meter" aria-label={ariaLabel ?? label}
      aria-valuemin={gr ? 0 : -span} aria-valuemax={gr ? span : 0} aria-valuenow={Number(value.toFixed(1))}>
      <i style={{ height: `${amount * 100}%` }} />
    </div>
    {label && <small>{label}</small>}
  </div>;
}

export const formatDb = (value: number | undefined, digits = 1) =>
  value === undefined || !Number.isFinite(value) || value <= -119 ? "−∞" : `${value > 0 ? "+" : ""}${value.toFixed(digits)}`;
