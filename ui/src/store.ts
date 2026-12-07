import { create } from "zustand";
import { applyPatch, reconcile, type StatePatch, type SyncReply } from "./bridge/sync";
import { createMockBackend } from "./bridge/mock";
import { createNativeBackend, hasNativeBackend } from "./bridge/native";
import { loadSizes, type PanelSizes } from "./lib/layout";
import type { Activity, Backend, Clip, GrooveAudioCapture, GrooveTarget, Meters, Note, Response, SceneQuantize, Session, Transport } from "./bridge/types";
import { usePreferences } from "./lib/preferences";
import { feedLiveTake } from "./lib/liveTake";

export const backend: Backend = hasNativeBackend() ? createNativeBackend() : createMockBackend();
// The host applies the saved interface size itself; the browser mock restores its CSS stand-in.
if (!backend.native) void backend.uiZoom?.();

const READ_ONLY = new Set(["session.sync", "session.get", "routing.latency", "monitor.get", "monitor.set", "monitor.listen", "monitor.reference_load",
  "monitor.reference_clear", "mixer.snapshots", "mixer.snapshot_diff", "eq.match_status", "eq.match_learn", "plugins.list", "plugin.parameters", "jobs.get", "audio.peaks", "takes.get", "midi_takes.get", "midi.recall_preview", "track_versions.get", "macro.get", "automation.params", "preset.list", "tempo.convert", "section.preview", "warp.get", "chain.preview", "scene.get", "harmony.get", "harmony.preview", "drum.rack_get", "drum.pattern_get", "drum.pattern_preview", "drum.pad_audition", "clip.crossfade_preview", "audio.transients", "audio.transient_preview", "groove.get", "groove.capture_preview", "groove.midi_preview"]);
const clipMembership = new WeakMap<Session["tracks"][number], Set<string>>();
function clipIdsFor(track: Session["tracks"][number]) {
  let ids = clipMembership.get(track);
  if (!ids) { ids = new Set(track.clips.map((c) => c.id)); clipMembership.set(track, ids); }
  return ids;
}

let playbackStart: { projectPath: string; beat: number } | undefined;
let togglingPlayback = false;

export type DockTab = "editor" | "steps" | "score" | "mixer" | "devices" | "takes" | "sample" | "warp" | "pitch" | "ara" | "scenes" | "drums" | "patterns" | "cues" | "players" | "chordpads" | "tomi";
/** Grid in beats (quarter notes): 4 = bar (meter-aware), 2/3, 1/3, 1/6 = triplets, 0 = off. */
export type Snap = number;
export type Tool = "pointer" | "draw" | "split" | "erase" | "mute" | "range";
export type TrackRenderAction = { trackId: string; operation: "freeze" | "bounce"; clipIds: string[] };
export type PresetAction = { kind: "device"; instanceId: string; name: string }
  | { kind: "track" | "effects"; trackId: string; name: string }
  | { kind: "rename"; presetId: string; name: string };
export type MarkerDraft = { markerId: string } | { startBeat: number; endBeat: number | null };
export type SectionOperation = "move" | "copy";
export type SongMapView = { page: "markers"; draft?: MarkerDraft } | { page: "meter" | "tempo"; beat?: number }
  | { page: "chains"; chainId?: string; markerId?: string }
  | { page: "harmony"; tab?: "chords" | "keys" | "parts"; beat?: number; chordId?: string; clipId?: string }
  | { page: "section"; markerId: string; operation: SectionOperation };
export type GrooveView = { mode: "library"; grooveId?: string }
  | { mode: "capture"; source: GrooveTarget; audio?: GrooveAudioCapture; selectionRevision?: number }
  | { mode: "apply"; targets: GrooveTarget[]; selectionRevision?: number };

export interface Toast { id: number; kind: "error" | "info"; text: string }

interface State {
  session: Session | null;
  transport: Transport;
  activity: Activity[];
  toasts: Toast[];

  selectedTrackId: string | null;
  /** All selected tracks (multi-select); always contains selectedTrackId when that is set. */
  selectedTrackIds: string[];
  selectedClipIds: string[];
  editClipId: string | null;

  dock: DockTab;
  dockOpen: boolean;
  /** The dock fills the whole work area (arranger, browser and inspector hidden), like a maximized lower zone. */
  dockMax: boolean;
  dockHeight: number;
  /** Remembered height of each dock panel, and the sidebar widths. */
  panelSizes: PanelSizes;
  warpPage: "anchors" | "transients";
  sceneQuantize: SceneQuantize;
  browserOpen: boolean;
  inspectorOpen: boolean;
  snap: Snap;
  /** Auto grid: the finest musical grid that stays readable at the current zoom (replaces `snap` in the arranger). */
  snapAuto: boolean;
  /** Magnetic snapping to clip edges, markers, loop and playhead within a few pixels. */
  snapEvents: boolean;
  /** Relative grid (Cubase): moved clips shift by whole grid steps and keep their offset from the grid. */
  snapRelative: boolean;
  pxPerBeat: number;
  trackHeight: number;
  follow: boolean;
  tool: Tool;
  /** Range tool selection: a time range across tracks (Cubase Range Selection). */
  timeRange: { startBeat: number; endBeat: number; trackIds: string[] } | null;
  showHelp: boolean;
  showSettings: boolean;
  addTrackKind: "instrument" | "audio" | "group" | "return" | null;
  showAudio: boolean;
  showStemExport: boolean;
  midiImport: { path?: string; dataBase64?: string; name?: string; startBeat: number } | null;
  showMidiExport: boolean;
  mixExport: Record<string, unknown> | null;
  stemMarkerId: string | null;
  stemChainId: string | null;
  songMapView: SongMapView | null;
  grooveView: GrooveView | null;
  midiToolsView: { clipId: string; noteIndices?: number[]; page?: string; revision?: number } | null;
  midiNoteSelection: { clipId: string; noteIds: string[]; indices?: number[] } | null;
  /** Logical Editor dialog: the clips it works on and the piano-roll note selection it was opened with. */
  logicalView: { clipIds: string[]; focusClipId: string; noteIndices?: number[]; revision?: number } | null;
  /** Live Logical Editor preview drawn over the piano roll, per clip. */
  logicalPreview: Record<string, { matched: number[]; notes?: Note[]; mode: string }> | null;
  midiRecallTrackId: string | null;
  trackVersionsId: string | null;
  modulatorView: { trackId: string; modulatorId?: string; seed?: { instanceId: string; parameterId: string } } | null;
  /** Live modulated values (normalized) keyed "instanceId:parameterId" or "macro:id"; filled while the modulator panel polls. */
  modulation: Record<string, number>;
  macroView: { trackId: string; macroId?: string; seed?: {
    instanceId: string; parameterId: string; device: string; name: string; value: number;
  } } | null;
  crossfadeIds: [string, string] | null;
  drumPatternId: string | null;
  /** Cross-track pattern open in the Pattern dock. */
  patternEditId: string | null;
  drumTab: "pads" | "patterns";
  instrumentOutputsId: string | null;
  trackRenderAction: TrackRenderAction | null;
  presetsOpen: boolean;
  presetTargetId: string | null;
  presetAction: PresetAction | null;
  floatingBuiltinIds: string[];
  autoLanes: Record<string, string>;
  scale: { root: number; mode: string };
  harmonyGuide: boolean;

