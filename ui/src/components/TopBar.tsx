import { useMidiMapping, toggleMidiMapping } from "./MidiMapping";
import { MonitorAlert } from "./MonitorSection";
import { midiProps } from "../lib/midiMapping";
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import "../lcd.css";
import { dragPointer, useCanvas } from "../lib/canvas";
import { barAt, formatBBT, formatTime } from "../lib/music";
import { backend, cmd, getMeters, togglePlayback, toggleRecording, transportRef, useStore, type Tool } from "../store";
import { duplicateClips, importAudio, trackCreationItems } from "./Arranger";
import * as I from "./Icons";
import { openAudioSettings } from "./AudioSettings";
import { openMidiImport, openMidiExport, openMixExport } from "./FileExchange";
import { openGroove } from "./Groove";
import { openMidiRecall } from "./MidiRecall";
import { openMenu, type MenuItem } from "./Menu";
import { openStemExport } from "./StemExport";
import { openSongMap, tempoAtPlayhead } from "./SongMap";
import { openMixAssistant } from "./MixAssistant";
import { openSampleLibrary } from "./SampleLibrary";
import { openShortcuts } from "./Shortcuts";
import { keyLabel } from "../lib/projectHub";
import { openHarmony } from "./Harmony";
import { WorkspaceButton, workspaceMenu } from "./Workspaces";
import { browseAndOpenProject, closeProject, exportArchive, HomeIcon, importArchive, openHub, openMediaManager, openNewProject, openTemplateSave, openVersions, saveProject } from "./ProjectHub";

export const openProject = browseAndOpenProject;
export async function saveAs() {
  const path = await backend.dialog("save_project_as", "工程另存为（选择一个空文件夹）");
  if (path) cmd("project.save_as", { path });
}
export async function exportMix() {
  openMixExport();
}
export const save = saveProject;

const RangeIcon = () => <svg width="14" height="14" viewBox="0 0 16 16" fill="none" stroke="currentColor" strokeWidth="1.5" strokeLinecap="round"><path d="M3 2.5v11M13 2.5v11" /><rect x="5" y="5" width="6" height="6" rx="1" fill="currentColor" stroke="none" opacity=".45" /></svg>;

export const TOOLS: { id: Tool; icon: JSX.Element; name: string; key: string; hint: string }[] = [
  { id: "pointer", icon: <I.Pointer size={14} />, name: "选择", key: "1", hint: "选择工具：点选/框选片段，拖动移动，拖边缘改长度，Alt+拖动复制" },
  { id: "draw", icon: <I.Pencil size={14} />, name: "画笔", key: "2", hint: "画笔工具：在乐器轨空白处点击或拖动画出 MIDI 片段；在钢琴卷帘里画音符" },
  { id: "split", icon: <I.Scissors size={14} />, name: "剪刀", key: "3", hint: "剪刀工具：点击片段在该位置（按网格吸附）拆分" },
  { id: "erase", icon: <I.Eraser size={14} />, name: "橡皮", key: "4", hint: "橡皮工具：点击或划过片段/音符将其删除" },
  { id: "mute", icon: <I.MuteTool size={14} />, name: "静音", key: "5", hint: "静音工具：点击片段切换静音" },
  { id: "range", icon: <RangeIcon />, name: "范围", key: "6", hint: "范围工具：跨轨拖出一段时间，Delete 删除、Shift+Delete 删除并合拢、Ctrl+X/C/V 剪切复制粘贴、Ctrl+D 复制到后面，右键看全部操作" },
];

