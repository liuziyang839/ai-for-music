import { midiProps } from "../lib/midiMapping";
import { memo, useState } from "react";
import { AutomationMode, GlobalAutomationModes } from "./AutomationMode";
import { visibleFolderTracks } from "../lib/folders";
import { FolderToggle, createFolder, folderMenuItems, trackDragHandleProps, trackDropTargetProps } from "./FolderControls";
import { VcaStrip, VcaMembership, EffectiveLevel, createVca } from "./VcaControls";
import type { Plugin, Track } from "../bridge/types";
import { formatDb, formatPan, isMixTrack, trackKindNames } from "../lib/music";
import { cmd, selectionFor, useStore } from "../store";
import { pointerSelect } from "../lib/trackDrag";
import { editorLabel, leafPlugins, openPluginEditor, showDeviceChain } from "../plugins";
import { Fader, Knob, Meter, resetPeak, usePeak } from "./Controls";
import { openMenu } from "./Menu";
import { pluginMenuItems } from "./Inspector";
import { addTrack } from "./Arranger";
import { OutputPicker, SidechainPicker } from "./Routing";
import { openInstrumentOutputs } from "./InstrumentOutputs";
import * as I from "./Icons";
import { devicePresetItems, openChannelStripMenu } from "./Presets";
import { isolationMenuItems, PluginFault, pluginFaultLabel } from "./PluginIsolation";
import { MasterLoudness } from "./BuiltinAnalysis";
import { openMixAssistant } from "./MixAssistant";
import { LatencyBadge, LatencyDialog } from "./LatencyView";
import { MonitorButton } from "./MonitorButton";
import { MonitorStrip, SnapshotBar, SnapshotDialog, toggleListen, useListening, useListenMode } from "./MonitorSection";
import { delayText } from "../lib/monitor";
import { MasterMeters, MasterMetersDialog } from "./MasterMeters";
import * as batchEdit from "../lib/batchEdit";

/** A fader on a selected strip moves every selected strip by the same amount (Logic/Cubase-style), one undo step. */
async function commitGain(track: Track, db: number) {
  const ids = selectionFor(track.id);
  if (ids.length < 2) { await cmd("track.gain", { trackId: track.id, db }); return; }
  const request = batchEdit.offsetTrackGain(batchEdit.selectedTracks(useStore.getState().session, ids), db - track.gainDb);
  if (request) await cmd(request.method, request.params);
}

function Slots({ plugins, trackId }: { plugins: Plugin[]; trackId: string }) {
  return (
    <div className="slots">
      {plugins.map((p) => {
        const label = p.branches ? `显示 ${p.name} 的支路` : editorLabel(p);
        const failedPlugin = leafPlugins([p]).find((device) => pluginFaultLabel(device));
        const fault = failedPlugin && pluginFaultLabel(failedPlugin);
        const canOpen = !!p.branches || (p.hasEditor && p.ready && !p.error && !fault);
        const open = () => p.branches ? showDeviceChain(trackId) : openPluginEditor(p);
        return (
        <div key={p.id} className={"slot" + (p.type === "instrument" ? " inst" : "") + (p.enabled ? "" : " off") + (fault ? " fault" : "")}
          onContextMenu={(e) => openMenu(e, [
            { label, disabled: !canOpen, action: open },
            { label: p.enabled ? "旁通" : "启用", action: () => cmd("plugin.enable", { instanceId: p.id, enabled: !p.enabled }) },
            ...devicePresetItems(p),
            ...isolationMenuItems(p),
            { sep: true },
            { label: "移除", danger: true, action: () => cmd("plugin.remove", { instanceId: p.id }) },
          ])}>
          <button className="pw" title={p.enabled ? "旁通" : "启用"}
            onClick={() => cmd("plugin.enable", { instanceId: p.id, enabled: !p.enabled })} />
          {failedPlugin ? <PluginFault plugin={failedPlugin} compact /> : <button className="slot-editor" title={label} aria-label={label} disabled={!canOpen}
            onClick={open}><span>{p.name}</span>{p.branches ? <I.Layers size={11} /> : <I.Window size={11} />}</button>
          }
          <SidechainPicker plugin={p} trackId={trackId} compact />
          {(p.outputBuses?.length ?? 0) > 1 && <button className="btn flat small slot-outputs" title={`设置 ${p.name} 的多输出`}
            onClick={() => openInstrumentOutputs(p.id)}>OUT</button>}
        </div>
      ); })}
      <div className="slot add" title="添加插件" onClick={(e) => openMenu(e, pluginMenuItems(trackId))}>+</div>
    </div>
  );
}

