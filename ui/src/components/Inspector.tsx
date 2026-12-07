import { useEffect, useState, type ReactNode } from "react";
import type { Clip, EditHistory, EditHistoryEntry } from "../bridge/types";
import { fadeNames } from "../lib/fades";
import { inputLevel, peakDb, resetInputClip } from "../lib/liveTake";
import { inputLabel, isMixTrack, trackColors, trackKindNames } from "../lib/music";
import { pluginCatalog } from "../lib/pluginGroups";
import { useTheme } from "../lib/theme";
import { backend, cmd, findSceneCell, useStore } from "../store";
import { addPlugin, createParallelRack } from "../plugins";
import { useSelectedTrack } from "./Arranger";
import { cachedPlugins, scanFolder, usePluginList } from "./Browser";
import { EditableText } from "./Controls";
import * as I from "./Icons";
import { type MenuItem } from "./Menu";
import { pluginSelectionMenu } from "./PluginGrouping";
import { MasterStrip, Strip } from "./Mixer";
import { RoutingPanel } from "./Routing";
import { canBounceTrack, openTrackRender } from "./TrackRender";
import { importTake, openTakes } from "./Takes";
import { openWarp } from "./Warp";
import { openPresetSave } from "./Presets";
import * as batchEdit from "../lib/batchEdit";
import { openTrackVersions } from "./TrackVersions";
import { openTrackMacros } from "./TrackMacros";
import { SideResize, useSideWidth } from "./SideResize";
import { AudioProcess } from "./AudioProcess";
import { Select } from "./Select";
import { openPluginManager } from "./PluginManager";

/** Menu of plugins that can be added to a track (used by inspector and mixer). */
export function pluginMenuItems(trackId: string): MenuItem[] {
  const session = useStore.getState().session;
  const track = session?.tracks.find((t) => t.id === trackId);
  const chain = trackId === "master" ? session?.master.plugins : track?.plugins;
  if (track?.frozen?.mode === "pre_fader")
    return [{ label: "解冻轨道", icon: <I.Freeze />, action: () => cmd("track.unfreeze", { trackId }) }];
  const onNewTrack = track?.kind !== "instrument" || track.plugins.some((p) => p.type === "instrument");
  const plugins = pluginCatalog(cachedPlugins()).filter((p) => !p.instrument || (trackId !== "master" && !track?.frozen));
  return pluginSelectionMenu(plugins, (plugin) => addPlugin(plugin, trackId), {
    instrumentCreatesTrack: onNewTrack,
    above: track && !track.frozen ? [
      { label: "并联效果机架", icon: <I.Layers />, disabled: !!session?.playing, action: () => createParallelRack(trackId, "effect") },
      { label: "音源分层机架", icon: <I.Layers />, disabled: !!session?.playing || isMixTrack(track.kind) || track.plugins.some((p) => p.type === "instrument"),
        action: () => createParallelRack(trackId, "instrument") },
      { sep: true },
    ] : [],
    below: [
      { sep: true },
      ...(!track?.frozen && chain?.some((p) => p.type === "effect") ? [{
        label: "保存效果链…", action: () => openPresetSave({ kind: "effects", trackId, name: track?.name ?? "主输出" }),
      }] : []),
      { label: "扫描插件目录…", action: scanFolder },
      { label: "插件管理（隐藏 / 黑名单）…", action: () => openPluginManager() },
    ],
  });
}

