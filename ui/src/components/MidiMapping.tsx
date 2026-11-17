import { useEffect, useState } from "react";
import { create } from "zustand";
import { backend, cmd, useStore } from "../store";
import { sourceLabel, targetKey, type MidiMap, type MidiTarget } from "../lib/midiMapping";
import { openMenu, setContextMenuExtension, type MenuItem } from "./Menu";
import { MidiControllerSettings } from "./MidiControllers";
import { Select } from "./Select";

type MappingState = { mode: boolean; rows: MidiMap[]; learning: boolean; learnedId: string; selectionSerial: number; inputs: { id: string; enabled: boolean }[] };
export const useMidiMapping = create<MappingState>(() => ({ mode: false, rows: [], learning: false, learnedId: "", selectionSerial: 0, inputs: [] }));
export function toggleMidiMapping() { useMidiMapping.setState((s) => ({ mode: !s.mode })); }
export async function refreshMidiMappings() {
  if (!backend.native) return;
  const response = await backend.request("midi_map.list");
  if (response.ok) {
    const data = response.result as { mappings: MidiMap[]; learning: boolean; learnedId: string; inputs: MappingState["inputs"]; focus?: { trackId: string; selectionSerial?: number } };
    const previous = useMidiMapping.getState();
    const serial = data.focus?.selectionSerial ?? 0;
    useMidiMapping.setState({ rows: data.mappings, learning: data.learning, learnedId: data.learnedId, inputs: data.inputs, selectionSerial: serial });
    if (serial > previous.selectionSerial && data.focus?.trackId && useStore.getState().session?.tracks.some((t) => t.id === data.focus!.trackId)) useStore.getState().selectTrack(data.focus.trackId);
    if (data.learnedId && data.learnedId !== previous.learnedId) useStore.getState().toast("MIDI 绑定已保存");
  }
}
export async function learnMidi(target: MidiTarget) {
  const response = await backend.request("midi_map.learn", { target });
  if (!response.ok) useStore.getState().toast(response.error ?? "无法开始 MIDI 学习", "error");
  else { useStore.getState().toast("请转动旋钮或按下按钮；正反转动可识别相对编码器"); await refreshMidiMappings(); }
}
function parseControl(element: Element | null) {
  const control = element?.closest<HTMLElement>("[data-midi-target]");
  if (!control) return null;
  try { return { control, target: JSON.parse(control.dataset.midiTarget!) as MidiTarget }; } catch { return null; }
}

