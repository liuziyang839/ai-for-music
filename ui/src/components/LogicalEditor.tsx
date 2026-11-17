// Logical Editor: "find these notes, then do this". A floating panel (not modal) so the piano roll stays visible
// underneath and shows the live preview of every rule edit.
import { useEffect, useMemo, useRef, useState } from "react";
import type { Clip, Session } from "../bridge/types";
import {
  ACT_OP_LABELS, ACT_PROPS, actionFields, COND_PROPS, defaultAction, defaultCondition, describeRule, errorRow, FACTORY_PRESETS,
  MAX_CONDITIONS, MODES, noteName, OP_LABELS, PITCH_CLASSES, ruleProblems,
  type ActOp, type ActProperty, type CondOp, type CondProperty, type LogicalAction, type LogicalCondition,
  type LogicalPreset, type LogicalResult, type LogicalRule,
} from "../lib/logical";
import { backend, cmd, translateError, useStore } from "../store";
import "./logical.css";
import { Select } from "./Select";

export function openLogicalEditor(focusClipId: string, clipIds: string[] = [focusClipId], noteIndices?: number[]) {
  const s = useStore.getState();
  const ids = [focusClipId, ...clipIds.filter((id) => id !== focusClipId)].filter((id) => midiClip(s.session, id));
  if (!ids.length) return s.toast("逻辑编辑器只处理 MIDI 片段");
  s.set({ logicalView: { clipIds: ids, focusClipId, ...(noteIndices?.length ? { noteIndices, revision: s.session?.revision } : {}) } });
}

function midiClip(s: Session | null, id: string): Clip | undefined {
  for (const t of s?.tracks ?? []) for (const c of t.clips) if (c.id === id && c.type === "midi") return c;
  return undefined;
}
const linkedText = (c: Clip) => c.player ? "演奏员片段" : c.harmonyPart ? "和弦联动片段" : c.drumPatternId ? "鼓组 Pattern 片段" : "";

export function LogicalEditorDialog() {
  const view = useStore((s) => s.logicalView);
  const session = useStore((s) => s.session);
  if (!view || !session) return null;
  const clips = view.clipIds.map((id) => midiClip(session, id)).filter((c): c is Clip => !!c);
  if (!clips.length) return null;
  return <LogicalPanel key={view.clipIds.join(",")} clips={clips} />;
}

const EMPTY: LogicalRule = { mode: "transform", conditions: [{ property: "velocity", op: "lt", value: 40 }], actions: [{ property: "velocity", op: "add", value: 10 }] };
const same = (a: LogicalRule, b: LogicalRule) => JSON.stringify([a.mode, a.conditions, a.actions]) === JSON.stringify([b.mode, b.conditions, b.actions]);