export const METHOD_NAMES: Record<string, string> = {
  "harmony.replace": "编辑和弦轨", "harmony.generate": "生成和弦声部", "harmony.part_set": "调整和弦声部",
  "harmony.detach": "解除和弦联动", "harmony.stamp": "印入和弦",
  "scene.save": "保存场景", "scene.move": "移动场景", "scene.remove": "删除场景", "scene.cell_set": "编辑场景单元",
  "scene.launch": "启动场景片段", "scene.stop": "停止场景片段", "scene.return": "返回编曲",
  "scene.capture_begin": "开始捕捉场景", "scene.capture_end": "结束捕捉场景", "scene.capture_write": "把场景写入编曲",
  "track.add": "新建轨道", "track.delete": "删除轨道", "track.rename": "重命名轨道", "track.color": "轨道颜色", "track.color_batch": "按用途配色", "track.move": "移动轨道",
  "midi.logical": "逻辑编辑器", "modulator.configure": "编辑调制器", "modulator.remove": "删除调制器", "logical.preset_save": "保存逻辑预设", "logical.preset_delete": "删除逻辑预设",
  "cue.add": "新建耳返", "cue.set": "调整耳返", "cue.remove": "删除耳返", "cue.send_set": "调整耳返发送", "cue.send_remove": "移除耳返发送", "cue.copy_main": "从主混音复制耳返", "transport.metronome_target": "节拍器去向", "track.enable": "启用/禁用轨道", "render.cue": "导出耳返混音",
  "track.freeze": "冻结轨道", "track.unfreeze": "解冻轨道", "track.bounce": "转为音频轨",
  "takes.choose": "选择录次", "takes.import": "添加录次", "takes.rename": "录次名称", "takes.crossfade_set": "录次交叉淡化",
  "midi_takes.choose": "选择 MIDI 录次", "midi_takes.rename": "MIDI 录次名称", "transport.midi_cycle": "MIDI 循环录音方式",
  "track.gain": "音量", "track.pan": "声像", "track.mute": "静音", "track.solo": "独奏", "track.arm": "录音准备", "track.input": "轨道输入", "audio.set": "音频设备", "audio.test_tone": "测试音",
  "routing.output_set": "设置输出", "routing.send_set": "调整发送", "routing.send_remove": "移除发送",
  "routing.sidechain_set": "设置侧链",
  "routing.instrument_outputs_set": "设置音源多输出", "midi.channel_set": "设置 MIDI 通道",
  "midi.add": "新建 MIDI 片段", "midi.set_notes": "编辑音符", "midi.toggle_note": "编辑音符", "midi.quantize": "量化",
  "articulation.map_set": "保存奏法映射", "articulation.marker_set": "编辑奏法标记",
  "clip.move": "移动片段", "clip.resize": "调整片段长度", "clip.delete": "删除片段", "clip.duplicate": "复制片段", "clip.split": "拆分片段",
  "clip.rename": "重命名片段", "clip.mute": "片段静音", "audio.import": "导入音频",
  "clip.audio_set": "片段增益和淡变", "clip.crossfade": "交叉淡变", "midi.step_set": "编辑 MIDI 步进",
  "audio.transient_apply": "按起音对齐或切片",
  "plugin.load": "加载插件", "plugin.builtin": "加载内置插件", "plugin.remove": "移除插件", "plugin.enable": "插件开关", "plugin.move": "插件顺序",
  "plugin.parameter_set": "插件参数", "plugin.editor": "打开插件界面", "plugins.scan": "扫描插件", "plugins.scan_folder": "扫描插件目录",
  "plugin.isolation.set": "插件运行方式", "plugin.isolation.reload": "重新载入插件",
  "rack.create": "新建并联机架", "rack.rename": "重命名机架", "rack.branch_add": "添加并联支路", "rack.branch_remove": "删除并联支路",
  "rack.branch_set": "调整支路混音", "rack.device_move": "移动支路设备",
  "rack.zones_set": "编辑音源分区", "rack.selector_set": "设置链选择",
  "preset.save": "保存预设", "preset.apply": "载入预设", "preset.update": "管理预设",
  "tempo.set": "保存速度点", "tempo.remove": "删除速度点", "tempo.replace": "替换速度图",
  "timesig.set": "保存拍号", "timesig.remove": "删除拍号", "section.apply": "重排段落",
  "warp.enable": "启用 Warp", "warp.set": "编辑 Warp 锚点", "warp.disable": "关闭 Warp",
  "chain.save": "保存播放顺序", "chain.remove": "删除播放顺序", "chain.play": "试听播放顺序",
  "chain.stop": "停止试听", "chain.flatten": "另存播放顺序工程",
  "marker.set": "保存标记", "marker.remove": "删除标记", "marker.jump": "跳到标记", "marker.loop": "循环段落",
  "transport.loop": "循环", "transport.metronome": "节拍器",
  "edit.undo": "撤销", "edit.redo": "重做", "project.save": "保存", "project.new": "新建工程", "project.open": "打开工程", "project.save_as": "另存为",
  "render.start": "导出音频",
  "render.stems": "分轨导出", "jobs.cancel": "取消渲染",
};