export function MidiMappingLayer() {
  const { mode, rows, learning } = useMidiMapping();
  const trackId = useStore((s) => s.selectedTrackId);
  const project = useStore((s) => s.session?.projectPath);
  const [marks, setMarks] = useState<{ key: string; rect: DOMRect; label: string; waiting: boolean }[]>([]);
  useEffect(() => {
    const menuItems = (element: EventTarget | null): MenuItem[] => {
      const found = element instanceof Element ? parseControl(element) : null;
      if (!found) return [];
      return [{ label: "MIDI 学习", action: () => { void learnMidi(found.target); } },
        ...useMidiMapping.getState().rows.filter((r) => targetKey(r.resolvedTarget ?? r.target) === targetKey(found.target)).map((r) => ({
          label: `删除绑定：${sourceLabel(r.source)}`, action: () => { void cmd("midi_map.delete", { id: r.id }).then(refreshMidiMappings); },
        })), { label: "MIDI 映射设置…", action: () => useStore.getState().set({ showSettings: true }) }];
    };
    setContextMenuExtension(menuItems);
    void refreshMidiMappings();
    let busy = false;
    const timer = setInterval(async () => {
      if (busy || !document.hasFocus()) return;
      busy = true;
      try { await refreshMidiMappings(); } finally { busy = false; }
    }, 200);
    return () => clearInterval(timer);
  }, []);
  useEffect(() => {
    if (backend.native) void backend.request("midi_map.focus", { trackId: trackId ?? "", instanceId: "" });
  }, [trackId, project]);
  useEffect(() => {
    const pointer = (e: PointerEvent) => {
      const selectedPlugin = (e.target as Element)?.closest<HTMLElement>("[data-midi-plugin]")?.dataset.midiPlugin;
      if (selectedPlugin && backend.native) void backend.request("midi_map.focus", { instanceId: selectedPlugin });
      const found = parseControl(e.target as Element);
      if (!useMidiMapping.getState().mode || !found || e.button !== 0) return;
      e.preventDefault(); e.stopImmediatePropagation();
      void learnMidi(found.target);
    };
    const click = (e: MouseEvent) => {
      if (useMidiMapping.getState().mode && parseControl(e.target as Element)) { e.preventDefault(); e.stopImmediatePropagation(); }
    };
    const context = (e: MouseEvent) => {
      if (e.defaultPrevented) return;
      const found = parseControl(e.target as Element);
      if (!found) return;
      e.preventDefault(); e.stopImmediatePropagation();
      const mappings = useMidiMapping.getState().rows.filter((r) => targetKey(r.resolvedTarget ?? r.target) === targetKey(found.target));
      openMenu({ clientX: e.clientX, clientY: e.clientY }, [
        { label: "MIDI 学习", action: () => { void learnMidi(found.target); } },
        ...mappings.map((r) => ({ label: `删除绑定：${sourceLabel(r.source)}`, action: () => { void cmd("midi_map.delete", { id: r.id }).then(refreshMidiMappings); } })),
        { label: "MIDI 映射设置…", action: () => useStore.getState().set({ showSettings: true }) },
      ]);
    };
    document.addEventListener("pointerdown", pointer, true);
    document.addEventListener("click", click, true);
    document.addEventListener("contextmenu", context);
    return () => {
      document.removeEventListener("pointerdown", pointer, true);
      document.removeEventListener("click", click, true);
      document.removeEventListener("contextmenu", context);
      setContextMenuExtension(undefined);
    };
  }, []);
  useEffect(() => {
    const update = () => setMarks(Array.from(document.querySelectorAll<HTMLElement>("[data-midi-target]")).flatMap((el, i) => {
      const target = parseControl(el)?.target;
      if (!target) return [];
      const mapped = rows.find((r) => r.enabled && targetKey(r.resolvedTarget ?? r.target) === targetKey(target));
      const rect = el.getBoundingClientRect();
      if ((!mode && !mapped?.direction) || !rect.width || !rect.height || rect.bottom < 0 || rect.top > innerHeight) return [];
      return [{ key: `${targetKey(target)}-${i}`, rect, label: mapped ? `${sourceLabel(mapped.source)}${mapped.direction ? ` · ${mapped.direction > 0 ? "↑" : "↓"} 等待接管` : ""}` : "点击学习", waiting: !!mapped?.direction }];
    }));
    update();
    window.addEventListener("scroll", update, true); window.addEventListener("resize", update);
    const timer = setInterval(update, 250);
    return () => { window.removeEventListener("scroll", update, true); window.removeEventListener("resize", update); clearInterval(timer); };
  }, [mode, rows]);
  return <>
    {marks.map(({ key, rect, label, waiting }) => <div key={key} className={"midi-map-mark" + (waiting ? " waiting" : "")}
      style={{ left: rect.left, top: rect.top, width: rect.width, height: rect.height }}><span>{label}</span></div>)}
    {(mode || learning) && <div className="midi-learn-status" role="status">{learning ? "正在学习：请移动硬件控件" : "映射模式：点击控件，然后移动硬件"}
      <button className="btn small" onClick={() => { void backend.request("midi_map.learn", { cancel: true }).then(refreshMidiMappings); useMidiMapping.setState({ mode: false }); }}>退出 / 取消学习</button></div>}
  </>;
}

