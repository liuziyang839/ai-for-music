// Monitor section beside the master strip (listening mode, dim, cut, monitor level, reference A/B with
// loudness matching) and mixer snapshots in the mixer toolbar (save, recall, compare, partial recall).
// Monitoring is engine-level (monitor.*): no undo, nothing rendered. Snapshots live in the project (mixer.snapshot*).
import { useEffect, useState } from "react";
import { createPortal } from "react-dom";
import { create } from "zustand";
import { backend, cmd, useStore } from "../store";
import { Knob } from "./Controls";
import { openMenu } from "./Menu";
import * as I from "./Icons";
import {
  MONITOR_MODES, SNAPSHOT_SCOPES, describeChange, lufsText, monitorAltered, nextSnapshotName,
  type MixerSnapshotDiff, type MixerSnapshotList, type MonitorState, type SnapshotScope,
} from "../lib/monitor";

// ---------------------------------------------------------------------------------------------- monitor
const monitorStore = create<{ state: MonitorState | null }>(() => ({ state: null }));

export async function refreshMonitor() {
  const state = await cmd<MonitorState>("monitor.get");
  if (state) monitorStore.setState({ state });
}

export async function setMonitor(patch: Partial<MonitorState>) {
  const state = await cmd<MonitorState>("monitor.set", patch as Record<string, unknown>);
  if (state) monitorStore.setState({ state });
}

/** Channel listen (AFL / PFL): exclusive by default, added to the current listens with Ctrl/Shift. */
export async function toggleListen(trackId: string, additive: boolean) {
  const current = monitorStore.getState().state?.listening ?? [];
  const enabled = !current.includes(trackId) || (!additive && current.length > 1);
  const state = await cmd<MonitorState>("monitor.listen", { trackId, enabled, exclusive: !additive });
  if (state) monitorStore.setState({ state });
}
export async function clearListen() {
  const state = await cmd<MonitorState>("monitor.listen", { clear: true });
  if (state) monitorStore.setState({ state });
}
export const useListening = (trackId: string) => monitorStore((st) => !!st.state?.listening?.includes(trackId));
export const useListenMode = () => monitorStore((st) => st.state?.listenMode ?? "afl");

/** Reads the monitor state once, then every second while a reference is loaded and the transport runs
 *  (the mix loudness and the matching gain follow the music). */
export function useMonitor() {
  const state = monitorStore((st) => st.state);
  const playing = useStore((st) => st.session?.playing);
  const hasReference = !!state?.reference;
  useEffect(() => { void refreshMonitor(); }, []);
  useEffect(() => {
    if (!playing || !hasReference) return;
    const timer = window.setInterval(() => void refreshMonitor(), 1000);
    return () => window.clearInterval(timer);
  }, [playing, hasReference]);
  return state;
}

async function loadReference() {
  const path = await backend.dialog("import_audio", "选择参考曲");
  if (!path) return;
  const state = await cmd<MonitorState>("monitor.reference_load", { path });
  if (state) {
    monitorStore.setState({ state });
    useStore.getState().toast(`已载入参考曲 ${state.reference?.name ?? ""}（${lufsText(state.reference?.lufs)}）`, "info");
  }
}

/** Small toolbar warning when the monitor is not plain stereo at unity; click resets it. */
export function MonitorAlert() {
  const state = useMonitor();
  if (!monitorAltered(state) || !state) return null;
  const listening = state.listening?.length ?? 0;
  const parts = [listening > 0 && `${(state.listenMode ?? "afl").toUpperCase()} ${listening} 轨`,
    state.mode !== "stereo" && MONITOR_MODES.find((m) => m.mode === state.mode)?.label,
    state.referenceOn && "参考曲", state.dim && "Dim", state.cut && "静音", Math.abs(state.levelDb) > .05 && `${state.levelDb > 0 ? "+" : ""}${state.levelDb.toFixed(1)} dB`]
    .filter(Boolean);
  return <button type="button" className="btn small monitor-alert" title="监听区不是普通立体声：只影响你听到的声音，不影响导出。点击恢复立体声、关闭 Dim/静音/参考曲"
    onClick={() => { void setMonitor({ mode: "stereo", dim: false, cut: false, referenceOn: false }); if (listening) void clearListen(); }}>
    <I.Headphones size={12} />监听：{parts.join(" · ")}
  </button>;
}

