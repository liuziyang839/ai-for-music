import { MidiMappingLayer, toggleMidiMapping } from "./components/MidiMapping";
import { AiPlayers } from "./components/AiPlayers";
import { AudioAnalysisDialog } from "./components/AudioAnalysis";
import { SmartTempoDialog } from "./components/SmartTempo";
import { StemSeparationDialog, StemSeparationTask } from "./components/StemSeparation";
import { SongAnalysisDialog } from "./components/SongAnalysis";
import { ScoreBook } from "./components/ScoreBook";
import { MixAssistantDialog, MixAssistantTask, openMixAssistant } from "./components/MixAssistant";
import { Recovery } from "./components/Recovery";
import { openHub, openNewProject, ProjectDialogs, useHub } from "./components/ProjectHub";
import { ChordMidiDialog } from "./components/ChordMidi";
import { ArrangeDialog } from "./components/ArrangeFromChords";
import { openShortcuts, ShortcutsDialog } from "./components/Shortcuts";
import { rangeKey } from "./components/RangeTool";
import { copySelectedClips, paste } from "./components/EditClipboard";
import { applyKeymap, COMMANDS, effectiveKey, loadBindings } from "./lib/keymap";
import { openSampleLibrary, useBrowserPage } from "./components/SampleLibrary";
import { PluginIsolationSuggestion, PluginProcesses } from "./components/PluginIsolation";
import { PluginManager } from "./components/PluginManager";
import { FileExchange } from "./components/FileExchange";
import { Suspense, lazy, useEffect, useState } from "react";
import { Arranger, duplicateClips, importAudio } from "./components/Arranger";
import { Browser } from "./components/Browser";
import * as I from "./components/Icons";
import { Inspector } from "./components/Inspector";
import { MenuHost } from "./components/Menu";
import { Mixer } from "./components/Mixer";
import { PianoRoll } from "./components/PianoRoll";
import { Devices, FloatingBuiltinDevices } from "./components/Devices";
import { Drums } from "./components/Drums";
import { Patterns } from "./components/Patterns";
import { TomiView } from "./components/TomiView";
import { Cues } from "./components/Cues";
import { CrossfadeDialog, openCrossfade } from "./components/Crossfade";
import { AudioEditDialogs } from "./components/AudioEditDialogs";
import { GrooveDialog } from "./components/Groove";
import { MidiToolsDialog, openMidiTools } from "./components/MidiTools";
import { LogicalEditorDialog } from "./components/LogicalEditor";
import { ModulatorsDialog } from "./components/Modulators";
import { PanelBoundary } from "./components/PanelBoundary";
import { ChordPads } from "./components/ChordPads";
const Score = lazy(() => import("./components/Score"));
import { MidiRecallDialog, openMidiRecall } from "./components/MidiRecall";
import { TrackVersionsDialog } from "./components/TrackVersions";
import { TrackMacrosDialog } from "./components/TrackMacros";
import { Steps } from "./components/Steps";
import { Settings } from "./components/Settings";
import { AddTrackDialog, openAddTrack } from "./components/AddTrack";
import { AudioSettings, looksVirtual, openAudioSettings } from "./components/AudioSettings";
import { openStemExport, StemExport } from "./components/StemExport";
import { InstrumentOutputs } from "./components/InstrumentOutputs";
import { TrackRenderDialog } from "./components/TrackRender";
import { Takes } from "./components/Takes";
import { Warp } from "./components/Warp";
import { SampleEditor } from "./components/SampleEditor";
import { PitchEditor } from "./components/PitchEditor";
import { AraEditor } from "./components/AraEditor";
import { Scenes } from "./components/Scenes";
import { openHarmony } from "./components/Harmony";
import { PresetDialog } from "./components/Presets";
import { addMarkerAtPlayhead, jumpMarker, SongMapDialog } from "./components/SongMap";
import { useTheme } from "./lib/theme";
import { exportMix, openProject, save, TOOLS, TopBar } from "./components/TopBar";
import { dragPointer } from "./lib/canvas";
import { DOCK_DEFAULT, dockMax, dockMin, saveSizes } from "./lib/layout";
import { snapTo } from "./lib/music";
import { leafPlugins, openPluginEditor } from "./plugins";
import { arrangerApi, backend, cmd, openDrums, togglePlayback, toggleRecording, translateError, transportRef, useStore } from "./store";
import { toggleLane } from "./components/Arranger";

function useViewportHeight() {
  const [height, setHeight] = useState(() => window.innerHeight);
  useEffect(() => {
    const update = () => setHeight(window.innerHeight);
    window.addEventListener("resize", update);
    return () => window.removeEventListener("resize", update);
  }, []);
  return height;
}

const DOCK_NAMES: Record<string, string> = { editor: "钢琴卷帘", steps: "步进", score: "乐谱", takes: "录次", sample: "采样编辑", warp: "Warp", pitch: "人声音高", ara: "ARA",
  mixer: "混音台", devices: "设备", scenes: "场景", drums: "鼓组", chordpads: "和弦板", patterns: "Pattern", cues: "耳返", players: "演奏员", tomi: "TOMI 结构" };