function Section({ title, right, children, defaultOpen = true }: { title: ReactNode; right?: ReactNode; children: ReactNode; defaultOpen?: boolean }) {
  const [open, setOpen] = useState(defaultOpen);
  return (
    <>
      <div className={"sec-head" + (open ? " open" : "")} onClick={() => setOpen(!open)}>
        <span className="chev"><I.Chevron size={12} /></span>
        <span className="t">{title}</span>
        <span onClick={(e) => e.stopPropagation()}>{right}</span>
      </div>
      {open && children}
    </>
  );
}

/** Undo history (Logic / Cubase model): one linear stack, click any row to step back or forward to it. */
function History() {
  const revision = useStore((s) => s.session?.revision ?? 0);
  const project = useStore((s) => s.session?.projectPath ?? "");
  const activity = useStore((s) => s.activity);
  const [hist, setHist] = useState<EditHistory | null>(null);
  const [busy, setBusy] = useState(false);
  useEffect(() => {
    let live = true;
    const t = window.setTimeout(() => {
      void backend.request<EditHistory>("edit.history", {}).then((r) => { if (live && r.ok && r.result) setHist(r.result); });
    }, 120);
    return () => { live = false; window.clearTimeout(t); };
  }, [revision, project]);
  const jump = async (method: "edit.undo" | "edit.redo", steps: number) => {
    if (busy || steps < 1) return;
    setBusy(true);
    await cmd(method, { steps: Math.min(100, steps) });
    setBusy(false);
  };
  // Tag steps an MCP client made: match the activity log by method and time.
  const sourceOf = (e: EditHistoryEntry) => {
    if (!e.at) return undefined;
    const hit = activity.find((a) => a.ok && a.method === e.label && Math.abs(a.at - (e.at ?? 0)) < 3000);
    return hit?.source;
  };
  const time = (at?: number) => at ? new Date(at).toLocaleTimeString("zh-CN", { hour12: false }) : "";
  const undo = hist?.undo ?? [];
  const redo = hist?.redo ?? [];
  const full = undo.length >= (hist?.limit ?? 100);
  const row = (e: EditHistoryEntry, kind: "undo" | "redo") => {
    const current = kind === "undo" && e.index === 0;
    const steps = kind === "undo" ? e.index : e.index + 1;
    const src = sourceOf(e);
    return <button key={kind + e.index} type="button" disabled={busy || current}
      className={"hrow" + (current ? " current" : "") + (kind === "redo" ? " future" : "")}
      title={current ? "当前状态" : kind === "undo" ? `撤销 ${steps} 步，回到这一步之后` : `重做 ${steps} 步`}
      onClick={() => void jump(kind === "undo" ? "edit.undo" : "edit.redo", steps)}>
      <span className="dot" aria-hidden />
      <span className="w">{historyLabel(e.label)}</span>
      {src === "ai" && <span className="src ai">AI</span>}
      <span className="t">{time(e.at)}</span>
    </button>;
  };
  const steps = undo.length + redo.length;
  return (
    <Section title="撤销历史" defaultOpen right={steps ? <span className="hist-count" title="可撤销 / 可重做的步数">{undo.length}{redo.length ? ` · +${redo.length}` : ""}</span> : null}>
      <div className="history" aria-label="撤销历史">
        {!hist ? <div className="empty" style={{ padding: 12 }}>正在读取…</div>
          : steps === 0 ? <div className="empty" style={{ padding: 12 }}>还没有可撤销的操作</div>
          : <>
            {[...redo].reverse().map((e) => row(e, "redo"))}
            {undo.map((e) => row(e, "undo"))}
            <button type="button" className={"hrow origin" + (undo.length === 0 ? " current" : "")} disabled={busy || undo.length === 0}
              title={full ? "历史只保留最近 100 步" : "撤销全部，回到打开工程时的状态"}
              onClick={() => void jump("edit.undo", undo.length)}>
              <span className="dot" aria-hidden /><span className="w">{full ? "更早的步骤（只保留 100 步）" : "打开工程时"}</span><span className="t" />
            </button>
          </>}
      </div>
    </Section>
  );
}