  set: (p: Partial<State>) => void;
  applySession: (s: Session) => void;
  selectTrack: (id: string | null) => void;
  /** Select several tracks; primary becomes the focused (inspector) track. */
  selectTracks: (ids: string[], primary?: string | null) => void;
  selectClips: (ids: string[], editId?: string | null) => void;
  toast: (text: string, kind?: Toast["kind"]) => void;
}

export const useStore = create<State>((set, get) => ({
  session: null,
  floatingBuiltinIds: [],
  transport: { playing: false, recording: false, positionBeats: 0, positionSeconds: 0, bpm: 120 },
  activity: [],
  toasts: [],

  selectedTrackId: null,
  selectedTrackIds: [],
  selectedClipIds: [],
  editClipId: null,

  dock: "editor",
  dockOpen: true,
  dockMax: false,
  dockHeight: 300,
  panelSizes: loadSizes(),
  warpPage: "anchors",
  sceneQuantize: "bar",
  browserOpen: true,
  inspectorOpen: true,
  snap: 1,
  snapAuto: false,
  snapEvents: false,
  snapRelative: false,
  pxPerBeat: 24,
  trackHeight: 58,
  follow: true,
  tool: "pointer",
  timeRange: null,
  showHelp: false,
  showSettings: false,
  addTrackKind: null,
  showAudio: false,
  showStemExport: false,
  midiImport: null,
  showMidiExport: false,
  mixExport: null,
  stemMarkerId: null,
  stemChainId: null,
  songMapView: null,
  grooveView: null,
  midiToolsView: null,
  midiNoteSelection: null,
  logicalView: null,
  logicalPreview: null,
  midiRecallTrackId: null,
  trackVersionsId: null,
  macroView: null,
  modulatorView: null,
  modulation: {},
  crossfadeIds: null,
  drumPatternId: null,
  patternEditId: null,
  drumTab: "patterns",
  instrumentOutputsId: null,
  trackRenderAction: null,
  presetsOpen: false,
  presetTargetId: null,
  presetAction: null,
  autoLanes: {},
  scale: { root: 9, mode: "off" },
  harmonyGuide: true,

  set: (p) => set(p),
  applySession: (s) => {
    const cur = get().session;
    s = reconcile(cur ?? undefined, s);
    if (s === cur) return;
    if (cur?.syncRevision !== undefined && s.syncRevision !== undefined && s.syncRevision < cur.syncRevision) return;
    if (cur && s.revision < cur.revision) return;
    if (cur?.projectPath !== s.projectPath) playbackStart = undefined;
    const ids = new Set(s.tracks.map((t) => t.id));
    const hasClip = (id: string) => s.tracks.some((t) => clipIdsFor(t).has(id));
    const sceneClips = new Set(s.scenes?.flatMap((row) => row.cells.map(({ clip }) => clip.id)));
    const st = get();
    const lastTrack = s.tracks.find((t) => t.id === st.selectedTrackId);
    const prevClips = cur?.tracks.find((t) => t.id === st.selectedTrackId)?.clips ?? [];
    const takeCount = (clip?: Clip) => (clip?.takeStack ?? clip?.midiTakeStack)?.takes.length ?? 0;
    const recorded = cur?.recording && !s.recording ? lastTrack?.clips.find((clip) =>
      takeCount(clip) > takeCount(prevClips.find((c) => c.id === clip.id))) : null;
    set({
      session: s,
      selectedTrackId: st.selectedTrackId && ids.has(st.selectedTrackId) ? st.selectedTrackId : s.tracks[0]?.id ?? null,
      selectedTrackIds: (() => {
        const kept = st.selectedTrackIds.filter((id) => ids.has(id));
        const primary = st.selectedTrackId && ids.has(st.selectedTrackId) ? st.selectedTrackId : s.tracks[0]?.id;
        return kept.length ? (primary && !kept.includes(primary) ? [...kept, primary] : kept) : primary ? [primary] : [];
      })(),
      selectedClipIds: st.selectedClipIds.filter((id) => hasClip(id)),
      editClipId: st.editClipId && (hasClip(st.editClipId) || sceneClips.has(st.editClipId)) ? st.editClipId : null,
      midiRecallTrackId: st.midiRecallTrackId && ids.has(st.midiRecallTrackId) ? st.midiRecallTrackId : null,
      trackVersionsId: st.trackVersionsId && ids.has(st.trackVersionsId) ? st.trackVersionsId : null,
      macroView: st.macroView && ids.has(st.macroView.trackId) ? st.macroView : null,
      modulatorView: st.modulatorView && ids.has(st.modulatorView.trackId) ? st.modulatorView : null,
      ...(s.scenePlayback ? { transport: { ...st.transport, scenePlayback: s.scenePlayback } } : {}),
      trackRenderAction: st.trackRenderAction && s.projectPath === cur?.projectPath && ids.has(st.trackRenderAction.trackId)
        ? st.trackRenderAction : null,
      ...(cur && s.projectPath !== cur.projectPath ? { presetTargetId: null, presetAction: null,
        songMapView: null, grooveView: null, midiToolsView: null, midiNoteSelection: null, logicalView: null, logicalPreview: null, midiRecallTrackId: null, trackVersionsId: null, macroView: null, modulatorView: null, modulation: {}, crossfadeIds: null,
        drumPatternId: null, patternEditId: null, drumTab: "patterns", warpPage: "anchors",
        midiImport: null, showMidiExport: false, mixExport: null,
        showStemExport: false, stemMarkerId: null, stemChainId: null } : {}),
      ...(recorded ? { dock: "takes", dockOpen: true, editClipId: recorded.id, selectedClipIds: [recorded.id] } : {}),
    });
  },
  selectTrack: (id) => set({ selectedTrackId: id, selectedTrackIds: id ? [id] : [] }),
  selectTracks: (ids, primary) => set((st) => {
    const unique = [...new Set(ids)];
    const focus = primary !== undefined ? primary : unique.includes(st.selectedTrackId ?? "") ? st.selectedTrackId : unique.at(-1) ?? null;
    return { selectedTrackIds: focus && !unique.includes(focus) ? [...unique, focus] : unique, selectedTrackId: focus };
  }),
  selectClips: (ids, editId) => set((st) => ({ selectedClipIds: ids, editClipId: editId === undefined ? st.editClipId : editId })),
  toast: (text, kind = "info") => {
    const id = Date.now() + Math.random();
    // The same message again (a repeated click, a retried command) restarts its timer instead of stacking a copy.
    set((st) => ({ toasts: [...st.toasts.filter((t) => t.text !== text || t.kind !== kind).slice(-3), { id, kind, text }] }));
    setTimeout(() => set((st) => ({ toasts: st.toasts.filter((t) => t.id !== id) })), kind === "error" ? 6000 : 3000);
  },
}));

