import { useEffect, useState } from "react";
import type { Track } from "../bridge/types";
import { backend, cmd, useStore } from "../store";
import { leafPlugins } from "../plugins";
import { toggleLane } from "./Arranger";
import { Knob } from "./Controls";
import * as I from "./Icons";
import { openMenu } from "./Menu";
import { Select } from "./Select";

type View = NonNullable<ReturnType<typeof useStore.getState>["macroView"]>;
type Shape = "linear" | "ease_in" | "ease_out";
type Mapping = { instanceId: string; parameterId: string; device: string; name: string;
  from: number; to: number; curve: Shape; available?: boolean; valueText?: string };
type Macro = { id: string; name: string; value: number; base: number; default: number;
  automated: boolean; automationParam: string; mappings: Mapping[] };
type Bank = { revision: number; editable: boolean; macros: Macro[]; variations: { id: string; name: string; macros: number }[] };
type Parameter = { id: string; name: string; normalized: number; text: string; macroId?: string };
type Draft = { id?: string; name: string; value: number; positionEdited?: boolean; mappings: Mapping[] };

const percent = (value: number) => Math.round(value * 100);
const close = () => useStore.getState().set({ macroView: null });
const fromMacro = (macro?: Macro): Draft => macro
  ? { id: macro.id, name: macro.name, value: macro.base, mappings: macro.mappings }
  : { name: "", value: .5, mappings: [] };

export function openTrackMacros(trackId: string, macroId?: string, seed?: View["seed"]) {
  const state = useStore.getState();
  if (!state.session?.tracks.some((t) => t.id === trackId)) return;
  state.selectTrack(trackId);
  state.set({ macroView: { trackId, macroId, seed } });
}

function useBank(trackId: string) {
  const revision = useStore((s) => s.session?.revision);
  const playing = useStore((s) => !!s.session?.playing);
  const [bank, setBank] = useState<Bank>();
  useEffect(() => {
    let cancelled = false;
    let reading = false;
    async function read() {
      if (reading) return;
      reading = true;
      try {
        const response = await backend.request<Bank>("macro.get", { trackId });
        if (!cancelled && response.ok && response.result) setBank(response.result);
      } finally {
        reading = false;
      }
    }
    void read().catch(() => {});
    const timer = playing ? setInterval(() => void read().catch(() => {}), 400) : undefined;
    return () => { cancelled = true; clearInterval(timer); };
  }, [trackId, revision, playing]);
  return bank;
}

function MacroKnob({ macro, track, disabled }: { macro: Macro; track: Track; disabled: boolean }) {
  const set = (value: number) => cmd("macro.set", { trackId: track.id, macroId: macro.id, value });
  return <div className="macro-knob" title={macro.automated ? "自动化控制 · 右键显示曲线" : `${macro.mappings.length} 个参数 · 右键编辑映射`}
    onContextMenu={(e) => openMenu(e, [
      { label: "编辑宏映射…", action: () => openTrackMacros(track.id, macro.id) },
      { label: "在编曲区显示自动化", action: () => { close(); toggleLane(track, macro.automationParam); } },
      { label: "还原旋钮初值", disabled: disabled || macro.automated, action: () => set(macro.default) },
    ])}>
    <Knob live={{ method: "macro.set", params: { trackId: track.id, macroId: macro.id } }} automated={macro.automated}
      value={macro.value} min={0} max={1} size={34} disabled={disabled} onCommit={set} />
    <button className="btn flat macro-knob-name" onClick={() => openTrackMacros(track.id, macro.id)} title={macro.name}>{macro.name}</button>
    <small>{percent(macro.value)}%{macro.automated ? " · 自动化" : ""}</small>
  </div>;
}

export function TrackMacroStrip({ track }: { track: Track }) {
  const bank = useBank(track.id);
  const recording = useStore((s) => s.session?.recording);
  return <div className="device macro-strip">
    <div className="dhead"><I.Sliders size={13} /><span className="t">宏控</span>
      <button className="btn small flat" onClick={() => openTrackMacros(track.id)}>管理…</button></div>
    <div className="macro-strip-knobs">
      {bank?.macros.map((m) => <MacroKnob key={m.id} macro={m} track={track} disabled={!!track.frozen || !!recording} />)}
    </div>
  </div>;
}