export function MonitorStrip() {
  const state = useMonitor();
  if (!state) return null;
  const ref = state.reference;
  const dimMenu = (e: React.MouseEvent) => openMenu(e, [{ header: "Dim 衰减量" },
    ...[-10, -15, -20, -30, -40].map((db) => ({ label: `${db} dB`, checked: Math.round(state.dimDb) === db, action: () => void setMonitor({ dimDb: db }) }))]);
  const refMenu = (e: React.MouseEvent) => openMenu(e, [
    { label: "载入参考曲…", action: () => void loadReference() },
    { label: "响度匹配", checked: state.referenceMatch, note: "参考曲按混音的整体响度自动增减音量，只比较音色与平衡",
      action: () => void setMonitor({ referenceMatch: !state.referenceMatch }) },
    { label: "卸载参考曲", disabled: !ref, danger: true, action: () => void cmd<MonitorState>("monitor.reference_clear").then((s) => s && monitorStore.setState({ state: s })) },
  ]);
  return (
    <div className="strip monitor-strip" aria-label="监听区">
      <div className="monitor-head"><I.Headphones size={12} />监听</div>
      <div className="monitor-modes" role="group" aria-label="监听模式">
        {MONITOR_MODES.map((m) => <button key={m.mode} type="button" className="dev-toggle" aria-pressed={state.mode === m.mode} title={m.title}
          onClick={() => void setMonitor({ mode: m.mode })}>{m.label}</button>)}
      </div>
      <div className="monitor-listen" role="group" aria-label="通道监听方式">
        {(["afl", "pfl"] as const).map((mode) => <button key={mode} type="button" className="dev-toggle" aria-pressed={(state.listenMode ?? "afl") === mode}
          title={mode === "afl" ? "AFL：推子后监听，听到的是这条通道送进混音的声音（含推子、声像）" : "PFL：推子前监听，不受推子和声像影响，适合检查源信号"}
          onClick={() => void setMonitor({ listenMode: mode })}>{mode.toUpperCase()}</button>)}
        {(state.listening?.length ?? 0) > 0
          ? <button type="button" className="btn flat small monitor-listening" title="正在单独监听这些通道（只影响你听到的声音，不改变混音和导出）；点击结束监听"
              onClick={() => void clearListen()}>监听 {state.listening!.length} 轨 ✕</button>
          : <span className="monitor-hint" title="点通道条上的 L 单独监听这条通道，Ctrl/Shift 点击可同时监听多条">点通道的 L 监听</span>}
      </div>
      <div className="monitor-row">
        <button type="button" className={"toggle monitor-dim" + (state.dim ? " on" : "")} aria-pressed={state.dim}
          title={`Dim：临时降低 ${Math.abs(state.dimDb)} dB（右键选衰减量）`} onClick={() => void setMonitor({ dim: !state.dim })} onContextMenu={dimMenu}>DIM</button>
        <button type="button" className={"toggle monitor-cut" + (state.cut ? " on" : "")} aria-pressed={state.cut}
          title="静音主输出（不影响导出）" onClick={() => void setMonitor({ cut: !state.cut })}>CUT</button>
      </div>
      <div className="monitor-level">
        <Knob value={state.levelDb} min={-60} max={12} defaultValue={0} center={0} bipolar size={34}
          title={`监听音量 ${state.levelDb.toFixed(1)} dB：只改变你听到的音量，双击回到 0 dB`}
          onCommit={(db) => void setMonitor({ levelDb: Math.abs(db) < .25 ? 0 : Math.round(db * 2) / 2 })} />
        <span className="monitor-value">{state.levelDb > 0 ? "+" : ""}{state.levelDb.toFixed(1)} dB</span>
      </div>
      <div className="monitor-ref" onContextMenu={refMenu}>
        <div className="monitor-ab" role="group" aria-label="混音与参考曲切换">
          <button type="button" className="dev-toggle" aria-pressed={!state.referenceOn} title="听自己的混音"
            onClick={() => void setMonitor({ referenceOn: false })}>混音</button>
          <button type="button" className="dev-toggle" aria-pressed={state.referenceOn} disabled={!ref}
            title={ref ? "听参考曲（跟随走带同步播放）" : "先载入参考曲"} onClick={() => void setMonitor({ referenceOn: true })}>参考</button>
        </div>
        {ref ? <>
          <button type="button" className="btn flat small monitor-ref-name" title={`${ref.path}\n右键：响度匹配、换一首或卸载`} onClick={refMenu}>{ref.name}</button>
          <div className="monitor-lufs">
            <span title="参考曲整体响度">参考 {lufsText(ref.lufs)}</span>
            <span title="播放时测得的混音整体响度（从本次播放开始累计）">混音 {lufsText(state.mixLufs)}</span>
            {state.referenceMatch && <span title="为让参考曲与混音响度一致而加在参考曲上的增益">匹配 {state.referenceGainDb > 0 ? "+" : ""}{state.referenceGainDb.toFixed(1)} dB</span>}
          </div>
          <label className="monitor-offset" title="参考曲在时间线上的起点（秒）；正数表示更晚开始">起点
            <input type="number" step={0.1} min={-600} max={600} value={state.referenceOffsetSeconds}
              onChange={(e) => { const v = Number(e.target.value); if (Number.isFinite(v)) void setMonitor({ referenceOffsetSeconds: Math.max(-600, Math.min(600, v)) }); }} /> s</label>
          {ref.sampleRateMismatch && <span className="monitor-warn">采样率已变，切换一次参考会重新载入</span>}
        </> : <button type="button" className="btn small" onClick={() => void loadReference()}>载入参考曲…</button>}
      </div>
    </div>
  );
}