/** Record / stop (R, the transport button). Like Logic, with no armed track the take goes to the selected audio or
 *  instrument track: the host arms it for this pass with its default input and disarms it afterwards. */
export function toggleRecording() {
  const st = useStore.getState();
  const s = st.session;
  if (!s) return;
  if (s.recording || s.tracks.some((t) => t.armed)) return void cmd("transport.record");
  const target = s.tracks.find((t) => t.id === st.selectedTrackId && (t.kind === "audio" || t.kind === "instrument"));
  if (!target) return st.toast("先选中一条音频轨或乐器轨（或点亮轨道上的 R），再按录音");
  if (target.frozen) return st.toast("先解冻这条轨道，再录音", "error");
  return void cmd("transport.record", { trackId: target.id });
}

/** Send a command through the shared engine command layer. Throws nothing; reports errors as toasts. */
export async function cmd<T = any>(method: string, params: Record<string, unknown> = {}, expectedRevision?: number): Promise<T | undefined> {
  return (await submitCommand<T>(method, params, expectedRevision))?.result;
}

function arrangementPlayback(session: Session | null, live: Transport): session is Session {
  if (!session || session.recording || live.recording || live.punchPhase && live.punchPhase !== "idle"
    || session.takePreview || session.midiTakePreview || session.chainPlayback || live.chainPlayback) return false;
  return ![session.scenePlayback, live.scenePlayback].some((scene) =>
    scene?.capture || scene?.overrides?.length || Object.keys(scene?.cells ?? {}).length);
}

async function submitCommand<T>(method: string, params: Record<string, unknown>, expectedRevision?: number): Promise<Response<T> | undefined> {
  try {
    const { session } = useStore.getState();
    const live = transportRef.current;
    const r = await backend.request<T>(method, params, expectedRevision);
    if (!r.ok) {
      useStore.getState().toast(translateError(r.error ?? "未知错误"), "error");
      return undefined;
    }
    if (!READ_ONLY.has(method)) await refreshSession();
    // A play click can follow a ruler click before the next 30 Hz transport event.
    if (method === "transport.seek" && typeof params.beat === "number" && !live.playing && transportRef.current === live
      && session?.projectPath === useStore.getState().session?.projectPath) {
      transportRef.current = { ...live, positionBeats: params.beat };
    }
    return r;
  } catch (e) {
    useStore.getState().toast(String(e), "error");
    return undefined;
  }
}

/** Main transport and Space share one pause preference. */
export async function togglePlayback() {
  const { session } = useStore.getState();
  if (!session || togglingPlayback) return;
  const live = transportRef.current;
  const arranging = arrangementPlayback(session, live);
  const rewind = arranging && live.playing && usePreferences.getState().returnToPlayStart
    && playbackStart?.projectPath === session.projectPath ? playbackStart.beat : undefined;
  togglingPlayback = true;
  try {
    const reply = await submitCommand("transport.toggle", {});
    const current = useStore.getState().session;
    if (!reply || !current || current.projectPath !== session.projectPath || current.revision !== reply.revision) return;
    const latest = transportRef.current;
    if (arranging && arrangementPlayback(current, latest) && latest.playing === live.playing) {
      // The command has completed. Reflect its play state while waiting for the next position tick.
      receiveTransport({ ...latest, playing: !live.playing });
    }
    if (rewind !== undefined && !transportRef.current.playing && arrangementPlayback(current, transportRef.current)) {
      if (await submitCommand("transport.seek", { beat: rewind }, reply.revision) && useStore.getState().follow)
        arrangerApi.revealBeat?.(rewind);
    }
  } finally {
    togglingPlayback = false;
  }
}