function MappingPicker({ track, draft, disabled, add }: { track: Track; draft: Draft; disabled: boolean;
  add: (p: Parameter, device: string, name: string) => void }) {
  const ready = leafPlugins(track.plugins).filter((p) => p.ready && !p.error);
  const [device, setDevice] = useState("");
  const [query, setQuery] = useState("");
  const [params, setParams] = useState<Parameter[]>([]);
  const [id, setId] = useState("");
  const selected = ready.find((p) => p.id === device) ?? ready[0];
  useEffect(() => {
    let cancelled = false;
    setParams([]);
    setId("");
    if (selected) void backend.request<Parameter[]>("plugin.parameters", { instanceId: selected.id }).then((r) => {
      if (!cancelled && r.ok && r.result) setParams(r.result);
    }).catch(() => {});
    return () => { cancelled = true; };
  }, [selected?.id]);
  const filtered = params.filter((p) => (!p.macroId || p.macroId === draft.id)
    && p.name.toLowerCase().includes(query.trim().toLowerCase())
    && !draft.mappings.some((m) => m.instanceId === selected?.id && m.parameterId === p.id));
  const chosen = filtered.find((p) => p.id === id) ?? filtered[0];
  return <div className="macro-picker">
    <Select aria-label="映射设备" value={selected?.id ?? ""} disabled={disabled || !ready.length}
      onChange={(e) => { setDevice(e.target.value); setQuery(""); }}>
      {!ready.length && <option value="">没有可用设备</option>}
      {ready.map((p) => <option key={p.id} value={p.id}>{p.name}</option>)}
    </Select>
    <input aria-label="搜索设备参数" placeholder="搜索参数" value={query} disabled={disabled || !selected}
      onChange={(e) => setQuery(e.target.value)} />
    <Select aria-label="映射参数" value={chosen?.id ?? ""} disabled={disabled || !filtered.length}
      onChange={(e) => setId(e.target.value)}>
      {!filtered.length && <option value="">无匹配参数</option>}
      {filtered.map((p) => <option value={p.id} key={p.id}>{p.name}</option>)}
    </Select>
    <button className="btn small" disabled={disabled || !chosen || draft.mappings.length >= 32}
      onClick={() => { if (chosen && selected) add(chosen, selected.id, selected.name); }}><I.Plus size={12} />加入映射</button>
  </div>;
}

