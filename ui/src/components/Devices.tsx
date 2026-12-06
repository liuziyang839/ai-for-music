// Ableton-style device chain for the selected track: each plugin is a panel
// with its automatable parameters as knobs (works for built-ins and VST3s).
import { useEffect, useRef, useState } from "react";
import type { BuiltinTelemetry, Plugin, RackBranch, Track } from "../bridge/types";
import { dbToFaderPos, faderPosToDb, formatDb, formatPan, isMixTrack } from "../lib/music";
import { pluginCatalog } from "../lib/pluginGroups";
import { addPlugin, createParallelRack, editorLabel, floatBuiltinEditor, leafPlugins, openPluginEditor } from "../plugins";
import { dragPointer } from "../lib/canvas";
import { backend, cmd, useStore } from "../store";
import { toggleLane, useSelectedTrack } from "./Arranger";
import { EditableText, Knob } from "./Controls";
import * as I from "./Icons";
import { openMenu, type MenuItem } from "./Menu";
import { pluginMenuItems } from "./Inspector";
import { cachedPlugins } from "./Browser";
import { pluginSelectionMenu } from "./PluginGrouping";
import { SidechainPicker } from "./Routing";
import { openInstrumentOutputs } from "./InstrumentOutputs";
import { devicePresetItems, openPresetSave } from "./Presets";
import { openTrackMacros, TrackMacroStrip } from "./TrackMacros";
import { ModulatorStrip, openModulators } from "./Modulators";
import { RackZonesButton } from "./RackZones";
import { isolationMenuItems, PluginFault, pluginFaultLabel } from "./PluginIsolation";
import { BuiltinAnalysis, isAnalysisType } from "./BuiltinAnalysis";
import { SamplerPanel, isSamplerType } from "./Sampler";
import { DynamicsPanel, DYNAMICS_WIDTH, isDynamicsType } from "./device/DynamicsPanels";
import { PitchTunePanel, PITCH_TUNE_WIDTH } from "./device/PitchTunePanel";
import { SynthPanel, SynthWindow, SYNTH_WIDTH } from "./device/SynthPanel";
import { MultisamplePanel, MultisampleWindow, MULTISAMPLE_WIDTH } from "./device/MultisamplePanel";
import { DrumSynthPanel, DrumSynthWindow, DRUMSYNTH_WIDTH } from "./device/DrumSynthPanel";
import { EPianoPanel, EPianoWindow, EPIANO_WIDTH } from "./device/EPianoPanel";
import { OrganPanel, OrganWindow, ORGAN_WIDTH } from "./device/OrganPanel";
import { PhysModPanel, PhysModWindow, PHYSMOD_WIDTH } from "./device/PhysModPanel";
import type { DeviceContext } from "./device/kit";
import { Select } from "./Select";

export interface Param { id: string; name: string; label?: string; normalized: number; text: string; macroId?: string; modulatorIds?: string[]; automated?: boolean;
  minimum?: number; maximum?: number; choices?: string[]; defaultValue?: number; step?: number; unit?: string }
const PAGE = 16;
const ANALYSIS_WIDTH: Record<string, number> = { afm_spectral_eq: 900, afm_spectrum: 760, afm_lufs: 900 };

type BranchContext = { rack: Plugin; branch: RackBranch };

function deviceRackItems(p: Plugin, trackId: string, context?: BranchContext): MenuItem[] {
  const session = useStore.getState().session;
  const track = session?.tracks.find((t) => t.id === trackId);
  if (!track || track.frozen || p.drumRack) return [];
  const stopped = !session?.playing && !session?.recording;
  const chain = context?.branch.devices ?? track.plugins;
  const index = chain.findIndex((d) => d.id === p.id);
  const move = (index: number) => cmd("plugin.move", { instanceId: p.id, index });
  const targets = context ? [context.rack] : track.plugins.filter((d) => d.branches);
  const branches = targets.flatMap((rack) => (rack.branches ?? [])
    .filter((branch) => branch.id !== context?.branch.id && (p.type === "effect" ||
      (rack.type === "instrument" && !branch.devices.some((d) => d.type === "instrument"))))
    .map((branch) => ({ label: `移到 ${rack.name} / ${branch.name}`, disabled: !stopped,
      action: () => cmd("rack.device_move", { rackId: rack.id, branchId: branch.id, instanceId: p.id }) })));
  return [
    { sep: true },
    ...(context ? [] : [{ label: p.type === "instrument" ? "用此音源开始分层" : "放入并联效果机架",
      disabled: !stopped || !p.ready || !!p.error || !!p.sidechainSourceId,
      action: () => createParallelRack(trackId, p.type, p.id) }]),
    ...branches,
    { label: "向前移动", disabled: !stopped || index <= 0, action: () => move(index - 1) },
    { label: "向后移动", disabled: !stopped || index < 0 || index >= chain.length - 1, action: () => move(index + 1) },
  ];
}