function targetChoices() {
  const result: [string, MidiTarget][] = [["主音量", { method: "track.gain", params: { trackId: "master" } }]];
  for (let i = 0; i < 8; ++i) {
    result.push([`选中轨道 · 宏 ${i+1}`, { method: "focus.macro", params: { index: i } }]);
    result.push([`选中插件 · 参数 ${i+1}`, { method: "focus.plugin", params: { index: i } }]);
    result.push([`当前组 · 轨道 ${i+1} 音量`, { method: "bank.gain", params: { index: i } }]);
  }
  for (const [name, method] of [["音量", "gain"], ["声像", "pan"]]) result.push([`选中轨道 · ${name}`, { method: `focus.${method}`, params: {} }]);
  for (let i = 0; i < 2; ++i) result.push([`选中轨道 · 发送 ${i+1}`, { method: "focus.send", params: { index: i } }]);
  for (const [label, method] of [["播放", "play"], ["停止", "stop"], ["录音", "record"], ["循环", "loop"], ["节拍器", "metronome"]]) result.push([label, { method: `transport.${method}`, params: {} }]);
  result.push(["回到开头", { method: "transport.seek", params: { beat: 0 } }]);
  const s = useStore.getState().session;
  for (const t of s?.tracks ?? []) for (const [label, method] of [["音量", "gain"], ["声像", "pan"], ["静音", "mute"], ["独奏", "solo"], ["录音预备", "arm"]])
    if (t.kind !== "vca" || method !== "pan") result.push([`${t.name} · ${label}`, { method: "track." + method, params: { trackId: t.id } }]);
  for (const m of s?.markers ?? []) result.push([`标记 · ${m.name}`, { method: "marker.jump", params: { markerId: m.id } }]);
  return result;
}