function MacroEditor({ track, view }: { track: Track; view: View }) {
  const bank = useBank(track.id);
  const playing = useStore((s) => !!s.session?.playing);
  const recording = useStore((s) => !!s.session?.recording);
  const revision = useStore((s) => s.session?.revision);
  const [draft, setDraft] = useState<Draft | undefined>(() => view.seed ? {
    name: view.seed.name.slice(0, 80), value: view.seed.value, mappings: [{ ...view.seed, from: 0, to: 1, curve: "linear" }],
  } : undefined);
  const [variationName, setVariationName] = useState("");
  const [variationId, setVariationId] = useState("");
  const [busy, setBusy] = useState(false);
  useEffect(() => {
    if (!draft && bank) setDraft(fromMacro(bank.macros.find((m) => m.id === view.macroId) ?? bank.macros[0]));
  }, [bank, draft, view.macroId]);
  if (!bank || !draft) return <div className="macro-editor"><p>正在读取宏控…</p></div>;
  const canChange = bank.editable && !busy && !recording && bank.revision === revision;
  const canMap = canChange && !playing;
  const variation = bank.variations.find((v) => v.id === variationId);
  const position = !draft.positionEdited && draft.id ? bank.macros.find((m) => m.id === draft.id)?.base ?? draft.value : draft.value;
  const editMap = (index: number, patch: Partial<Mapping>) =>
    setDraft({ ...draft, mappings: draft.mappings.map((m, i) => i === index ? { ...m, ...patch } : m) });
  const add = (p: Parameter, instanceId: string, device: string) => setDraft({
    ...draft, value: !draft.id && !draft.mappings.length ? p.normalized : draft.value,
    mappings: [...draft.mappings, { instanceId, parameterId: p.id, device, name: p.name, from: 0, to: 1, curve: "linear" }],
  });
  async function change(action: string, params: Record<string, unknown>) {
    if (!bank || !canChange) return;
    setBusy(true);
    const result = await cmd<{ macroId?: string; variationId?: string }>(`macro.${action}`, { trackId: track.id, ...params }, bank.revision);
    setBusy(false);
    if (!result) return;
    if (action === "configure" && result.macroId) setDraft({ ...draft!, id: result.macroId, positionEdited: false });
    if (action === "remove") setDraft(fromMacro());
    if (action === "capture_variation" && result.variationId) {
      setVariationId(result.variationId);
      setVariationName("");
    }
    if (action === "delete_variation") setVariationId("");
  }
  const save = () => void change("configure", {
    ...(draft.id ? { macroId: draft.id } : {}), name: draft.name, value: position,
    mappings: draft.mappings.map(({ instanceId, parameterId, from, to, curve }) => ({ instanceId, parameterId, from, to, curve })),
  });
  return <div className="macro-editor">
    <div className="macro-editor-top">
      <strong>{track.name}</strong>
      <button className="btn small" onClick={() => void cmd("transport.toggle")} disabled={recording}>
        {playing ? <I.Stop size={12} /> : <I.Play size={12} />}{playing ? "停止" : "播放试听"}
      </button>
    </div>
    <div className="macro-bank" aria-label="轨道宏控">
      {bank.macros.map((m) => <div className={"macro-bank-slot" + (m.id === draft.id ? " selected" : "")} key={m.id}>
        <MacroKnob macro={m} track={track} disabled={!canChange} />
        <button className="btn small flat" onClick={() => setDraft(fromMacro(m))}>编辑</button>
      </div>)}
      <button className="btn small" disabled={!canMap || bank.macros.length >= 16} onClick={() => setDraft(fromMacro())}><I.Plus size={12} />新建宏</button>
    </div>
    <div className="macro-fields">
      <label>名称<input aria-label="宏控名称" value={draft.name} maxLength={80} disabled={!canMap}
        placeholder="例如 明暗" onChange={(e) => setDraft({ ...draft, name: e.target.value })} /></label>
      <label>旋钮位置<input aria-label="旋钮位置百分比" type="number" min="0" max="100" value={percent(position)}
        disabled={!canMap} onChange={(e) => setDraft({ ...draft, positionEdited: true,
          value: Math.max(0, Math.min(100, Number(e.target.value))) / 100 })} />%</label>
    </div>
    <div className="macro-map-list">
      {draft.mappings.map((m, i) => <div className="macro-map" key={`${m.instanceId}:${m.parameterId}`}>
        <span className="macro-target" title={`${m.device} · ${m.name}`}>{m.device} · {m.name}{m.available === false ? "（离线）" : ""}</span>
        <input aria-label={`${m.name} 起点百分比`} type="number" min="0" max="100" value={percent(m.from)} disabled={!canMap}
          onChange={(e) => editMap(i, { from: Math.max(0, Math.min(100, Number(e.target.value))) / 100 })} />
        <button className="btn small flat" title="反转范围" disabled={!canMap} onClick={() => editMap(i, { from: m.to, to: m.from })}>⇄</button>
        <input aria-label={`${m.name} 终点百分比`} type="number" min="0" max="100" value={percent(m.to)} disabled={!canMap}
          onChange={(e) => editMap(i, { to: Math.max(0, Math.min(100, Number(e.target.value))) / 100 })} />
        <Select aria-label={`${m.name} 映射曲线`} value={m.curve} disabled={!canMap}
          onChange={(e) => editMap(i, { curve: e.target.value as Shape })}>
          <option value="linear">线性</option><option value="ease_in">慢起</option><option value="ease_out">快起</option>
        </Select>
        <button className="btn icon flat" title="移除映射" disabled={!canMap}
          onClick={() => setDraft({ ...draft, mappings: draft.mappings.filter((_, j) => j !== i) })}><I.X size={12} /></button>
      </div>)}
    </div>
    <MappingPicker track={track} draft={draft} add={add} disabled={!canMap} />
    <div className="macro-actions">
      <span className="macro-muted">{playing ? "停止播放后可编辑映射。" : "起点和终点按插件参数的百分比设置。"}</span>
      {draft.id && <button className="btn small" disabled={!canMap}
        onClick={() => void change("remove", { macroId: draft.id })}><I.Trash size={12} />删除宏</button>}
      <button className="btn primary" disabled={!canMap || !draft.name.trim()} onClick={save}>保存宏映射</button>
    </div>
    <div className="macro-variations">
      <strong>旋钮快照</strong>
      <Select aria-label="选择旋钮快照" value={variationId} onChange={(e) => setVariationId(e.target.value)}>
        <option value="">选择已保存的位置</option>
        {bank.variations.map((v) => <option value={v.id} key={v.id}>{v.name} · {v.macros} 个旋钮</option>)}
      </Select>
      <button className="btn small" disabled={!canChange || !variation?.macros}
        onClick={() => void change("recall_variation", { variationId })}>调用</button>
      <button className="btn icon flat" title="删除旋钮快照" disabled={!canChange || !variation}
        onClick={() => void change("delete_variation", { variationId })}><I.Trash size={12} /></button>
      <input aria-label="旋钮快照名称" value={variationName} maxLength={80} placeholder="例如 主歌"
        onChange={(e) => setVariationName(e.target.value)} />
      <button className="btn small" disabled={!canChange || !variationName.trim() || !bank.macros.length}
        onClick={() => void change("capture_variation", { name: variationName })}>存位置</button>
    </div>
  </div>;
}

export function TrackMacrosDialog() {
  const view = useStore((s) => s.macroView);
  const track = useStore((s) => s.session?.tracks.find((t) => t.id === view?.trackId));
  if (!view || !track) return null;
  return <div className="modal-back" onPointerDown={close}>
    <section className="modal macro-modal" role="dialog" aria-modal="true" aria-label="轨道宏控" onPointerDown={(e) => e.stopPropagation()}>
      <div className="phead"><I.Sliders size={14} /><span className="title">轨道宏控</span>
        <button className="btn icon flat" onClick={close} title="关闭"><I.X size={14} /></button></div>
      <MacroEditor key={`${track.id}:${view.macroId ?? view.seed?.parameterId ?? ""}`} track={track} view={view} />
    </section>
  </div>;
}