const HISTORY_EXTRA: Record<string, string> = {
  Record: "录音", "Record automation": "录制自动化", "Plugin parameter": "插件参数", "MIDI learn": "MIDI 学习",
  "MCU navigation": "控制器导航", "players.set": "AI 演奏设置", "stems.separate": "分离音轨", "track.freeze": "冻结轨道",
  "track.bounce": "轨道并轨", "audio.slice_pads": "切片到鼓垫", "transport.count_in": "预备拍", "transport.punch": "补录设置",
  "track.add": "新建轨道", "track.delete": "删除轨道", "track.rename": "重命名轨道", "track.color": "轨道颜色", "track.gain": "轨道音量",
  "track.pan": "轨道声像", "track.mute": "静音", "track.solo": "独奏", "track.arm": "录音布防", "track.input": "轨道输入",
  "track.monitor": "输入监听", "track.duplicate": "复制轨道", "track.move": "移动轨道", "track.view": "轨道高度",
  "drum.pattern_save": "编辑鼓型", "drum.kit_from_library": "从采样库组鼓", "drum.kit_load_folder": "载入成套鼓",
  "drum.pad_replace": "更换鼓垫采样", "chordpads.set": "和弦板设置", "midi.logical": "逻辑编辑器", "automation.set": "编辑自动化",
  "automation.remove": "删除自动化点", "range.cut": "范围剪切", "range.delete": "范围删除", "range.paste": "范围粘贴",
  "range.move": "范围移动", "range.insert_silence": "插入空白", "clip.gain_set": "片段增益", "midi.cc_set": "编辑控制器",
  "midi.expression_set": "编辑音符表情", "routing.send_set": "发送", "sampler.set": "采样器设置",
};
function historyLabel(method: string) {
  const hit = METHOD_NAMES[method] ?? HISTORY_EXTRA[method];
  if (hit) return hit;
  const ns = method.split(".")[0];
  const NS: Record<string, string> = { track: "轨道设置", clip: "片段编辑", midi: "MIDI 编辑", plugin: "插件", automation: "自动化",
    drum: "鼓机", sampler: "采样器", range: "范围编辑", tempo: "速度", marker: "标记", scene: "场景", routing: "路由", mix: "混音助手",
    chordpads: "和弦板", harmony: "和声", folder: "文件夹轨", vca: "VCA", cue: "耳返", macro: "宏", modulator: "调制器" };
  return NS[ns] ?? method;
}

function InputPicker({ trackId, kind, input }: { trackId: string; kind: string; input?: string | null }) {
  const inputs = useStore((s) => s.session?.inputs ?? []);
  const recording = useStore((s) => s.session?.recording);
  const usable = inputs.filter((i) => (kind === "instrument" ? i.type === "midi" : i.type === "audio"));
  return (
    <div className="kv" style={{ gridTemplateColumns: "34px 1fr" }}>
      <span className="label">输入</span>
      <Select className="input" value={input ?? ""} disabled={recording}
        title={kind === "instrument" ? "MIDI 输入（键盘）" : "音频输入（麦克风 / 声卡）"}
        onChange={(e) => cmd("track.input", { trackId, inputId: e.target.value || null })}>
        <option value="">{usable.length ? "无" : kind === "instrument" ? "未检测到 MIDI 设备" : "未检测到音频输入"}</option>
        {input && !usable.some((i) => i.id === input) && <option value={input} disabled>已分配的输入不可用</option>}
        {usable.map((i) => <option key={i.id} value={i.id} title={i.name}>{inputLabel(i)}</option>)}
      </Select>
    </div>
  );
}