const AUDIO_DOCKS = new Set(["sample", "warp", "pitch"]);
const AUDIO_KEY = "afm.audioDock";
const lastAudioDock = (): "sample" | "warp" | "pitch" => { try { const v = localStorage.getItem(AUDIO_KEY); return v === "warp" || v === "pitch" ? v : "sample"; } catch { return "sample"; } };
/** One audio editor with pages (Cubase Sample Editor / Logic Audio Track Editor): waveform, Warp, onsets, vocal pitch. */
function AudioTabs() {
  const dock = useStore((s) => s.dock);
  const page = useStore((s) => s.warpPage);
  const set = useStore((s) => s.set);
  useEffect(() => { try { localStorage.setItem(AUDIO_KEY, dock); } catch { /* convenience only */ } }, [dock]);
  const tabs: [string, string, () => void, boolean][] = [
    ["sample", "波形", () => set({ dock: "sample" }), dock === "sample"],
    ["warp", "Warp", () => set({ dock: "warp", warpPage: "anchors" }), dock === "warp" && page !== "transients"],
    ["transients", "起音", () => set({ dock: "warp", warpPage: "transients" }), dock === "warp" && page === "transients"],
    ["pitch", "人声音高", () => set({ dock: "pitch" }), dock === "pitch"],
  ];
  return <div className="audio-tabs" role="tablist" aria-label="音频编辑页">
    {tabs.map(([id, label, go, on]) => <button key={id} type="button" role="tab" aria-selected={on} className={on ? "on" : ""} onClick={go}>{label}</button>)}
  </div>;
}

