// Ableton-style device chain for the selected track: each plugin is a panel
// with its automatable parameters as knobs (works for built-ins and VST3s).
import { useEffect, useRef, useState } from "react";
import type { Plugin } from "../bridge/types";
import { editorLabel, openPluginEditor } from "../plugins";
import { backend, cmd, useStore } from "../store";
import { toggleLane, useSelectedTrack } from "./Arranger";
import { Knob } from "./Controls";
import * as I from "./Icons";
import { openMenu } from "./Menu";
import { pluginMenuItems } from "./Inspector";
import { SidechainPicker } from "./Routing";
import { openInstrumentOutputs } from "./InstrumentOutputs";
import { devicePresetItems, openPresetSave } from "./Presets";
import { openTrackMacros, TrackMacroStrip } from "./TrackMacros";

interface Param { id: string; name: string; label?: string; normalized: number; text: string; macroId?: string }
const PAGE = 16;

function Device({ p, trackId }: { p: Plugin; trackId: string }) {
  const [params, setParams] = useState<Param[]>([]);
  const [page, setPage] = useState(0);
  const [q, setQ] = useState("");
  const busy = useRef(false);
  const load = async () => {
    if (busy.current) return;
    const r = await backend.request<Param[]>("plugin.parameters", { instanceId: p.id });
    if (r.ok && Array.isArray(r.result)) setParams(r.result);
  };
  useEffect(() => {
    load();
    const t = setInterval(load, 700); // keep in sync with the plugin's own UI / automation
    return () => clearInterval(t);
  }, [p.id]);
  const filtered = q ? params.filter((x) => x.name.toLowerCase().includes(q.toLowerCase())) : params;
  const pages = Math.max(1, Math.ceil(filtered.length / PAGE));
  const shown = filtered.slice(page * PAGE, page * PAGE + PAGE);
  const set = async (param: Param, normalized: number) => {
    busy.current = true;
    setParams((ps) => ps.map((x) => (x.id === param.id ? { ...x, normalized } : x)));
    const r = await cmd<{ normalized: number; text: string }>("plugin.parameter_set", { instanceId: p.id, parameterId: param.id, normalized });
    busy.current = false;
    if (r) setParams((ps) => ps.map((x) => (x.id === param.id ? { ...x, ...r } : x)));
  };
  const cols = Math.max(2, Math.min(8, Math.ceil(shown.length / 2)));
  const canOpen = p.hasEditor && p.ready && !p.error;
  return (
    <div className={"device" + (p.enabled ? "" : " off")} style={{ width: 24 + cols * 66 }}>
      <div className="dhead">
        <button className={"pw" + (p.enabled ? " on" : "")} title={p.enabled ? "旁通" : "启用"} onClick={() => cmd("plugin.enable", { instanceId: p.id, enabled: !p.enabled })}><I.Power size={11} /></button>
        <span className="t" title={p.manufacturer}>{p.name}</span>
        {p.hasEditor && <button className="btn flat small" title={editorLabel(p)} disabled={!canOpen}
          onClick={() => openPluginEditor(p)}><I.Window size={13} />打开界面</button>}
        {p.presetKey && <button className="btn flat icon small" title={`保存 ${p.name} 预设`} aria-label={`保存 ${p.name} 预设`}
          disabled={!p.ready || !!p.error} onClick={() => openPresetSave({ kind: "device", instanceId: p.id, name: p.name })}><I.Save size={12} /></button>}
        <button className="btn flat icon small" title="更多" onClick={(e) => openMenu(e, [
          { label: "打开插件界面", icon: <I.Window />, disabled: !canOpen, action: () => openPluginEditor(p) },
          { label: p.enabled ? "旁通" : "启用", icon: <I.Power />, action: () => cmd("plugin.enable", { instanceId: p.id, enabled: !p.enabled }) },
          ...devicePresetItems(p),
          { sep: true },
          { label: "移除", icon: <I.Trash />, danger: true, action: () => cmd("plugin.remove", { instanceId: p.id }) },
        ])}><I.Chevron size={12} style={{ transform: "rotate(90deg)" }} /></button>
      </div>
      <SidechainPicker plugin={p} trackId={trackId} />
      {(p.outputBuses?.length ?? 0) > 1 && <div className="device-sidechain">
        <button className="btn small" onClick={() => openInstrumentOutputs(p.id)}><I.Chain size={12} />多输出</button>
        <span>{p.outputBuses?.filter((bus) => bus.enabled).length} 个输出已启用</span>
      </div>}
      <div className="dbody" style={{ gridTemplateColumns: `repeat(${cols}, 64px)`, gridAutoFlow: "row", gridTemplateRows: "unset" }}>
        {!p.ready && !p.error && <div className="empty">加载中…</div>}
        {p.error && <div className="empty" style={{ color: "var(--rec)" }}>{p.error}</div>}
        {shown.map((x) => (
          <div key={x.id} className="param" title={`${x.name}：${x.text}（双击归零 · 右键自动化）`}
            onContextMenu={(e) => openMenu(e, [
              x.macroId
                ? { label: "打开对应宏控", action: () => openTrackMacros(trackId, x.macroId) }
                : { label: "映射到新宏…", action: () => openTrackMacros(trackId, undefined,
                  { instanceId: p.id, parameterId: x.id, device: p.name, name: x.name, value: x.normalized }) },
              { label: "在编曲区显示自动化", action: () => {
                const t = useStore.getState().session?.tracks.find((t2) => t2.id === trackId);
                if (t) toggleLane(t, x.macroId ? `macro:${x.macroId}` : `${p.id}:${x.id}`);
              } },
            ])}>
            <Knob value={x.normalized} min={0} max={1} size={34} disabled={!!x.macroId} onCommit={(v) => set(x, v)} />
            <span className="pn">{x.name}</span>
            <span className="pv">{x.macroId ? "宏控 · " : ""}{x.text}{x.label && !x.text.includes(x.label) ? " " + x.label : ""}</span>
          </div>
        ))}
        {p.ready && !p.error && !params.length && <div className="empty">点击“打开界面”进入插件窗口</div>}
      </div>
      {params.length > PAGE || q ? (
        <div className="dfoot">
          <input className="input" style={{ height: 20, width: 110, fontSize: 11 }} placeholder="搜索参数" value={q} onChange={(e) => { setQ(e.target.value); setPage(0); }} onKeyDown={(e) => e.stopPropagation()} />
          <span className="label">{filtered.length} 个参数</span>
          <button className="btn flat icon small" disabled={page === 0} onClick={() => setPage(page - 1)}>‹</button>
          <span className="label">{page + 1}/{pages}</span>
          <button className="btn flat icon small" disabled={page >= pages - 1} onClick={() => setPage(page + 1)}>›</button>
        </div>
      ) : null}
    </div>
  );
}

export function Devices() {
  const t = useSelectedTrack();
  if (!t) return <div className="roll-empty">选择一条轨道查看它的设备链</div>;
  return (
    <div className="devices">
      {!!t.macroCount && <TrackMacroStrip key={t.id} track={t} />}
      {t.plugins.map((p, i) => (
        <div key={p.id} style={{ display: "flex", gap: 6 }}>
          {i > 0 && <span className="chain-arrow">›</span>}
          <Device p={p} trackId={t.id} />
        </div>
      ))}
      <div className="device-add" onClick={(e) => openMenu(e, pluginMenuItems(t.id))} title="添加音源或效果器">
        <div style={{ textAlign: "center" }}><I.Plus size={18} /><div style={{ fontSize: 11, marginTop: 4 }}>添加设备</div></div>
      </div>
      {!t.macroCount && !t.frozen && <button className="device-add" onClick={() => openTrackMacros(t.id)}
        title="给常用参数建立宏控"><span><I.Sliders size={17} />宏控…</span></button>}
    </div>
  );
}