/** The armed track's input level (the level the take will have): bar, held peak, dBFS readout that turns red
 *  after an over and stays red until clicked (Logic's peak display, an interface's clip LED). */
function InputMeter({ trackId }: { trackId: string }) {
  const [, redraw] = useState(0);
  useEffect(() => { const timer = setInterval(() => redraw((n) => n + 1), 80); return () => clearInterval(timer); }, []);
  const level = inputLevel(trackId);
  const position = (gain: number) => Math.max(0, Math.min(1, ((gain > 0 ? 20 * Math.log10(gain) : -100) + 60) / 60)) * 100;
  return (
    <div className="kv input-meter-row" style={{ gridTemplateColumns: "34px 1fr auto" }}>
      <span className="label">电平</span>
      <div className="input-meter" role="meter" aria-label="输入电平" aria-valuemin={-60} aria-valuemax={0}
        aria-valuenow={level?.peak ? Math.round(20 * Math.log10(level.peak)) : -60}>
        <i style={{ width: `${position(level?.peak ?? 0)}%` }} />
        {(level?.hold ?? 0) > 0 && <b style={{ left: `${position(level!.hold)}%` }} />}
      </div>
      <button type="button" className={"input-peak" + (level?.clip ? " clip" : "")}
        title={level?.clip ? "录音输入削波过：调低声卡上的增益旋钮，然后点击清除" : "最近 1.5 秒的峰值（dBFS）；人声建议峰值在 −18 到 −6 之间"}
        onClick={() => resetInputClip(trackId)}>{peakDb(level?.hold ?? 0)}</button>
    </div>
  );
}
function AudioClipSettings({ clip, scene = false }: { clip: Clip; scene?: boolean }) {
  const duration = (clip.lengthSeconds ?? 0) * 1000;
  const fields = [
    { key: "gainDb", label: "增益 (dB)", value: clip.gainDb ?? 0, min: -100, max: 12 },
    { key: "fadeInMs", label: "淡入 (ms)", value: clip.fadeInMs ?? 0, min: 0, max: duration },
    { key: "fadeOutMs", label: "淡出 (ms)", value: clip.fadeOutMs ?? 0, min: 0, max: duration },
  ];
  return (
    <Section title="音频片段" right={<span className="label" title={clip.name}>{duration.toFixed(0)} ms</span>}>
      <div className="sec-body">
        {!scene && <div className="freeze-actions">
          {clip.takeStack && <button className="btn small" onClick={() => openTakes(clip.id)}>
            <I.Wave size={12} />录次 · {clip.takeStack.takes.length} 遍
          </button>}
          {!clip.warp && <button className="btn small" onClick={() => importTake(clip.id)}><I.Plus size={12} />添加录次…</button>}
          {!clip.takeStack && <button className="btn small" onClick={() => openWarp(clip.id)}><I.Wave size={12} />{clip.warp ? "编辑 Warp" : "Warp 对齐"}</button>}
          {!clip.takeStack && <button className="btn small" onClick={() => openWarp(clip.id, undefined, "transients")}><I.Scissors size={12} />检测起音</button>}
        </div>}
        <div className="kv clip-settings">
          {fields.map(({ key, label, value, min, max }) => {
            const shown = String(Number(value.toFixed(3)));
            return (
              <label key={key + value} className="clip-setting">
                <span className="label">{label}</span>
                <input type="number" className="input" defaultValue={shown} min={min} max={max} step="any"
                  onKeyDown={(e) => {
                    if (e.key === "Escape") e.currentTarget.value = shown;
                    if (e.key === "Enter" || e.key === "Escape") e.currentTarget.blur();
                  }}
                  onBlur={async (e) => {
                    const input = e.currentTarget;
                    if (input.value === shown) return;
                    if (!Number.isFinite(input.valueAsNumber) || !input.validity.valid) {
                      input.value = shown;
                      useStore.getState().toast(`${label}须在 ${min} 到 ${Number(max.toFixed(3))} 之间`, "error");
                      return;
                    }
                    const result = await cmd("clip.audio_set", { clipId: clip.id, [key]: input.valueAsNumber });
                    if (result === undefined) input.value = shown;
                  }} />
              </label>
            );
          })}
          {(["In", "Out"] as const).map((side) => {
            const key = `fade${side}Curve` as const;
            return <label className="clip-setting" key={key}>
              <span className="label">{side === "In" ? "淡入曲线" : "淡出曲线"}</span>
              <Select className="input" value={clip[key] ?? "linear"}
                onChange={(e) => void cmd("clip.audio_set", { clipId: clip.id, [key]: e.target.value })}>
                {Object.entries(fadeNames).map(([value, label]) => <option key={value} value={value}>{label}</option>)}
              </Select>
            </label>;
          })}
        </div>
        <AudioProcess clip={clip} locked={!!useStore.getState().session?.recording} />
      </div>
    </Section>
  );
}