function Dock() {
  const dock = useStore((s) => s.dock);
  const max = useStore((s) => s.dockMax);
  const sizes = useStore((s) => s.panelSizes);
  const set = useStore((s) => s.set);
  const [toolbar, setToolbar] = useState<HTMLDivElement | null>(null);
  const viewport = useViewportHeight();
  // Each panel remembers its own height (the mixer wants more room than the piano
  // roll), and the dock never takes more than the window can give.
  const wanted = sizes.dock[dock] ?? DOCK_DEFAULT;
  // Each panel's own floor (the mixer needs its faders); a height saved below it comes back up to it.
  const floor = dockMin(dock);
  const h = Math.round(Math.min(Math.max(wanted, floor), dockMax(viewport, dock)));
  const resize = (height: number) => {
    const current = useStore.getState().panelSizes;
    const next = { ...current, dock: { ...current.dock, [dock]: Math.round(height) } };
    set({ panelSizes: next, dockHeight: Math.round(height) });
    saveSizes(next);
  };
  return (
    <div className={"dock" + (max ? " max" : "")} style={max ? undefined : { height: h }}>
      {!max && <div className="dock-resize" title="拖动调整面板高度 · 双击恢复默认" onPointerDown={(e) => {
        if (e.button !== 0) return;
        e.preventDefault();
        const h0 = h;
        document.body.classList.add("resizing-rows");
        dragPointer(e, (_dx, dy) => resize(Math.max(floor, Math.min(dockMax(window.innerHeight, dock), h0 - dy))),
          () => document.body.classList.remove("resizing-rows"), () => document.body.classList.remove("resizing-rows"));
      }} onDoubleClick={() => resize(dock === "mixer" ? 480 : DOCK_DEFAULT)} />}
      <div className="dock-head" onDoubleClick={(e) => {
        // Double-click on empty header space toggles full screen, like a window title bar.
        if (e.target === e.currentTarget || (e.target as HTMLElement).classList.contains("dock-toolbar")) set({ dockMax: !max });
      }}>
        <div className="seg">
          <button className={"btn" + (dock === "editor" ? " on" : "")} onClick={() => set({ dock: "editor" })} title="钢琴卷帘 (F7)"><I.Piano size={13} />钢琴卷帘</button>
          <button className={"btn" + (dock === "steps" ? " on" : "")} onClick={() => set({ dock: "steps" })} title="步进编辑当前 MIDI 片段 (F9)"><I.Midi size={13} />步进</button>
          <button className={"btn" + (dock === "score" ? " on" : "")} onClick={() => set({ dock: "score" })} title="乐谱：把 MIDI 片段显示成五线谱，可直接编辑并导出 MusicXML"><I.Note size={13} />乐谱</button>
          <button className={"btn" + (dock === "takes" ? " on" : "")} onClick={() => set({ dock: "takes", editClipId: null })} title="录音录次与选段"><I.Wave size={13} />录次</button>
          <button className={"btn" + (AUDIO_DOCKS.has(dock) ? " on" : "")} onClick={() => set({ dock: AUDIO_DOCKS.has(dock) ? dock : lastAudioDock(), editClipId: null })}
            title="音频编辑：采样编辑、Warp 对齐、起音和人声音高"><I.Wave size={13} />音频编辑</button>
          <button className={"btn" + (dock === "ara" ? " on" : "")} onClick={() => set({ dock: "ara", editClipId: null })}>ARA</button>
          <button className={"btn" + (dock === "mixer" ? " on" : "")} onClick={() => set({ dock: "mixer" })} title="混音台 (F3)"><I.Sliders size={13} />混音台</button>
          <button className={"btn" + (dock === "devices" ? " on" : "")} onClick={() => set({ dock: "devices" })} title="设备链：当前轨道的音源和效果器参数 (F4)"><I.Chain size={13} />设备</button>
          <button className={"btn" + (dock === "scenes" ? " on" : "")} onClick={() => set({ dock: "scenes" })} title="场景网格 (F10)"><I.Grid size={13} />场景</button>
          <button className={"btn" + (dock === "drums" ? " on" : "")} onClick={() => set({ dock: "drums" })} title="鼓垫、采样和共享节奏"><I.Midi size={13} />鼓组</button>
          <button className={"btn" + (dock === "chordpads" ? " on" : "")} onClick={() => set({ dock: "chordpads" })} title="和弦板：一个键弹一个和弦，可用鼠标、电脑键盘或 MIDI 键盘"><I.Pads size={13} />和弦板</button>
          <button className={"btn" + (dock === "patterns" ? " on" : "")} onClick={() => set({ dock: "patterns" })} title="跨轨 Pattern：一块驱动几条轨"><I.Grid size={13} />Pattern</button>
          <button className={"btn" + (dock === "cues" ? " on" : "")} onClick={() => set({ dock: "cues" })} title="耳返混音：给录音的人单独一份耳机混音"><I.Headphones size={13} />耳返</button>
          <button className={"btn" + (dock === "players" ? " on" : "")} onClick={() => set({ dock: "players" })}>演奏员</button>
          <button className={"btn" + (dock === "tomi" ? " on" : "")} onClick={() => set({ dock: "tomi" })} title="TOMI 结构：把工程读成段落 × 轨道 × 素材 × 变换（He, Xia & Wang, ISMIR 2025）"><I.Layers size={13} />TOMI</button>
        </div>
        {AUDIO_DOCKS.has(dock) && <AudioTabs />}
        <div ref={setToolbar} className="dock-toolbar" />
        <button className={"btn flat icon small dock-max-btn" + (max ? " on" : "")} aria-pressed={max}
          aria-label={max ? "退出全屏" : `全屏${DOCK_NAMES[dock] ?? ""}`}
          title={max ? "退出全屏 (Ctrl+Shift+F / Esc)" : `全屏编辑${DOCK_NAMES[dock] ?? ""} (Ctrl+Shift+F) · 双击标题栏空白处也可以`}
          onClick={() => set({ dockMax: !max })}>{max ? <I.Restore size={13} /> : <I.Maximize size={13} />}</button>
        <button className="btn flat icon small" title="收起面板" onClick={() => set({ dockOpen: false, dockMax: false })}><I.X size={13} /></button>
      </div>
      <div className="dock-body"><PanelBoundary key={dock} name={dock}>{dock === "editor" ? <PianoRoll toolbar={toolbar} /> :
        dock === "steps" ? <Steps /> : dock === "score" ? <Suspense fallback={<div className="score-empty">正在载入乐谱…</div>}><Score /></Suspense> : dock === "takes" ? <Takes /> : dock === "warp" ? <Warp /> : dock === "sample" ? <SampleEditor /> : dock === "scenes" ? <Scenes /> : dock === "drums" ? <Drums /> : dock === "chordpads" ? <ChordPads /> : dock === "patterns" ? <Patterns /> : dock === "cues" ? <Cues /> :
          dock === "players" ? <AiPlayers /> : dock === "tomi" ? <TomiView /> : dock === "pitch" ? <PitchEditor /> : dock === "ara" ? <AraEditor /> : dock === "mixer" ? <Mixer /> : <Devices />}</PanelBoundary></div>
    </div>
  );
}