function Position() {
  const bbt = useRef<HTMLSpanElement>(null);
  const time = useRef<HTMLSpanElement>(null);
  const cell = useRef<HTMLDivElement>(null);
  useEffect(() => {
    let raf = 0;
    const tick = () => {
      const t = transportRef.current;
      const s = useStore.getState().session;
      const counting = !!t.countIn?.active;
      if (cell.current) cell.current.classList.toggle("counting", counting);
      if (bbt.current) {
        if (counting) bbt.current.textContent = `预备  ${t.countIn!.remainingBeats}`;
        else {
          const [bar, beat, six] = formatBBT(t.positionBeats, s).split(".");
          // Centred in a fixed-width field (lcd.css), so no space padding and the LCD never changes width.
          bbt.current.textContent = `${bar}. ${beat}. ${six}`;
        }
      }
      if (time.current) time.current.textContent = formatTime(t.positionSeconds);
      raf = requestAnimationFrame(tick);
    };
    raf = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(raf);
  }, []);
  return (
    <>
      <div ref={cell} className="cell position-cell bars" title="当前位置（小节.拍.十六分）"><span className="big" ref={bbt} style={{ whiteSpace: "pre" }}>1. 1. 1</span><span className="small">小节 · 拍</span></div>
      <div className="cell position-cell time" title="当前位置（分:秒）"><span className="big" ref={time}>00:00.000</span><span className="small">时间</span></div>
    </>
  );
}

const COUNT_IN_KEY = "afm.countIn.lastBars";
/** Count-in before recording (Logic / Ableton): click toggles, right-click picks 1 / 2 / 4 bars. */
function CountInButton() {
  const bars = useStore((s) => s.session?.countIn?.bars ?? 0);
  const has = useStore((s) => !!s.session?.countIn);
  const recording = useStore((s) => !!s.session?.recording);
  if (!has) return null;
  const last = () => { try { const n = Number(localStorage.getItem(COUNT_IN_KEY)); return n === 2 || n === 4 ? n : 1; } catch { return 1; } };
  const setBars = (n: 0 | 1 | 2 | 4) => {
    if (n) try { localStorage.setItem(COUNT_IN_KEY, String(n)); } catch { /* per-viewer convenience only */ }
    void cmd("transport.count_in", { bars: n });
  };
  const options: [0 | 1 | 2 | 4, string][] = [[0, "不用预备拍"], [1, "1 小节"], [2, "2 小节"], [4, "4 小节"]];
  return <button type="button" className={"count-in" + (bars ? " on" : "")} disabled={recording}
    title={(bars ? `录音前预备 ${bars} 小节` : "录音前预备拍（关）") + " · 右键选小节数"}
    onClick={() => setBars(bars ? 0 : last() as 1 | 2 | 4)}
    onContextMenu={(e) => openMenu(e, options.map(([n, label]) => ({ label: (bars === n ? "✓ " : "　 ") + label, action: () => setBars(n) })))}>
    <svg viewBox="0 0 16 16" width="15" height="15" aria-hidden fill="none" stroke="currentColor" strokeWidth="1.4" strokeLinecap="round">
      <path d="M3 12.5V9M6.3 12.5V7M9.7 12.5V5M13 12.5V3" />
    </svg>
    {bars > 0 && <span className="count-in-n">{bars}</span>}
  </button>;
}

function Tempo() {
  const bpm = useStore((s) => s.session?.bpm ?? 120);
  const variable = useStore((s) => (s.session?.tempoMap?.length ?? 0) > 1);
  const current = useStore((s) => Math.round(s.transport.bpm * 10) / 10);
  const locked = useStore((s) => !!s.session?.recording);
  const [local, setLocal] = useState<number | null>(null);
  const [editing, setEditing] = useState(false);
  const cancelled = useRef(false);
  const v = local ?? (variable ? current : bpm);
  const menu = (e: React.MouseEvent) => {
    e.preventDefault();
    openMenu(e, [
      { label: "查看速度图…", action: () => openSongMap({ page: "tempo" }) },
      { label: "在播放头设置速度点…", disabled: locked, action: tempoAtPlayhead },
    ]);
  };
  const down = (e: React.PointerEvent) => {
    if (editing || locked || e.button !== 0) return;
    let last = bpm, moved = false;
    dragPointer(e, (_dx, dy, ev) => {
      if (Math.abs(dy) > 2) moved = true;
      last = Math.max(20, Math.min(300, Math.round((bpm - dy / (ev.shiftKey ? 20 : 2)) * 10) / 10));
      setLocal(last);
    }, () => { if (moved) cmd("tempo.set", { bpm: last }); setLocal(null); });
  };
  if (variable) return <button type="button" className="cell map-sig-button tempo-cell" onContextMenu={menu}
    onClick={() => openSongMap({ page: "tempo" })} title="当前速度 · 打开速度图">
    <span className="big">{v.toFixed(v % 1 ? 1 : 0)}</span><span className="small">速度</span>
  </button>;
  return (
    <div className="cell drag tempo-cell" onPointerDown={down} onContextMenu={menu}
      onDoubleClick={() => { if (!locked) { cancelled.current = false; setEditing(true); } }}
      title="上下拖动调整速度（Shift 精细） · 双击输入 · 右键打开速度图">
      {editing ? (
        <input className="big" type="number" min={20} max={300} step="any" autoFocus defaultValue={v}
          onBlur={(e) => {
            setEditing(false);
            const n = e.currentTarget.valueAsNumber;
            if (!cancelled.current && n >= 20 && n <= 300) cmd("tempo.set", { bpm: n });
          }}
          onKeyDown={(e) => {
            e.stopPropagation();
            if (e.key === "Escape") cancelled.current = true;
            if (e.key === "Enter" || e.key === "Escape") e.currentTarget.blur();
          }} />
      ) : <span className="big">{v.toFixed(v % 1 ? 1 : 0)}</span>}
      <span className="small">速度</span>
    </div>
  );
}