export function MidiMappingSettings() {
  const { rows, inputs } = useMidiMapping();
  const [editing, setEditing] = useState<MidiMap | null>(null);
  const [page, setPage] = useState("list");
  const change = async (method: string, params: Record<string, unknown>) => { if (await cmd(method, params)) { await refreshMidiMappings(); setEditing(null); } };
  const choices = targetChoices();
  if (editing && !choices.some(([, t]) => targetKey(t) === targetKey(editing.target))) choices.unshift([editing.name, editing.target]);
  const field = <K extends keyof MidiMap>(key: K, value: MidiMap[K]) => setEditing(editing ? { ...editing, [key]: value } : null);
  const source = (key: string, value: string | number) => editing && setEditing({ ...editing, source: { ...editing.source, [key]: value } });
  return <section className="midi-settings" aria-label="MIDI 映射设置">
    <div className="seg"><button className={"btn small"+(page === "list" ? " on" : "")} onClick={() => setPage("list")}>MIDI 映射</button><button className={"btn small"+(page === "controllers" ? " on" : "")} onClick={() => setPage("controllers")}>控制器</button></div>
    {page === "controllers" ? <MidiControllerSettings /> : <>
    <p className="settings-hint">右键控件可学习。Ctrl+Shift+M 批量映射。工程映射优先，全局映射用于通用操作。</p>
    <div className="midi-map-list" role="table" aria-label="映射列表">
      <div className="midi-map-row heading" role="row"><span>来源 / 目标</span><span>范围 / 模式</span><span>操作</span></div>
      {rows.map((r) => <div key={r.id} role="row" className={"midi-map-row"+(r.conflict || r.missing ? " warn" : "")}>
        <button className="btn flat" onClick={() => setEditing(structuredClone(r))}>{sourceLabel(r.source)}<small>{r.name} · {r.scope === "project" ? "工程" : "全局"} · {r.status}{r.conflict ? " · 来源冲突" : ""}</small></button>
        <span>{r.min} → {r.max}<small>{{ pickup: "拾取", jump: "跳变", scaling: "按比例" }[r.takeover] ?? r.takeover}{r.direction ? ` · ${r.direction > 0 ? "↑" : "↓"} 等待接管` : ""}</small></span>
        <span><label><input type="checkbox" aria-label={`启用 ${r.name}`} checked={r.enabled} onChange={(e) => void change("midi_map.set_enabled", { id: r.id, enabled: e.target.checked })} />启用</label>
          <button className="btn small" onClick={() => void change("midi_map.delete", { id: r.id })}>删除</button></span>
      </div>)}
      {!rows.length && <p className="settings-hint">尚无映射</p>}
    </div>
    <div className="midi-map-add"><Select className="input" aria-label="选择学习目标" defaultValue="" onChange={(e) => { if (e.target.value) void learnMidi(JSON.parse(e.target.value)); e.target.value = ""; }}><option value="">选择焦点或走带目标并学习…</option>{choices.map(([label, t]) => <option key={targetKey(t)} value={JSON.stringify(t)}>{label}</option>)}</Select></div>
    {editing && <form className="midi-map-editor" onSubmit={(e) => { e.preventDefault(); void change("midi_map.update", { ...editing, id: editing.id }); }}>
      <label>名称<input className="input" value={editing.name} onChange={(e) => field("name", e.target.value)} /></label>
      <label>目标<Select className="input" value={JSON.stringify(editing.target)} onChange={(e) => field("target", JSON.parse(e.target.value))}>{choices.map(([name, t]) => <option key={targetKey(t)} value={JSON.stringify(t)}>{name}</option>)}</Select></label>
      <label>输入端口<Select className="input" value={editing.source.device} onChange={(e) => source("device", e.target.value)}><option value="*">所有已启用端口</option>{Array.from(new Set([editing.source.device, ...inputs.map((p) => p.id)])).filter((p) => p !== "*").map((p) => <option key={p}>{p}</option>)}</Select></label>
      <label>消息<Select className="input" value={editing.source.type} onChange={(e) => source("type", e.target.value)}>{[["cc", "CC"], ["cc14", "14 位 CC"], ["nrpn", "NRPN"], ["pitch", "弯音"], ["pressure", "通道触后"], ["note", "音符"]].map(([v, l]) => <option key={v} value={v}>{l}</option>)}</Select></label>
      <label>通道<input className="input" type="number" min={1} max={16} value={editing.source.channel} onChange={(e) => source("channel", +e.target.value)} /></label>
      <label>编号<input className="input" type="number" min={0} max={editing.source.type === "nrpn" ? 16383 : 127} value={editing.source.number} onChange={(e) => source("number", +e.target.value)} /></label>
      <label>编码<Select className="input" value={editing.source.encoding} onChange={(e) => source("encoding", e.target.value)}>{[["absolute", "绝对值"], ["twos_complement", "二进制补码"], ["offset_64", "偏移 64"], ["sign_magnitude", "符号位"]].map(([v, l]) => <option key={v} value={v}>{l}</option>)}</Select></label>
      <label>接管<Select className="input" value={editing.takeover} onChange={(e) => field("takeover", e.target.value)}>{[["pickup", "拾取（默认）"], ["jump", "跳变"], ["scaling", "按比例"]].map(([v, l]) => <option key={v} value={v}>{l}</option>)}</Select></label>
      <label>按钮<Select className="input" value={editing.buttonMode} onChange={(e) => field("buttonMode", e.target.value)}>{[["toggle", "切换"], ["momentary", "瞬时"], ["trigger", "触发"]].map(([v, l]) => <option key={v} value={v}>{l}</option>)}</Select></label>
      <label>曲线<Select className="input" value={editing.curve} onChange={(e) => field("curve", e.target.value)}><option value="linear">线性（音量为 dB 线性）</option><option value="log">对数</option></Select></label>
      {(["min", "max", "timeoutMs"] as const).map((k) => <label key={k}>{{ min: "最小值", max: "最大值", timeoutMs: "松手超时（毫秒）" }[k]}<input className="input" type="number" step="any" value={editing[k]} onChange={(e) => field(k, +e.target.value)} /></label>)}
      <label><input type="checkbox" checked={editing.invert} onChange={(e) => field("invert", e.target.checked)} />反向</label>
      <label><input type="checkbox" checked={editing.forward} onChange={(e) => field("forward", e.target.checked)} />同时送到轨道</label>
      <div><button className="btn" type="submit">保存修改</button><button className="btn" type="button" onClick={() => void change("midi_map.create", { ...editing, scope: "global" })}>另存为全局映射</button><button className="btn flat" type="button" onClick={() => setEditing(null)}>取消</button></div>
    </form>}
    </>}
  </section>;
}