/** FL-style hint bar: shows what the control under the mouse does. */
function HintBar() {
  const s = useStore((st) => st.session);
  const tool = useStore((st) => st.tool);
  const [hint, setHint] = useState("");
  useEffect(() => {
    const over = (e: MouseEvent) => {
      let el = e.target as HTMLElement | null;
      while (el && !el.getAttribute?.("title") && !el.dataset?.hint) el = el.parentElement;
      setHint(el ? el.dataset.hint ?? el.getAttribute("title") ?? "" : "");
    };
    window.addEventListener("mouseover", over);
    return () => window.removeEventListener("mouseover", over);
  }, []);
  const running = s?.jobs.filter((j) => j.running) ?? [];
  const last = s?.jobs.filter((j) => !j.running && j.kind !== "scan").at(-1);
  const lastTrackRender = last?.kind === "track_render";
  const lastSlice = last?.result?.operation === "slice_pads";
  const t = TOOLS.find((x) => x.id === tool)!;
  return (
    <div className="hintbar">
      <span className="hint">{hint ? <><I.Help size={12} />{hint}</> : <span style={{ color: "var(--text-3)" }}>{t.name}工具 · 把鼠标放在任何按钮上，这里会显示它的作用 · 按 F1 查看快捷键</span>}</span>
      {running.map((j) => j.kind === "separation" ? <StemSeparationTask key={j.jobId} jobId={j.jobId} /> : j.kind === "mix" ? <MixAssistantTask key={j.jobId} jobId={j.jobId} /> : j.kind === "track_render"
        ? <span key={j.jobId} className="item job" role="status" title={j.result?.trackName}>
          {j.result?.operation === "slice_pads" ? "正在生成鼓垫…" : j.result?.operation === "freeze" ? "正在冻结轨道…" : "正在生成音频轨…"}
          <button className="btn flat small" onClick={() => cmd("jobs.cancel", { jobId: j.jobId })}>取消</button>
        </span>
        : j.kind === "stems"
        ? <span key={j.jobId} className="item job" role="status" title={j.result?.trackName}>
          正在导出 {j.result?.completed ?? 0}/{j.result?.total ?? "…"}
          <button className="btn flat small" onClick={() => cmd("jobs.cancel", { jobId: j.jobId })}>取消导出</button>
        </span>
        : <span key={j.jobId} className="item job">{j.kind === "scan" ? "● 正在扫描插件…" : "● 正在导出…"}</span>)}
      {!running.length && last?.result?.ok && lastTrackRender && s?.tracks.some((t) => t.id === last.result.trackId
        && t.clips.some((c) => c.id === last.result.clipId)) && <button className="btn flat small item" title={last.result.path}
        onClick={() => {
          if (lastSlice) { openDrums(last.result.trackId, { id: last.result.clipId }); return; }
          const state = useStore.getState();
          state.selectTrack(last.result.trackId);
          state.selectClips([last.result.clipId]);
        }}>{lastSlice ? `已生成 ${last.result.padCount} 个鼓垫 · 打开鼓组`
          : last.result.operation === "freeze" ? "已冻结轨道 · 选中片段" : "已生成音频轨 · 选中片段"}</button>}
      {!running.length && last?.result?.ok && last.kind === "separation" && <span className="item" role="status">音轨分离完成 · 可一步撤销</span>}
      {!running.length && last?.result?.ok && last.kind === "mix" && <button className="btn flat small item" onClick={openMixAssistant}>智能混音方案已就绪 · 查看与应用</button>}
      {!running.length && last?.result?.ok && !lastTrackRender && last.kind !== "separation" && last.kind !== "mix" && <button className="btn flat small item" title={last.result.path}
        onClick={async () => {
          if (!await backend.revealExport(last.jobId)) useStore.getState().toast("无法打开导出位置", "error");
        }}>
        {last.kind === "stems" ? `已导出 ${last.result.files.length} 个 ${(last.result.audioFormat ?? "wav").toUpperCase()} · 打开位置` : `已导出 ${String(last.result.path).split(/[\\/]/).pop()}`}
      </button>}
      {!running.length && last?.result?.ok && last.result.missingPlugins?.length > 0 && (
        <span className="item audio-status warn" title={`这台电脑上没有安装或未激活：${last.result.missingPlugins.join("、")}。导出时这些插件被跳过（直通），对应音源轨没有声音。`}>
          ⚠ 跳过了 {last.result.missingPlugins.length} 个缺失插件
        </span>
      )}
      {!running.length && last?.result && !last.result.ok && <span className="item" role="status" title={last.result.error}>
        {last.kind === "separation" ? last.result.cancelled ? "音轨分离已取消" : "音轨分离失败 · " + last.result.error
          : last.kind === "mix" ? last.result.cancelled ? "智能混音分析已取消" : "智能混音分析失败 · " + last.result.error
          : lastSlice ? last.result.cancelled ? "鼓垫生成已取消" : "鼓垫生成失败 · " + translateError(last.result.error)
          : lastTrackRender ? last.result.cancelled ? "轨道渲染已取消" : "轨道渲染失败 · " + translateError(last.result.error)
          : last.result.cancelled ? "导出已取消" : "导出失败 · " + last.result.error}
      </span>}
      <button className={"btn flat small item audio-status" + (s?.audioDevice && looksVirtual(s.audioDevice) ? " warn" : "")}
        title="音频设置：选择输出设备、采样率和缓冲区" onClick={openAudioSettings}>
        {s?.audioDevice && looksVirtual(s.audioDevice) ? "⚠ 输出到虚拟设备，可能没声音 · " : ""}
        {s?.audioDevice || "无音频设备"}{s && s.sampleRate > 0 ? ` · ${(s.sampleRate / 1000).toFixed(1)} kHz · ${s.bufferSize}` : ""}
      </button>
      {s?.recordingNotice && <span className="item" role="status" title={s.recordingNotice}>
        {s.recordingNotice.startsWith("Punch recording kept muted") ? "补录已保留为静音片段" : "录音文件已保留，部分录次尚未整理"}
      </span>}
      {!backend.native && <span className="item" style={{ color: "var(--accent)" }}>演示模式</span>}
    </div>
  );
}