// ---------------------------------------------------------------------------------------------- snapshots
const snapshotDialog = create<{ id: string | null }>(() => ({ id: null }));

function useSnapshots() {
  const revision = useStore((st) => st.session?.revision);
  const [list, setList] = useState<MixerSnapshotList | null>(null);
  useEffect(() => {
    let live = true;
    void cmd<MixerSnapshotList>("mixer.snapshots").then((r) => { if (live && r) setList(r); });
    return () => { live = false; };
  }, [revision]);
  return list;
}

/** Whether the mix still equals the active snapshot (re-checked after edits, debounced). */
function useActiveModified(activeId: string | null | undefined) {
  const revision = useStore((st) => st.session?.revision);
  const [modified, setModified] = useState(false);
  useEffect(() => {
    if (!activeId) { setModified(false); return; }
    let live = true;
    const timer = window.setTimeout(() => void cmd<MixerSnapshotDiff>("mixer.snapshot_diff", { snapshotId: activeId })
      .then((d) => { if (live && d) setModified(!d.matches); }), 400);
    return () => { live = false; window.clearTimeout(timer); };
  }, [activeId, revision]);
  return modified;
}

async function recall(id: string, name: string, include?: SnapshotScope[]) {
  const r = await cmd<{ applied: number; skipped: { track: string; item: string; reason: string }[] }>("mixer.snapshot_recall",
    { snapshotId: id, ...(include ? { include } : {}) });
  if (!r) return;
  const skipped = r.skipped.length ? `，${r.skipped.length} 项跳过（自动化或已删除）` : "";
  useStore.getState().toast(r.applied ? `已调用「${name}」：${r.applied} 处改动${skipped}` : `「${name}」与当前混音相同${skipped}`, "info");
}

export function SnapshotBar() {
  const list = useSnapshots();
  const modified = useActiveModified(list?.activeId);
  if (!list) return null;
  const save = () => void cmd("mixer.snapshot_save", { name: nextSnapshotName(list.snapshots) });
  return (
    <div className="snapshot-bar" role="group" aria-label="混音快照">
      <span className="dev-group-title" title="保存整台混音台（推子、声像、静音独奏、极性、发送、插件开关和参数），一键切换比较">快照</span>
      {list.snapshots.map((s, index) => {
        const active = s.id === list.activeId;
        return <button key={s.id} type="button" className={"snapshot-chip" + (active ? " active" : "")}
          title={`${s.name}：点击调用（可撤销）· 右键更多${active && modified ? "\n当前混音已改动，和快照不同" : ""}${index < 9 ? `` : ""}`}
          onClick={() => void recall(s.id, s.name)}
          onContextMenu={(e) => openMenu(e, [
            { header: s.name },
            { label: "调用", action: () => void recall(s.id, s.name) },
            { label: "比较 / 部分调用 / 重命名…", action: () => snapshotDialog.setState({ id: s.id }) },
            { label: "用当前混音覆盖", action: () => void cmd("mixer.snapshot_save", { snapshotId: s.id }) },
            { sep: true },
            { label: "删除", danger: true, action: () => void cmd("mixer.snapshot_delete", { snapshotId: s.id }) },
          ])}>{s.name}{active && modified && <span className="snapshot-dirty" aria-label="已改动">•</span>}</button>;
      })}
      <button type="button" className="btn icon flat small" title={list.snapshots.length >= 32 ? "每个工程最多 32 个快照" : "把当前混音存为新快照"}
        disabled={list.snapshots.length >= 32} onClick={save}><I.Plus size={12} /></button>
    </div>
  );
}

export function SnapshotDialog() {
  const id = snapshotDialog((st) => st.id);
  return id ? <SnapshotPanel id={id} close={() => snapshotDialog.setState({ id: null })} /> : null;
}