/** L: listen to this channel alone on the monitor (AFL or PFL, chosen in the monitor section). Ctrl/Shift adds to the listens. */
function ListenButton({ track }: { track: Track }) {
  const on = useListening(track.id), mode = useListenMode();
  if (track.kind === "vca" || (track.kind === "folder" && track.folderType !== "summing")) return null;
  return <button type="button" className={"toggle l" + (on ? " on" : "")} aria-pressed={on}
    title={`单独监听这条通道（${mode === "pfl" ? "PFL 推子前" : "AFL 推子后"}，只影响你听到的声音，不改变混音）· Ctrl/Shift 点击同时监听多条`}
    onClick={(e) => void toggleListen(track.id, e.ctrlKey || e.metaKey || e.shiftKey)}>L</button>;
}

/** Track time offset: drag up/down (Shift for fine steps), double-click for 0, right-click for common values. */
function TrackDelay({ track }: { track: Track }) {
  const [dragging, setDragging] = useState<number | null>(null);
  const value = dragging ?? track.delayMs ?? 0;
  const commit = (ms: number) => cmd("track.delay", { trackId: track.id, ms: Math.max(-250, Math.min(250, Math.round(ms * 100) / 100)) });
  const onPointerDown = (e: React.PointerEvent<HTMLButtonElement>) => {
    if (e.button !== 0) return;
    e.stopPropagation();
    const start = { y: e.clientY, value: track.delayMs ?? 0 };
    let latest = start.value;
    const target = e.currentTarget;
    target.setPointerCapture(e.pointerId);
    const move = (ev: PointerEvent) => {
      latest = Math.max(-250, Math.min(250, start.value + (start.y - ev.clientY) * (ev.shiftKey ? .02 : .25)));
      latest = Math.round(latest * (ev.shiftKey ? 100 : 4)) / (ev.shiftKey ? 100 : 4);
      setDragging(latest);
    };
    const up = () => {
      target.removeEventListener("pointermove", move);
      target.removeEventListener("pointerup", up);
      target.removeEventListener("pointercancel", up);
      setDragging(null);
      if (Math.abs(latest - start.value) > .001) void commit(latest);
    };
    target.addEventListener("pointermove", move);
    target.addEventListener("pointerup", up);
    target.addEventListener("pointercancel", up);
  };
  const menu = (e: React.MouseEvent) => { e.stopPropagation(); openMenu(e, [{ header: "通道时间偏移" },
    ...[-20, -10, -5, -2, -1, 0, 1, 2, 5, 10, 20].map((ms) => ({ label: delayText(ms), checked: Math.abs((track.delayMs ?? 0) - ms) < .005, action: () => void commit(ms) }))]); };
  return <button type="button" className={"strip-delay" + (Math.abs(value) >= .005 ? " on" : "")}
    title={`通道时间偏移 ${delayText(value)}：正值让这条轨更晚发声，负值更早（导出也生效）。上下拖动调整，按住 Shift 微调，双击归零，右键选常用值`}
    onPointerDown={onPointerDown} onDoubleClick={() => void commit(0)} onContextMenu={menu}>⏱ {delayText(value)}</button>;
}

function Peak({ id }: { id: string }) {
  const db = usePeak(id);
  return <div className={"db peak" + (db > 0 ? " clip" : "")} title="峰值，点击复位" onClick={() => resetPeak(id)}>{db <= -99 ? "-∞" : db.toFixed(1)}</div>;
}