export function translateError(e: string): string {
  if (e === "no_midi_input") return "没有可用的 MIDI 输入：连接 MIDI 键盘后，在检查器里给这条乐器轨选择 MIDI 输入再录音";
  const map: [RegExp, string][] = [
    [/^Stop recording before range editing$/i, "请停止录音后再编辑范围"],
    [/^Range must have positive length$/i, "范围结束位置必须晚于开始位置"],
    [/^Range clipboard is empty$/i, "范围剪贴板为空"],
    [/^Not enough destination tracks for the range$/i, "目标轨道数量不足"],
    [/^Destination track has no matching automation parameter/i, "目标轨道上没有对应的自动化参数"],
    [/^Clip gain point beats must be unique$/i, "片段增益点的拍位不能重复"],
    [/^unsaved_changes$/, "工程有未保存的改动"],
    [/^Project manifest is missing$/i, "找不到工程清单"],
    [/^Cannot move an open or trashed project$/i, "请先关闭工程，再移动或删除"],
    [/^Destination folder must be empty$/i, "请选择空目录"],
    [/^Unsafe or duplicate archive entry$/i, "归档包含不安全或重复的路径"],
    [/^SHA-256 mismatch/i, "归档校验失败"],
    [/Factory preset cannot be overwritten/i, "内置预设不能覆盖，请换个名字"],
    [/pitches must be/i, "试听的音高无效"],
    [/Choose an instrument track to audition harmony/i, "选一条乐器轨来试听和弦"],
    [/Choose a folder outside Windows and Program Files/i, "请选择系统文件夹以外的位置保存"],
    [/Choose a project or personal document folder/i, "请保存到工程文件夹、文档、桌面或音乐文件夹"],
    [/Another file dialog is open/i, "已经有一个保存窗口打开了"],
    [/Cannot (write|publish) text export/i, "无法写入文件，请检查权限或换个位置"],
    [/Factory preset cannot be deleted/i, "内置预设不能删除"],
    [/Maximum of 200 user logical presets/i, "我的预设最多 200 个"],
    [/^Logical preset not found/i, "这个预设已不存在，请刷新"],
    [/^transpose must be between -24 and 24 semitones/i, "转调范围是 −24 到 +24 半音"],
    [/^pan must be between -1 and 1/i, "声像范围是左 100 到右 100"],
    [/^channels must be stereo, left, right, mono or swap/i, "声道只能是立体声、仅左、仅右、单声道或交换"],
    [/^This audio file is mono/i, "这是单声道音频，不能选择声道"],
    [/^Cannot normalize a silent clip/i, "这个片段是静音的，无法标准化"],
    [/^targetDb must be between -24 and 0/i, "标准化目标需在 −24 到 0 dB 之间"],
    [/Chord pads need an instrument track/i, "和弦板只能用在乐器轨上"],
    [/Unfreeze the track before editing chord pads/i, "先解冻轨道，再编辑和弦板"],
    [/Unfreeze the track before triggering chord pads/i, "先解冻轨道，再弹奏和弦板"],
    [/between 1 and 16 pads/i, "和弦板要有 1 到 16 格"],
    [/Trigger range must end at or below MIDI note 127/i, "触发键超出了 MIDI 音域，请把起点调低"],
    [/^Pad index out of range/i, "没有这一格和弦"],
    [/already has 8 modulators/i, "每条轨道最多 8 个调制器"],
    [/up to 32 modulator targets/i, "每个调制器最多连接 32 个目标"],
    [/controlled by a track macro; modulate that macro/i, "这个参数由宏控制，请调制对应的宏"],
    [/^Duplicate modulator target/i, "这个参数已经是目标了"],
    [/^Track modulator not found/i, "这个调制器已不存在，请刷新"],
    [/^Target (device|plugin parameter|track macro) not found/i, "目标设备或参数已不存在，请刷新"],
    [/^Unfreeze the track before editing modulators/i, "请先解冻轨道，再编辑调制器"],
    [/^Stop recording before editing modulators/i, "录音中不能编辑调制器"],
    [/^Use an empty source string for the current track/i, "跟随本轨道时请选“本轨道”"],
    [/^Envelope source track not found/i, "侧链源轨道已不存在，请换一条"],
    [/^Envelope source must be an audio-producing track/i, "侧链源必须是能发声的轨道"],
    [/sidechain.*(loop|cycle)|feedback loop/i, "这个侧链会形成回路，请换一条源轨道"],
    [/^Load this preset on a track without modulators/i, "这个预设带调制器，请加载到还没有调制器的轨道"],
    [/^Modulator name must be/i, "名称需要 1–80 个字符，且只能一行"],
    [/^(LFO|Envelope|Step modulator|Target) [\w ]+ must be between/i, "数值超出允许范围"],
    [/Preset name must be 1 to 60 characters/i, "预设名称须为 1–60 个字符且不换行"],
    [/(inScale|toScale) requires an active project or clip scale/i, "片段的调式是「无音阶」，请先在调式设置里选一个调"],
    [/value must be <= value2/i, "下限不能大于上限"],
    [/" out of range \(/i, "数值超出允许范围"],
    [/Choose 1\.\.128 MIDI clips/i, "一次最多处理 128 个 MIDI 片段"],
    [/MIDI clip exceeds 200000 events/i, "片段事件超过 200000 个，请减少叠加副本"],
    [/Stop recording before editing MIDI tools/i, "录音中不能用 MIDI 工具改写音符"],
    [/^Stop recording before editing MIDI expression/i, "请停止录音后再编辑 MIDI 控制器或逐音表情"],
    [/^Invalid MIDI controller lane/i, "MIDI 控制器类型无效"],
    [/^MIDI note index is outside the clip/i, "这个音符已不在片段中，请刷新后再试"],
    [/^Only the lower MPE zone is supported/i, "当前支持 MPE 下区"],
    [/^Dither requires 16-bit WAV or AIFF/i, "抖动设置适用于 16 位 WAV 或 AIFF"],
    [/^MP3 supports 44100 or 48000 Hz/i, "MP3 导出采样率可选 44.1 或 48 kHz"],
    [/^Cannot normalize audio below the loudness gate/i, "音频低于响度门限或短于 400 毫秒，无法标准化"],
    [/^Could not meet both the loudness target and the true-peak ceiling/i, "本次导出无法同时达到目标响度和真峰值上限"],
    [/^MIDI clip required/i, "这里只能处理 MIDI 片段"],
    [/Stop recording before adding or removing cues/i, "录音中不能新建或删除耳返"],
    [/Project cue limit reached/i, "最多 4 个耳返"],
    [/Stop recording before changing cue output routing/i, "录音中不能改耳返的输出声道"],
    [/Stop recording before removing cue sends/i, "录音中不能移除耳返发送"],
    [/Stop recording before copying main mix to cue/i, "录音中不能从主混音复制"],
    [/Stop recording before enabling or disabling tracks/i, "录音中不能禁用或启用轨道"],
    [/Cue output cannot use main output channels/i, "1/2 是主输出，耳返请选 3/4 或更后面的声道"],
    [/Selected cue output channels are not available/i, "当前声卡没有这对输出声道"],
    [/Cue output channels conflict with another cue/i, "这对声道已经被另一个耳返占用"],
    [/Cue name must be 1 to 100 characters/i, "耳返名称须为 1–100 个字符且不换行"],
    [/VCA tracks cannot send to cues/i, "VCA 轨没有声音，请在成员轨上设置耳返发送"],
    [/Organizational folders have no audio to send to cues/i, "纯组织型文件夹没有声音，不能送进耳返"],
    [/VCA tracks cannot be disabled/i, "VCA 轨不能禁用"],
    [/^Cue not found/i, "耳返已不存在，请刷新"],
    [/Select a scanned ARA2-capable VST3 plugin/i, "请先扫描支持 ARA 2 的 VST3 插件"],
    [/ARA plugin could not bind/i, "ARA 插件未能绑定，请检查插件可用性、授权和 ARA 模式"],
    [/Finish and bounce cached vocal pitch edits before enabling ARA/i, "请先完成并固化人声音高编辑，再启用 ARA"],
    [/Bounce existing clip time\/pitch processing before enabling ARA/i, "请先固化已有的片段时间或音高变换，再启用 ARA"],
    [/Stop recording before changing ARA/i, "停止录音后可以更改 ARA"],
    [/Pitch source.*changed/i, "原始音频已变化，请重新检测音符"],
    [/Pitch time targets overlap/i, "音符时间与其他音符重叠，请调整目标范围"],
    [/Pitch time target is outside/i, "音符时间超出原始音频范围"],
    [/Pitch time ratio must be/i, "音符伸缩比例须为 0.25–4 倍"],
    [/Pitch blob not found/i, "所选音符已变化，请重新选择"],
    [/Merge requires adjacent pitch blobs/i, "请选择相邻音符进行粘合"],
    [/Split needs 20 ms/i, "切分位置两侧各需保留至少 20 毫秒"],
    [/Render existing clip transformations before pitch editing/i, "请先固化已有的片段变换，再编辑人声音高"],
    [/Stop playback before changing the articulation map/i, "停止播放后可以编辑奏法映射"],
    [/Stop recording before editing articulation markers/i, "停止录音后可以编辑奏法标记"],
    [/Articulation is not in this track's map/i, "找不到这条轨道上的奏法"],
    [/Articulation names must be unique/i, "奏法名称须各不相同，长度为 1 到 64 个字符"],
    [/Stop playback before changing macro mappings/i, "停止播放后可以编辑宏映射"],
    [/Stop recording before editing macros/i, "停止录音后可以调整宏控"],
    [/Unfreeze the track before editing macros/i, "解冻轨道后可以调整宏控"],
    [/A track macro already has this name|A macro variation already has this name/i, "这个名称已经在使用"],
    [/This parameter is controlled by a track macro|This parameter already has a controller mapping/i, "这个参数已由旋钮控制"],
    [/Load this preset on a track without macros/i, "请选择新轨或一条没有宏控的轨道"],
    [/Stop recording before changing track versions/i, "请先停止录音，再编辑轨道版本"],
    [/A track version already has this name/i, "这条轨已使用这个版本名"],
    [/Track version not found|Clip not found in this track version/i, "找不到该版本或片段"],
    [/Keep at least one track version/i, "每条轨至少保留一个版本"],
    [/Track version clip exceeds project time limits/i, "此版本的片段超出工程时间范围"],
    [/This track already has 32 versions/i, "这条轨已达到 32 个版本"],
    [/MIDI (performance expired|recall preview expired)/i, "回溯预览已过期，请刷新演奏"],
    [/MIDI recall placement exceeds/i, "回溯片段超出工程时间范围"],
    [/Stop recording before recovering MIDI/i, "请先停止录音，再写入回溯演奏"],
    [/Audio source changed.*transient/i, "源文件已变更，请重新检测起音"],
    [/Leave at least 1 ms/i, "切片与相邻切点或片段边缘之间至少需要 1 ms"],
    [/Choose fewer transients|Choose 1 to 256 transient/i, "请选择更少的起音，Warp 锚点最多 256 个"],
    [/Trim the clip to its source/i, "请把片段边缘裁到有效音频范围内，再做起音对齐"],
    [/The clip edge is too close/i, "裁剪边缘离已有 Warp 锚点太近"],
    [/Choose transients inside/i, "请选择片段内的起音"],
    [/The selected transients already/i, "这些起音已有 Warp 锚点"],
    [/Stop recording before editing transients/i, "请先停止录音"],
    [/Stop playback before rendering drum slices/i, "请先停止播放，再生成鼓垫"],
    [/Choose a mono or stereo clip for drum slices/i, "请选择单声道或立体声音频片段"],
    [/Use up to 32 pads.*cut points/i, "最多生成 32 个鼓垫，请选择不超过 31 个切点"],
    [/The pad range must end/i, "最后一个鼓垫须在 MIDI 音符 127 以内，请调低起始音符"],
    [/Choose a clip between.*slice MIDI/i, "生成 MIDI 需要长度为 1/16 至 4096 拍的片段"],
    [/Leave more space between slice MIDI/i, "切点间距太小，请减少切点"],
    [/Each drum pad can hold up to 30 seconds/i, "每个鼓垫最多 30 秒，请增加切点或裁短片段"],
    [/Drum rack sample memory limit/i, "采样总长度超出鼓组容量，请裁短片段"],
    [/Project changed during the slice render/i, "生成期间工程已改动，请重新预览"],
    [/Wait for slice rendering/i, "请等鼓垫生成完成，再复制工程"],
    [/Groove template not found/i, "找不到这个律动模板"],
    [/Use a groove name/i, "请输入 1 至 100 个字符的模板名称"],
    [/A groove with this name/i, "已有同名律动，请换个名字"],
    [/No source hits fall/i, "律动周期内没有可用的音符或起音"],
    [/Choose a non-looped MIDI clip for groove/i, "请选用展开的 MIDI 片段"],
    [/Use up to 64 groove templates/i, "每个工程可保存 64 个律动模板"],
    [/Choose 1 to 32 MIDI clips/i, "一次可应用到 1 至 32 个 MIDI 片段"],
    [/Choose up to 10000 MIDI notes/i, "一次最多调整 10000 个音符"],
    [/Stop recording before editing grooves/i, "请停止录音后编辑律动"],
    [/No (MIDI notes|audio onsets) would change with this groove/i, "当前设置下没有可移动的音符或起音"],
    [/Stop playback before (changing or auditioning drum pads|editing drum patterns)/i, "请停止播放后编辑鼓组"],
    [/Pattern placement would overlap|longer pattern would overlap/i, "所选位置已有片段，请换一个空白区间"],
    [/Choose an empty scene cell/i, "这个场景位置已有片段，请选一个空单元"],
    [/Detach the drum pattern before editing/i, "请先解除节奏引用，再编辑 MIDI 音符"],
    [/Unfreeze tracks that use this pattern/i, "请先解冻使用这个节奏的轨道"],
    [/Remove steps beyond the new lane length/i, "请先移除新长度以外的步进"],
    [/Choose a mono or stereo drum sample/i, "请选择 30 秒以内的单声道或立体声采样"],
    [/Stop playback before editing harmony/i, "停止播放后可以编辑或试听和弦"],
    [/Harmony chords cannot overlap/i, "同一时段只能有一个和弦，请调整起止位置"],
    [/Harmony part would overlap/i, "这条轨道在所选区间已有片段，请改用空白乐器轨或范围"],
    [/Detach the harmony part before editing/i, "请先解除和弦联动，再编辑这个 MIDI 片段的音符"],
    [/No harmony notes fall|No chord at the stamp position/i, "这个位置还没有和弦"],
    [/Unfreeze the harmony part/i, "请先解冻联动的和弦轨道"],
    [/Chord voicing falls outside/i, "所选八度无法容纳这个和弦，试试中间的音区"],
    [/Stop playback before editing a scene|Stop playback before editing the scene/i, "停止播放后可以编辑场景"],
    [/Stop input recording and turn off the timeline loop/i, "停止轨道录音并关闭编曲循环后，可以捕捉场景"],
    [/Scene capture would overlap/i, "写入位置与原编曲有重叠，请选择追加或移动播放头"],
    [/Scene capture contains no played clips/i, "没有捕捉到已播放的场景片段"],
    [/Finish scene capture before changing/i, "请先结束场景捕捉"],
    [/Write or discard the .*scene capture/i, "请先写入编曲或丢弃本次捕捉"],
    [/Bounce the .*audio.* before adding/i, "请先把录次合成或处理过的音频转成单个音频片段"],
    [/Scene audio source is unavailable/i, "场景的音频源文件不可用"],
    [/Scene clip is too short for the current audio buffer/i, "这个片段短于当前音频缓冲区，请用较长的片段或调小缓冲区"],
    [/Plugin unavailable/i, "插件不可用，请先扫描"],
    [/Missing preset plugins; scan first:\s*(.*)/i, "请先安装并扫描预设所需的插件：" + (e.match(/scan first:\s*(.*)/i)?.[1] ?? "")],
    [/Preset belongs to a different plugin/i, "这个预设属于另一款插件"],
    [/Preset not found/i, "找不到这个预设"],
    [/Invalid preset (file|metadata|device|ID|sound|parameter)/i, "这个预设文件无法读取"],
    [/Stop recording before changing presets/i, "请先停止录音，再保存或载入预设"],
    [/Wait until the plugin is ready/i, "请等插件加载完成，再保存或载入预设"],
    [/Load this track preset on a new track/i, "请载入到新轨道，以保留当前音源的多输出连接"],
    [/Choose a track of the same type/i, "请选择与预设类型相同的轨道"],
    [/Plugin is still loading/i, "插件正在加载，请稍后打开"],
    [/Could not open the plugin window/i, "插件窗口未打开，请关闭其他弹窗后重试"],
    [/Stop recording before changing plugin isolation mode/i, "请先停止录音，再更改插件运行方式"],
    [/Could not reload isolated plugin/i, "无法重新载入插件，请稍后重试"],
    [/Isolation is available for external VST3 plugins only|Per-instance isolation currently supports VST3 plugins/i, "此插件暂不支持独立进程运行"],
    [/This plugin is running in the main process/i, "请先选择在独立进程运行，再重新载入插件"],
    [/Fades cannot overlap/i, "淡入和淡出的总长度不能超过片段"],
    [/Fade handle must stay inside/i, "淡变手柄须在片段内"],
    [/Choose two audio clips on the same track/i, "请选择同一轨道上的两个音频片段"],
    [/Crossfade needs two consecutive clips/i, "请选择前后相接的两个片段，片段不能完全包含在另一段内"],
    [/Bring the two clips together/i, "请把两个片段移到相接或重叠的位置"],
    [/A third audio clip covers/i, "接缝处还有第三个音频片段，请先调整它的位置"],
    [/Crossfade would overlap another clip or fade/i, "这个范围会碰到另一段音频或已有淡变，请缩短长度"],
    [/The clips need more unused source audio/i, "接缝没有足够的源音频余量，请先手动调整片段边缘"],
    [/This length requires trimming a processed clip edge/i, "这个长度需要裁切受处理的片段边缘，请改用现有重叠长度"],
    [/Replace the speed fade/i, "请先移除接缝处的速度淡变"],
    [/Stop recording before editing a crossfade/i, "请先停止录音"],
    [/Out of range: fade/i, "淡变长度必须在片段时长内"],
    [/feedback loop/i, "这条路由会形成反馈回路，请选择其他目标"],
    [/Stop recording before changing routing/i, "请先停止录音，再更改混音路由"],
    [/Stop recording before recoloring tracks/i, "请先停止录音，再为轨道配色"],
    [/plugin and send slots are full/i, "这条通道的插件和发送插槽已满"],
    [/Track not found/i, "找不到这条轨道"],
    [/This route would create a feedback loop/i, "这条路由会形成反馈回路，请选择其他来源或输出"],
    [/does not have a supported sidechain input/i, "此效果器没有可用的外部侧链输入"],
    [/ready instrument with additional|Instrument output is unavailable/i, "此音源没有可用的额外输出，请检查插件的输出设置"],
    [/clip not found/i, "找不到这个片段"],
    [/Cycle recording requires/i, "循环录音的区间至少要有 2 秒"],
    [/Punch range must be at least 20 milliseconds/i, "补录区间至少需要 20 毫秒"],
    [/Punch range exceeds the project/i, "补录区间超出了工程时长上限"],
    [/Punch recording uses audio inputs/i, "补录适用于音频轨。请先关闭乐器轨的录音准备 R。"],
    [/^No armed tracks/i, "没有轨道处于录音准备：选中一条音频轨或乐器轨再按录音，或点亮轨道上的 R"],
    [/has no available audio input device/i, "这条轨道没有可用的音频输入：在检查器里选择输入，或在音频设置里打开输入设备"],
    [/^Could not start (recording|count-in recording|punch recording)/i, "无法开始录音：检查轨道的输入是否可用，以及音频设置里的输入设备"],
    [/^Cannot change track inputs while recording/i, "录音中不能更换轨道输入，请先停止录音"],
    [/^Input device not found or unavailable/i, "找不到这个输入设备：声卡可能已断开，请在音频设置里重新选择"],
    [/^Audio tracks require an audio input/i, "音频轨需要选择音频输入（麦克风 / 声卡通道）"],
    [/^Instrument tracks require a MIDI input/i, "乐器轨需要选择 MIDI 输入（键盘）"],
    [/^Turn off looping to start punch recording/i, "区间补录和循环录音不能同时使用：请先关闭循环"],
    [/^Punch recording requires the audio input's keep existing clips mode/i, "区间补录需要保留原有片段的录音方式，请在录音设置里检查"],
    [/^Assign this track's input before arming it during recording/i, "录音中要加入新轨道，请先给它选择输入"],
    [/^Cannot record: no audio device is available/i, "无法录音：没有可用的音频设备，请先在音频设置里选择声卡"],
    [/^Audio cycle recording requires a loop of at least 2 seconds/i, "循环录音的循环区间至少要 2 秒"],
    [/^The MIDI cycle is too short/i, "MIDI 循环区间太短，至少要比音频缓冲长"],
    [/^Stop recording before changing the recording settings/i, "请先停止录音，再修改录音设置"],
    [/Stop recording before (changing the loop|changing the punch|changing armed tracks|changing the time signature|moving the playhead|editing takes|changing the tempo|deleting an armed track)/i, "请先停止录音"],
    [/Selection extends beyond this take/i, "这遍录音没有覆盖所选范围"],
    [/Choose a range inside the visible clip/i, "请选择片段内有录音的范围"],
    [/The selected take's audio file is missing|Take audio is unavailable/i, "找不到这遍录音的音频文件"],
    [/Stop playback before previewing a take/i, "先暂停播放，就能单独试听录次"],
    [/Stop playback before auditioning a MIDI take/i, "先暂停播放，再试听 MIDI 录次"],
    [/Make the MIDI clip and its track audible/i, "请检查片段和轨道的静音，以及其他轨道的独奏"],
    [/MIDI cycle is too short/i, "循环区间太短，请把两端拉开一些"],
    [/No audio output device for take preview/i, "没有可用的音频输出设备"],
    [/Choose an unwarped audio clip/i, "请选一段未经时间拉伸的音频来添加录次"],
    [/Unfreeze tracks before changing the tempo/i, "请先解冻轨道，再调整工程速度"],
    [/Unfreeze the shared instrument before changing its tracks/i, "这些输出轨和音源一起冻结了，请先解冻音源轨"],
    [/Freeze from the primary instrument track/i, "多输出音源请在音源所在的主轨上冻结，已启用的输出轨会一起冻结"],
    [/This track is already frozen/i, "这条轨道已经冻结了"],
    [/Native plugin rejected the remote bus layout|Invalid remote (bus|channel)|Cannot expose native remote bus|Duplicate remote channel type/i, "插件不接受这种输入输出布局，已保持原来的设置"],
    [/remote bus count limit|exceeds 256 remote audio channels/i, "插件的输入输出通道太多，无法在独立进程中运行，请改回主进程"],
    [/Cannot change buses on an unavailable remote plugin/i, "插件当前不可用，请先重新载入再修改路由"],
    [/Could not (start track render worker|create the rendered audio track|insert the rendered audio clip)/i, "渲染没有完成，工程没有改动，请重试"],
    [/Unfreeze the track/i, "请先解冻这条轨道"],
    [/Stop playback before freezing/i, "请先停止播放，再冻结轨道"],
    [/Stop recording before (unfreezing|rendering a track)/i, "请先停止录音"],
    [/Disarm the track/i, "请先关闭这条轨道的录音准备 R"],
    [/Freeze is unavailable for multi-output/i, "请将多输出通道分别转为音频"],
    [/Project changed during the track render/i, "渲染期间工程已改动，请重新开始"],
    [/Wait for the track freeze/i, "请等冻结完成，再操作插件"],
    [/Another scan or render/i, "已有扫描或导出任务在运行"],
    [/Stop recording before exporting stems/i, "请先停止录音，再导出分轨"],
    [/Not enough free space/i, "磁盘剩余空间不足，无法导出这些文件"],
    [/Stem export duration/i, "分轨导出时长须在 0.1 秒至 30 分钟之间"],
    [/Export tails are available/i, "导出范围到达最后一个片段末尾时才可追加尾音"],
    [/Stop recording before changing the song map/i, "请先停止录音，再编辑歌曲结构或跳转"],
    [/Stop recording before changing the tempo/i, "请先停止录音，再编辑速度图"],
    [/Unfreeze tracks before changing the tempo/i, "请先解冻轨道，再编辑速度图"],
    [/Tempo points must be at least/i, "相邻速度点之间至少要间隔一个 MIDI 刻度"],
    [/A tempo point already exists/i, "这个位置已有速度点"],
    [/Keep the opening tempo|Choose a tempo point after/i, "第一个速度点须保留在工程开头"],
    [/Tempo map exceeds/i, "这次变速会超出工程的时长上限"],
    [/Stop playback and recording before rearranging/i, "先停止播放和录音，再重排段落"],
    [/Unfreeze tracks before rearranging/i, "先解冻轨道，再重排段落"],
    [/Choose an insertion position outside/i, "选择段落范围之外的位置"],
    [/A section cut is too close to a tempo point/i, "切口距速度点不足一个 MIDI 刻度，请调整插入位置或段落边界"],
    [/A section cut is too close to a time signature/i, "切口距换拍点不足一个 MIDI 刻度，请调整插入位置或段落边界"],
    [/A section cut is too close to a clip edge/i, "切口离片段边缘太近，请调整插入位置或段落边界"],
    [/A section cut crosses a curved automation/i, "切口落在旧式曲线自动化中，请在自动化点处切分"],
    [/A section cut crosses a legacy tempo curve|would change the duration of a tempo curve/i, "这个切口会改变旧式速度曲线，请换一个切点"],
    [/A section cut crosses a clip speed fade/i, "切口落在音频变速淡变中，请调整切点"],
    [/Playback order not found/i, "找不到这个播放顺序"],
    [/Playback order name already exists/i, "这个方案名称已被使用"],
    [/Stop playback and recording before auditioning/i, "先停止工程播放或录音，再试听方案"],
    [/Playback order entries need a range/i, "播放顺序需要有起点和终点的范围段落"],
    [/Unfreeze tracks before saving a playback order/i, "请先解冻轨道，再另存为可编辑工程"],
    [/Playback order destination must be empty|destination is no longer empty/i, "请选择空文件夹来存放方案工程"],
    [/Warp needs an individual audio clip/i, "Warp 适用于单个音频片段。录次合成可先转为音频轨"],
    [/Warp needs a forward audio clip/i, "这个片段已有倒放、循环或变速变调处理"],
    [/Stop recording before changing Warp/i, "请先停止录音，再编辑 Warp"],
    [/Unfreeze the track to edit Warp/i, "请先解冻轨道，再编辑 Warp"],
    [/Audio source is unavailable/i, "找不到原始音频"],
    [/Warp anchors must advance/i, "锚点须按原始时间和目标拍的顺序排列"],
    [/Warp segment tempo must be/i, "相邻锚点之间的源速度须在 10–600 BPM 内"],
    [/Warp.*project time limits/i, "调整后的片段超出工程时长范围"],
    [/Section edit would exceed/i, "重排后的标记或时间点超过工程上限"],
    [/Section edit exceeds/i, "重排后会超出工程时长上限"],
    [/Project changed; read state again/i, "工程已改动，请核对刷新后的预览"],
    [/No later marker/i, "后面没有标记了"],
    [/No earlier marker/i, "前面没有标记了"],
    [/Marker end must be after/i, "段落的终点须晚于起点"],
    [/Time signature changes must be/i, "两次拍号变化之间至少要间隔一个 MIDI 刻度"],
    [/Choose an unused position/i, "请选择没有拍号标记的位置，起始拍号须保留在开头"],
    [/Player clip would overlap/i, "当前小节已有片段重叠，请移动播放头到空白小节再新建演奏员"],
    [/Stop recording before editing a? ?players?/i, "请先停止录音，再编辑 AI 演奏员"],
    [/Choose an ordinary non-looped MIDI clip/i, "请选择未循环的普通 MIDI 片段"],
    [/Player requires an instrument track|Choose an instrument track/i, "请选择乐器轨"],
    [/Unknown method/i, "引擎还不支持这个操作：" + e.replace(/.*Unknown method:\s*/i, "")],
  ];
  for (const [re, zh] of map) if (re.test(e)) return zh;
  return e;
}

export function findSceneCell(session: Session | null, clipId: string | null) {
  if (!clipId) return undefined;
  for (const row of session?.scenes ?? []) {
    const cell = row.cells.find(({ clip }) => clip.id === clipId);
    if (cell) return cell;
  }
}

export function openDrums(trackId?: string, clip?: { id: string; drumPatternId?: string }, scene = false) {
  useStore.setState({
    dock: "drums", dockOpen: true, drumTab: clip?.drumPatternId ? "patterns" : "pads",
    ...(trackId ? { selectedTrackId: trackId } : {}),
    ...(clip ? { editClipId: clip.id, selectedClipIds: scene ? [] : [clip.id], drumPatternId: clip.drumPatternId ?? null } : {}),
  });
}

/** Opens the Pattern dock on a cross-track pattern (or the library when none is given). */
export function openPattern(patternId?: string | null) {
  useStore.setState({ dock: "patterns", dockOpen: true, ...(patternId !== undefined ? { patternEditId: patternId } : {}) });
}

// Wire engine events into the store.
let meters: Meters = { master: [0, 0], tracks: {} };
export const getMeters = () => meters;

// One recovery request at a time. Late full replies are rejected by stream revision.
let refreshing: Promise<void> | undefined;
let recoveryNeeded = false;
export function refreshSession(force = false): Promise<void> {
  recoveryNeeded ||= force;
  if (refreshing) return refreshing;
  refreshing = (async () => {
    do {
      const full = recoveryNeeded; recoveryNeeded = false;
      if (!backend.native) {
        const r = await backend.request<Session>("session.get");
        if (r.ok && r.result) useStore.getState().applySession(r.result);
        return;
      }
      const r = await backend.request<SyncReply>("session.sync", { baseRevision: full ? -1 : useStore.getState().session?.syncRevision ?? -1 });
      if (!r.ok || !r.result) throw new Error(r.error ?? "Session synchronization failed");
      if (r.result.kind === "full") useStore.getState().applySession(r.result.state);
      else if (r.result.kind === "patch") receivePatch(r.result.state);
    } while (recoveryNeeded);
  })().finally(() => { refreshing = undefined; });
  return refreshing;
}
function receivePatch(patch: StatePatch) {
  const current = useStore.getState().session;
  const next = current && applyPatch(current, patch);
  if (!next) { void refreshSession(true).catch((e) => useStore.getState().toast(String(e), "error")); return; }
  if (next !== current) useStore.getState().applySession(next);
}
backend.on("afm_state", (s) => useStore.getState().applySession(s));
backend.on("afm_state_patch", receivePatch);
function receiveTransport(t: Transport) {
  const { transport: cur, session } = useStore.getState();
  const previous = transportRef.current;
  if (!t.playing || t.recording) playbackStart = undefined;
  else if (!previous.playing && arrangementPlayback(session, t)) {
    const { loop } = session;
    const from = previous.positionBeats;
    const beat = loop.enabled && (from < loop.startBeat || from >= loop.endBeat) ? loop.startBeat : from;
    playbackStart = { projectPath: session.projectPath, beat };
  }
  // Canvases use the live position. React gets only coarse transport changes.
  transportRef.current = t;
  const crossedSignature = session?.timeSignatureMap?.some((signature) =>
    (cur.positionBeats >= signature.beat) !== (t.positionBeats >= signature.beat));
  const chainChanged = cur.chainPlayback?.chainId !== t.chainPlayback?.chainId
    || cur.chainPlayback?.occurrence !== t.chainPlayback?.occurrence
    || Math.floor((cur.chainPlayback?.positionSeconds ?? -1) * 5) !== Math.floor((t.chainPlayback?.positionSeconds ?? -1) * 5);
  const before = cur.scenePlayback, after = t.scenePlayback;
  const sceneChanged = before?.capture?.state !== after?.capture?.state
    || before?.capture?.clipCount !== after?.capture?.clipCount
    || before?.overrides.join(",") !== after?.overrides.join(",")
    || Object.keys(before?.cells ?? {}).length !== Object.keys(after?.cells ?? {}).length
    || Object.entries(after?.cells ?? {}).some(([id, cell]) => before?.cells[id]?.queued !== cell.queued
      || before?.cells[id]?.playing !== cell.playing);
  const countInChanged = cur.countIn?.bars !== t.countIn?.bars || cur.countIn?.active !== t.countIn?.active
    || cur.countIn?.remainingBeats !== t.countIn?.remainingBeats || cur.countIn?.currentBeat !== t.countIn?.currentBeat;
  if (cur.playing !== t.playing || cur.recording !== t.recording || chainChanged || sceneChanged || cur.punchPhase !== t.punchPhase || Math.round(cur.bpm * 10) !== Math.round(t.bpm * 10) || crossedSignature
      || countInChanged || Math.floor(cur.positionBeats * 4) !== Math.floor(t.positionBeats * 4))
    useStore.setState({ transport: t });
}
backend.on("afm_transport", (t) => {
  receiveTransport(t);

});
backend.on("afm_meters", (m) => { meters = m; feedLiveTake(m, transportRef.current.positionBeats); });
backend.on("afm_activity", (a) => useStore.setState((st) => ({ activity: [a, ...st.activity].slice(0, 200) })));

export const transportRef: { current: Transport } = { current: useStore.getState().transport };

void refreshSession(true).catch((e) => useStore.getState().toast(String(e), "error"));

/** Imperative hooks the arranger registers (used by global shortcuts / menus). */
export const arrangerApi: { zoomToFit?: () => void; zoomH?: (f: number) => void; zoomV?: (f: number) => void; revealBeat?: (beat: number) => void } = {};
if (!backend.native) (window as any).__afm = { backend, useStore };

// Code that focuses a track by setting selectedTrackId directly also collapses
// the multi-selection to that track, so the two never disagree.
useStore.subscribe((state, previous) => {
  if (state.selectedTrackId !== previous.selectedTrackId && state.selectedTrackId
    && !state.selectedTrackIds.includes(state.selectedTrackId)) useStore.setState({ selectedTrackIds: [state.selectedTrackId] });
});

/** Tracks a header/strip button should act on: the whole selection when the clicked track is part of it. */
export function selectionFor(trackId: string) {
  const ids = useStore.getState().selectedTrackIds;
  return ids.length > 1 && ids.includes(trackId) ? ids : [trackId];
}