const SHORTCUTS: [string, [string, string][]][] = [
  ["场景", [["F10", "打开 / 收起场景网格"]]],
  ["和弦", [["F11", "打开和弦轨与调号"]]],
  ["播放", [["空格", "播放 / 暂停"], ["R", "录音"], ["Shift+R", "MIDI 回溯录音"], ["Home / Enter", "回到开头"], ["L", "循环开关"], ["C", "节拍器开关"]]],
  ["工具", [["1", "选择"], ["2", "画笔"], ["3", "剪刀"], ["4", "橡皮"], ["5", "静音"]]],
  ["MIDI 映射与标记", [["Ctrl+M", "添加标记"], ["Ctrl+Shift+M", "MIDI 映射模式"]]],
  ["编辑", [["Ctrl+Z / Ctrl+Y", "撤销 / 重做"], ["Ctrl+D", "复制所选"], ["Delete", "删除所选"], ["S", "在播放头处拆分"], ["Ctrl+A", "全选"], ["M", "当前轨道静音"]]],
  ["钢琴卷帘", [["↑ ↓", "移调半音（Shift 一个八度）"], ["← →", "按网格移动"], ["Q", "量化"], ["右键", "删除音符"], ["Alt+拖动", "复制"], ["Shift+拖动", "关闭吸附"]]],
  ["MIDI 工具", [["Ctrl+Alt+Q / R", "量化设置 / 恢复原始时值"], ["Ctrl+Alt+K / G", "调式与参考轨道"], ["Ctrl+Alt+F / N", "音阶折叠 / 音阶吸附"], ["Ctrl+Alt+J / X", "合并 / 按范围切分"], ["Ctrl+Alt+A / H", "琶音器 / 人性化"], ["Ctrl+Alt+L / V / U", "长度 / 力度 / 扫弦"]]],
  ["视图", [["F3 / F4 / F7", "混音台 / 设备 / 钢琴卷帘"], ["Ctrl+Shift+F", "底部编辑器全屏 / 还原（Esc 退出）"], ["F5 / F6", "采样库 / 检查器"], ["拖动轨道下边缘", "调整这条轨道的高度（Ctrl 调整全部，双击恢复）"], ["中键拖动", "平移视图"], ["G / H", "水平缩小 / 放大"], ["Shift+G / H", "垂直缩小 / 放大"], ["Z", "缩放到所选/全部"], ["Ctrl+滚轮", "水平缩放"], ["Alt+滚轮", "垂直缩放"], ["标尺上下拖", "缩放（Ableton 式）"], ["A", "显示自动化"]]],
  ["插件", [["F8", "打开当前轨道的音源窗口"], ["点击轨道上的插件名", "打开原厂界面，换音色请使用插件内的预设浏览器"]]],
  ["片段", [["F9", "用步进格编辑选中的 MIDI 片段"], ["拖动波形上方方块", "编辑淡入或淡出，Shift 吸附到网格"], ["X", "为同轨选中的两段音频设置交叉淡变"]]],
  ["文件", [["Ctrl+N", "新建"], ["Ctrl+O", "打开"], ["Ctrl+S", "保存"], ["Ctrl+I", "导入音频"], ["Ctrl+E", "导出混音"], ["Ctrl+Shift+E", "分轨导出"], ["Ctrl+T", "新建乐器轨"]]],
];

/** Shows a user's own key where the help table lists a rebindable command's built-in key. */
function custom(key: string) {
  const b = loadBindings();
  const c = COMMANDS.find((x) => x.key === key);
  return c && b[c.id] !== undefined ? (effectiveKey(c, b) || "无") : key;
}

function Help() {
  const show = useStore((s) => s.showHelp);
  const set = useStore((s) => s.set);
  if (!show) return null;
  return (
    <div className="modal-back" onPointerDown={() => set({ showHelp: false })}>
      <div className="modal" onPointerDown={(e) => e.stopPropagation()}>
        <div className="phead"><span className="title">快捷键</span><span style={{ flex: 1 }} />
          <button className="btn small" onClick={openShortcuts}><I.Keyboard size={12} />自定义…</button>
          <button className="btn flat icon small" onClick={() => set({ showHelp: false })}><I.X size={13} /></button></div>
        <div className="body">
          {SHORTCUTS.map(([group, rows]) => (
            <div key={group}>
              <h4>{group}</h4>
              {rows.map(([k, d]) => <div key={k} className="krow"><span>{d}</span><kbd>{custom(k)}</kbd></div>)}
            </div>
          ))}
        </div>
      </div>
    </div>
  );
}