export const Strip = memo(function Strip({ t, index, selected, showRouting }: { t: Track; index: number; selected: boolean; showRouting?: boolean }) {
  if (t.kind === "vca") return <VcaStrip track={t} selected={selected} />;
  const mute = <button {...midiProps({ method: "track.mute", params: { trackId: t.id } })} className={"toggle m" + (t.muted ? " on" : "")} title="静音" onClick={() => { const enabled = !t.muted; for (const id of selectionFor(t.id)) void cmd("track.mute", { trackId: id, enabled }); }}>M</button>;
  const solo = t.kind !== "return" && <button {...midiProps({ method: "track.solo", params: { trackId: t.id } })} className={"toggle s" + (t.solo ? " on" : "") + (t.soloSafe ? " safe" : "")}
    title={t.soloSafe ? "独奏 · 已开启独奏保护：别的轨独奏时这条轨仍然发声（右键关闭）" : "独奏（右键：独奏保护，别的轨独奏时这条轨不被静音）"}
    onClick={() => { const enabled = !t.solo; for (const id of selectionFor(t.id)) void cmd("track.solo", { trackId: id, enabled }); }}
    onContextMenu={(e) => { e.preventDefault(); e.stopPropagation(); const enabled = !t.soloSafe; for (const id of selectionFor(t.id)) void cmd("track.solo_safe", { trackId: id, enabled }); }}>S</button>;
  const name = <div className="name" {...trackDragHandleProps(t)} title={`${t.name} · 拖动名称可调整顺序或放入文件夹${t.kind === "audio" || t.kind === "instrument" ? "，右键存取通道条预设" : ""}`}
    onContextMenu={t.kind === "audio" || t.kind === "instrument" ? (e) => { e.stopPropagation(); void openChannelStripMenu(e, t); } : undefined}>
    <div className="cb" style={{ background: t.kind === "folder" ? "var(--text-3)" : t.color }} />
    <span className="n">{t.name}</span>
    <span className="i">{index + 1}{isMixTrack(t.kind) ? ` · ${trackKindNames[t.kind]}` : ""}</span>
  </div>;
  if (t.kind === "folder" && t.folderType === "organizational") return <div {...trackDropTargetProps(t)} className={"strip folder-strip" + (selected ? " selected" : "")}
    onPointerDown={(e) => { if (e.button === 0) pointerSelect(t, e, useStore.getState().session?.tracks.map((x) => x.id) ?? []); }} onContextMenu={(e) => openMenu(e, folderMenuItems(t))}>
    <div className="strip-controls">
      <div className="strip-meta"><FolderToggle track={t} /><VcaMembership track={t} /></div>
      <small className="folder-note">纯组织型文件夹</small>
      <div className="btns">{mute}{solo}<ListenButton track={t} />
        <button {...midiProps({ method: "track.arm", params: { trackId: t.id } })} className={"toggle r" + (t.armed ? " on" : "")} title="录音准备" onClick={() => cmd("track.arm", { trackId: t.id, enabled: !t.armed })}>R</button>
      </div>
    </div>
    <div className="strip-level" />
    {name}
  </div>;
  return (
    <div {...trackDropTargetProps(t)} className={"strip" + (selected ? " selected" : "") + (t.automationWriting ? " automation-writing" : "")} onPointerDown={(e) => { if (e.button === 0) pointerSelect(t, e, useStore.getState().session?.tracks.map((x) => x.id) ?? []); }}
      onContextMenu={t.kind === "folder" ? (e) => openMenu(e, folderMenuItems(t)) : undefined}>
      <div className="strip-inserts"><Slots plugins={t.plugins} trackId={t.id} /></div>
      {showRouting && <div className="strip-routing">
        <OutputPicker track={t} />
        <button className="btn flat small" title="在检查器中编辑发送" onClick={() => {
          const state = useStore.getState();
          state.selectTrack(t.id);
          state.set({ inspectorOpen: true });
        }}>发送 {t.sends?.length ?? 0}</button>
      </div>}
      <div className="strip-controls">
        <div className="strip-meta"><FolderToggle track={t} /><AutomationMode track={t} /><VcaMembership track={t} /><TrackDelay track={t} /></div>
        <div className="panrow">
          <Knob live={{ method: "track.pan", params: { trackId: t.id } }} automated={t.panAutomated} value={t.pan} min={-1} max={1} bipolar size={28} title={`声像 ${formatPan(t.pan)}：上下拖动，双击居中`}
            onCommit={(pan) => cmd("track.pan", { trackId: t.id, pan: Math.abs(pan) < 0.02 ? 0 : Math.round(pan * 100) / 100 })} />
          <div className="panv">{formatPan(t.pan)}</div>
        </div>
        <div className="btns">
          {mute}{solo}<ListenButton track={t} />
          {!isMixTrack(t.kind) && !t.frozen && <button {...midiProps({ method: "track.arm", params: { trackId: t.id } })} className={"toggle r" + (t.armed ? " on" : "")} title="录音准备" onClick={() => { const enabled = !t.armed; for (const id of selectionFor(t.id)) void cmd("track.arm", { trackId: id, enabled }); }}>R</button>}
          {!isMixTrack(t.kind) && !t.frozen && <MonitorButton track={t} ids={() => selectionFor(t.id)} />}
          <button className={"toggle pol" + (t.polarityInverted ? " on" : "")} title="极性反相 180°" aria-label="极性反相" aria-pressed={!!t.polarityInverted} onClick={() => cmd("track.polarity", { trackId: t.id, inverted: !t.polarityInverted })}>Ø</button>
        </div>
      </div>
      <div className="strip-level">
        <div className="dbrow"><div className="db" title="推子增益">{formatDb(t.gainDb)}</div><Peak id={t.id} /></div>
        <EffectiveLevel track={t} />
        <div className="faderzone">
          <Fader live={{ method: "track.gain", params: { trackId: t.id } }} automated={t.gainAutomated} db={t.gainDb} onCommit={(db) => commitGain(t, db)} />
          <Meter trackId={t.id} width={12} />
        </div>
      </div>
      {name}
    </div>
  );
}, (a, b) => a.index === b.index && a.selected === b.selected && a.showRouting === b.showRouting
  && Object.keys(a.t).length === Object.keys(b.t).length
  && Object.keys(a.t).every((key) => key === "clips" || key === "version" || Object.is(a.t[key as keyof Track], b.t[key as keyof Track])));