/** Project key (Logic shows it in the LCD); click to open the chord track and key settings. */
function KeyCell() {
  const key = useStore((s) => s.session?.midiEditor);
  const label = key && key.mode !== "off" ? keyLabel(key) : "—";
  return <button type="button" className="cell key-cell" title={`工程调号${label === "—" ? "" : "：" + label} · 点击打开和弦轨与调号 (F11)`} onClick={() => openHarmony()}>
    <span className="big">{label}</span><span className="small">调号</span>
  </button>;
}

function TimeSig() {
  const label = useStore((s) => {
    const bar = barAt(s.transport.positionBeats, s.session);
    return `${bar.numerator}/${bar.denominator}`;
  });
  const pick = (e: React.MouseEvent<HTMLButtonElement>) => {
    const session = useStore.getState().session;
    const bar = barAt(transportRef.current.positionBeats, session);
    const locked = !!session?.recording;
    const rect = e.currentTarget.getBoundingClientRect();
    openMenu({ clientX: rect.left, clientY: rect.bottom }, [
      { header: `第 ${bar.number} 小节起的拍号` },
      ...[[4, 4], [3, 4], [2, 4], [5, 4], [6, 8], [7, 8], [12, 8]].map(([n, d]) => ({
        label: `${n}/${d}`, disabled: locked, action: () => cmd("timesig.set", { beat: bar.start, numerator: n, denominator: d }),
      })),
      { sep: true }, { label: "查看拍号图…", action: () => openSongMap({ page: "meter" }) },
    ]);
  };
  return <button type="button" className="cell map-sig-button meter-cell" onClick={pick} title="从当前小节起更改拍号">
    <span className="big">{label}</span><span className="small">拍号</span>
  </button>;
}

/** Hide top-bar items in priority order (.fit-1 … .fit-7, see lcd.css) until everything fits; media queries
 *  cannot know how wide the menus, project name and transport actually are. */
const FIT_LEVELS = 7;
function useFitTopBar(bar: React.RefObject<HTMLDivElement>) {
  useLayoutEffect(() => {
    const el = bar.current;
    if (!el) return;
    let frame = 0;
    const fit = () => {
      frame = 0;
      for (let i = 1; i <= FIT_LEVELS; i++) el.classList.remove("fit-" + i);
      for (let i = 1; i <= FIT_LEVELS && el.scrollWidth > el.clientWidth + 1; i++) el.classList.add("fit-" + i);
    };
    const schedule = () => { if (!frame) frame = requestAnimationFrame(fit); };
    fit();
    // The bar itself and each direct child: a longer project name or an extra transport button changes a child's width.
    const observer = new ResizeObserver(schedule);
    observer.observe(el);
    for (const child of Array.from(el.children)) observer.observe(child);
    return () => { observer.disconnect(); cancelAnimationFrame(frame); };
  }, [bar]);
}