/** Dynamics telemetry: one fetch, then the host's afm_meters stream. The browser mock has no stream, so it polls. */
function useBuiltinTelemetry(plugin: Plugin) {
  const [data, setData] = useState<BuiltinTelemetry | null>(null);
  useEffect(() => {
    let active = true;
    const fetch = () => void backend.request<BuiltinTelemetry>("plugin.telemetry", { instanceId: plugin.id }).then((r) => {
      if (active && r.ok && r.result) setData(r.result);
    });
    fetch();
    const poll = backend.native ? undefined : setInterval(fetch, 66);
    const unsubscribe = backend.on("afm_meters", (meters) => {
      const latest = meters.plugins?.[plugin.id];
      if (latest) setData(latest);
    });
    return () => { active = false; unsubscribe(); if (poll) clearInterval(poll); };
  }, [plugin.id]);
  return data;
}

function BuiltinPanel({ ctx, params, detached }: { ctx: DeviceContext; params: Param[]; detached?: boolean }) {
  if (ctx.plugin.builtinType === "afm_pitch_tune") return <PitchTunePanel ctx={ctx} params={params} />;
  if (ctx.plugin.builtinType === "afm_synth") return detached ? <SynthWindow ctx={ctx} params={params} /> : <SynthPanel ctx={ctx} params={params} />;
  if (ctx.plugin.builtinType === "afm_multisample") return detached ? <MultisampleWindow ctx={ctx} params={params} /> : <MultisamplePanel ctx={ctx} params={params} />;
  if (ctx.plugin.builtinType === "afm_drumsynth") return detached ? <DrumSynthWindow ctx={ctx} params={params} /> : <DrumSynthPanel ctx={ctx} params={params} />;
  if (ctx.plugin.builtinType === "afm_epiano") return detached ? <EPianoWindow ctx={ctx} params={params} /> : <EPianoPanel ctx={ctx} params={params} />;
  if (ctx.plugin.builtinType === "afm_organ") return detached ? <OrganWindow ctx={ctx} params={params} /> : <OrganPanel ctx={ctx} params={params} />;
  if (ctx.plugin.builtinType === "afm_physmod") return detached ? <PhysModWindow ctx={ctx} params={params} /> : <PhysModPanel ctx={ctx} params={params} />;
  return <DynamicsBuiltinPanel ctx={ctx} params={params} />;
}