export function MasterStrip() {
  const master = useStore((st) => st.session?.master);
  if (!master) return null;
  return (
    <div className="strip master">
      <div className="strip-inserts"><Slots plugins={master.plugins} trackId="master" /></div>
      <div className="strip-routing master-lufs"><MasterLoudness /><MasterMeters /></div>
      <div className="strip-controls">
        <div className="panrow">
          <Knob live={{ method: "track.pan", params: { trackId: "master" } }} automated={master.panAutomated} value={master.pan} min={-1} max={1} bipolar size={28} title="主输出声像" onCommit={(pan) => cmd("track.pan", { trackId: "master", pan })} />
          <div className="panv">{formatPan(master.pan)}</div>
        </div>
        <div className="btns">
          <button className={"toggle pol" + (master.polarityInverted ? " on" : "")} title="主输出极性反相 180°" aria-label="主输出极性反相" aria-pressed={!!master.polarityInverted} onClick={() => cmd("track.polarity", { trackId: "master", inverted: !master.polarityInverted })}>Ø</button>
        </div>
      </div>
      <div className="strip-level">
        <div className="dbrow"><div className="db">{formatDb(master.gainDb)}</div><Peak id="master" /></div>
        <div className="faderzone">
          <Fader live={{ method: "track.gain", params: { trackId: "master" } }} automated={master.gainAutomated} db={master.gainDb} onCommit={(db) => cmd("track.gain", { trackId: "master", db })} />
          <Meter trackId="master" width={16} />
        </div>
      </div>
      <div className="name">
        <div className="cb" style={{ background: "var(--accent)" }} />
        <span className="n">主输出</span>
        <span className="i">Stereo Out</span>
      </div>
    </div>
  );
}

const VIEW_KEY = "afm.mixer.view";
type MixerView = { inserts: boolean; routing: boolean; wide: boolean };
function loadView(): MixerView {
  try { return { inserts: true, routing: true, wide: false, ...JSON.parse(localStorage.getItem(VIEW_KEY) ?? "{}") }; }
  catch { return { inserts: true, routing: true, wide: false }; }
}

export function Mixer() {
  const s = useStore((st) => st.session);
  const sel = useStore((st) => st.selectedTrackIds);
  const [view, setViewState] = useState(loadView);
  const setView = (patch: Partial<MixerView>) => {
    const next = { ...view, ...patch };
    setViewState(next);
    try { localStorage.setItem(VIEW_KEY, JSON.stringify(next)); } catch { /* per-viewer convenience only */ }
  };
  if (!s) return null;
  return (
    <div className="mixer-view">
      <div className="mixer-toolbar">
        <div className="mixer-show" role="group" aria-label="显示的区域">
          <span className="dev-group-title">显示</span>
          <button type="button" className="dev-toggle" aria-pressed={view.inserts} title="插件槽（面板较矮时自动收起）" onClick={() => setView({ inserts: !view.inserts })}>插件</button>
          <button type="button" className="dev-toggle" aria-pressed={view.routing} title="输出与发送（面板较矮时自动收起）" onClick={() => setView({ routing: !view.routing })}>路由</button>
          <button type="button" className="dev-toggle" aria-pressed={view.wide} title="加宽通道条" onClick={() => setView({ wide: !view.wide })}>宽通道</button>
        </div>
        <span className="mixer-sep" />
        <GlobalAutomationModes />
        <span className="mixer-sep" />
        <SnapshotBar />
        <span className="mixer-sep" />
        <button className="btn small" onClick={createFolder}>新建文件夹</button>
        <button className="btn small" onClick={createVca}>新建 VCA</button>
        <button className="btn small" onClick={() => addTrack("group")}><I.Plus size={12} />新建分组轨</button>
        <button className="btn small" onClick={() => addTrack("return")}><I.Plus size={12} />新建返回轨</button>
        <span className="mixer-fill" />
        <LatencyBadge />
        <button className="btn small" onClick={openMixAssistant}><I.Sliders size={12} />AI 混音与母带…</button>
      </div>
      <div className={"mixer" + (view.inserts ? "" : " hide-inserts") + (view.routing ? "" : " hide-routing") + (view.wide ? " wide" : "")}>
        <div className="mixer-strips">
          {visibleFolderTracks(s.tracks).map((t, i) => <Strip key={t.id} t={t} index={i} selected={sel.includes(t.id)} showRouting />)}
          {s.tracks.length === 0 && <div className="empty mixer-empty">还没有轨道</div>}
        </div>
        <MasterStrip />
        <MonitorStrip />
      </div>
      <LatencyDialog />
      <SnapshotDialog />
      <MasterMetersDialog />
    </div>
  );
}