function Toasts() {
  const toasts = useStore((s) => s.toasts);
  return <div className="toasts">{toasts.map((t) => <div key={t.id} className={"toast " + t.kind}>{t.text}</div>)}</div>;
}

function useShortcuts() {
  useEffect(() => {
    const onKey = (raw: KeyboardEvent) => {
      // User key bindings: translate to the built-in key (or swallow a key that was moved elsewhere).
      const mapped = applyKeymap(raw);
      if (!mapped) return;
      const e = mapped as KeyboardEvent;
      const st = useStore.getState();
      if (st.showSettings) {
        if (e.key === "Escape") st.set({ showSettings: false });
        return;
      }
      if (useHub.getState().open) return;
      if (st.presetAction) {
        if (e.key === "Escape") st.set({ presetAction: null });
        return;
      }
      if (st.showStemExport || st.instrumentOutputsId || st.trackRenderAction || st.songMapView) {
        if (e.key === "Escape") st.set({ showStemExport: false, stemMarkerId: null, stemChainId: null, instrumentOutputsId: null, trackRenderAction: null, songMapView: null });
        return;
      }
      if (st.crossfadeIds) {
        if (e.key === "Escape") st.set({ crossfadeIds: null });
        return;
      }
      if (st.grooveView) {
        if (e.key === "Escape") st.set({ grooveView: null });
        return;
      }
      if (st.midiToolsView) {
        if (e.key === "Escape") st.set({ midiToolsView: null });
        return;
      }
      if (st.midiRecallTrackId) {
        if (e.key === "Escape") st.set({ midiRecallTrackId: null });
        return;
      }
      if (st.trackVersionsId) {
        if (e.key === "Escape") st.set({ trackVersionsId: null });
        return;
      }
      if (st.macroView) {
        if (e.key === "Escape") st.set({ macroView: null });
        return;
      }
      const target = e.target as HTMLElement;
      if (target.matches("input, textarea, select, [contenteditable=true]")) return;
      if ((e.code === "Space" || e.key === "Enter") && target.matches("button:focus-visible, [role=button]:focus-visible")) return;
      const s = st.session;
      const k = e.key.toLowerCase();
      const ctrl = e.ctrlKey || e.metaKey;
      const go = (fn: () => void) => { e.preventDefault(); fn(); };
      if (ctrl && e.altKey && s) {
        const clip = s.tracks.flatMap(t => t.clips).find(c => st.selectedClipIds.includes(c.id) && c.type === "midi");
        const pages: Record<string, string> = { q: "quantize", k: "scale", h: "humanize", l: "legato", v: "velocity", u: "strum", a: "arp", x: "split", g: "scale" };
        if (clip && pages[k]) return go(() => openMidiTools(clip.id, pages[k]));
        if (clip && k === "r") return go(() => cmd("midi.restore_timing", { clipId: clip.id }));
        if (clip && k === "j") return go(() => cmd<{clipId: string}>("clip.merge", { clipIds: st.selectedClipIds }).then(result => { if (result) st.selectClips([result.clipId], result.clipId); }));
        if (clip && (k === "f" || k === "n")) return go(() => {
          const value = clip.scale && !clip.scale.inherited ? clip.scale : s.midiEditor;
          void cmd("project.key", { ...(clip.scale && !clip.scale.inherited ? { clipId: clip.id } : {}), [k === "f" ? "fold" : "snap"]: !(k === "f" ? value?.fold : value?.snap) });
        });
      }
      if (e.code === "Space" || e.key === " ") return go(() => { if (!e.repeat) void togglePlayback(); });
      if (k === "f1") return go(() => st.set({ showHelp: !st.showHelp }));
      if (k === "f4") return go(() => st.set({ dockOpen: !(st.dockOpen && st.dock === "devices"), dock: "devices" }));
      if (k === "f3") return go(() => st.set({ dockOpen: !(st.dockOpen && st.dock === "mixer"), dock: "mixer" }));
      // F5 opens the sample library like Cubase's MediaBay; a second press closes the browser.
      if (k === "f5") return go(() => {
        const onSamples = st.browserOpen && !st.presetsOpen && useBrowserPage.getState().page === "samples";
        if (onSamples) st.set({ browserOpen: false }); else openSampleLibrary();
      });
      if (k === "f6") return go(() => st.set({ inspectorOpen: !st.inspectorOpen }));
      if (k === "f7") return go(() => st.set({ dockOpen: !(st.dockOpen && st.dock === "editor"), dock: "editor" }));
      if (k === "f8") return go(() => {
        const track = s?.tracks.find((t) => t.id === st.selectedTrackId);
        const instrument = track && leafPlugins(track.plugins).find((p) => p.type === "instrument");
        if (track?.frozen) st.toast("先解冻轨道，再打开音源换音色");
        else if (!instrument) st.toast("先选择加载了音源的轨道");
        else if (!instrument.ready || instrument.error) st.toast(instrument.error || "音源正在加载", instrument.error ? "error" : "info");
        else void openPluginEditor(instrument);
      });
      if (k === "f9") return go(() => st.set({ dockOpen: !(st.dockOpen && st.dock === "steps"), dock: "steps" }));
      if (k === "f10") return go(() => st.set({ dockOpen: !(st.dockOpen && st.dock === "scenes"), dock: "scenes" }));
      if (k === "f11") return go(() => openHarmony());
      if (ctrl && e.shiftKey && k === "f") return go(() => st.set(st.dockOpen ? { dockMax: !st.dockMax } : { dockOpen: true, dockMax: true }));
      if (e.key === "Escape" && st.dockMax && st.dockOpen && !e.defaultPrevented) return go(() => st.set({ dockMax: false }));
      if (ctrl && k === "z") return go(() => cmd(e.shiftKey ? "edit.redo" : "edit.undo"));
      if (ctrl && k === "y") return go(() => cmd("edit.redo"));
      if (ctrl && k === "s") return go(save);
      const onRange = rangeKey(e);
      if (onRange) return go(onRange);
      // Clips in the arrangement (the piano roll takes these keys for notes after a click inside it).
      if (ctrl && !e.altKey && !e.shiftKey && (k === "c" || k === "x") && st.selectedClipIds.length) return go(() => void copySelectedClips(k === "x"));
      if (ctrl && !e.altKey && !e.shiftKey && k === "v") return go(() => void paste());
      if (ctrl && e.shiftKey && k === "o") return go(() => openHub());
      if (ctrl && k === "o") return go(openProject);
      if (ctrl && k === "n") return go(() => openNewProject());
      if (ctrl && k === "e") return go(e.shiftKey ? openStemExport : exportMix);
      if (ctrl && k === "m") return go(e.shiftKey ? toggleMidiMapping : addMarkerAtPlayhead);
      if (ctrl && k === "i") return go(() => importAudio(st.selectedTrackId ?? undefined));
      if (ctrl && k === "t") return go(() => openAddTrack(e.shiftKey ? "audio" : "instrument"));
      if (ctrl && k === "d" && st.selectedClipIds.length) return go(() => duplicateClips(st.selectedClipIds));
      if (ctrl && k === "a" && s) return go(() => st.selectClips(s.tracks.flatMap((t) => t.clips.map((c) => c.id))));
      if (ctrl || e.altKey) return;
      if ((k === "[" || k === "]") && s?.markers?.length && !s.recording)
        return go(() => void jumpMarker({ direction: k === "[" ? "previous" : "next" }));
      if (k === "g") return go(() => (e.shiftKey ? arrangerApi.zoomV?.(1 / 1.25) : arrangerApi.zoomH?.(1 / 1.3)));
      if (k === "h") return go(() => (e.shiftKey ? arrangerApi.zoomV?.(1.25) : arrangerApi.zoomH?.(1.3)));
      if (k === "z") return go(() => arrangerApi.zoomToFit?.());
      if (k === "x" && st.selectedClipIds.length === 2) return go(() => openCrossfade());
      if (k === "r") return go(e.shiftKey ? () => openMidiRecall() : toggleRecording);
      if (k === "a" && s && st.selectedTrackId) {
        const t = s.tracks.find((x) => x.id === st.selectedTrackId);
        if (t) return go(() => toggleLane(t));
      }
      const toolKey = TOOLS.find((t) => t.key === e.key);
      if (toolKey) return go(() => st.set({ tool: toolKey.id }));
      if ((k === "delete" || k === "backspace") && st.selectedClipIds.length) return go(() => cmd("clip.delete", { clipIds: st.selectedClipIds }));
      if (k === "home" || k === "enter") return go(() => cmd("transport.seek", { beat: s?.loop.enabled ? s.loop.startBeat : 0 }));
      if (k === "l" && s) return go(() => cmd("transport.loop", { enabled: !s.loop.enabled }));
      if (k === "c" && s) return go(() => cmd("transport.metronome", { enabled: !s.metronome }));
      if (k === "m" && s && st.selectedTrackId) {
        const t = s.tracks.find((x) => x.id === st.selectedTrackId);
        if (t) return go(() => cmd("track.mute", { trackId: t.id, enabled: !t.muted }));
      }
      if (k === "s" && s && st.selectedClipIds.length) {
        const at = snapTo(transportRef.current.positionBeats, 0.0625);
        return go(() => {
          const ids = s.tracks.flatMap(t => t.clips).filter(c => st.selectedClipIds.includes(c.id) && at > c.startBeat && at < c.startBeat + c.lengthBeats).map(c => c.id);
          if (ids.length) void cmd("clip.split", { clipIds: ids, beat: at });
        });
      }
      if (k === "escape") return go(() => { st.selectClips([]); st.set({ tool: "pointer", showHelp: false }); });
    };
    // Like Cubase/Logic, a mouse click never takes the transport keys away: after a
    // pointer click on a button, toggle, checkbox, slider or a closed select, give
    // focus back to the page so Space/Enter/shortcuts keep working. Keyboard focus
    // (Tab) is untouched, so Space still activates a button reached by keyboard.
    const releaseFocus = (el: Element | null) => {
      if (!(el instanceof HTMLElement) || el.closest("[role=dialog], .modal, .menu")) return;
      setTimeout(() => { if (document.activeElement === el) el.blur(); }, 0);
    };
    const nonText = "button, [role=button], [role=tab], a, input[type=checkbox], input[type=radio], input[type=range], input[type=color]";
    const onClick = (e: MouseEvent) => {
      if (e.detail === 0) return; // keyboard-activated
      releaseFocus((e.target as Element | null)?.closest(nonText) ?? null);
    };
    const onChange = (e: Event) => {
      const el = e.target as HTMLElement;
      if (el.matches("select, input[type=checkbox], input[type=radio], input[type=range]") && !el.matches(":focus-visible")) releaseFocus(el);
    };
    // Space always plays / stops the project (Cubase, Logic): it never "clicks" a focused button,
    // pop-up or tab. Only text fields keep it, and an open pop-up menu or a dialog that types text.
    const onSpace = (raw: KeyboardEvent) => {
      if (raw.code !== "Space" && raw.key !== " ") return;
      if (raw.ctrlKey || raw.metaKey || raw.altKey) return;
      const t = raw.target as HTMLElement | null;
      if (t?.closest?.("input:not([type=checkbox]):not([type=radio]):not([type=range]):not([type=button]), textarea, [contenteditable=true], .sel-menu, .keys-modal")) return;
      if (useHub.getState().open) return;
      const mapped = applyKeymap(raw);
      if (mapped && mapped.key !== " " && mapped.code !== "Space") return;
      raw.preventDefault();
      raw.stopImmediatePropagation();
      if (t instanceof HTMLElement && t !== document.body) t.blur();
      if (!raw.repeat && mapped) void togglePlayback();
    };
    window.addEventListener("keydown", onSpace, true);
    window.addEventListener("keyup", (e) => { if ((e.code === "Space" || e.key === " ") && !(e.target as HTMLElement)?.closest?.("input, textarea, [contenteditable=true]")) e.preventDefault(); }, true);
    window.addEventListener("keydown", onKey);
    window.addEventListener("click", onClick, true);
    window.addEventListener("change", onChange, true);
    return () => {
      window.removeEventListener("keydown", onSpace, true);
      window.removeEventListener("keydown", onKey);
      window.removeEventListener("click", onClick, true);
      window.removeEventListener("change", onChange, true);
    };
  }, []);
}

