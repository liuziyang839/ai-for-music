// Generic parameter panel for plugins without a designed panel (third-party VST3/VST2, and the "参数" list of
// built-ins), in the effects' plastic look: one moulded card of ivory-cap knobs per page, a search field, group
// keys derived from the parameter names (Serum's "A Level", "Env1 Atk"... -> A, Env1), a "常用" group of pinned
// parameters remembered per plugin, and a pager that also jumps with a slider or the mouse wheel.
// Selection follows the shared rule (--sel-*): the chosen key is raised, never underlined or barred.
import { useEffect, useMemo, useRef, useState, type ReactNode } from "react";
import type { Plugin } from "../../bridge/types";
import { useStore } from "../../store";
import { Knob } from "../Controls";
import type { Param } from "../Devices";
import * as I from "../Icons";
import type { MenuItem } from "../Menu";
import { Select } from "../Select";

type Set = (param: Param, normalized: number) => Promise<void>;
type ParamMenu = (event: React.MouseEvent, param: Param, extra?: MenuItem[]) => void;

/** One knob tile's row height, and what the toolbar, card frame and pager take around the rows (device.css .gp). */
const TILE_H = 64, CHROME = 82;
const ALL = "\u0000all", PINNED = "\u0000pinned", AUTOMATED = "\u0000automated";
const pinKey = (p: Plugin) => `afm.paramPins.${p.presetKey || `${p.manufacturer}/${p.name}`}`;
const readPins = (p: Plugin): string[] => { try { return JSON.parse(localStorage.getItem(pinKey(p)) ?? "[]"); } catch { return []; } };

/** Group name from a parameter name: its first word ("Osc A Level" -> "Osc"), digits kept ("Env1 Atk" -> "Env1"). */
export function paramGroup(name: string): string {
  const word = name.trim().split(/[\s:_\-./|]+/)[0] ?? "";
  return word.length > 12 ? word.slice(0, 12) : word;
}

/** Group keys worth showing: 2..40 groups, small ones folded into "其他", in first-appearance order. */
export function paramGroups(params: Param[]): { name: string; count: number }[] {
  const counts = new Map<string, number>();
  for (const x of params) { const g = paramGroup(x.name); counts.set(g, (counts.get(g) ?? 0) + 1); }
  const big = [...counts].filter(([, n]) => n >= 2);
  const other = params.length - big.reduce((sum, [, n]) => sum + n, 0);
  const groups = big.map(([name, count]) => ({ name, count }));
  if (other > 0) groups.push({ name: "其他", count: other });
  if (groups.length < 2 || groups.length > 40 || Math.max(...groups.map((g) => g.count)) > params.length * .85) return [];
  return groups;
}

function inGroup(x: Param, group: string, groups: { name: string }[]) {
  const g = paramGroup(x.name);
  return group === "其他" ? !groups.some((entry) => entry.name === g && entry.name !== "其他") : g === group;
}

/** Double-click target: the declared default (plain units) mapped into the 0..1 knob range, when there is one. */
const defaultPosition = (x: Param) => x.defaultValue === undefined ? undefined
  : x.minimum !== undefined && x.maximum !== undefined && x.maximum > x.minimum ? (x.defaultValue - x.minimum) / (x.maximum - x.minimum)
  : x.defaultValue >= 0 && x.defaultValue <= 1 ? x.defaultValue : undefined;