/** Several clips selected (on any tracks): edit them together; each button is one host request, one undo step. */
function MultiClipSettings({ ids }: { ids: string[] }) {
  const session = useStore((s) => s.session);
  const clips = batchEdit.selectedClips(session, ids);
  const [fadeIn, setFadeIn] = useState("10"), [fadeOut, setFadeOut] = useState("10"), [target, setTarget] = useState("-1"), [name, setName] = useState("");
  if (clips.length < 2) return null;
  const audio = clips.filter((c) => c.clip.type === "audio").length, midi = clips.length - audio;
  const trackCount = new Set(clips.map((c) => c.track.id)).size;
  const run = async (request: batchEdit.BatchRequest) => { if (request) await cmd(request.method, request.params); };
  const ms = (text: string) => { const v = Number(text); return text.trim() !== "" && Number.isFinite(v) && v >= 0 ? v : undefined; };
  return (
    <Section title={`${clips.length} 个片段（${trackCount} 条轨道）`}>
      <div className="sec-body multi-clip">
        <span className="label">{audio} 个音频片段 · {midi} 个 MIDI 片段，每个按钮都是一步撤销</span>
        {audio > 0 && <div className="freeze-actions">
          <span className="label">增益</span>
          {[-3, -1, 1, 3].map((db) => <button key={db} className="btn small" onClick={() => run(batchEdit.offsetGain(clips, db))}>{db > 0 ? "+" : "−"}{Math.abs(db)} dB</button>)}
        </div>}
        <div className="freeze-actions">
          <span className="label">移调</span>
          {[-12, -1, 1, 12].map((st) => <button key={st} className="btn small" onClick={() => run(batchEdit.transpose(clips, st))}>{st > 0 ? "+" : "−"}{Math.abs(st)}</button>)}
        </div>
        <div className="freeze-actions">
          <button className="btn small" onClick={() => run(batchEdit.setMuted(clips, true))}>全部静音</button>
          <button className="btn small" onClick={() => run(batchEdit.setMuted(clips, false))}>全部取消静音</button>
        </div>
        {audio > 0 && <div className="kv clip-settings">
          <label className="clip-setting"><span className="label">淡入 (ms)</span>
            <input type="number" className="input" min={0} value={fadeIn} onChange={(e) => setFadeIn(e.target.value)} /></label>
          <label className="clip-setting"><span className="label">淡出 (ms)</span>
            <input type="number" className="input" min={0} value={fadeOut} onChange={(e) => setFadeOut(e.target.value)} /></label>
          <button className="btn small" disabled={ms(fadeIn) === undefined && ms(fadeOut) === undefined}
            title="淡入淡出过长时会按比例缩短，保证同一片段里两者不重叠"
            onClick={() => run(batchEdit.setFades(clips, ms(fadeIn), ms(fadeOut), session?.bpm ?? 120))}>应用淡入淡出</button>
          <label className="clip-setting"><span className="label">标准化到 (dBFS)</span>
            <input type="number" className="input" min={-24} max={0} step={0.1} value={target} onChange={(e) => setTarget(e.target.value)} /></label>
          <button className="btn small" disabled={!Number.isFinite(Number(target)) || Number(target) < -24 || Number(target) > 0}
            onClick={() => run(batchEdit.normalize(clips, Number(target)))}>标准化</button>
        </div>}
        <div className="kv clip-settings">
          <label className="clip-setting"><span className="label">按序号重命名</span>
            <input className="input" placeholder={clips[0].clip.name} value={name} onChange={(e) => setName(e.target.value)}
              onKeyDown={(e) => { if (e.key === "Enter" && name.trim()) void run(batchEdit.renameSeries(clips, name)); }} /></label>
          <button className="btn small" disabled={!name.trim()} title="从上到下、从左到右依次加上 1、2、3…"
            onClick={() => run(batchEdit.renameSeries(clips, name))}>重命名</button>
        </div>
      </div>
    </Section>
  );
}