function SnapshotPanel({ id, close }: { id: string; close: () => void }) {
  const session = useStore((st) => st.session);
  const list = useSnapshots();
  const snapshot = list?.snapshots.find((s) => s.id === id);
  const [scopes, setScopes] = useState<Set<SnapshotScope>>(new Set(SNAPSHOT_SCOPES.map((s) => s.scope)));
  const [diff, setDiff] = useState<MixerSnapshotDiff | null>(null);
  const [name, setName] = useState("");
  useEffect(() => { if (snapshot) setName(snapshot.name); }, [snapshot?.name]);
  const include = SNAPSHOT_SCOPES.map((s) => s.scope).filter((s) => scopes.has(s));
  const scopeKey = include.join(",");
  useEffect(() => {
    if (!include.length) { setDiff(null); return; }
    let live = true;
    void cmd<MixerSnapshotDiff>("mixer.snapshot_diff", { snapshotId: id, include }).then((d) => { if (live && d) setDiff(d); });
    return () => { live = false; };
  }, [id, scopeKey, session?.revision]);
  useEffect(() => {
    // Escape closes even after the focused button went away (e.g. recall disables itself once nothing differs).
    const onKey = (e: KeyboardEvent) => { if (e.key === "Escape") close(); };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, [close]);
  if (list && !snapshot) { close(); return null; }
  const rename = () => { const next = name.trim(); if (snapshot && next && next !== snapshot.name) void cmd("mixer.snapshot_rename", { snapshotId: id, name: next.slice(0, 80) }); };
  const toggle = (scope: SnapshotScope) => setScopes((old) => { const next = new Set(old); if (next.has(scope)) next.delete(scope); else next.add(scope); return next; });
  return createPortal(
    <div className="modal-back" onPointerDown={close}>
      <section className="modal snapshot-dialog" role="dialog" aria-modal="true" aria-label="混音快照"
        onPointerDown={(e) => e.stopPropagation()}>
        <div className="phead"><I.Sliders size={14} />
          <input className="snapshot-name" aria-label="快照名称" value={name} maxLength={80} onChange={(e) => setName(e.target.value)}
            onBlur={rename} onKeyDown={(e) => { if (e.key === "Enter") (e.target as HTMLInputElement).blur(); }} />
          <button className="btn icon flat" autoFocus title="关闭" onClick={close}><I.X size={14} /></button></div>
        <div className="snapshot-body">
          <div className="snapshot-scopes" role="group" aria-label="调用哪些部分">
            <span className="label">调用范围</span>
            {SNAPSHOT_SCOPES.map((s) => <button key={s.scope} type="button" className="dev-toggle" aria-pressed={scopes.has(s.scope)}
              onClick={() => toggle(s.scope)}>{s.label}</button>)}
          </div>
          {!include.length ? <div className="empty">至少选一项</div> : !diff ? <div className="empty">正在比较…</div>
            : diff.matches ? <div className="empty">当前混音和这个快照一致</div>
            : <div className="snapshot-changes" role="table" aria-label="与当前混音的差异">
                <div className="snapshot-row head" role="row"><span>通道</span><span>项目</span><span>当前</span><span>快照</span></div>
                {diff.changes.map((c, i) => { const d = describeChange(c, session); return <div key={i} className="snapshot-row" role="row">
                  <span>{d.channel}</span><span>{d.what}</span><span className="label">{d.from}</span><span>{d.to}</span></div>; })}
              </div>}
          {diff && diff.skipped.length > 0 && <div className="snapshot-skipped label">
            会跳过：{diff.skipped.slice(0, 6).map((s) => `${s.track} ${s.item}（${s.reason === "automated" ? "有自动化" : s.reason}）`).join("、")}{diff.skipped.length > 6 ? ` 等 ${diff.skipped.length} 项` : ""}</div>}
          <div className="snapshot-actions">
            <button className="btn danger small" onClick={() => { void cmd("mixer.snapshot_delete", { snapshotId: id }); close(); }}>删除</button>
            <span className="mixer-fill" />
            <button className="btn small" onClick={() => void cmd("mixer.snapshot_save", { snapshotId: id })}>用当前混音覆盖</button>
            <button className="btn primary small" disabled={!include.length || !diff || diff.matches}
              onClick={() => snapshot && void recall(id, snapshot.name, include.length === SNAPSHOT_SCOPES.length ? undefined : include)}>
              调用{include.length === SNAPSHOT_SCOPES.length ? "" : "所选部分"}</button>
          </div>
        </div>
      </section>
    </div>, document.body);
}