function PunchControls() {
  const s = useStore((st) => st.session);
  const phase = useStore((st) => st.transport.punchPhase);
  const punch = s?.punch;
  if (!s || !punch) return null;
  const status = phase === "pre_roll" ? "预放" : phase === "capturing" ? "录入" : phase === "post_roll" ? "回放" : "补录";
  const markerHint = punch.enabled ? "已启用。在标尺顶部拖出要补录的区间，再按录音。" : "启用音频和 MIDI 区间补录";
  function options(e: React.MouseEvent<HTMLButtonElement>) {
    const { session, selectedClipIds } = useStore.getState();
    if (!session) return;
    const selected = session.tracks.flatMap((t) => t.clips).filter((c) => selectedClipIds.includes(c.id));
    const current = session.punch;
    const midiMode = current.midiMode ?? "replace";
    const bars = (key: "preRollBars" | "postRollBars"): MenuItem[] =>
      [...new Set([0, 1, 2, 4, 8, current[key]])].sort((a, b) => a - b).map((n) => ({
        label: (n === current[key] ? "✓ " : "　 ") + (n ? `${n} 小节` : "关闭"),
        action: () => cmd("transport.punch", { [key]: n }),
      }));
    const rect = e.currentTarget.getBoundingClientRect();
    openMenu({ clientX: rect.left, clientY: rect.bottom + 3 }, [
      { header: `补录范围 ${formatBBT(current.startBeat, session)} – ${formatBBT(current.endBeat, session)}` },
      { label: "用所选片段设置范围", disabled: !selected.length, action: () => cmd("transport.punch", {
        enabled: true, startBeat: Math.min(...selected.map((c) => c.startBeat)),
        endBeat: Math.max(...selected.map((c) => c.startBeat + c.lengthBeats)),
      }) },
      { sep: true },
      { header: "MIDI 补录方式" },
      { label: `${midiMode === "replace" ? "✓ " : "　 "}替换区间 · 保留原录次`, action: () => cmd("transport.punch", { midiMode: "replace" }) },
      { label: `${midiMode === "layer" ? "✓ " : "　 "}叠加 · 另建 MIDI 片段`, action: () => cmd("transport.punch", { midiMode: "layer" }) },
      { sep: true },
      { header: "录前播放" }, ...bars("preRollBars"),
      { label: (current.countIn ? "✓ " : "　 ") + "录前加节拍提示", action: () => cmd("transport.punch", { countIn: !current.countIn }) },
      { sep: true },
      { header: "录后播放" }, ...bars("postRollBars"),
    ]);
  }
  return <>
    <button className={"punch" + (punch.enabled ? " on" : "") + (phase === "capturing" ? " live" : "")}
      title={markerHint} aria-label="区间补录" aria-pressed={punch.enabled} disabled={s.recording}
      onClick={() => cmd("transport.punch", { enabled: !punch.enabled })}>{status}</button>
    <button className="punch-menu" title="补录设置" aria-label="补录设置" aria-haspopup="menu" disabled={s.recording}
      onClick={options}><I.Chevron size={12} /></button>
  </>;
}

function MidiCycleModeButton() {
  const session = useStore((s) => s.session);
  if (!session?.loop.enabled) return null;
  const mode = session.midiCycleMode ?? "overdub";
  return <button className="cycle-mode" title="MIDI 循环录音方式" aria-label="MIDI 循环录音方式"
    aria-haspopup="menu" disabled={session.recording} onClick={(e) => {
      const rect = e.currentTarget.getBoundingClientRect();
      openMenu({ clientX: rect.left, clientY: rect.bottom + 3 }, [
        { header: "MIDI 循环录音" },
        { label: `${mode === "takes" ? "✓ " : "　 "}分圈 · 每圈保留一遍`, action: () => cmd("transport.midi_cycle", { mode: "takes" }) },
        { label: `${mode === "overdub" ? "✓ " : "　 "}叠录 · 边听边加音符`, action: () => cmd("transport.midi_cycle", { mode: "overdub" }) },
      ]);
    }}>{mode === "takes" ? "分圈" : "叠录"}<I.Chevron size={10} /></button>;
}