function ParamTile({ plugin, x, set, reload, menu, pinned, togglePin, shortName }: {
  plugin: Plugin; x: Param; set: Set; reload: () => unknown; menu: ParamMenu; pinned: boolean; togglePin: () => void; shortName: string;
}) {
  const modulated = useStore((s) => s.modulation[`${plugin.id}:${x.id}`]);
  const [dragging, setDragging] = useState(false);
  const value = `${x.macroId ? "宏控 · " : ""}${x.text}${x.label && !x.text.includes(x.label) ? " " + x.label : ""}`;
  const extra: MenuItem[] = [{ label: pinned ? "从常用中移除" : "钉到常用", action: togglePin }, { sep: true }];
  return <div className={"dev-knob gp-tile" + (pinned ? " pinned" : "") + (x.macroId ? " macro" : "")} aria-disabled={!!x.macroId || undefined}
    title={`${x.name}：${value}（拖动或滚轮调节 · 双击恢复默认 · 右键钉到常用 / 自动化）`} onContextMenu={(e) => menu(e, x, extra)}>
    <span className="label">{shortName}</span>
    {x.choices?.length
      ? <Select className="input gp-choice" aria-label={x.name} disabled={!!x.macroId}
        data-midi-target={JSON.stringify({ method: "plugin.parameter_set", params: { instanceId: plugin.id, parameterId: x.id } })}
        value={Math.round(x.normalized * (x.choices.length - 1))}
        onChange={(e) => void set(x, Number(e.target.value) / Math.max(1, x.choices!.length - 1))}>
        {x.choices.map((option, index) => <option value={index} key={option + index}>{option}</option>)}
      </Select>
      : <Knob value={x.normalized} min={0} max={1} size={32} automated={x.automated} disabled={!!x.macroId} title={x.name}
        modulated={dragging ? undefined : modulated} defaultValue={defaultPosition(x)}
        live={{ method: "plugin.parameter_set", params: { instanceId: plugin.id, parameterId: x.id }, onSettled: async () => { setDragging(false); await reload(); } }}
        onChange={() => setDragging(true)}
        onCommit={async (v) => { try { await set(x, v); } finally { setDragging(false); } }} />}
    <span className="value">{value}</span>
    {pinned && <i className="gp-pin" aria-label="常用" />}
  </div>;
}