function LogicalPanel({ clips }: { clips: Clip[] }) {
  const view = useStore((s) => s.logicalView)!;
  const revision = useStore((s) => s.session?.revision);
  const [rule, setRule] = useState<LogicalRule>(EMPTY);
  const [loaded, setLoaded] = useState<LogicalPreset | null>(null);
  const [seed, setSeed] = useState(0);
  const [presets, setPresets] = useState<{ factory: LogicalPreset[]; user: LogicalPreset[] }>({ factory: FACTORY_PRESETS, user: [] });
  const [query, setQuery] = useState("");
  const [saveName, setSaveName] = useState<string | null>(null);
  const [confirmDelete, setConfirmDelete] = useState<string | null>(null);
  const [preview, setPreview] = useState<LogicalResult | null>(null);
  const [hostError, setHostError] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  const [useSelection, setUseSelection] = useState(!!view.noteIndices?.length);
  const close = () => useStore.setState({ logicalView: null, logicalPreview: null });

  const focus = clips[0];
  const stale = !!view.noteIndices?.length && view.revision !== undefined && view.revision !== revision;
  const scoped = useSelection && !!view.noteIndices?.length && !stale;
  const targets = useMemo(() => clips.map((c) => ({ clipId: c.id, ...(scoped && c.id === focus.id ? { noteIndices: view.noteIndices } : {}) })), [clips, scoped, focus.id, view.noteIndices]);
  const linked = clips.filter((c) => linkedText(c));
  const total = scoped ? view.noteIndices!.length : clips.reduce((n, c) => n + (c.notes?.length ?? 0), 0);
  const problems = ruleProblems(rule);
  const randomUsed = rule.actions.some((a) => a.op === "random");
  const params = { targets, mode: rule.mode, conditions: rule.conditions, actions: rule.mode === "select" || rule.mode === "delete" ? [] : rule.actions, ...(randomUsed ? { seed } : {}) };

  const loadPresets = async () => {
    const r = await backend.request<{ factory: LogicalPreset[]; user: LogicalPreset[] }>("logical.presets", {});
    if (r.ok && r.result) setPresets(r.result);
  };
  useEffect(() => { void loadPresets(); }, []);
  useEffect(() => () => useStore.setState({ logicalPreview: null }), []);
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => { if (e.key === "Escape" && !(e.target as HTMLElement).closest("input, select")) { e.stopImmediatePropagation(); close(); } };
    window.addEventListener("keydown", onKey, true);
    return () => window.removeEventListener("keydown", onKey, true);
  }, []);

  // Live preview: debounced, never changes the project.
  const token = useRef(0);
  const paramsKey = JSON.stringify(params);
  useEffect(() => {
    if (problems.length || linked.length) { setPreview(null); setHostError(null); useStore.setState({ logicalPreview: null }); return; }
    const mine = ++token.current;
    const t = setTimeout(async () => {
      const r = await backend.request<LogicalResult>("midi.logical", { ...params, preview: true });
      if (mine !== token.current) return;
      if (!r.ok || !r.result) { setPreview(null); setHostError(r.error ?? "预览失败"); useStore.setState({ logicalPreview: null }); return; }
      setHostError(null);
      setPreview(r.result);
      useStore.setState({ logicalPreview: Object.fromEntries(r.result.clips.map((c) => [c.clipId, { matched: c.matched, notes: c.notes, mode: rule.mode }])) });
    }, 110);
    return () => clearTimeout(t);
  }, [paramsKey, revision, problems.length, linked.length]);

  const update = (patch: Partial<LogicalRule>) => setRule((r) => ({ ...r, ...patch }));
  const setCond = (i: number, c: LogicalCondition) => update({ conditions: rule.conditions.map((x, j) => j === i ? c : x) });
  const setAct = (i: number, a: LogicalAction) => update({ actions: rule.actions.map((x, j) => j === i ? a : x) });
  const load = (p: LogicalPreset) => { setRule({ mode: p.mode, conditions: structuredClone(p.conditions), actions: structuredClone(p.actions) }); setLoaded(p); setSaveName(null); };
  const isUser = !!loaded && presets.user.some((p) => p.name === loaded.name);
  const dirty = !loaded || !same(rule, loaded);

  const apply = async () => {
    setBusy(true);
    try {
      const r = await cmd<LogicalResult>("midi.logical", params);
      if (!r) return;
      const mine = r.clips.find((c) => c.clipId === focus.id);
      if (mine && rule.mode !== "delete") useStore.setState({ midiNoteSelection: { clipId: focus.id, noteIds: mine.noteIds ?? [], ...(mine.noteIds?.length ? {} : { indices: mine.matched }) } });
      const n = r.matchedCount;
      useStore.getState().toast(rule.mode === "select" ? `已选中 ${n} 个音符` : r.changed ? `已${MODES.find((m) => m.id === rule.mode)!.verb} ${n} 个音符` : "没有音符被改变");
      close();
    } finally { setBusy(false); }
  };
  const save = async () => {
    const name = (saveName ?? "").trim();
    if (!name) return;
    const r = await cmd<LogicalPreset>("logical.preset_save", { name, preset: { mode: rule.mode, conditions: rule.conditions, actions: rule.actions } });
    if (r) { setLoaded(r); setSaveName(null); await loadPresets(); }
  };
  const remove = async (name: string) => {
    if (confirmDelete !== name) return setConfirmDelete(name);
    setConfirmDelete(null);
    if (await cmd("logical.preset_delete", { name })) { if (loaded?.name === name) setLoaded(null); await loadPresets(); }
  };

  const q = query.trim().toLowerCase();
  const filter = (list: LogicalPreset[]) => q ? list.filter((p) => (p.name + (p.description ?? "")).toLowerCase().includes(q)) : list;
  const hostRow = hostError ? errorRow(hostError) : null;
  const rowError = (where: "condition" | "action", i: number) =>
    problems.find((p) => p.where === where && p.index === i + 1)?.text ?? (hostRow?.where === where && hostRow.index === i + 1 ? translateError(hostError!.replace(/^\w+\s+\d+:\s*/, "")) : undefined);
  const blockers = [
    ...linked.map((c) => `「${c.name}」是${linkedText(c)}，先解除联动再编辑音符`),
    ...problems.filter((p) => p.where === "rule").map((p) => p.text),
    ...(hostError && !hostRow ? [translateError(hostError)] : []),
  ];
  const canApply = !busy && !blockers.length && !problems.length && !!preview && preview.matchedCount > 0;
  const mode = MODES.find((m) => m.id === rule.mode)!;
  const preset = (p: LogicalPreset, user: boolean) =>
    <div key={(user ? "u:" : "f:") + p.name} className={"lg-preset" + (loaded?.name === p.name ? " on" : "")}>
      <button className="lg-preset-main" onClick={() => load(p)} title={p.description ?? describeRule(p)}>
        <span className="lg-preset-name">{p.name}</span>
        <span className="lg-preset-desc">{p.description ?? describeRule(p)}</span>
      </button>
      {user && <button className={"lg-x" + (confirmDelete === p.name ? " confirm" : "")} onClick={() => remove(p.name)} onBlur={() => setConfirmDelete(null)}
        title="删除这个预设" aria-label={`删除预设 ${p.name}`}>{confirmDelete === p.name ? "删除？" : "×"}</button>}
    </div>;

  return <div className="lg" role="dialog" aria-label="逻辑编辑器" onPointerDown={(e) => e.stopPropagation()}>
    <div className="lg-head">
      <span className="lg-title">逻辑编辑器</span>
      <span className="lg-target">{clips.length > 1 ? `${clips.length} 个片段` : focus.name}</span>
      {view.noteIndices?.length ? <div className="seg" role="group" aria-label="作用范围">
        <button className={"btn" + (scoped ? " on" : "")} disabled={stale} onClick={() => setUseSelection(true)}>所选 {view.noteIndices.length} 个音符</button>
        <button className={"btn" + (!scoped ? " on" : "")} onClick={() => setUseSelection(false)}>{clips.length > 1 ? "全部片段" : "整个片段"}</button>
      </div> : <span className="lg-scope">全部 {total} 个音符</span>}
      {stale && useSelection && <span className="lg-warn">音符选择后工程已变化，改为作用于整个片段</span>}
      <span className="lg-fill" />
      <button className="btn small" onClick={close} title="关闭 (Esc)">关闭</button>
    </div>
    <div className="lg-main">
      <aside className="lg-rail">
        <input className="input lg-search" placeholder="搜索预设" value={query} onChange={(e) => setQuery(e.target.value)} aria-label="搜索预设" />
        <div className="lg-presets">
          <div className="lg-group">常用</div>
          {filter(presets.factory).map((p) => preset(p, false))}
          <div className="lg-group">我的预设</div>
          {filter(presets.user).map((p) => preset(p, true))}
          {!presets.user.length && <div className="lg-none">把右边的规则保存下来，就会出现在这里，所有工程通用。</div>}
        </div>
        <div className="lg-save">
          {saveName === null
            ? <button className="btn small" disabled={!!problems.length} onClick={() => setSaveName(isUser ? loaded!.name : "")}>{isUser && dirty ? "更新预设…" : "保存为预设…"}</button>
            : <form onSubmit={(e) => { e.preventDefault(); void save(); }} className="lg-save-form">
                <input className="input" autoFocus maxLength={60} placeholder="预设名称" value={saveName} onChange={(e) => setSaveName(e.target.value)} aria-label="预设名称"
                  onKeyDown={(e) => { if (e.key === "Escape") { e.stopPropagation(); setSaveName(null); } }} />
                <button className="btn small primary" disabled={!saveName.trim()}>{presets.user.some((p) => p.name === saveName.trim()) ? "覆盖" : "保存"}</button>
              </form>}
        </div>
      </aside>

      <section className="lg-editor">
        <div className="lg-modes">
          <div className="seg" role="radiogroup" aria-label="模式">
            {MODES.map((m) => <button key={m.id} role="radio" aria-checked={rule.mode === m.id} className={"btn" + (rule.mode === m.id ? " on" : "")}
              onClick={() => update({ mode: m.id, ...((m.id === "transform" || m.id === "copy") && !rule.actions.length ? { actions: [defaultAction(m.id === "copy" ? "pitch" : "velocity")] } : {}) })}>{m.label}</button>)}
          </div>
          <span className="lg-hint">{mode.hint}</span>
          {loaded && <span className="lg-loaded">{loaded.name}{dirty ? " · 已修改" : ""}</span>}
        </div>

        <div className="lg-section">
          <div className="lg-section-head"><span className="lg-step">1</span>找到这些音符<small>{rule.conditions.length ? "全部条件都满足" : "没有条件时作用于全部音符"}</small></div>
          {rule.conditions.map((c, i) => <CondRow key={i} index={i} c={c} error={rowError("condition", i)} onChange={(x) => setCond(i, x)}
            onRemove={() => update({ conditions: rule.conditions.filter((_, j) => j !== i) })} />)}
          <button className="lg-add" disabled={rule.conditions.length >= MAX_CONDITIONS} onClick={() => update({ conditions: [...rule.conditions, defaultCondition("pitch")] })}>＋ 添加条件</button>
        </div>

        <div className="lg-section">
          <div className="lg-section-head"><span className="lg-step">2</span>{rule.mode === "select" ? "选中它们" : rule.mode === "delete" ? "删除它们" : rule.mode === "copy" ? "副本这样改" : "然后这样改"}
            <small>{rule.mode === "select" || rule.mode === "delete" ? "这个模式不需要动作" : "按顺序执行"}</small></div>
          {(rule.mode === "transform" || rule.mode === "copy") && <>
            {rule.actions.map((a, i) => <ActRow key={i} index={i} a={a} error={rowError("action", i)} onChange={(x) => setAct(i, x)}
              onRemove={() => update({ actions: rule.actions.filter((_, j) => j !== i) })} />)}
            <button className="lg-add" onClick={() => update({ actions: [...rule.actions, defaultAction("velocity")] })}>＋ 添加动作</button>
            {randomUsed && <div className="lg-seed">随机种子 <NumField value={seed} onChange={setSeed} min={0} max={4294967295} step={1} width={96} label="随机种子" />
              <button className="btn small" onClick={() => setSeed(crypto.getRandomValues(new Uint32Array(1))[0])} title="换一组随机结果">换一组</button>
              <small>同一个种子每次结果相同</small></div>}
          </>}
        </div>
      </section>
    </div>

    <div className="lg-foot">
      <div className="lg-summary">
        <div className="lg-sentence">{describeRule(rule)}</div>
        <div className={"lg-stats" + (blockers.length ? " bad" : "")} aria-live="polite">
          {blockers.length ? blockers[0]
            : problems.length ? "规则还没填完整"
            : !preview ? "正在预览…"
            : <>命中 <b>{preview.matchedCount}</b> / {total} 个音符{preview.clamped ? <span className="lg-clamp"> · {preview.clamped} 个超出范围，已限制在边界</span> : null}{clips.length > 1 && preview.clips.length > 1 ? ` · 涉及 ${preview.clips.filter((c) => c.matched.length).length} 个片段` : ""}</>}
        </div>
      </div>
      <button className="btn" onClick={close}>取消</button>
      <button className={"btn primary" + (rule.mode === "delete" ? " danger" : "")} disabled={!canApply} onClick={apply}>
        {mode.verb}{preview?.matchedCount ? ` ${preview.matchedCount} 个音符` : ""}
      </button>
    </div>
  </div>;
}