export function Inspector() {
  useTheme((s) => s.base);
  const t = useSelectedTrack();
  const canBounce = useStore((s) => !!t && canBounceTrack(t, s.session));
  const sceneCell = useStore((s) => s.dock === "scenes" ? findSceneCell(s.session, s.editClipId) : undefined);
  const selectedClip = useStore((s) => {
    if (s.selectedClipIds.length !== 1) return undefined;
    for (const track of s.session?.tracks ?? []) {
      const clip = track.clips.find((c) => c.id === s.selectedClipIds[0]);
      if (clip) return clip;
    }
    return undefined;
  });
  const multiClipIds = useStore((s) => s.selectedClipIds.length > 1 ? s.selectedClipIds : null);
  const index = useStore((s) => s.session?.tracks.findIndex((x) => x.id === t?.id) ?? -1);
  const frozenClip = useStore((s) => s.session?.tracks.some((track) =>
    track.frozen && track.clips.some((clip) => clip.id === selectedClip?.id)));
  usePluginList();
  const sideWidth = useSideWidth("inspector");
  return (
    <div className="side right inspector" style={{ width: sideWidth }}>
      <SideResize side="inspector" />
      <div className="phead"><span className="title">检查器</span></div>
      <div className="scroll" style={{ display: "flex", flexDirection: "column" }}>
        {sceneCell?.clip.type === "audio" && !t?.frozen && <AudioClipSettings key={sceneCell.clip.id} clip={sceneCell.clip} scene />}
        {multiClipIds && <MultiClipSettings ids={multiClipIds} />}
        {selectedClip?.type === "audio" && !frozenClip && <AudioClipSettings key={selectedClip.id} clip={selectedClip} />}
        {selectedClip?.type === "midi" && <Section title="MIDI 片段">
          <div className="sec-body">{selectedClip.midiTakeStack && <div className="freeze-actions">
            <button className="btn small" onClick={() => openTakes(selectedClip.id)}><I.Piano size={12} />MIDI 录次 · {selectedClip.midiTakeStack.takes.length} 遍</button>
          </div>}<div className="kv route-pick">
            <span className="label">通道</span>
            <Select className="input" aria-label="片段 MIDI 通道" value={selectedClip.midiChannel ?? 1}
              onChange={(e) => cmd("midi.channel_set", { clipId: selectedClip.id, midiChannel: Number(e.target.value) })}>
              {Array.from({ length: 16 }, (_, i) => <option value={i + 1} key={i}>MIDI {i + 1}</option>)}
            </Select>
          </div></div>
        </Section>}
        {t ? (
          <Section title={<span style={{ display: "flex", alignItems: "center", gap: 6 }}>
            <i style={{ width: 9, height: 9, borderRadius: 2, background: t.color, display: "block" }} />{t.name}</span>}
            right={<span className="label">{trackKindNames[t.kind]}轨</span>}>
            <div className="sec-body">
              <div className="kv" style={{ gridTemplateColumns: "34px 1fr" }}>
                <span className="label">名称</span>
                <EditableText value={t.name} onCommit={(name) => cmd("track.rename", { trackId: t.id, name })} />
              </div>
              {!isMixTrack(t.kind) && !t.frozen && <InputPicker trackId={t.id} kind={t.kind} input={t.input} />}
              {t.armed && t.kind === "audio" && <InputMeter trackId={t.id} />}
              {!isMixTrack(t.kind) && <div className="kv route-pick">
                <span className="label">版本</span>
                <button className="btn small version-picker" title="保留和切换此轨的不同编配" onClick={() => openTrackVersions(t.id)}>
                  <I.Layers size={12} /><span>{t.trackVersions?.name ?? "原版"}</span>
                  <span className="label">{t.trackVersions?.count ?? 1} 版</span>
                </button>
              </div>}
              <div className="swatches">
                {trackColors().map((c: string) => (
                  <span key={c} className={"swatch" + (c.toLowerCase() === t.color.toLowerCase() ? " on" : "")} style={{ background: c }} title="轨道颜色" onClick={() => cmd("track.color", { trackId: t.id, color: c })} />
                ))}
              </div>
              {!t.frozen && <div className="freeze-actions">
                <button className="btn small" title="用一个旋钮联动多个插件参数"
                  onClick={() => openTrackMacros(t.id)}><I.Sliders size={12} />宏控{t.macroCount ? ` · ${t.macroCount}` : "…"}</button>
                {!isMixTrack(t.kind) && !t.drumRack && <button className="btn small" title="保存音源、插入效果、宏控、音量和声像"
                  onClick={() => openPresetSave({ kind: "track", trackId: t.id, name: t.name })}><I.Save size={12} />存轨道音色…</button>}
                {t.plugins.some((p) => p.type === "effect") && <button className="btn small"
                  onClick={() => openPresetSave({ kind: "effects", trackId: t.id, name: t.name + " FX" })}>存效果链…</button>}
              </div>}
              {t.frozen && <p className="freeze-info">
                {t.frozen.missingAudio ? "冻结音频缺失，解冻可恢复原始素材和设备。"
                  : t.frozen.mode === "instrument" ? "已冻结音源，插入效果仍可调整。" : "正在播放冻结音频。"}
                {!t.frozen.missingAudio && ` 已保留 ${t.frozen.sourceClips} 个片段和 ${t.frozen.sourcePlugins.length} 个设备。`}
              </p>}
              {(t.frozen || canBounce) && <div className="freeze-actions">
                {t.frozen
                  ? <button className="btn small frozen-indicator" onClick={() => cmd("track.unfreeze", { trackId: t.id })}><I.Freeze size={12} />解冻</button>
                  : !isMixTrack(t.kind) && <button className="btn small" disabled={t.canFreeze === false}
                    title={t.canFreeze === false ? "多输出音源可以按通道转为音频" : "用音频暂代原来的片段与插件"}
                    onClick={() => openTrackRender(t.id, "freeze")}><I.Freeze size={12} />冻结…</button>}
                {canBounce && <button className="btn small" onClick={() => openTrackRender(t.id, "bounce")}><I.Wave size={12} />转为音频…</button>}
              </div>}
            </div>
          </Section>
        ) : <div className="empty">选择一条轨道</div>}
        {t && <Section title="混音路由"><RoutingPanel key={t.id} track={t} /></Section>}
        <Section title="通道条">
          <div className="strips-pair">
            {t ? <Strip key={t.id} t={t} index={index} selected={false} /> : <div style={{ flex: 1, background: "var(--panel)" }} />}
            <MasterStrip />
          </div>
        </Section>
        <History />
      </div>
    </div>
  );
}