function OutMeter() {
  const ref = useCanvas((ctx, w, h) => {
    const [l, r] = getMeters().master;
    const pos = (g: number) => Math.max(0, Math.min(1, ((g > 0 ? 20 * Math.log10(g) : -100) + 60) / 66));
    const rows = [l, r];
    const hh = (h - 1) / 2;
    rows.forEach((g, i) => {
      const y = i * (hh + 1);
      for (let x = 0; x < w; x += 3) {
        const p = x / w;
        const lit = p < pos(g);
        const col = p > 0.91 ? "255,74,74" : p > 0.78 ? "242,201,76" : "79,212,94";
        ctx.fillStyle = lit ? `rgb(${col})` : `rgba(${col},0.1)`;
        ctx.fillRect(x, y, 2, hh);
      }
    });
  });
  return <div className="outmeter" title="主输出电平"><canvas ref={ref} /></div>;
}

function ProjectName() {
  const name = useStore((st) => st.session?.project?.scratch ? "未命名草稿" : st.session?.projectName ?? "");
  const dirty = useStore((st) => !!st.session?.project?.dirty);
  const path = useStore((st) => st.session?.projectPath ?? "");
  return <button type="button" className="project-name" title={(path || "还没有保存") + (dirty ? " · 有未保存的改动" : "") + " · 点击打开工程中心"} onClick={() => openHub()}>
    {dirty && <span className="hub-dirty on" />}<span>{name}</span></button>;
}

function Menus() {
  const set = useStore((s) => s.set);
  const at = (e: React.MouseEvent) => { const r = (e.currentTarget as HTMLElement).getBoundingClientRect(); return { clientX: r.left, clientY: r.bottom + 2 }; };
  const file: MenuItem[] = [
    { label: "工程中心", icon: <HomeIcon size={14} />, kbd: "Ctrl+Shift+O", action: () => openHub() },
    { label: "新建工程…", icon: <I.FileNew />, kbd: "Ctrl+N", action: () => openNewProject() },
    { label: "打开工程…", icon: <I.Folder />, kbd: "Ctrl+O", action: openProject },
    { label: "关闭工程", action: () => void closeProject() },
    { sep: true },
    { label: "保存", icon: <I.Save />, kbd: "Ctrl+S", action: save },
    { label: "另存为…", action: saveAs },
    { label: "历史版本…", action: () => openVersions() },
    { label: "存为模板…", action: openTemplateSave },
    { sep: true },
    { label: "工程素材（收集 / 重新链接）…", action: openMediaManager },
    { label: "导出带素材的归档 (.zip)…", action: () => void exportArchive() },
    { label: "导入工程归档 (.zip)…", action: () => void importArchive() },
    { sep: true },
    { label: "导入音频…", icon: <I.Wave />, kbd: "Ctrl+I", action: () => importAudio(useStore.getState().selectedTrackId ?? undefined) },
    { label: "导入 MIDI…", action: () => openMidiImport(transportRef.current.positionBeats) },
    { label: "导出 MIDI…", action: openMidiExport },
    { label: "导出混音 (WAV / FLAC)…", icon: <I.Export />, kbd: "Ctrl+E", action: exportMix },
    { label: "分轨导出 (WAV / FLAC)…", icon: <I.Export />, kbd: "Ctrl+Shift+E", action: openStemExport },
  ];
  const edit = (): MenuItem[] => {
    const st = useStore.getState();
    return [
      { label: "撤销" + (st.session?.undo ? `：${st.session.undo}` : ""), icon: <I.Undo />, kbd: "Ctrl+Z", disabled: !st.session?.canUndo, action: () => cmd("edit.undo") },
      { label: "重做", icon: <I.Redo />, kbd: "Ctrl+Y", disabled: !st.session?.canRedo, action: () => cmd("edit.redo") },
      { sep: true },
      { label: "复制所选片段", kbd: "Ctrl+D", disabled: !st.selectedClipIds.length, action: () => duplicateClips(st.selectedClipIds) },
      { label: "删除所选片段", kbd: "Del", disabled: !st.selectedClipIds.length, action: () => cmd("clip.delete", { clipIds: st.selectedClipIds }) },
      { label: "全选片段", kbd: "Ctrl+A", action: () => st.selectClips(st.session?.tracks.flatMap((t) => t.clips.map((c) => c.id)) ?? []) },
      { label: "工程律动库…", icon: <I.Note />, action: () => openGroove() },
      { label: "MIDI 回溯录音…", icon: <I.Note />, kbd: "Shift+R", action: () => openMidiRecall() },
      { label: "AI 混音与母带助手…", icon: <I.Sliders />, action: openMixAssistant },
      { sep: true },
      ...trackCreationItems,
    ];
  };
  const view = (): MenuItem[] => {
    const st = useStore.getState();
    const mark = (b: boolean) => (b ? "✓ " : "　 ");
    return [
      { label: mark(st.browserOpen) + "浏览器", action: () => set({ browserOpen: !st.browserOpen }) },
      { label: "　 采样库", kbd: "F5", action: openSampleLibrary },
      { label: "　 自定义快捷键…", action: openShortcuts },
      { sep: true },
      ...workspaceMenu(),
      { label: mark(st.inspectorOpen) + "检查器", kbd: "F6", action: () => set({ inspectorOpen: !st.inspectorOpen }) },
      { sep: true },
      { label: mark(st.dockOpen && st.dock === "editor") + "钢琴卷帘", kbd: "F7", action: () => set({ dockOpen: !(st.dockOpen && st.dock === "editor"), dock: "editor" }) },
      { label: mark(st.dockOpen && st.dock === "mixer") + "混音台", kbd: "F3", action: () => set({ dockOpen: !(st.dockOpen && st.dock === "mixer"), dock: "mixer" }) },
      { sep: true },
      { label: mark(st.follow) + "播放时跟随", action: () => set({ follow: !st.follow }) },
      { sep: true },
      { label: "音频设置…", icon: <I.Wave />, action: openAudioSettings },
      { label: "播放与外观设置…", icon: <I.Gear />, action: () => set({ showSettings: true }) },
    ];
  };
  return (
    <div className="menubar">
      <button className="mbtn" onClick={(e) => openMenu(at(e), file)}>文件</button>
      <button className="mbtn" onClick={(e) => openMenu(at(e), edit())}>编辑</button>
      <button className="mbtn" onClick={(e) => openMenu(at(e), view())}>视图</button>
      <button className="mbtn" onClick={() => set({ showHelp: true })}>帮助</button>
    </div>
  );
}