// ---------- rows ----------

function NumField({ value, onChange, min, max, step, width = 64, label, suffix }: { value: number | undefined; onChange: (v: number) => void; min: number; max: number; step: number; width?: number; label: string; suffix?: string }) {
  const [text, setText] = useState(value === undefined || !Number.isFinite(value) ? "" : String(+value.toFixed(4)));
  const last = useRef(value);
  if (!Object.is(value, last.current)) {
    last.current = value;
    const typed = text.trim() === "" ? NaN : Number(text);
    if (!Object.is(typed, value ?? NaN)) setText(value === undefined || !Number.isFinite(value) ? "" : String(+value.toFixed(4)));
  }
  return <span className="lg-num" style={{ width }}>
    <input className="input" aria-label={label} inputMode="decimal" value={text} onChange={(e) => {
      setText(e.target.value);
      const v = Number(e.target.value);
      if (e.target.value.trim() !== "" && Number.isFinite(v)) { last.current = v; onChange(v); } else { last.current = NaN; onChange(NaN); }
    }} onBlur={() => { const v = Number(text); if (Number.isFinite(v) && text.trim() !== "") { const c = Math.min(max, Math.max(min, v)); if (c !== v) { setText(String(c)); onChange(c); } } }}
      onWheel={(e) => { if (document.activeElement !== e.currentTarget) return; const v = Number(text) || 0; const c = Math.min(max, Math.max(min, +(v + (e.deltaY < 0 ? step : -step)).toFixed(4))); setText(String(c)); onChange(c); }} />
    {suffix && <span className="lg-unit">{suffix}</span>}
  </span>;
}