function DynamicsBuiltinPanel({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const telemetry = useBuiltinTelemetry(ctx.plugin);
  return <DynamicsPanel ctx={ctx} params={params} telemetry={telemetry} />;
}

function BuiltinMeter({ plugin, params }: { plugin: Plugin; params: Param[] }) {
  const data = useBuiltinTelemetry(plugin);
  const bands = plugin.builtinType === "afm_multiband" ? 3 + Math.round(params.find((x) => x.id === "bands")?.normalized ?? 0) : 1;
  const gainReductionDb = data?.gainReductionDb ?? [], upwardGainDb = data?.upwardGainDb ?? [];
  return <div className="builtin-meter" aria-label="动态处理表">
    {plugin.builtinType !== "afm_saturator" && Array.from({ length: bands }, (_, band) => {
      const reduction = gainReductionDb[band] ?? 0;
      const upward = upwardGainDb[band] ?? 0;
      return <div className="builtin-gr" key={band}>
        <span>{bands > 1 ? `${band + 1} 段` : "衰减"}</span>
        <meter min={0} max={48} value={reduction} aria-label={`${band + 1} 段增益衰减`} />
        <output>{reduction.toFixed(1)} dB{upward > .05 ? ` / 提升 ${upward.toFixed(1)} dB` : ""}</output>
      </div>;
    })}
    <span className="label">延迟 {data?.latencySamples ?? 0} 样本</span>
  </div>;
}

/** Generic parameter knob for plugins without a custom panel; shows the live modulation ring. */
function ParamKnob({ p, x, load, set }: { p: Plugin; x: Param; load: () => unknown; set: (x: Param, v: number) => Promise<void> }) {
  const modulated = useStore((s) => s.modulation[`${p.id}:${x.id}`]);
  return <Knob live={{ method: "plugin.parameter_set", params: { instanceId: p.id, parameterId: x.id }, onSettled: async () => { await load(); } }}
    automated={x.automated} value={x.normalized} min={0} max={1} size={34} disabled={!!x.macroId} modulated={modulated}
    onCommit={(v) => set(x, v)} />;
}

/** Instrument windows have no separate title bar: the device header is the drag handle and carries the close button. */
type WindowHead = { drag: (event: React.PointerEvent<HTMLDivElement>) => void; close: React.ReactNode };
function Device({ p, trackId, context, detached = false, head }: { p: Plugin; trackId: string; context?: BranchContext; detached?: boolean; head?: WindowHead }) {
  const [params, setParams] = useState<Param[]>([]);
  const [page, setPage] = useState(0);
  const [q, setQ] = useState("");
  const [samplerSlot, selectSamplerSlot] = useState(0);
  const busy = useRef(false);
  const fault = pluginFaultLabel(p);
  const load = async () => {
    if (busy.current || fault) return;
    const r = await backend.request<Param[]>("plugin.parameters", { instanceId: p.id });
    if (r.ok && Array.isArray(r.result)) setParams(r.result);
  };
  useEffect(() => {
    load();
    const t = setInterval(load, 700); // keep in sync with the plugin's own UI / automation
    return () => clearInterval(t);
  }, [p.id, fault]);
  const sampler = isSamplerType(p.builtinType);
  const visible = sampler ? params.filter((entry) => !/^p\d+\./.test(entry.id)
    || entry.id.startsWith(`p${samplerSlot + 1}.`) && !entry.id.endsWith(".mode")) : params;
  const filtered = q ? visible.filter((x) => x.name.toLowerCase().includes(q.toLowerCase())) : visible;
  const perPage = sampler ? 32 : context ? 8 : PAGE;
  const pages = Math.max(1, Math.ceil(filtered.length / perPage));
  const shown = filtered.slice(page * perPage, page * perPage + perPage);
  const set = async (param: Param, normalized: number) => {
    busy.current = true;
    setParams((ps) => ps.map((x) => (x.id === param.id ? { ...x, normalized } : x)));
    const r = await cmd<{ normalized: number; text: string }>("plugin.parameter_set", { instanceId: p.id, parameterId: param.id, normalized });
    busy.current = false;
    if (r) setParams((ps) => ps.map((x) => (x.id === param.id ? { ...x, ...r } : x)));
  };
  const cols = sampler ? 8 : Math.max(2, Math.min(perPage / 2, Math.ceil(shown.length / 2)));
  const canOpen = p.hasEditor && p.ready && !p.error && !fault;
  const pitchTune = p.builtinType === "afm_pitch_tune";
  const synthesizer = p.builtinType === "afm_synth";
  const multisampler = p.builtinType === "afm_multisample";
  const drummer = p.builtinType === "afm_drumsynth";
  const pianist = p.builtinType === "afm_epiano";
  const organist = p.builtinType === "afm_organ";
  const modeller = p.builtinType === "afm_physmod";
  const dynamics = isDynamicsType(p.builtinType) || pitchTune || synthesizer || multisampler || drummer || pianist || organist || modeller;
  const analysis = isAnalysisType(p.builtinType);
  const [allParams, showAllParams] = useState(false);
  const designed = dynamics && !allParams && p.ready && !p.error && !fault;
  /** Designed analysis panels carry their own controls; the raw list is one click away. */
  const hideGrid = designed || ((analysis || sampler) && !allParams && p.ready && !p.error && !fault);
  const paramMenu = (e: React.MouseEvent, x: Param) => openMenu(e, [
    x.macroId
      ? { label: "打开对应宏控", action: () => openTrackMacros(trackId, x.macroId) }
      : { label: "映射到新宏…", action: () => openTrackMacros(trackId, undefined,
        { instanceId: p.id, parameterId: x.id, device: p.name, name: x.name, value: x.normalized }) },
    x.macroId
      ? { label: "用调制器控制对应宏…", action: () => openModulators(trackId) }
      : x.modulatorIds?.length
        ? { label: "打开调制它的调制器", action: () => openModulators(trackId, x.modulatorIds![0]) }
        : { label: "用调制器控制…", disabled: trackId === "master", action: () => openModulators(trackId, undefined, { instanceId: p.id, parameterId: x.id }) },
    { label: "在编曲区显示自动化", action: () => {
      const t = useStore.getState().session?.tracks.find((t2) => t2.id === trackId);
      if (t) toggleLane(t, x.macroId ? `macro:${x.macroId}` : `${p.id}:${x.id}`);
    } },
  ]);
  const ctx: DeviceContext = { plugin: p, set, reload: load, menu: paramMenu };
  const instrument = synthesizer || multisampler || drummer || pianist || organist || modeller;
  // Effect windows are drawn at the docked design width and zoomed as a whole (FloatingBuiltin), so both share one width.
  const dockedWidth = dynamics && !allParams ? (pitchTune ? PITCH_TUNE_WIDTH : synthesizer ? SYNTH_WIDTH : multisampler ? MULTISAMPLE_WIDTH : drummer ? DRUMSYNTH_WIDTH : pianist ? EPIANO_WIDTH : organist ? ORGAN_WIDTH : modeller ? PHYSMOD_WIDTH : DYNAMICS_WIDTH[p.builtinType!])
    : analysis ? ANALYSIS_WIDTH[p.builtinType!] ?? 760 : sampler ? 940 : 24 + cols * 66;
  const width = detached ? (synthesizer && !allParams ? SYNTH_WIDTH : multisampler && !allParams ? MULTISAMPLE_WIDTH : drummer && !allParams ? DRUMSYNTH_WIDTH : pianist && !allParams ? EPIANO_WIDTH : organist && !allParams ? ORGAN_WIDTH : modeller && !allParams ? PHYSMOD_WIDTH : instrument || pitchTune ? "100%" : dockedWidth) : dockedWidth;
  // Effects never clip a control: the design width is a minimum, and the device grows if its controls need more.
  const effect = !!p.builtinType && (isDynamicsType(p.builtinType) || analysis) && !pitchTune;
  return (
    <div data-midi-plugin={p.id} className={"device" + (p.builtinType ? " builtin" : "") + (effect ? " fx-device" : "") + (isAnalysisType(p.builtinType) || sampler || synthesizer || multisampler || drummer || pianist || organist || modeller ? " analysis-device" : "") + (p.enabled ? "" : " off")}
      style={effect && typeof width === "number" ? { width: "max-content", minWidth: width } : { width }}>
      <div className={"dhead" + (head ? " window-head" : "")}
        onPointerDown={head ? (event) => { if (!(event.target as HTMLElement).closest("button, select, input")) head.drag(event); } : undefined}>
        <button className={"pw" + (p.enabled ? " on" : "")} title={p.enabled ? "旁通" : "启用"} onClick={() => cmd("plugin.enable", { instanceId: p.id, enabled: !p.enabled })}><I.Power size={11} /></button>
        <span className="t" title={p.manufacturer}>{p.name}</span>
        {(dynamics || analysis || sampler) && <button className={"btn flat small" + (allParams ? " on" : "")} aria-pressed={allParams}
          title={allParams ? "返回设备面板" : "显示全部参数列表"} onClick={() => showAllParams(!allParams)}>{allParams ? "面板" : "参数"}</button>}
        {p.hasEditor && !p.builtinType && <button className="btn flat small" title={editorLabel(p)} disabled={!canOpen}
          onClick={() => openPluginEditor(p)}><I.Window size={13} />打开界面</button>}
        {p.builtinType && !detached && (synthesizer
          ? <button className="btn flat small" title="在可拖动的窗口中打开合成器界面" onClick={() => floatBuiltinEditor(p.id)}><I.Window size={13} />打开界面</button>
          : multisampler ? <button className="btn flat small" title="在可拖动、可缩放的窗口中打开多采样乐器界面" onClick={() => floatBuiltinEditor(p.id)}><I.Window size={13} />打开界面</button>
          : drummer ? <button className="btn flat small" title="在可拖动、可缩放的窗口中打开鼓合成器界面" onClick={() => floatBuiltinEditor(p.id)}><I.Window size={13} />打开界面</button>
          : pianist ? <button className="btn flat small" title="在可拖动、可缩放的窗口中打开电钢琴界面" onClick={() => floatBuiltinEditor(p.id)}><I.Window size={13} />打开界面</button>
          : organist ? <button className="btn flat small" title="在可拖动、可缩放的窗口中打开音轮风琴界面" onClick={() => floatBuiltinEditor(p.id)}><I.Window size={13} />打开界面</button>
          : modeller ? <button className="btn flat small" title="在可拖动、可缩放的窗口中打开物理建模界面" onClick={() => floatBuiltinEditor(p.id)}><I.Window size={13} />打开界面</button>
          : <button className="btn flat small" title="弹出设备面板" onClick={() => floatBuiltinEditor(p.id)}><I.Window size={13} />弹出</button>)}
        {p.presetKey && <button className="btn flat icon small" title={`保存 ${p.name} 预设`} aria-label={`保存 ${p.name} 预设`}
          disabled={!p.ready || !!p.error} onClick={() => openPresetSave({ kind: "device", instanceId: p.id, name: p.name })}><I.Save size={12} /></button>}
        <button className="btn flat icon small" title="更多" onClick={(e) => openMenu(e, [
          { label: "打开插件界面", icon: <I.Window />, disabled: !canOpen, action: () => openPluginEditor(p) },
          { label: p.enabled ? "旁通" : "启用", icon: <I.Power />, action: () => cmd("plugin.enable", { instanceId: p.id, enabled: !p.enabled }) },
          ...devicePresetItems(p),
          ...isolationMenuItems(p),
          ...deviceRackItems(p, trackId, context),
          { sep: true },
          { label: "移除", icon: <I.Trash />, danger: true, action: () => cmd("plugin.remove", { instanceId: p.id }) },
        ])}><I.Chevron size={12} style={{ transform: "rotate(90deg)" }} /></button>
        {head?.close}
      </div>
      <PluginFault plugin={p} />
      {sampler && <SamplerPanel plugin={p} trackId={trackId} params={params} slot={samplerSlot} reload={load} setParameter={set} menu={paramMenu}
        select={(slot) => { selectSamplerSlot(slot); setPage(0); }} />}
      {designed && <BuiltinPanel ctx={ctx} params={params} detached={detached} />}
      {p.builtinType && !sampler && !synthesizer && !multisampler && !drummer && !pianist && !organist && !modeller && !designed && (isAnalysisType(p.builtinType)
        ? <BuiltinAnalysis plugin={p} params={params} setParameter={set} reload={load} menu={paramMenu} selectBand={(band) => setPage(Math.floor(band * 8 / perPage))} />
        : <BuiltinMeter plugin={p} params={params} />)}
      {!context && <SidechainPicker plugin={p} trackId={trackId} />}
      {(p.outputBuses?.length ?? 0) > 1 && <div className="device-sidechain">
        <button className="btn small" onClick={() => openInstrumentOutputs(p.id)}><I.Chain size={12} />多输出</button>
        <span>{p.outputBuses?.filter((bus) => bus.enabled).length} 个输出已启用</span>
      </div>}
      {!hideGrid && <><div className="dbody" style={{ gridTemplateColumns: `repeat(${cols}, 64px)`, gridAutoFlow: "row", gridTemplateRows: "unset" }}>
        {!p.ready && !p.error && !fault && <div className="empty">加载中…</div>}
        {p.error && !fault && <div className="empty" style={{ color: "var(--rec)" }}>{p.error}</div>}
        {!fault && shown.map((x) => (
          <div key={x.id} className="param" title={`${x.name}：${x.text}（双击归零 · 右键自动化）`}
            onContextMenu={(e) => paramMenu(e, x)}>
            {x.choices?.length ? <Select className="input builtin-choice" aria-label={x.name} disabled={!!x.macroId}
              data-midi-target={JSON.stringify({ method: "plugin.parameter_set", params: { instanceId: p.id, parameterId: x.id } })}
              value={Math.round(x.normalized * (x.choices.length - 1))}
              onChange={(e) => void set(x, Number(e.target.value) / Math.max(1, x.choices!.length - 1))}>
              {x.choices.map((option, index) => <option value={index} key={option}>{option}</option>)}
            </Select> : <ParamKnob p={p} x={x} load={load} set={set} />}
            <span className="pn">{sampler ? x.name.replace(/^第 \d+ 垫 /, "") : x.name}</span>
            <span className="pv">{x.macroId ? "宏控 · " : ""}{x.text}{x.label && !x.text.includes(x.label) ? " " + x.label : ""}</span>
          </div>
        ))}
        {p.ready && !p.error && !params.length && <div className="empty">点击“打开界面”进入插件窗口</div>}
      </div>
      {visible.length > perPage || q ? (
        <div className="dfoot">
          <input className="input" style={{ height: 20, width: 110, fontSize: 11 }} placeholder="搜索参数" value={q} onChange={(e) => { setQ(e.target.value); setPage(0); }} onKeyDown={(e) => e.stopPropagation()} />
          <span className="label">{filtered.length} 个参数</span>
          <button className="btn flat icon small" disabled={page === 0} onClick={() => setPage(page - 1)}>‹</button>
          <span className="label">{page + 1}/{pages}</span>
          <button className="btn flat icon small" disabled={page >= pages - 1} onClick={() => setPage(page + 1)}>›</button>
        </div>
      ) : null}</>}
    </div>
  );
}

/** Dev gallery entry point (ui/gallery.html): the real device panel for one plugin. */
export function DeviceForGallery({ plugin, trackId }: { plugin: Plugin; trackId: string }) {
  return <Device p={plugin} trackId={trackId} />;
}

/** The synth window is drawn at a fixed natural size and zoomed as a whole, like a plugin GUI: dragging its corner
 *  scales everything with the frame (aspect kept) instead of leaving empty space or clipping. The chosen scale is
 *  remembered; double-click the corner to fit the app window again. */
const SYNTH_SCALE_KEY = "afm.synthWindowScale";
function useSynthWindowScale(enabled: boolean, key = SYNTH_SCALE_KEY, initial = { width: 1326, height: 960 }) {
  const natural = useRef(initial);
  const [chosen, setChosen] = useState<number | null>(() => Number(localStorage.getItem(key)) || null);
  const [viewport, setViewport] = useState(() => ({ width: window.innerWidth, height: window.innerHeight }));
  useEffect(() => {
    if (!enabled) return;
    const update = () => setViewport({ width: window.innerWidth, height: window.innerHeight });
    window.addEventListener("resize", update);
    return () => window.removeEventListener("resize", update);
  }, [enabled]);
  const largest = Math.min((viewport.width - 8) / natural.current.width, (viewport.height - 40) / natural.current.height);
  const fit = Math.min(1, largest);
  const scale = Math.max(.45, Math.min(Math.max(.45, largest), chosen ?? fit));
  return { scale, natural, choose: (value: number | null) => {
    if (value === null) localStorage.removeItem(key); else localStorage.setItem(key, value.toFixed(3));
    setChosen(value);
  }, setChosen };
}

function FloatingBuiltin({ plugin, trackId, order }: { plugin: Plugin; trackId: string; order: number }) {
  const synth = plugin.builtinType === "afm_synth" || plugin.builtinType === "afm_multisample" || plugin.builtinType === "afm_drumsynth" || plugin.builtinType === "afm_epiano" || plugin.builtinType === "afm_organ" || plugin.builtinType === "afm_physmod";  // instrument windows scale as a whole
  // Effect windows scale as a whole too (each type remembers its own size); the vocal pitch editor keeps a free frame.
  const scaled = synth || plugin.builtinType !== "afm_pitch_tune";
  const { scale, natural, choose, setChosen } = useSynthWindowScale(scaled, synth ? SYNTH_SCALE_KEY : `afm.effectWindowScale.${plugin.builtinType}`,
    synth ? { width: 1326, height: 960 } : { width: 900, height: 420 });
  const content = useRef<HTMLDivElement>(null);
  const [, remeasured] = useState(0);
  const [position, setPosition] = useState(() => scaled
    ? { left: Math.max(4, Math.round((window.innerWidth - natural.current.width * scale) / 2) + order * 24),
        top: Math.max(4, Math.min(48, Math.round((window.innerHeight - natural.current.height * scale) / 2))) + order * 24 }
    : { left: 120 + order * 24, top: 90 + order * 24 });
  // Measure the real unscaled size once rendered (the zoomed box divided by the zoom).
  useEffect(() => {
    if (!scaled || !content.current) return;
    const rect = content.current.getBoundingClientRect();
    const width = rect.width / scale, height = rect.height / scale + 30;
    if (Math.abs(width - natural.current.width) > 2 || Math.abs(height - natural.current.height) > 2) {
      natural.current = { width, height };
      remeasured((n) => n + 1);  // recompute the fit with the real size
    }
  });
  // Keep the window on screen when it grows.
  useEffect(() => {
    if (!scaled) return;
    setPosition((at) => ({ left: Math.max(4, Math.min(at.left, window.innerWidth - natural.current.width * scale - 4)),
      top: Math.max(4, Math.min(at.top, window.innerHeight - natural.current.height * scale - 4)) }));
  }, [scale]);
  const [resizing, setResizing] = useState(false);
  const resize = (event: React.PointerEvent) => {
    event.stopPropagation();
    const start = scale;
    let latest = start;
    setResizing(true);
    dragPointer(event, (dx, dy) => {
      latest = Math.max(.45, start + Math.max(dx / natural.current.width, dy / natural.current.height));
      setChosen(latest);
    }, () => { choose(latest); setResizing(false); }, () => setResizing(false));
  };
  const drag = (event: React.PointerEvent) => {
    const start = position;
    dragPointer(event, (dx, dy) => setPosition({ left: Math.max(0, Math.min(window.innerWidth - 160, start.left + dx)),
      top: Math.max(0, Math.min(window.innerHeight - 60, start.top + dy)) }));
  };
  const close = <button className="btn flat icon small" aria-label={`收起 ${plugin.name} 浮动面板`} onPointerDown={(e) => e.stopPropagation()}
    onClick={() => { const state = useStore.getState(); state.set({ floatingBuiltinIds: state.floatingBuiltinIds.filter((id) => id !== plugin.id) }); }}><I.X size={13} /></button>;
  return <section className={"builtin-floating" + (synth ? " synth-window" : scaled ? " effect-window" : "")} aria-label={`${plugin.name} 浮动面板`}
    style={{ ...position, zIndex: 160 + order }}>
    {!scaled && <div className="builtin-floating-title" onPointerDown={(event) => {
      const start = position;
      dragPointer(event, (dx, dy) => setPosition({ left: Math.max(0, Math.min(window.innerWidth - 160, start.left + dx)),
        top: Math.max(0, Math.min(window.innerHeight - 60, start.top + dy)) }));
    }}>
      <strong>{plugin.name}</strong>
      {close}
    </div>}
    {scaled ? <>
      <div ref={content} className="synth-window-scale" style={{ zoom: scale }}><Device p={plugin} trackId={trackId} detached head={{ drag, close }} /></div>
      <div className="synth-window-grip" role="separator" aria-label={`拖动缩放${synth ? "合成器" : plugin.name}窗口，双击恢复适应屏幕`} title="拖动缩放 · 双击恢复适应屏幕"
        onPointerDown={resize} onDoubleClick={() => choose(null)} />
      {resizing && <span className="synth-window-scale-tag">{Math.round(scale * 100)}%</span>}
    </> : <Device p={plugin} trackId={trackId} detached />}
  </section>;
}

export function FloatingBuiltinDevices() {
  const ids = useStore((s) => s.floatingBuiltinIds);
  const session = useStore((s) => s.session);
  useEffect(() => { useStore.getState().set({ floatingBuiltinIds: [] }); }, [session?.projectPath]);
  const devices = [...(session?.tracks ?? []).flatMap((t) => leafPlugins(t.plugins).map((plugin) => ({ plugin, trackId: t.id }))),
    ...leafPlugins(session?.master.plugins ?? []).map((plugin) => ({ plugin, trackId: "master" }))];
  return <>{ids.map((id, order) => {
    const device = devices.find((d) => d.plugin.id === id && d.plugin.builtinType);
    return device ? <FloatingBuiltin key={id} {...device} order={order} /> : null;
  })}</>;
}

function branchPlugins(trackId: string, rack: Plugin, branch: RackBranch): MenuItem[] {
  const destination = { rackId: rack.id, branchId: branch.id };
  const allowInstrument = rack.type === "instrument" && !branch.devices.some((d) => d.type === "instrument");
  const available = pluginCatalog(cachedPlugins()).filter((p) => !p.instrument || (allowInstrument && p.builtin !== "drum_rack"));
  return pluginSelectionMenu(available, (plugin) => addPlugin(plugin, trackId, destination));
}

function RackDevice({ rack, track }: { rack: Plugin; track: Track }) {
  const [selected, select] = useState("");
  const playing = useStore((s) => !!s.session?.playing);
  const recording = useStore((s) => !!s.session?.recording);
  const branches = rack.branches ?? [];
  const branch = branches.find((b) => b.id === selected) ?? branches[0];
  const editable = !track.frozen && !recording;
  const topology = editable && !playing;
  const mix = (id: string, values: Record<string, unknown>) => cmd("rack.branch_set", { rackId: rack.id, branchId: id, ...values });
  const addBranch = async () => {
    const result = await cmd<{ branchId: string }>("rack.branch_add", { rackId: rack.id });
    if (result) select(result.branchId);
  };
  const branchMenu = (e: React.MouseEvent, b: RackBranch) => openMenu(e, [
    { label: "显示支路音量自动化", action: () => toggleLane(track, b.gainParam) },
    { label: "显示支路声像自动化", action: () => toggleLane(track, b.panParam) },
    { sep: true },
    { label: "删除支路及其设备", disabled: !topology || branches.length <= 1, danger: true,
      action: () => cmd("rack.branch_remove", { rackId: rack.id, branchId: b.id }) },
  ]);
  const rackIndex = track.plugins.findIndex((p) => p.id === rack.id);
  const move = (index: number) => cmd("plugin.move", { instanceId: rack.id, index });
  return <section className={"device parallel-device" + (rack.enabled ? "" : " off")} aria-label={rack.name}>
    <div className="dhead">
      <button className={"pw" + (rack.enabled ? " on" : "")} title="旁通机架" disabled={!editable}
        onClick={() => cmd("plugin.enable", { instanceId: rack.id, enabled: !rack.enabled })}><I.Power size={11} /></button>
      <I.Layers size={13} />
      <EditableText className="t" value={rack.name} onCommit={(name) => { if (editable) void cmd("rack.rename", { rackId: rack.id, name }); }} />
      <span className="rack-flow">{rack.type === "instrument" ? "MIDI" : "音频"} → {branches.length} 条支路 → 汇总</span>
      {rack.type === "instrument" && <RackZonesButton track={track} rack={rack} branchId={branch?.id} />}
      <button className="btn flat icon small" title="机架菜单" onClick={(e) => openMenu(e, [
        { label: "向前移动", disabled: !topology || rackIndex <= 0, action: () => move(rackIndex - 1) },
        { label: "向后移动", disabled: !topology || rackIndex >= track.plugins.length - 1, action: () => move(rackIndex + 1) },
        { label: "移除机架及全部支路", danger: true, disabled: !topology,
          action: () => cmd("plugin.remove", { instanceId: rack.id }) },
      ])}>···</button>
    </div>
    <div className="rack-body">
      <div className="rack-branches" aria-label="并联支路">
        {branches.map((b) => <div key={b.id} className={"rack-branch" + (b.id === branch?.id ? " selected" : "")}
          onContextMenu={(e) => branchMenu(e, b)}>
          <button className="rack-branch-name" title={b.name} onClick={() => select(b.id)}>{b.name}</button>
          <button className={"toggle m" + (b.muted ? " on" : "")} title="静音支路" aria-pressed={b.muted}
            disabled={!editable} onClick={() => mix(b.id, { muted: !b.muted })}>M</button>
          <button className={"toggle s" + (b.solo ? " on" : "")} title="独奏支路" aria-pressed={b.solo}
            disabled={!editable} onClick={() => mix(b.id, { solo: !b.solo })}>S</button>
        </div>)}
        <button className="btn small rack-add-branch" disabled={!topology || branches.length >= 8} onClick={addBranch}>
          <I.Plus size={12} />添加支路
        </button>
      </div>
      {branch && <div className="rack-content">
        <div className="rack-mix">
          <EditableText className="rack-branch-title" value={branch.name} onCommit={(name) => { if (editable) void mix(branch.id, { name }); }} />
          <div className="rack-mix-value" title="支路音量 · 右键显示曲线" onContextMenu={(e) => branchMenu(e, branch)}>
            <Knob key={branch.id} value={dbToFaderPos(branch.gainDb)} min={0} max={1} size={22} disabled={!editable} automated={branch.gainAutomated}
              live={{ method: "rack.branch_set", params: { rackId: rack.id, branchId: branch.id, parameter: "gainDb" },
                toValue: (v) => Math.max(-100, Math.min(6, faderPosToDb(v))) }}
              onCommit={(v) => mix(branch.id, { gainDb: Math.max(-100, Math.min(6, faderPosToDb(v))) })} />
            <span>{branch.gainAutomated ? "音量自动化" : formatDb(branch.gainDb)}</span>
          </div>
          <div className="rack-mix-value" title="支路声像 · 右键显示曲线" onContextMenu={(e) => branchMenu(e, branch)}>
            <Knob key={branch.id} value={branch.pan} min={-1} max={1} size={22} bipolar disabled={!editable} automated={branch.panAutomated}
              live={{ method: "rack.branch_set", params: { rackId: rack.id, branchId: branch.id, parameter: "pan" } }}
              onCommit={(pan) => mix(branch.id, { pan })} />
            <span>{branch.panAutomated ? "声像自动化" : formatPan(branch.pan)}</span>
          </div>
          <button className="btn small rack-insert" title="向这条支路添加设备" disabled={!topology || branch.devices.length >= 16}
            onClick={(e) => openMenu(e, branchPlugins(track.id, rack, branch))}><I.Plus size={12} />设备</button>
          <button className="btn small flat" title="支路菜单" onClick={(e) => branchMenu(e, branch)}>···</button>
        </div>
        <div className="rack-chain">
          {branch.devices.map((p, i) => <div key={p.id} className="rack-chain-device">
            {i > 0 && <span className="chain-arrow">›</span>}
            <Device p={p} trackId={track.id} context={{ rack, branch }} />
          </div>)}
          {!branch.devices.length && <>
            <button className="device-add rack-add-device" disabled={!topology}
              onClick={(e) => openMenu(e, branchPlugins(track.id, rack, branch))}>
              <span><I.Plus size={15} />添加设备</span>
            </button>
            <span className="rack-empty">{rack.type === "effect" ? "干声直通" : "添加音源开始分层"}</span>
          </>}
        </div>
      </div>}
    </div>
  </section>;
}

export function Devices() {
  const t = useSelectedTrack();
  const playing = useStore((s) => !!s.session?.playing);
  const master = useStore((s) => s.selectedTrackId === "master" ? s.session?.master : null);
  if (master) return <div className="devices" aria-label="主输出设备链">
    {master.plugins.map((plugin) => <Device key={plugin.id} p={plugin} trackId="master" />)}
    <div className="device-add" onClick={(event) => openMenu(event, pluginMenuItems("master"))} title="添加主输出效果器">
      <span><I.Plus size={18} />添加效果器</span>
    </div>
  </div>;
  if (!t) return <div className="roll-empty">选择一条轨道查看它的设备链</div>;
  return (
    <div className="devices">
      {!!t.macroCount && <TrackMacroStrip key={t.id} track={t} />}
      {!!t.modulatorCount && <ModulatorStrip key={"mod:" + t.id} track={t} />}
      {t.plugins.map((p, i) => p.branches ? <RackDevice key={p.id} rack={p} track={t} /> : (
        <div key={p.id} style={{ display: "flex", gap: 6 }}>
          {i > 0 && <span className="chain-arrow">›</span>}
          <Device p={p} trackId={t.id} />
        </div>
      ))}
      <div className="device-add" onClick={(e) => openMenu(e, pluginMenuItems(t.id))} title="添加音源或效果器">
        <div style={{ textAlign: "center" }}><I.Plus size={18} /><div style={{ fontSize: 11, marginTop: 4 }}>添加设备</div></div>
      </div>
      {!t.frozen && <button className="device-add" disabled={playing} title="将音频分流或叠加音源"
        onClick={(e) => openMenu(e, [
          { label: "新建并联效果机架", action: () => createParallelRack(t.id, "effect") },
          { label: "新建音源分层机架", disabled: isMixTrack(t.kind) || t.plugins.some((p) => p.type === "instrument"),
            action: () => createParallelRack(t.id, "instrument") },
        ])}><span><I.Layers size={17} />并联机架…</span></button>}
      {!t.macroCount && !t.frozen && <button className="device-add" onClick={() => openTrackMacros(t.id)}
        title="给常用参数建立宏控"><span><I.Sliders size={17} />宏控…</span></button>}
      {!t.modulatorCount && !t.frozen && <button className="device-add" onClick={() => openModulators(t.id)}
        title="用 LFO、包络跟随或步进让参数自动运动"><span><I.Wave size={17} />调制器…</span></button>}
    </div>
  );
}