export function TopBar() {
  const mappingMode = useMidiMapping((s) => s.mode);
  const s = useStore((st) => st.session);
  const playing = useStore((st) => st.transport.playing);
  const chainId = useStore((st) => st.transport.chainPlayback?.chainId);
  const chainName = useStore((st) => st.transport.chainPlayback?.name);
  const tool = useStore((st) => st.tool);
  const set = useStore((st) => st.set);
  const ui = useStore((st) => ({ browser: st.browserOpen, inspector: st.inspectorOpen, mixer: st.dockOpen && st.dock === "mixer", editor: st.dockOpen && st.dock === "editor" }));
  const bar = useRef<HTMLDivElement>(null);
  useFitTopBar(bar);
  return (
    <div className="topbar" ref={bar}>
      <div className="logo" title={s?.projectPath}>
        <div className="mark"><I.Wave size={13} /></div>
      </div>
      <button type="button" className="home-btn" title="工程中心 (Ctrl+Shift+O)" onClick={() => openHub()}><HomeIcon /></button>
      <Menus />
      <ProjectName />
      <span className="vsep" />
      <div className="tools">
        {TOOLS.map((t) => (
          <button key={t.id} className={tool === t.id ? "on" : ""} title={`${t.name} (${t.key}) — ${t.hint}`} onClick={() => set({ tool: t.id })}>{t.icon}</button>
        ))}
      </div>
      <button className="btn flat icon undo-redo" title="撤销 (Ctrl+Z)" disabled={!s?.canUndo} onClick={() => cmd("edit.undo")}><I.Undo /></button>
      <button className="btn flat icon undo-redo" title="重做 (Ctrl+Y)" disabled={!s?.canRedo} onClick={() => cmd("edit.redo")}><I.Redo /></button>

      <div className="transport">
        <div className="tp">
          <button {...midiProps({ method: "transport.seek", params: { beat: 0 } })} title="回到开头 (Home)" onClick={() => cmd("transport.seek", { beat: s?.loop.enabled ? s.loop.startBeat : 0 })}><I.ToStart /></button>
          <button {...midiProps({ method: "transport.stop", params: {} })} title="停止" onClick={() => !playing ? cmd("transport.seek", { beat: 0 }) : s?.recording ? cmd("transport.stop") : togglePlayback()}><I.Stop /></button>
          <button {...midiProps({ method: "transport.toggle", params: {} })} className={"play" + (playing ? " active" : "")} title="播放 / 暂停 (空格)" onClick={togglePlayback}><I.Play /></button>
          <button {...midiProps({ method: "transport.record", params: {} })} className={"rec" + (s?.recording ? " active" : "")}
            title={(s?.punch?.enabled ? "开始 / 停止区间补录 (R)" : s?.loop.enabled
              ? `循环录音 (R) · 音频分圈 · MIDI ${s.midiCycleMode === "takes" ? "分圈" : "叠录"}` : "录音 (R) · 录到已按下录音准备的轨道；都没按时录到所选轨道")
              + " · 右键回溯演奏"}
            onContextMenu={(e) => openMenu(e, [
              { label: "MIDI 回溯录音…", icon: <I.Note />, kbd: "Shift+R", action: () => openMidiRecall() },
            ])}
            onClick={toggleRecording}><I.Record /></button>
        </div>
        <div className="tp">
          <button {...midiProps({ method: "transport.loop", params: {} })} className={s?.loop.enabled ? "on" : ""} title="循环 (L)：在标尺顶部拖动设置循环区间" onClick={() => cmd("transport.loop", { enabled: !s?.loop.enabled })}><I.Loop /></button>
          <MidiCycleModeButton />
          <button {...midiProps({ method: "transport.metronome", params: {} })} className={s?.metronome ? "on" : ""} title="节拍器 (C) · 右键设置首拍重音"
            onClick={() => cmd("transport.metronome", { enabled: !s?.metronome })}
            onContextMenu={(e) => openMenu(e, [{ label: (s?.metronomeAccent ? "✓ " : "") + "小节首拍加重音",
              action: () => cmd("transport.metronome", { accentBars: !s?.metronomeAccent }) }])}><I.Metronome /></button>
          <CountInButton />
          <PunchControls />
        </div>
        <div className="lcd">
          <Position />
          <Tempo />
          <KeyCell />
          <TimeSig />
        </div>
        {chainId && <button className="btn small on order-playing" title={`试听「${chainName}」`}
          onClick={() => openSongMap({ page: "chains", chainId })}>试听方案</button>}
      </div>

      <div className="top-right">
        <button className={"btn map-btn" + (mappingMode ? " on" : "")} title="MIDI 映射模式 (Ctrl+Shift+M)" onClick={toggleMidiMapping}><I.Midi size={14} /><span className="lbl">映射模式</span></button>
        <MonitorAlert />
        <OutMeter />
        <span className="mcp" title={s?.aiEndpoint ? "AI 接口（MCP）在线：Claude 等客户端可以读取和编辑本工程" : "AI 接口未启动"}>
          <span className={"led" + (s?.aiEndpoint ? " on" : "")} /><span className="lbl">MCP</span>
        </span>
        <span className="vsep" />
        <WorkspaceButton />
        <button className={"btn icon" + (ui.browser ? " on" : "")} title="浏览器（F5 打开采样库）" onClick={() => set({ browserOpen: !ui.browser })}><I.Sidebar size={15} /></button>
        <button className={"btn icon" + (ui.editor ? " on" : "")} title="钢琴卷帘 (F7)" onClick={() => set({ dockOpen: !ui.editor, dock: "editor" })}><I.Piano size={15} /></button>
        <button className={"btn icon" + (ui.mixer ? " on" : "")} title="混音台 (F3)" onClick={() => set({ dockOpen: !ui.mixer, dock: "mixer" })}><I.Sliders size={15} /></button>
        <button className={"btn icon" + (ui.inspector ? " on" : "")} title="检查器 (F6)" onClick={() => set({ inspectorOpen: !ui.inspector })}><I.SidebarRight size={15} /></button>
        <button className="btn icon" title="播放与外观设置" onClick={() => set({ showSettings: true })}><I.Gear size={15} /></button>
      </div>
    </div>
  );
}