const NOTE_RE = /^([a-g])([#♯b♭]?)(-?\d+)$/i;
function parsePitch(t: string): number {
  const s = t.trim();
  if (/^\d+$/.test(s)) return Number(s);
  const m = NOTE_RE.exec(s);
  if (!m) return NaN;
  const base = { c: 0, d: 2, e: 4, f: 5, g: 7, a: 9, b: 11 }[m[1].toLowerCase() as "c"]!;
  const acc = m[2] === "#" || m[2] === "♯" ? 1 : m[2] ? -1 : 0;
  const p = base + acc + (Number(m[3]) + 1) * 12;
  return p >= 0 && p <= 127 ? p : NaN;
}
function PitchField({ value, onChange, label }: { value: number | undefined; onChange: (v: number) => void; label: string }) {
  const show = (v: number | undefined) => v === undefined || !Number.isFinite(v) ? "" : noteName(v);
  const [text, setText] = useState(show(value));
  const last = useRef(value);
  if (!Object.is(value, last.current)) { last.current = value; if (!Object.is(parsePitch(text), value ?? NaN)) setText(show(value)); }
  const bad = text.trim() !== "" && !Number.isFinite(parsePitch(text));
  return <span className={"lg-num lg-pitch" + (bad ? " bad" : "")} style={{ width: 74 }} title="输入音名（如 C4、F#3）或 MIDI 编号（0–127）">
    <input className="input" aria-label={label} value={text} onChange={(e) => { setText(e.target.value); const p = parsePitch(e.target.value); last.current = p; onChange(p); }}
      onBlur={() => { const p = parsePitch(text); if (Number.isFinite(p)) setText(noteName(p)); }}
      onKeyDown={(e) => { if (e.key === "ArrowUp" || e.key === "ArrowDown") { e.preventDefault(); const p = Math.min(127, Math.max(0, (parsePitch(text) || 60) + (e.key === "ArrowUp" ? (e.shiftKey ? 12 : 1) : (e.shiftKey ? -12 : -1)))); setText(noteName(p)); onChange(p); } }} />
    <span className="lg-unit">{Number.isFinite(parsePitch(text)) ? parsePitch(text) : ""}</span>
  </span>;
}

const RANKS: [number, string][] = [[0, "最低音"], [1, "第 2 低"], [2, "第 3 低"], [-1, "最高音"], [-2, "第 2 高"], [-3, "第 3 高"]];
const GRIDS: [number, string][] = [[0.25, "十六分"], [0.5, "八分"], [1, "一拍"], [2, "两拍"]];

function CondRow({ index, c, error, onChange, onRemove }: { index: number; c: LogicalCondition; error?: string; onChange: (c: LogicalCondition) => void; onRemove: () => void }) {
  const m = COND_PROPS[c.property];
  const label = `条件 ${index + 1}`;
  const value = (v: number | undefined, set: (v: number) => void, name: string) => m.kind === "pitch"
    ? <PitchField value={v} onChange={set} label={`${label} ${name}`} />
    : m.kind === "percent" ? <NumField value={v === undefined ? undefined : v * 100} onChange={(x) => set(x / 100)} min={0} max={100} step={1} suffix="%" label={`${label} ${name}`} />
    : <NumField value={v} onChange={set} min={m.min} max={m.max} step={m.step} suffix={m.unit} width={m.unit ? 78 : 60} label={`${label} ${name}`} />;
  const num = (v: unknown) => typeof v === "number" ? v : undefined;
  let body: React.ReactNode;
  if (m.kind === "bool") body = <div className="seg">{[[true, "是"], [false, "否"]].map(([v, t]) =>
    <button key={String(v)} className={"btn" + (!!c.value === v ? " on" : "")} onClick={() => onChange({ ...c, value: v as boolean })}>{t as string}</button>)}</div>;
  else if (c.property === "pitchClass") body = <div className="lg-keys" role="group" aria-label={`${label} 音名`}>
    {PITCH_CLASSES.map((n, pc) => { const on = c.values?.includes(pc); const black = [1, 3, 6, 8, 10].includes(pc);
      return <button key={pc} className={"lg-key" + (black ? " black" : "") + (on ? " on" : "")} aria-pressed={on}
        onClick={() => onChange({ ...c, values: on ? c.values!.filter((x) => x !== pc) : [...(c.values ?? []), pc].sort((a, b) => a - b) })}>{n}</button>; })}
    <button className="lg-key-preset" onClick={() => onChange({ ...c, values: [1, 3, 6, 8, 10] })} title="只选黑键">黑键</button>
    <button className="lg-key-preset" onClick={() => onChange({ ...c, values: [0, 2, 4, 5, 7, 9, 11] })} title="只选白键">白键</button>
  </div>;
  else if (m.kind === "rank") body = <Select className="input lg-sel" aria-label={`${label} 位置`} value={num(c.value) ?? -1} onChange={(e) => onChange({ ...c, value: Number(e.target.value) })}>
    {RANKS.map(([v, t]) => <option key={v} value={v}>{t}</option>)}</Select>;
  else if (c.op === "every") body = <span className="lg-inline">每 <NumField value={num(c.value)} onChange={(v) => onChange({ ...c, value: v })} min={1} max={64} step={1} width={48} label={`${label} N`} />
    个中的第 <NumField value={c.value2 === undefined ? 1 : c.value2 + 1} onChange={(v) => onChange({ ...c, value2: v - 1 })} min={1} max={1024} step={1} width={48} label={`${label} M`} /> 个</span>;
  else if (c.op === "inside" || c.op === "outside") body = <span className="lg-inline">{value(num(c.value), (v) => onChange({ ...c, value: v }), "下限")}<span className="lg-to">到</span>{value(c.value2, (v) => onChange({ ...c, value2: v }), "上限")}</span>;
  else body = value(num(c.value), (v) => onChange({ ...c, value: v }), "数值");
  const changeProp = (p: CondProperty) => onChange({ ...defaultCondition(p), not: c.not });
  const changeOp = (op: CondOp) => {
    const two = op === "inside" || op === "outside";
    const next: LogicalCondition = { ...c, op };
    if (op === "every") { next.value = 2; next.value2 = 0; }
    else if (two && c.value2 === undefined) next.value2 = typeof c.value === "number" ? c.value + (m.kind === "percent" ? 0.25 : m.step * (m.kind === "pitch" ? 12 : 8)) : undefined;
    else if (!two && c.op === "every") next.value = m.def;
    if (!two && op !== "every") delete next.value2;
    onChange(next);
  };
  return <div className={"lg-row" + (c.not ? " not" : "") + (error ? " error" : "")}>
    <span className="lg-idx">{index + 1}</span>
    <Select className="input lg-sel lg-prop" aria-label={`${label} 属性`} value={c.property} onChange={(e) => changeProp(e.target.value as CondProperty)}>
      {(Object.keys(COND_PROPS) as CondProperty[]).map((p) => <option key={p} value={p}>{COND_PROPS[p].label}</option>)}
    </Select>
    {m.ops.length > 1 && <Select className="input lg-sel lg-op" aria-label={`${label} 比较`} value={c.op} onChange={(e) => changeOp(e.target.value as CondOp)}>
      {m.ops.map((op) => <option key={op} value={op}>{OP_LABELS[op]}</option>)}
    </Select>}
    <div className="lg-val">{body}
      {c.property === "beatPosition" && <Select className="input lg-sel" aria-label={`${label} 网格`} value={c.grid ?? 1} onChange={(e) => onChange({ ...c, grid: Number(e.target.value) })} title="在多长的一格里看位置">
        {GRIDS.map(([g, t]) => <option key={g} value={g}>每格 {t}</option>)}</Select>}
    </div>
    <button className={"lg-not" + (c.not ? " on" : "")} aria-pressed={!!c.not} onClick={() => onChange({ ...c, not: !c.not })} title="取反：找不满足这一条的音符">非</button>
    <button className="lg-x" onClick={onRemove} aria-label={`删除${label}`} title="删除这一条">×</button>
    {error && <span className="lg-err" role="alert">{error}</span>}
  </div>;
}

function ActRow({ index, a, error, onChange, onRemove }: { index: number; a: LogicalAction; error?: string; onChange: (a: LogicalAction) => void; onRemove: () => void }) {
  const label = `动作 ${index + 1}`;
  const f = actionFields(a);
  const pct = a.property === "chance";
  const pitchAbs = a.property === "pitch" && (a.op === "set" || a.op === "mirror");
  const num = (v: unknown) => typeof v === "number" ? v : undefined;
  const field = (v: number | undefined, set: (v: number) => void, name: string, unit?: string) => pitchAbs
    ? <PitchField value={v} onChange={set} label={`${label} ${name}`} />
    : <NumField value={pct && v !== undefined ? v * 100 : v} onChange={(x) => set(pct ? x / 100 : x)} min={f.min} max={f.max} step={f.step} suffix={unit} width={unit ? 84 : 60} label={`${label} ${name}`} />;
  let body: React.ReactNode = null;
  if (f.none) body = <span className="lg-quiet">{a.op === "toScale" ? "按片段的调式，平局向下" : "静音的取消，没静音的静音"}</span>;
  else if (a.property === "muted") body = <div className="seg">{[[true, "静音"], [false, "取消静音"]].map(([v, t]) =>
    <button key={String(v)} className={"btn" + (!!a.value === v ? " on" : "")} onClick={() => onChange({ ...a, value: v as boolean })}>{t as string}</button>)}</div>;
  else if (a.op === "compress") body = <span className="lg-inline">以 {field(num(a.value), (v) => onChange({ ...a, value: v }), "中心", undefined)} 为中心，距离变为
    <NumField value={a.value2 === undefined ? undefined : a.value2 * 100} onChange={(v) => onChange({ ...a, value2: v / 100 })} min={0} max={1000} step={5} suffix="%" width={84} label={`${label} 比例`} /></span>;
  else if (f.two) body = <span className="lg-inline">{field(num(a.value), (v) => onChange({ ...a, value: v }), "下限", a.op === "random" ? undefined : f.unit)}<span className="lg-to">到</span>{field(a.value2, (v) => onChange({ ...a, value2: v }), "上限", f.unit)}</span>;
  else body = field(num(a.value), (v) => onChange({ ...a, value: v }), "数值", f.unit);
  return <div className={"lg-row act" + (error ? " error" : "")}>
    <span className="lg-idx">{index + 1}</span>
    <Select className="input lg-sel lg-prop" aria-label={`${label} 属性`} value={a.property} onChange={(e) => onChange(defaultAction(e.target.value as ActProperty))}>
      {(Object.keys(ACT_PROPS) as ActProperty[]).map((p) => <option key={p} value={p}>{ACT_PROPS[p].label}</option>)}
    </Select>
    <Select className="input lg-sel lg-op" aria-label={`${label} 操作`} value={a.op} onChange={(e) => onChange(defaultAction(a.property, e.target.value as ActOp))}>
      {ACT_PROPS[a.property].ops.map((op) => <option key={op} value={op}>{ACT_OP_LABELS[op]}</option>)}
    </Select>
    <div className="lg-val">{body}</div>
    <span className="lg-not-spacer" />
    <button className="lg-x" onClick={onRemove} aria-label={`删除${label}`} title="删除这一条">×</button>
    {error && <span className="lg-err" role="alert">{error}</span>}
  </div>;
}