export function App() {
  useTheme((s) => s.base);
  const ready = useStore((s) => s.session !== null);
  const browser = useStore((s) => s.browserOpen);
  const inspector = useStore((s) => s.inspectorOpen);
  const dockOpen = useStore((s) => s.dockOpen);
  const dockMax = useStore((s) => s.dockMax && s.dockOpen);
  useShortcuts();
  useEffect(() => {
    const block = (e: MouseEvent) => e.preventDefault();
    window.addEventListener("contextmenu", block);
    return () => window.removeEventListener("contextmenu", block);
  }, []);
  if (!ready) return <div style={{ height: "100%", display: "grid", placeItems: "center", color: "var(--text-3)" }}>正在连接音频引擎…</div>;
  return (
    <div className="app">
      <MidiMappingLayer />
      <TopBar />
      <div className={"workspace" + (dockMax ? " dock-max" : "")}>
        {browser && <Browser />}
        <div className="center">
          <Arranger />
          {dockOpen && <Dock />}
        </div>
        {inspector && <Inspector />}
      </div>
      <HintBar />
      <MenuHost />
      <Toasts />
      <Help />
      <Settings />
      <Recovery />
      <ProjectDialogs />
      <ChordMidiDialog />
      <ArrangeDialog />
      <ShortcutsDialog />
      <PluginIsolationSuggestion />
      <PluginProcesses />
      <PluginManager />
      <FileExchange />
      <AddTrackDialog />
      <AudioSettings />
      <StemExport />
      <InstrumentOutputs />
      <TrackRenderDialog />
      <PresetDialog />
      <FloatingBuiltinDevices />
      <SongMapDialog />
      <CrossfadeDialog />
      <AudioEditDialogs />
      <GrooveDialog />
      <MidiToolsDialog />
      <LogicalEditorDialog />
      <ModulatorsDialog />
      <MidiRecallDialog />
      <TrackVersionsDialog />
      <TrackMacrosDialog />
      <AudioAnalysisDialog />
      <SmartTempoDialog />
      <StemSeparationDialog />
      <SongAnalysisDialog />
      <ScoreBook />
      <MixAssistantDialog />
    </div>
  );
}