export function GenericParams({ plugin, params, perPage: base, set, reload, menu, rename, empty }: {
  /** Knobs per page in the dock (two rows); taller panels add rows of the same width. */
  plugin: Plugin; params: Param[]; perPage: number; set: Set; reload: () => unknown; menu: ParamMenu;
  /** Shorter knob labels (the sampler drops its "第 N 垫" prefix). */
  rename?: (name: string) => string;
  /** Shown in the card when there is nothing to list (loading, error, "open the plugin"). */
  empty?: ReactNode;
}) {
  const [q, setQ] = useState("");
  const [group, setGroup] = useState(ALL);
  const [page, setPage] = useState(0);
  const [pins, setPins] = useState(() => readPins(plugin));
  // Two rows in the dock; a taller dock (or a maximised one) shows as many rows as fit, so fewer pages.
  const root = useRef<HTMLDivElement>(null);
  const [rows, setRows] = useState(2);
  useEffect(() => {
    const el = root.current;
    if (!el || typeof ResizeObserver === "undefined") return;
    const fit = () => setRows(Math.max(1, Math.min(10, Math.floor((el.clientHeight - CHROME) / TILE_H))));
    const observer = new ResizeObserver(fit);
    observer.observe(el);
    fit();
    return () => observer.disconnect();
  }, []);
  const across = Math.max(1, Math.ceil(base / 2));
  const perPage = across * rows;
  const groups = useMemo(() => paramGroups(params), [params]);
  const automated = params.some((x) => x.automated);
  const togglePin = (id: string) => {
    const next = pins.includes(id) ? pins.filter((x) => x !== id) : [...pins, id];
    setPins(next);
    try { localStorage.setItem(pinKey(plugin), JSON.stringify(next)); } catch { /* storage full: pins stay for this session */ }
  };
  const needle = q.trim().toLowerCase();
  // A search always looks through every parameter; the group keys narrow the list only without one.
  const filtered = params.filter((x) => needle ? x.name.toLowerCase().includes(needle) || x.id.toLowerCase() === needle
    : group === ALL || (group === PINNED ? pins.includes(x.id) : group === AUTOMATED ? x.automated : inGroup(x, group, groups)));
  const pages = Math.max(1, Math.ceil(filtered.length / perPage));
  const current = Math.min(page, pages - 1);
  const shown = filtered.slice(current * perPage, current * perPage + perPage);
  // Fill a row across before starting the next, so a short page is one tidy row.
  const cols = Math.min(across, Math.max(4, shown.length));
  const choose = (next: string) => { setGroup(next); setPage(0); };
  const strip = groups.length > 0 && !needle;
  const keys: { id: string; label: string; count: number }[] = [
    { id: ALL, label: "全部", count: params.length },
    ...(pins.length ? [{ id: PINNED, label: "常用", count: params.filter((x) => pins.includes(x.id)).length }] : []),
    ...(automated ? [{ id: AUTOMATED, label: "自动化", count: params.filter((x) => x.automated).length }] : []),
    ...(strip ? groups.map((g) => ({ id: g.name, label: g.name, count: g.count })) : []),
  ];
  const title = needle ? `搜索“${q.trim()}”` : group === ALL ? "全部参数" : group === PINNED ? "常用" : group === AUTOMATED ? "已自动化" : group;
  const flip = (delta: number) => setPage(Math.max(0, Math.min(pages - 1, current + delta)));
  // Names inside a group drop the group word ("A Level" in group A reads "Level").
  const label = (x: Param) => {
    const name = rename ? rename(x.name) : x.name;
    if (needle || group === ALL || group === PINNED || group === AUTOMATED || group === "其他") return name;
    const rest = name.slice(paramGroup(name).length).replace(/^[\s:_\-./|]+/, "");
    return rest || name;
  };
  return <div className="gp" ref={root} style={{ ["--gp-cols" as string]: cols }}>
    <div className="gp-bar">
      <label className="gp-search">
        <I.Search size={12} />
        <input className="input" placeholder={`搜索 ${params.length} 个参数`} value={q} aria-label="搜索参数"
          onChange={(e) => { setQ(e.target.value); setPage(0); }}
          onKeyDown={(e) => { e.stopPropagation(); if (e.key === "Escape") { setQ(""); setPage(0); } }} />
        {q && <button type="button" className="gp-clear" aria-label="清除搜索" onClick={() => { setQ(""); setPage(0); }}>×</button>}
      </label>
      {keys.length > 1 && <div className="gp-keys" role="tablist" aria-label="参数分组"
        onWheel={(e) => { (e.currentTarget as HTMLElement).scrollLeft += e.deltaY; }}>
        {keys.map((k) => <button key={k.id} type="button" role="tab" aria-selected={needle ? k.id === ALL : group === k.id}
          title={`${k.label} · ${k.count} 个参数`} onClick={() => { choose(k.id); if (needle) setQ(""); }}>
          {k.label}<small>{k.count}</small>
        </button>)}
      </div>}
    </div>
    <div className="dev-group gp-card">
      <span className="dev-group-title">{title}<small>{filtered.length ? `${current * perPage + 1}–${current * perPage + shown.length} / ${filtered.length}` : ""}</small></span>
      <div className="gp-grid">
        {shown.map((x) => <ParamTile key={x.id} plugin={plugin} x={x} set={set} reload={reload} menu={menu} pinned={pins.includes(x.id)}
          togglePin={() => togglePin(x.id)} shortName={label(x)} />)}
        {!shown.length && <div className="gp-empty">{empty ?? (needle ? "没有匹配的参数" : group === PINNED ? "右键任意参数，选“钉到常用”" : "没有参数")}</div>}
      </div>
    </div>
    {pages > 1 && <div className="gp-pager" onWheel={(e) => flip(e.deltaY > 0 ? 1 : -1)} title="滚轮翻页">
      <button type="button" className="btn flat icon small" aria-label="上一页" disabled={current === 0} onClick={() => flip(-1)}>‹</button>
      {pages <= 9
        ? <div className="gp-dots" role="tablist" aria-label="页码">{Array.from({ length: pages }, (_, i) =>
          <button key={i} type="button" role="tab" aria-selected={i === current} aria-label={`第 ${i + 1} 页`} onClick={() => setPage(i)}>{i + 1}</button>)}</div>
        : <input className="gp-slider" type="range" min={0} max={pages - 1} value={current} aria-label="页码" onChange={(e) => setPage(Number(e.target.value))} />}
      <span className="gp-page">{current + 1} / {pages}</span>
      <button type="button" className="btn flat icon small" aria-label="下一页" disabled={current >= pages - 1} onClick={() => flip(1)}>›</button>
    </div>}
  </div>;
}

/** Docked width for a generic panel showing `perPage` knobs (two rows), never narrower than its toolbar. */
export const genericParamsWidth = (perPage: number, count: number) =>
  Math.max(420, 36 + Math.max(4, Math.min(Math.ceil(perPage / 2), Math.ceil(Math.min(perPage, count) / 2) || 4)) * 68);
