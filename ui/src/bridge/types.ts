// Mirrors docs/bridge-protocol.md §3. All positions are quarter-note beats.

export interface MidiPoint { beat: number; value: number }
export type MidiControllerLane = `cc${number}` | "pitchbend" | "chanpressure" | "program";
export type MidiNoteExpression = Partial<Record<"pitchbend" | "pressure" | "timbre", MidiPoint[]>>;
export interface TrackMpe { enabled: boolean; zone: "lower"; pitchBendRange: number }

export interface ExportLoudness { mode: "normalize"; targetLufs: number; truePeakDb: number }
export interface AudioExportOptions {
  format?: "wav" | "aiff" | "flac" | "ogg" | "mp3";
  sampleRate?: 44100 | 48000 | 96000;
  bitDepth?: 16 | 24 | 32;
  dither?: "none" | "tpdf" | "shaped";
  quality?: number;
  bitrateKbps?: 128 | 160 | 192 | 224 | 256 | 320;
  loudness?: ExportLoudness;
}
export interface LoudnessLevels { integratedLufs: number; lra: number; truePeakDb: number }
export interface ExportLoudnessReport {
  before: LoudnessLevels;
  after: LoudnessLevels;
  appliedGainDb: number;
  targetLufs?: number;
  truePeakLimitDb?: number;
  errorLu?: number;
}

export interface Note {
  expression?: MidiNoteExpression;
  noteId?: string;
  originalTiming?: { startBeat: number; lengthBeats: number };
  muted?: boolean;
  pitch: number;
  startBeat: number;
  lengthBeats: number;
  velocity: number;
  startsBeforeClip?: boolean;
  chance?: number;
  velocityRange?: number;
}

export type ArticulationKind = "key" | "cc" | "program";
export interface ArticulationSlot {
  id: number;
  name: string;
  kind: ArticulationKind;
  channel: number;
  number: number;
  value: number;
}

export interface Clip {
  controllers?: Partial<Record<MidiControllerLane, MidiPoint[]>>;
  seed?: number;
  player?: PlayerSettings;
  scale?: MidiScale & { inherited: boolean };
  referenceNotes?: Note[];
  sourceNotes?: Note[];
  loopStartBeat?: number;
  loopLengthBeats?: number;
  version?: number;
  harmonyPart?: HarmonyPart;
  drumPatternId?: string;
  patternId?: string;
  patternInstanceId?: string;
  id: string;
  type: "midi" | "audio";
  name: string;
  color?: string;
  startBeat: number;
  lengthBeats: number;
  offsetBeats: number;
  startSeconds?: number;
  lengthSeconds?: number;
  muted: boolean;
  notes?: Note[];
  articulations?: { initialId: number; changes: { beat: number; id: number }[]; truncated: boolean };
  file?: string;
  transpose?: number;
  reversed?: boolean;
  polarityInverted?: boolean;
  channels?: "stereo" | "left" | "right" | "mono" | "swap";
  pan?: number;
  sourceChannels?: 1 | 2;
  gainDb?: number;
  gainEnvelope?: ClipGainPoint[];
  fadeInMs?: number;
  fadeOutMs?: number;
  fadeInEndBeat?: number;
  fadeOutStartBeat?: number;
  fadeInCurve?: FadeCurve;
  fadeOutCurve?: FadeCurve;
  fadeInRange?: { startBeat: number; endBeat: number };
  fadeOutRange?: { startBeat: number; endBeat: number };
  fadeInEditable?: false;
  fadeOutEditable?: false;
  looped?: boolean;
  midiChannel?: number;
  takeStack?: TakeStack;
  midiTakeStack?: MidiTakeStack;
  warp?: { version: string; anchorCount: number };
  sampleEdits?: SampleEdit[];
  sampleEditor?: SampleEditorInfo;
  smartTempo?: TempoCurve;
}

export type SampleEditOp = "gain" | "normalize" | "fade_in" | "fade_out" | "silence" | "reverse" | "invert"
  | "dc_remove" | "delete" | "crop" | "insert_silence" | "paste" | "pitch_shift" | "time_stretch" | "plugin";
export type SampleFadeCurve = FadeCurve | "exponential";
export type SampleCoordinateSpace = "original" | "render";
export interface SampleDeviceRef {
  trackId: string;
  pluginId: string;
}
export interface SampleDeviceSource extends SampleDeviceRef {
  trackName: string;
  name: string;
  kind: "builtin" | "vst2" | "vst3";
  bypassed: boolean;
}
export interface SampleEditParams {
  db?: number;
  targetDb?: number;
  targetLufs?: number;
  truePeakDb?: number | null;
  builtin?: string;
  pluginId?: string;
  state?: string;
  fromDevice?: SampleDeviceRef;
  deviceParameters?: Record<string, number>;
  deviceMix?: { dry: number; wet: number };
  tailSeconds?: number | null;
  curve?: SampleFadeCurve;
  samples?: number;
  sourceClipId?: string;
  sourceStart?: number;
  sourceEnd?: number;
  sourceSpace?: SampleCoordinateSpace;
  mode?: "insert" | "overwrite" | "peak" | "lufs";
  semitones?: number;
  cents?: number;
  ratio?: number;
}
export interface SamplePreviewRequest {
  clipId: string;
  op: SampleEditOp;
  start: number;
  end: number;
  space?: SampleCoordinateSpace;
  params?: SampleEditParams;
}
export interface SampleEditRequest extends SamplePreviewRequest {
  scope?: "clip" | "all";
}
export type SampleStepResult =
  | { kind: "lufs"; measuredLufs: number; measuredTruePeakDb: number; appliedGainDb: number; truePeakLimited: boolean }
  | { kind: "plugin"; tailSeconds: number; tailFrames: number; latencyFrames: number; isolation: "worker" }
  | { kind: "lufs" | "plugin"; skipped: true };
export interface SamplePluginTargets {
  builtins: { builtin: string; name: string }[];
  plugins: { pluginId: string; name: string; manufacturer: string; format: "VST2" | "VST3"; isolation: "worker" }[];
}
export interface SampleEdit {
  id: string;
  op: SampleEditOp;
  start: number;
  end: number;
  params: SampleEditParams;
  enabled: boolean;
  deviceName?: string;
  pasteSourcePath?: string;
  result?: SampleStepResult;
}
export interface SampleEditorInfo {
  sourcePath: string;
  renderPath: string;
  sourceSampleRate: number;
  sourceLength: number;
  renderLength: number;
  renderStatus: "ready" | "rendering" | "missing" | "error";
  jobId?: string;
  renderError?: string;
}
export interface SampleEditorState extends SampleEditorInfo {
  clipId: string;
  sampleEdits: SampleEdit[];
  updatedClipIds?: string[];
}
export interface SampleRenderPending {
  clipId: string;
  jobId: string;
  renderStatus: "rendering";
}
export interface SamplePlayback {
  clipId: string;
  playing: boolean;
  frames: number;
  loop?: boolean;
  result?: SampleStepResult;
}
export interface SampleZeroCrossing {
  sample: number | null;
  found: boolean;
}
export interface SampleSelectionClip {
  clipId: string;
  trackId: string;
}
export interface SampleSelectionExportRequest extends AudioExportOptions {
  clipId: string;
  start: number;
  end: number;
  /** Absolute or relative to the project directory. */
  path: string;
}
export interface SampleSelectionExport {
  /** Actual absolute output path, including any collision suffix. */
  path: string;
  format: NonNullable<AudioExportOptions["format"]>;
  sampleRate: number;
  frames: number;
  loudness?: ExportLoudnessReport;
}
export interface SamplePeaks {
  mode: "samples" | "peaks";
  values: number[];
  width: number;
  startSample: number;
  endSample: number;
  sampleRate: number;
  channels: number;
  valueChannels: number;
}
export interface SampleMeasure {
  peak: number;
  peakDb: number;
  truePeakDb: number;
  rms: number;
  rmsDb: number;
  integratedLufs: number;
  dcOffset: number[];
}

export interface TempoCurve {
  beats: { seconds: number; confidence: number; downbeat: boolean }[];
  downbeatIndex: number;
  beatsPerBar: number;
  beatUnit: number;
  confidence: number;
  downbeatConfidence: number;
  bpm?: number;
}

export interface SongAnalysisRange { start: number; end: number }
export type SongBeatModel = "smart-tempo" | "beat-this-small0";
export type SongChordModel = "chordino" | "spectral-chroma";
export type SongAnalysisRequest = ({ clipId: string; trackId?: never } | { trackId: string; clipId?: never }) & {
  range?: SongAnalysisRange;
  beatModel?: SongBeatModel;
  chordModel?: SongChordModel;
};
export interface SongChordCandidate { root: number; quality: string; bass?: number | null; confidence: number }
export interface SongChord extends SongChordCandidate {
  start: number;
  end: number;
  startBeat: number;
  endBeat: number;
  alternatives: SongChordCandidate[];
}
export interface SongKeyCandidate { root: number; scale: "major" | "minor"; confidence: number }
export interface SongAnalysisResult {
  ok: true;
  clipId: string;
  range: SongAnalysisRange;
  beats: { t: number; beat: number; confidence: number }[];
  downbeats: number[];
  meter: { num: number; den: number; confidence: number };
  tempo: { bpm: number; stable: boolean; curve: { t: number; bpm: number }[] };
  key: (SongKeyCandidate & { alt?: SongKeyCandidate }) | null;
  chords: SongChord[];
  models: { beat: SongBeatModel; chord: SongChordModel };
  elapsedSeconds: number;
  audioSeconds: number;
}
export interface SongAnalysisFailure {
  ok: false;
  error: string;
  errorCode?: "model_missing";
  modelId?: SongBeatModel;
  cancelled?: boolean;
}
export interface SongApplyRequest {
  jobId: string;
  tempo?: "none" | "constant" | "curve";
  chords?: boolean;
  key?: boolean;
  snap?: "beat" | "bar" | "none";
  range?: SongAnalysisRange;
}
export interface SongChordPickRequest { jobId: string; index: number; alternative: number }
export interface SongAnalysisJob extends Job {
  kind: "analysis";
  method: "analysis.song";
  result: SongAnalysisResult | SongAnalysisFailure | null;
  progress?: number;
  message?: string | null;
}

export type PlayerKind = "drummer" | "bass" | "keyboard";
export interface PlayerSettings {
  kind: PlayerKind;
  style: string;
  complexity: number;
  energy: number;
  fill: number;
  swing: number;
  humanize: number;
  seed: number;
  pieces: Record<"kick" | "snare" | "closedHat" | "openHat" | "toms" | "crash" | "percussion" | "clap", boolean>;
  low: number;
  high: number;
  followKick: boolean;
  texture: "block" | "arpeggio" | "syncopated";
  grooveTrackId: string;
  grooveId: string;
  grooveAmount: number;
  kickTrackId: string;
}

export type FadeCurve = "linear" | "equal_power" | "smooth" | "slow";
export type CrossfadeCurve = Extract<FadeCurve, "linear" | "equal_power">;

export interface CrossfadePlan {
  leftClipId: string;
  rightClipId: string;
  startBeat: number;
  endBeat: number;
  startSeconds: number;
  endSeconds: number;
  lengthMs: number;
  requestedMs: number;
  curve: CrossfadeCurve;
  clamped: boolean;
}

export interface WarpAnchor {
  sourceSeconds: number;
  targetBeat: number;
}

export interface AudioWarp {
  clipId: string;
  enabled: boolean;
  available: boolean;
  reason: string;
  sourceDuration: number;
  sourceStart: number;
  sourceEnd: number;
  startBeat: number;
  lengthBeats: number;
  offsetBeats: number;
  anchors: WarpAnchor[];
}

export interface TransientMarker {
  sourceSeconds: number;
  strength: number;
  beat?: number;
  editable: boolean;
}

export interface TransientAnalysis {
  status: "queued" | "analyzing" | "ready";
  sourceVersion: string;
  startSeconds: number;
  endSeconds: number;
  progress?: number;
  markers?: TransientMarker[];
  limited?: boolean;
}

export type TransientMode = "quantize" | "slice" | "pads" | "groove";
export interface TransientPosition {
  sourceSeconds: number;
  beforeBeat: number;
  targetBeat: number;
  status: "aligned" | "pinned" | "conflict" | "existing_anchor" | "near_anchor" | "slice" | "skipped";
}

export interface TransientPlan {
  mode: TransientMode;
  sourceVersion: string;
  positions: TransientPosition[];
  canApply: boolean;
  added?: number;
  moved?: number;
  conflicts?: number;
  sliceCount?: number;
  clipIds?: string[];
  pads?: { note: number; startBeat: number; endBeat: number; frames: number }[];
  jobId?: string;
  grooveId?: string;
}

export interface GrooveSummary {
  id: string;
  name: string;
  sourceType: "midi" | "audio";
  grid: number;
  stepCount: number;
  filled: number;
}

export interface GrooveTemplate extends GrooveSummary {
  cells: { index: number; offset: number; velocity: number | null }[];
}

export interface GrooveTarget {
  clipId: string;
  noteIndices?: number[];
}

export interface GrooveAudioCapture {
  sourceVersion: string;
  hits: { sourceSeconds: number; strength?: number }[];
}

export type GroovePhase = "clip" | "bar";

export interface GrooveNoteChange {
  index: number;
  pitch: number;
  beforeBeat: number;
  targetBeat: number;
  lengthBeats: number;
  beforeVelocity: number;
  velocity: number;
  status: "unmatched" | "matched" | "edge" | "collision" | "moved";
}

export interface GrooveClipPreview {
  clipId: string;
  name: string;
  lengthBeats: number;
  positions: GrooveNoteChange[];
  moved: number;
  accented: number;
  changed: number;
  blocked: number;
}

export interface GroovePreview {
  grooveId: string;
  clips: GrooveClipPreview[];
  changed: number;
  canApply: boolean;
}

export interface TakeSection {
  takeId: number;
  startBeat: number;
  endBeat: number;
}

export interface AudioTake extends TakeSection {
  name: string;
  file: string;
  missing: boolean;
}

export interface TakeStack {
  takes: AudioTake[];
  sections: TakeSection[];
  crossfadeMs: number;
}

export interface MidiTake extends TakeSection {
  lap: number;
  kind?: "cycle" | "original" | "punch";
  name: string;
  complete: boolean;
  notes?: Note[];
}

export interface MidiTakeStack {
  takes: MidiTake[];
  sections: TakeSection[];
  editable: boolean;
}

export interface InstrumentBus {
  index: number;
  name: string;
  channels: number;
  enabled: boolean;
  trackId: string | null;
}

export interface Plugin {
  id: string;
  name: string;
  manufacturer: string;
  type: "instrument" | "effect";
  builtin: boolean;
  builtinType?: "afm_limiter" | "afm_gate" | "afm_saturator" | "afm_multiband" | "afm_compressor" | "afm_deesser"
    | "afm_transient" | "afm_imager" | "afm_reverb" | "afm_delay" | "afm_modulation" | "afm_utility" | "afm_dynamic_eq"
    | "afm_convolution" | "afm_amp" | "afm_tape" | "afm_auto_filter" | "afm_tremolo" | "afm_lofi" | "afm_spectral_eq" | "afm_lufs" | "afm_spectrum" | "afm_sampler" | "afm_drum_machine" | "afm_pitch_tune"
    | "afm_synth" | "afm_multisample" | "afm_drumsynth" | "afm_epiano" | "afm_organ" | "afm_physmod" | "afm_granular";
  enabled: boolean;
  ready: boolean;
  error: string;
  errorCode?: "plugin_blocked";
  hasEditor: boolean;
  isolation?: PluginIsolation;
  drumRack?: boolean;
  sampler?: DrumRack;
  /** afm_multisample: loaded SFZ/SF2 instrument (status: empty | loading | ready | error). */
  multisample?: { status: string; name: string | null; format: string | null; path: string; program: number };
  presetKey?: string;
  sidechainChannels?: number;
  sidechainSourceId?: string | null;
  /** Every detector source (several when the extended sidechain is used), with gain and tap point. */
  sidechainSources?: { trackId: string; gainDb: number; preFader: boolean }[];
  outputBuses?: InstrumentBus[];
  branches?: RackBranch[];
  selector?: { position: number; param: string | null; automated: boolean };
}

export type IsolationGrouping = "instance" | "manufacturer" | "track" | "shared";
export interface IsolationGroup {
  id: string; key: string; grouping: IsolationGrouping;
  instances: { instanceId: string; name: string; status: PluginIsolation["status"] }[];
  pid?: number | null; workingSetBytes?: number | null; commitBytes?: number | null;
  roundTrips?: number; averageRoundTripUs?: number; maxRoundTripUs?: number; timeouts?: number;
}
export interface PluginIsolation {
  mode: "in_process" | "per_instance";
  /** Which instances share a child process (per-instance mode only). */
  grouping?: IsolationGrouping;
  group?: { id: string; key: string; grouping: IsolationGrouping };
  status: "running" | "crashed" | "unresponsive" | "loading";
  name?: string;
  version?: string;
  generation?: number;
  crashCount?: number;
  pid?: number;
  latencySamples?: number;
  reason?: string;
}

export interface RackRange {
  low: number;
  high: number;
  fadeIn: number;
  fadeOut: number;
}

export interface RackZone {
  keys: RackRange;
  velocity: RackRange;
  selector: RackRange;
  transpose: number;
}

export interface RackBranch {
  id: string;
  name: string;
  gainDb: number;
  pan: number;
  muted: boolean;
  solo: boolean;
  devices: Plugin[];
  gainParam: string;
  panParam: string;
  gainAutomated: boolean;
  panAutomated: boolean;
  zone?: RackZone;
}

export type TrackKind = "instrument" | "audio" | "group" | "return" | "instrument_output" | "folder" | "vca";

export type PresetKind = "device" | "effects" | "track";
export interface SoundPreset {
  id: string;
  name: string;
  kind: PresetKind;
  trackKind?: "audio" | "instrument";
  favorite: boolean;
  devices: { key: string; name: string; manufacturer: string; version: string; instrument: boolean }[];
  rackLayout?: ({ deviceIndex: number } | { kind: Plugin["type"]; name: string; branches: unknown[] })[];
  missingDevices: string[];
  versionDifferences: { name: string; savedVersion: string; installedVersion: string }[];
}

export interface Send {
  automated?: boolean;
  id: string;
  returnId: string;
  db: number;
  preFader: boolean;
  enabled: boolean;
}

export type MetronomeTarget = "main" | "cues" | "both";

export interface CueOutput {
  channels: [number, number];
}

export interface CueSend {
  id: string;
  trackId: string;
  db: number;
  pan: number;
  preFader: boolean;
  enabled: boolean;
  automated?: boolean;
}

export interface Cue {
  id: string;
  name: string;
  color: string;
  gainDb: number;
  muted: boolean;
  output: CueOutput | null;
  clickDb: number | null;
  sends: CueSend[];
}

export interface Track {
  mpe?: TrackMpe;
  height?: number;
  monitor?: TrackMonitorMode;
  arpeggiator?: ArpeggiatorSettings;
  chordPads?: ChordPadSettings;
  automationMode?: "off" | "read" | "touch" | "latch" | "write";
  automationWriting?: boolean;
  gainAutomated?: boolean;
  panAutomated?: boolean;
  version?: number;
  id: string;
  name: string;
  color: string;
  kind: TrackKind;
  folderId?: string | null;
  vcaControllers?: { id: string; name: string }[];
  vcaMembers?: string[];
  effectiveGainDb?: number;
  vcaGainLimited?: boolean;
  folderDepth?: number;
  folderType?: "organizational" | "summing";
  folderCollapsed?: boolean;
  folderChildren?: string[];
  folderOverview?: { trackId: string; name: string; startBeat: number; lengthBeats: number }[];
  enabled?: boolean;
  muted: boolean;
  solo: boolean;
  armed: boolean;
  gainDb: number;
  pan: number;
  polarityInverted?: boolean;
  /** Track time offset in ms (−250…+250): positive plays later, negative earlier. */
  delayMs?: number;
  /** Solo safe: stays audible when other tracks are soloed (returns always are). */
  soloSafe?: boolean;
  clips: Clip[];
  plugins: Plugin[];
  drumRack?: DrumRack;
  trackVersions?: { id: string; name: string; count: number };
  macroCount?: number;
  modulatorCount?: number;
  articulationMap?: ArticulationSlot[];
  outputId?: string;
  instrumentOutput?: { trackId: string; busIndex: number; enabled: boolean } | null;
  canFreeze?: boolean;
  frozen?: { mode: "pre_fader" | "instrument"; sourceClips: number; sourcePlugins: string[]; missingAudio: boolean } | null;
  sends?: Send[];
  automation?: AutomationLane[];
  input?: string | null;
}

export interface ArpeggiatorSettings {
  enabled: boolean; mode: "up" | "down" | "up_down" | "played" | "random" | "chord";
  rate: number; rateType: "straight" | "triplet" | "dotted"; rateHz: number;
  gate: number; octaves: number; swing: number; latch: boolean; sync: boolean;
  velocity: "original" | "fixed"; fixedVelocity: number; seed: number; latencySamples: number;
}

export interface ChordPad {
  root: number;
  quality: string;
  inversion: number;
  bass: number | null;
  symbol?: string;
}

export type ChordPadSpread = "close" | "open";
export type ChordPadSuggestStyle = "triads" | "sevenths";

export interface ChordPadSettings {
  enabled: boolean;
  pads: ChordPad[];
  triggerNote: number;
  octave: number;
  voiceLeading: boolean;
  spread: ChordPadSpread;
  bass: boolean;
  strumMs: number;
  latencySamples: number;
}

export interface ChordPadState extends ChordPadSettings {
  trackId: string;
  revision?: number;
  inAudioGraph?: boolean;
}

export interface ChordPadActivity {
  active: number[];
  notes: number[];
}

export interface EditRange {
  startBeat: number;
  endBeat: number;
  trackIds?: string[] | "*";
}

export interface ClipGainPoint {
  beatInClip: number;
  gainDb: number;
}

export interface AutomationCurveChange {
  index: number;
  curve: number;
}

export interface AutomationPoint {
  beat: number;
  value: number;
  curve?: number;
  curveWindow?: { start: number; end: number; from: number; to: number };
}

export interface AutomationLane {
  param: string;
  name: string;
  points: AutomationPoint[];
  valueText?: string;
}

export interface AutomationParam {
  param: string; name: string; value: number; valueText?: string;
  mode?: "off" | "read" | "touch" | "latch" | "write";
  writing?: boolean; writable?: boolean; restriction?: string;
}

export type ModulatorType = "lfo" | "envelope" | "step";
export type LfoShape = "sine" | "triangle" | "saw_up" | "saw_down" | "square" | "sample_hold" | "smooth_random";
export type LfoSyncMode = "tempo" | "free";
export type LfoRetriggerMode = "transport" | "note";

export interface ModulatorPluginTarget {
  instanceId: string;
  parameterId: string;
  depth: number;
}

export interface ModulatorMacroTarget {
  macroId: string;
  depth: number;
}

export type ModulatorTarget = ModulatorPluginTarget | ModulatorMacroTarget;

export interface ModulatorBase {
  id: string;
  name: string;
  enabled: boolean;
  bipolar: boolean;
  targets: ModulatorTarget[];
  value: number;
}

export interface LfoModulator extends ModulatorBase {
  type: "lfo";
  shape: LfoShape;
  sync: LfoSyncMode;
  rate: number;
  phase: number;
  retrigger: LfoRetriggerMode;
  smooth: number;
}

export interface EnvelopeModulator extends ModulatorBase {
  type: "envelope";
  source: string;
  attackMs: number;
  releaseMs: number;
  gainDb: number;
}

export interface StepModulator extends ModulatorBase {
  type: "step";
  steps: number[];
  stepBeats: number;
  glide: number;
}

export type Modulator = LfoModulator | EnvelopeModulator | StepModulator;

export interface ModulatorSettings {
  bipolar?: boolean;
  shape?: LfoShape;
  sync?: LfoSyncMode;
  rate?: number;
  phase?: number;
  retrigger?: LfoRetriggerMode;
  smooth?: number;
  source?: string;
  attackMs?: number;
  releaseMs?: number;
  gainDb?: number;
  steps?: number[];
  stepBeats?: number;
  glide?: number;
}

export interface ModulatorGetResponse {
  trackId: string;
  modulators: Modulator[];
  revision: number;
}

export interface ModulatorConfigureResponse {
  modulatorId: string;
  modulator: Modulator;
  revision: number;
}

export type ModulatorValuesTarget =
  | { instanceId: string; parameterId: string; base: number; modulated: number }
  | { macroId: string; base: number; modulated: number };

export interface ModulatorValuesResponse {
  values: Record<string, number>;
  targets: ModulatorValuesTarget[];
}

export type StemMode = "tracks" | "mix_stems";

export interface Job {
  jobId: string;
  kind: "scan" | "render" | "stems" | "track_render" | "separation" | "stem_model_download" | "analysis" | "mix" | "sample.render" | "sample.preview";
  progress?: number;
  clipId?: string;
  method?: string;
  running: boolean;
  result: any;
}

export type PunchPhase = "idle" | "pre_roll" | "capturing" | "post_roll";

export type CountInBars = 0 | 1 | 2 | 4;
export interface CountInStatus {
  bars: CountInBars;
  active: boolean;
  remainingBeats: number;
  currentBeat: number;
}

export interface EditHistoryEntry {
  index: number;
  label: string;
  at?: number;
}

export interface EditHistory {
  undo: EditHistoryEntry[];
  redo: EditHistoryEntry[];
  limit: number;
}

export interface PunchSettings {
  enabled: boolean;
  startBeat: number;
  endBeat: number;
  preRollBars: number;
  postRollBars: number;
  countIn: boolean;
  midiMode?: "replace" | "layer";
  phase: PunchPhase;
}

export interface SongMarker {
  id: string;
  name: string;
  color: string;
  startBeat: number;
  endBeat: number | null;
}

export interface PlaybackStep {
  markerId: string;
  repeats: number;
}

export interface PlaybackOrder {
  id: string;
  name: string;
  steps: PlaybackStep[];
}

export interface PlaybackOccurrence {
  markerId: string;
  name: string;
  step: number;
  repeat: number;
  sourceStartBeat: number;
  sourceEndBeat: number;
  startBeat: number;
  endBeat: number;
  startSeconds: number;
  endSeconds: number;
}

export interface PlaybackPlan {
  chainId: string;
  name: string;
  occurrences: PlaybackOccurrence[];
  seconds: number;
  endBeat: number;
  clipCount: number;
  automationLanes: number;
  markerCount: number;
}

export interface ChainPlayback {
  chainId: string;
  name: string;
  occurrence: number;
  markerId: string;
  positionSeconds: number;
  positionBeat: number;
  seconds: number;
}

export interface TimeSignatureChange {
  beat: number;
  bar: number;
  numerator: number;
  denominator: number;
}

export interface TempoPoint {
  beat: number;
  bpm: number;
  seconds: number;
  transition: "step" | "linear" | "custom";
  endBpm?: number;
  /** Optional tempo inscription supplied with the point. */
  text?: string;
}

export interface SessionInput {
  id: string;
  name: string;
  type: "audio" | "midi";
  channels?: number[];
  /** The driver's names for those channels (an interface's jack labels); empty strings when it gives none. */
  channelNames?: string[];
}

export type TrackMonitorMode = "in" | "auto" | "off";
export type StartupAction = "hub" | "last" | "new";
export type UnsavedChoice = "save" | "discard";

export interface ProjectState {
  path: string | null;
  scratch: boolean;
  dirty: boolean;
}
export interface ProjectMetadata {
  bpm: number;
  key: { root: number; mode: string };
  timeSig: { numerator: number; denominator: number };
  sampleRate: number;
  lengthBeats: number;
  lengthSeconds: number;
  trackCount: number;
  modifiedAt: number;
  hostVersion: string;
  cover: { colour: string | null; clips: { startSeconds: number; endSeconds: number }[] }[];
}
export interface ProjectCard {
  path: string;
  name: string;
  lastOpenedAt: number;
  pinned: boolean;
  starred: boolean;
  tags: string[];
  status: "ok" | "failed" | "missing";
  lastOpenResult: "ok" | "failed" | null;
  error: string | null;
  recoverable: boolean;
  metadata: ProjectMetadata | null;
}
export interface ProjectListParams {
  scope: "recent" | "all";
  query?: string;
  tag?: string;
  sort?: "recent" | "modified" | "name" | "bpm";
}
export interface ProjectList { projects: ProjectCard[]; folders: string[] }
export interface ProjectCreateParams {
  template?: string;
  name?: string;
  location?: string;
  bpm?: number;
  key?: { root: number; mode: string };
  timeSig?: { numerator: number; denominator: number };
  sampleRate?: 44100 | 48000 | 96000;
  unsaved?: UnsavedChoice;
}
export interface ProjectTemplate { id: string; name: string; category: string; builtin: boolean }
export interface ProjectTrashEntry { id: string; path: string; name: string; trashedAt: number }
export interface ProjectVersion { id: string; kind: "manual" | "auto"; createdAt: number; bytes: number }
export interface ProjectMedia {
  path: string;
  name: string;
  status: "internal" | "external" | "missing";
  bytes: number | null;
  references: number;
}
export interface QuitRequested { errorCode: "unsaved_changes"; projectName: string }

export type ScoreInstrumentId = "treble" | "piano" | "violin" | "viola" | "cello" | "bass"
  | "flute" | "oboe" | "bassoon" | "clarinet-bb" | "trumpet-bb" | "horn-f" | "alto-sax-eb"
  | "tenor-sax-bb" | "trombone" | "guitar" | "bass-guitar" | "drums" | "voice";
export type DrumHead = "normal" | "x" | "diamond" | "triangle";
export interface ScoreDrum { position: number; head: DrumHead }
export type ScoreFontWeight = "regular" | "bold";
export type ScoreGlyphOutline = readonly [advance: number, minX: number | null, minY: number | null,
  maxX: number | null, maxY: number | null, path: string];
export interface ScoreOutlineFace {
  units: number;
  ascent: number;
  descent: number;
  /** Unavailable code points are omitted. Browser mock always returns an empty dictionary. */
  glyphs: Readonly<Record<number, ScoreGlyphOutline>>;
}
export interface FontOutlinesParams { text: string; family?: string; weight?: ScoreFontWeight }
export interface ScorePageLayout {
  title: string; subtitle: string; composer: string; arranger: string;
  paper: "a4" | "letter"; orientation: "portrait" | "landscape";
  marginsMm: { top: number; right: number; bottom: number; left: number };
  staffSizeMm: number; firstSystemIndentMm: number; barsPerSystem?: number;
  /** -1 for system starts, 0 to hide, positive to number every N bars. */
  barNumbers: number;
  pitch: "concert" | "written";
  instrumentNames: "en" | "zh" | "track";
  showChords: boolean; showRehearsal: boolean; showTempo: boolean; multiMeasureRests: boolean;
}
export interface ScoreTrackSettings {
  instrument: ScoreInstrumentId; included: boolean; group: string;
  name?: string; abbreviation?: string;
  groupSymbol: "none" | "bracket" | "brace"; connectBarlines: boolean;
  grid: "auto" | "1/4" | "1/8" | "1/16" | "1/32" | "1/8T" | "1/16T";
  splitPitch: number; voiceThresholdBeats: number;
  drumMap?: Record<number, ScoreDrum>;
  partLayout?: Partial<ScorePageLayout>;
}
export interface ScoreSettings {
  layout: Partial<ScorePageLayout>;
  tracks: Record<string, Partial<ScoreTrackSettings>>;
  order: string[];
}
export type ScoreLayoutPatch = { [K in keyof ScorePageLayout]?: ScorePageLayout[K] | null };
export type ScoreTrackPatch = { [K in keyof ScoreTrackSettings]?: K extends "partLayout"
  ? ScoreLayoutPatch | null : ScoreTrackSettings[K] | null };

export interface Session {
  score?: ScoreSettings;
  project?: ProjectState;
  midiEditor?: MidiEditorSettings;
  syncRevision?: number;
  recovery?: { enabled: boolean; intervalSeconds: number; versions?: number; pending: boolean; writing: boolean; error: string; savedAt: number; path: string };
  harmony?: HarmonyMap;
  drumPatterns?: DrumPatternSummary[];
  patterns?: PatternSummary[];
  grooves?: GrooveSummary[];
  scenes?: Scene[];
  sceneFollowSeed?: number;
  scenePlayback?: ScenePlayback;
  revision: number;
  presetLibraryRevision?: number;
  projectName: string;
  projectPath: string;
  bpm: number;
  currentBpm?: number;
  tempoMap?: TempoPoint[];
  timeSig: { numerator: number; denominator: number };
  timeSignatureMap?: TimeSignatureChange[];
  markers?: SongMarker[];
  chains?: PlaybackOrder[];
  chainPlayback?: ChainPlayback | null;
  loop: { enabled: boolean; startBeat: number; endBeat: number };
  punch: PunchSettings;
  countIn?: CountInStatus;
  metronome: boolean;
  metronomeAccent?: boolean;
  metronomeTarget?: MetronomeTarget;
  cues?: Cue[];
  cueListen?: string | null;
  undo: string;
  redo: string;
  canUndo: boolean;
  canRedo: boolean;
  playing: boolean;
  positionBeats: number;
  positionSeconds: number;
  lengthBeats: number;
  audioDevice: string;
  sampleRate: number;
  bufferSize: number;
  aiEndpoint: boolean;
  master: { gainDb: number; pan: number; polarityInverted?: boolean; gainAutomated?: boolean; panAutomated?: boolean; plugins: Plugin[] };
  tracks: Track[];
  jobs: Job[];
  recording?: boolean;
  recordingNotice?: string;
  takePreview?: { clipId: string; takeId: number } | null;
  midiTakePreview?: { clipId: string; takeId: number } | null;
  mixAudition?: MixAuditionState | null;
  midiCycleMode?: "takes" | "overdub";
  inputs?: SessionInput[];
}

export interface MixAuditionState {
  playing: boolean;
  jobId: string;
  mode: "before" | "after" | "reference" | "off";
  loudnessMatch: boolean;
  appliedGainDb: number;
  matchedLufs: number;
  commonHeadroomTrimDb: number;
  crossfadeMs: number;
  durationSeconds: number;
  hasReference: boolean;
}

export type MixGoal = "balanced" | "vocal_focus" | "bright" | "warm" | "punchy" | "wide";
export type MixTrackRole =
  | "auto" | "vocal" | "kick" | "bass" | "snare" | "drums"
  | "keys" | "guitar" | "pad" | "synth" | "fx" | "bus" | "master";

export interface MixMetrics {
  durationSeconds: number;
  integratedLufs: number;
  shortTermMedianLufs: number;
  shortTermP95Lufs: number;
  momentaryMaxLufs: number;
  lraLu: number;
  truePeakDbTp: number;
  samplePeakDbFs: number;
  activeRmsDbFs: number;
  dutyCycle: number;
  crestFactorDb: number;
  plrDb: number;
  noiseFloorDbFs: number;
  dcOffset: number;
  clippedSamples: number;
  silent: boolean;
  sparse: boolean;
  bandRelDb: number[];
  bandAbsDb: number[];
  bandSideToMidDb: number[];
  spectralCentroidHz: number;
  spectralTiltDbPerOct: number;
  sideToMidDb: number;
  lrBalanceDb: number;
  stereoCorrelation: number;
  lowMonoCorrelation: number;
  lowMonoDropDb: number;
  resonances: { frequencyHz: number; prominenceDb: number; persistence: number; suggestedQ: number; suggestedCutDb: number }[];
}

export interface MixParameterChange {
  changeId: string;
  groupId: string;
  trackId: string;
  trackName: string;
  actionKind: "track_gain" | "track_pan" | "track_polarity" | "send_level" | "insert_builtin" | "plugin_param" | "create_return";
  category: string;
  deviceType: string;
  deviceId: string;
  returnId: string;
  parameterId: string;
  parameterName: string;
  unit: string;
  beforeValue: number;
  afterValue: number;
  beforeText: string;
  afterText: string;
  confidence: number;
  evidence: string;
}

export interface MixPlan {
  goal: MixGoal;
  goalLabel: string;
  sampleRate: number;
  startSeconds: number;
  durationSeconds: number;
  elapsedSeconds?: number;
  tapPosition: string;
  projectRevision: string;
  sourceFingerprint: string;
  referenceFingerprint: string;
  seed: number;
  candidateEvaluations: number;
  maxEvaluations: number;
  limiterMaxReductionDb: number;
  hasReference: boolean;
  referenceName: string;
  referenceMetrics: MixMetrics;
  arrangementMismatchWarning: boolean;
  arrangementMismatchReason: string;
  segments: { startSeconds: number; endSeconds: number; kind: string; activityDb: number }[];
  tracks: {
    trackId: string;
    trackName: string;
    kind: string;
    role: MixTrackRole;
    roleLabel: string;
    roleUserConfirmed: boolean;
    roleConfidence: number;
    before: MixMetrics;
    after: MixMetrics;
    warnings: string[];
  }[];
  maskingConflicts: {
    maskerTrackId: string;
    maskerTrackName: string;
    maskedTrackId: string;
    maskedTrackName: string;
    bandIndex: number;
    centerFrequencyHz: number;
    severity: number;
    cooccurrence: number;
    dynamicConflict: boolean;
    summary: string;
  }[];
  lowEndPhaseReports: {
    anchorTrackId: string;
    anchorTrackName: string;
    targetTrackId: string;
    targetTrackName: string;
    sharedEvents: number;
    zeroLagCorrelation: number;
    bestLagMs: number;
    bestCorrelation: number;
    eventAgreement: number;
    polarityFlipGainDb: number;
    recommendPolarityFlip: boolean;
    variablePitchPhase: boolean;
    summary: string;
  }[];
  warnings: string[];
  beforeMaster: MixMetrics;
  afterMaster: MixMetrics;
  beforeFit: MixMetrics;
  afterFit: MixMetrics;
  beforeHoldout: MixMetrics;
  afterHoldout: MixMetrics;
  fitBeforeObjective: { total: number; masking: number; spectral: number; dynamics: number; spatial: number };
  fitAfterObjective: { total: number; masking: number; spectral: number; dynamics: number; spatial: number };
  holdoutBeforeObjective: { total: number; masking: number; spectral: number; dynamics: number; spatial: number };
  holdoutAfterObjective: { total: number; masking: number; spectral: number; dynamics: number; spatial: number };
  holdoutImprovedOrNeutral: boolean;
  audition: {
    matchedLufs: number;
    beforeGainDb: number;
    afterGainDb: number;
    referenceGainDb: number;
    commonHeadroomTrimDb: number;
  };
  changes: MixParameterChange[];
  pruned: {
    trackId: string;
    trackName: string;
    description: string;
    fitDelta: number;
    holdoutDelta: number;
    reason: string;
  }[];
}

export interface MixPlanResponse {
  available: boolean;
  running?: boolean;
  jobId?: string;
  progress?: number;
  message?: string;
  expectedRevision?: number;
  currentRevision?: number;
  stale?: boolean;
  staleReason?: string;
  applied?: boolean;
  plan?: MixPlan;
  audition?: MixAuditionState | null;
}

export interface MidiScale { root: number; mode: string; fold: boolean; snap: boolean }
export interface MidiEditorSettings extends MidiScale { referenceMode: "auto" | "selected" | "off"; referenceTrackIds: string[] }

export type LogicalMode = "select" | "transform" | "delete" | "copy";

export type LogicalConditionProperty =
  | "pitch"
  | "pitchClass"
  | "velocity"
  | "length"
  | "position"
  | "beatPosition"
  | "barBeat"
  | "chance"
  | "muted"
  | "inScale"
  | "chordRank"
  | "chordSize"
  | "index";

export type LogicalConditionOp =
  | "eq"
  | "ne"
  | "lt"
  | "le"
  | "gt"
  | "ge"
  | "inside"
  | "outside"
  | "in"
  | "every";

export interface LogicalCondition {
  property: LogicalConditionProperty;
  op: LogicalConditionOp;
  value?: number | boolean;
  value2?: number;
  values?: number[];
  not?: boolean;
  grid?: number;
  tolerance?: number;
}

export type LogicalActionProperty =
  | "pitch"
  | "velocity"
  | "length"
  | "position"
  | "chance"
  | "muted";

export type LogicalActionOp =
  | "set"
  | "add"
  | "mirror"
  | "random"
  | "toScale"
  | "multiply"
  | "compress"
  | "limit"
  | "toggle";

export interface LogicalAction {
  property: LogicalActionProperty;
  op: LogicalActionOp;
  value?: number | boolean;
  value2?: number;
}

export interface LogicalTarget {
  clipId: string;
  noteIndices?: number[];
}

export interface LogicalClipResult {
  clipId: string;
  matched: number[];
  noteIds?: string[];
  notes?: Note[];
}

export interface LogicalResult {
  changed: number;
  clips: LogicalClipResult[];
  matchedCount: number;
  clamped: number;
  revision?: number;
}

export interface LogicalPreset {
  name: string;
  mode: LogicalMode;
  conditions: LogicalCondition[];
  actions: LogicalAction[];
  description?: string;
}

export interface LogicalPresetsResponse {
  factory: LogicalPreset[];
  user: LogicalPreset[];
}

export interface ChordVoicing {
  root: number;
  quality: string;
  inversion: number;
  bass: number | null;
}

export interface DrumPad {
  libraryPath?: string;
  libraryPack?: string;
  libraryCategory?: string;
  slot?: number;
  zone?: RackZone;
  detectedRoot?: number;
  detectedFrequency?: number;
  sampleRate?: number;
  waveform?: number[];
  note: number;
  name: string;
  file: string;
  missing: boolean;
  seconds: number;
  gainDb: number;
  pan: number;
  tune: number;
  choke: number;
  startSeconds: number;
  endSeconds: number;
  muted: boolean;
  gated: boolean;
}

export interface DrumRack { instanceId: string; pads: DrumPad[]; type?: string; version?: number; sourceFile?: string }
export interface DrumStep { index: number; velocity: number; repeats: number; offset: number; gate: number; probability?: number }
export interface DrumLane { note: number; cycle: number; steps: DrumStep[]; stepBeats?: number; stepCount?: number }
export interface DrumPatternSummary {
  seed?: number;
  id: string;
  name: string;
  stepCount: number;
  stepBeats: number;
  swing: number;
  lengthBeats: number;
  references: number;
}
export interface DrumPattern extends DrumPatternSummary { lanes: DrumLane[] }

export interface PatternLaneSummary {
  trackId: string;
  noteCount: number;
}
export interface PatternSummary {
  id: string;
  name: string;
  color: string;
  lengthBeats: number;
  lanes: PatternLaneSummary[];
  instanceCount: number;
}
export interface PatternLane {
  trackId: string;
  notes: Note[];
}
export interface PatternDetail {
  id: string;
  name: string;
  color: string;
  lengthBeats: number;
  lanes: PatternLane[];
  instanceCount: number;
}

export interface HarmonyChordInput extends ChordVoicing { id?: string; startBeat: number; endBeat: number }
export interface HarmonyChord extends HarmonyChordInput { id: string; symbol: string; pitchClasses: number[] }
export interface HarmonyKey { beat: number; root: number; scale: string; pitchClasses: number[] }
export interface HarmonyMap { chords: HarmonyChord[]; keys: HarmonyKey[] }
export interface HarmonyCatalog extends HarmonyMap {
  qualities: { id: string; suffix: string; toneCount: number }[];
  scales: string[];
}
export interface HarmonyPart {
  style: "chords" | "bass" | "arp";
  octave: number;
  velocity: number;
  stepBeats: number;
  gate: number;
}
export interface HarmonyPreview { startBeat: number; endBeat: number; part: HarmonyPart; notes: Note[] }

export type SceneQuantize = "bar" | "beat" | "half" | "immediate";
export type FollowActionType = "none" | "stop" | "again" | "previous" | "next" | "first" | "last" | "any" | "other" | "jump";
export type FollowQuantize = "none" | "bar" | "beat" | "half";
export interface CellFollowAction {
  enabled: boolean;
  actionA: FollowActionType;
  actionB: FollowActionType;
  chanceA: number;
  chanceB: number;
  linked: boolean;
  followBeats: number;
  loops: number;
  jumpIndexA: number;
  jumpIndexB: number;
  quantize: FollowQuantize;
}
export interface SceneFollowAction {
  enabled: boolean;
  actionA: FollowActionType;
  actionB: FollowActionType;
  chanceA: number;
  chanceB: number;
  bars: number;
  jumpIndexA: number;
  jumpIndexB: number;
  quantize: FollowQuantize;
}
export interface SceneCell { trackId: string; loop: boolean; clip: Clip; follow?: CellFollowAction }
export interface Scene { id: string; name: string; color: string; stopEmpty: boolean; follow?: SceneFollowAction; cells: SceneCell[] }
export interface ScenePlayback {
  overrides: string[];
  cells: Record<string, { queued: "play" | "stop" | null; playing: boolean; phaseBeat: number }>;
  capture: { state: "recording" | "ready" | "invalid"; startBeat: number; lengthBeats: number; clipCount: number; error: string } | null;
  activeSceneId?: string | null;
}

export interface Transport {
  effectiveGains?: Record<string, number>;
  vcaGainLimited?: string[];
  playing: boolean;
  recording: boolean;
  punchPhase?: PunchPhase;
  countIn?: CountInStatus;
  chainPlayback?: ChainPlayback | null;
  scenePlayback?: ScenePlayback;
  positionBeats: number;
  positionSeconds: number;
  bpm: number;
  cpu?: number;
}

export interface Meters {
  master: [number, number];
  tracks: Record<string, [number, number]>;
  cues?: Record<string, [number, number]>;
  plugins?: Record<string, BuiltinTelemetry>;
  masterLoudness?: BuiltinTelemetry;
  /** Present while any track is armed: input peaks (0..1) per armed track; while recording also the capture
   *  start and the notes played into armed instrument tracks so far ([pitch, startBeat, endBeat|null, velocity]). */
  recording?: { inputs?: Record<string, number>; startBeat?: number; notes?: Record<string, [number, number, number | null, number][]> } | null;
}

export interface SynthMatchStatus {
  running: boolean; progress: number; distance: number; source: string; applied: boolean; error?: string;
  startDistance?: number; note?: number; frequency?: number; cents?: number; evaluations?: number; startedFrom?: string; holdSeconds?: number;
}

export interface MultisampleSummary {
  name: string; format: "sfz" | "sf2"; path: string; regions: number; samples: number; streamedSamples: number;
  missingSamples: number; memoryMB: number; program: number; programs: number; problems: number;
}
/** multisample.get */
export interface MultisampleInfo extends BuiltinTelemetry {
  presets?: { index: number; name: string; bank: number; program: number }[];
  keyswitches?: { key: number; label: string }[];
  keyswitchDefault?: number;
  controllers?: { cc: number; label: string }[];
  problems?: string[];
  unsupported?: { opcode: string; count: number }[];
  /** Distinct regions: [loKey, hiKey, loVel, hiVel, kind (0 attack, 1 release, 2 CC trigger), keyswitch or -1]. */
  zones?: [number, number, number, number, number, number][];
}

export interface BuiltinTelemetry {
  instanceId: string;
  type: string;
  latencySamples: number;
  sampleRate: number;
  gainReductionDb?: number[];
  upwardGainDb?: number[];
  /** afm_imager: output L/R correlation, -1..1 (300 ms window). */
  correlation?: number;
  /** afm_compressor: the makeup gain auto makeup would add, dB. */
  autoMakeupDb?: number;
  /** afm_synth: sounding voices, output peak (linear), newest voice's envelope levels (0..1) and LFO values (-1..1). */
  voices?: number;
  peak?: number;
  envelopes?: number[];
  lfos?: number[];
  lfoPhases?: number[];
  /** afm_synth: the output, about two cycles from a rising zero crossing (empty when silent), and its detected pitch in Hz (0 = none). */
  scope?: number[];
  scopeHz?: number;
  /** afm_synth, newest voice: envelope stage (0 idle, 1 attack, 2 hold, 3 decay, 4 sustain, 5 release) and seconds in it,
   *  each oscillator's wavetable position after modulation (-1 off / silent), each filter's cutoff in Hz (0 off / silent),
   *  and the note the arpeggiator is playing (-1 none). */
  envelopeStages?: number[];
  envelopeTimes?: number[];
  oscillatorPositions?: number[];
  filterCutoffs?: number[];
  arpNote?: number;
  /** afm_synth: one cycle per oscillator at its current table position and warp (absent from meter pushes). */
  oscillatorShapes?: number[][];
  /** afm_synth: name of each oscillator's custom wavetable, null when none is loaded. */
  userTables?: (string | null)[];
  /** afm_synth: each LFO's drawn breakpoints [x, y, bend], null when none is drawn. */
  lfoCurves?: (number[][] | null)[];
  /** afm_synth: active microtuning, null for 12-tone equal temperament. */
  tuning?: { name: string; degrees: number; rootNote: number; rootFrequency: number } | null;
  /** afm_synth: FX unit ids in processing order. */
  fxOrder?: string[];
  /** afm_synth: background sound matching (plugin.synth_match). */
  match?: SynthMatchStatus | null;
  /** afm_multisample: disk-stream underruns, per-key state (bit 0 held, bit 1 sounding), current keyswitch,
   *  loading status/progress/error, instrument summary and per-key map [velocity layers, attack regions, release regions]. */
  underruns?: number;
  keys?: number[];
  keyswitch?: number;
  status?: "empty" | "loading" | "ready" | "error";
  progress?: number;
  error?: string;
  instrument?: MultisampleSummary | null;
  keyMap?: [number, number, number][];
  /** afm_drumsynth: per-drum envelope level (0..1, pad lights), hit counters, and the drum list (full telemetry only). */
  drumLevels?: number[];
  drumHits?: number[];
  drums?: { id: string; name: string; note: number; notes: number[]; sweep: boolean }[];
  /** afm_epiano: sounding keys [note, level 0..1], sustain pedal; models with keyboard ranges, bell ratio (full telemetry only). */
  notes?: [number, number][];
  pedal?: boolean;
  models?: { name: string; low: number; high: number }[];
  bellRatio?: number;
  polyphony?: number;
  /** afm_organ: held keys (MIDI notes), percussion envelope, Leslie horn/drum speeds (Hz) and angles (rad); full: wheel Hz, manual range. */
  keysHeld?: number[];
  percussion?: number;
  hornHz?: number;
  drumHz?: number;
  hornAngle?: number;
  drumAngle?: number;
  wheels?: number[];
  lowestNote?: number;
  keyCount?: number;
  /** afm_granular: sounding grains [read head 0..1, rate, pan], the source length and imported file; full: overview [min, max] columns. */
  grains?: [number, number, number][];
  sourceSeconds?: number;
  loadedName?: string | null;
  loadedPath?: string;
  loadError?: string;
  overview?: [number, number][];
  /** afm_sampler / afm_drum_machine: the sounding voices' read heads [slot, position 0..1]. */
  playheads?: [number, number][];
  fftFrames?: number;
  frozen?: boolean;
  targetLUFS?: number;
  loudness?: { seconds: number; momentary: number; shortTerm: number; integrated: number; lra: number;
    truePeakDbTP: number; maximumMomentary: number; maximumShortTerm: number; history: number[][];
    /** 300 ms phase correlation (−1…+1) and sine-calibrated RMS per channel (dBFS) for K-System meters. */
    correlation?: number; rmsDb?: [number, number] };
  /** Spectral equaliser: phase mode, its latency, and the match EQ learning state. */
  phase?: "minimum" | "linear"; ignoredBands?: number;
  /** Spectral equaliser: output peak since the last reading (after the output gain), dBFS. */
  outputPeakDb?: number;
  matchEq?: { learning: boolean; learnedSeconds: number };
  spectrum?: { fftSize: number; binWidthHz: number; frequenciesHz?: number[]; slopeDbPerOctave: number; channelMode: string;
    channels: { name: string; averageDb: number[]; peakHoldDb: number[]; peakFrequencyHz: number; peakLevelDbFS: number }[] };
  response?: { frequenciesHz: number[]; leftDb: number[]; rightDb: number[]; midDb: number[]; sideDb: number[];
    bands?: Record<string, number>[] };
}

export interface PitchTunePoint {
  sequence: number;
  seconds: number;
  inputMidi: number | null;
  confidence: number;
  targetMidi: number | null;
  correctionCents: number;
  activeNotes: number[];
}

export interface PitchTuneTelemetry extends BuiltinTelemetry, PitchTunePoint {
  type: "afm_pitch_tune";
  nextSequence: number;
  truncated: boolean;
  history: PitchTunePoint[];
}

export interface PitchTuneMidiSource {
  instanceId: string;
  trackId: string | null;
}

export interface Activity {
  source: "ui" | "ai";
  method: string;
  ok: boolean;
  error?: string;
  revision: number;
  at: number;
}

export interface AvailablePlugin {
  otherFormats?: { id: string; format: string; match: string }[];
  preferredPluginId?: string;
  isolationWarning?: string;
  format?: string;
  architecture?: number;
  defaultIsolationMode?: "in_process" | "per_instance";
  id: string;
  name: string;
  manufacturer: string;
  instrument: boolean;
  version: string;
  path: string;
  category?: string;
  isolationSuggested?: boolean;
  previousCrashCount?: number;
  mainProcessReason?: string;
}

export type PluginManagerState = "ok" | "hidden" | "blocked";
export type PluginManagerReason = "user" | "scan_failed" | "crashed";
export interface ManagedPlugin {
  key: string;
  name: string;
  path: string;
  format: string;
  manufacturer: string;
  state: PluginManagerState;
  reason: PluginManagerReason | null;
  scanError: string | null;
  crashCount: number;
  lastCrashAt: number | null;
  suggestBlock: boolean;
}

export interface Response<T = any> {
  errorCode?: "unsaved_changes" | "no_midi_input" | "plugin_blocked" | "range_unmappable";
  projectName?: string;
  id: string;
  ok: boolean;
  revision: number;
  result?: T;
  error?: string;
}

export type DialogKind =
  | "open_project"
  | "save_project_as"
  | "import_audio"
  | "import_midi"
  | "export_midi"
  | "choose_plugin"
  | "choose_plugin_folder"
  | "choose_folder"
  | "open_archive"
  | "save_archive"
  | "open_instrument";

export interface Backend {
  readonly native: boolean;
  request<T = any>(method: string, params?: Record<string, unknown>, expectedRevision?: number): Promise<Response<T>>;
  dialog(kind: DialogKind, title?: string): Promise<string | null>;
  revealExport(jobId: string): Promise<boolean>;
  /** Interface size (zoom factor 0.5–2). Without a factor, returns the current one. */
  uiZoom?(factor?: number): Promise<number>;
  on(event: "afm_state_patch", fn: (p: import("./sync").StatePatch) => void): () => void;
  on(event: "afm_state", fn: (s: Session) => void): () => void;
  on(event: "afm_transport", fn: (t: Transport) => void): () => void;
  on(event: "afm_meters", fn: (m: Meters) => void): () => void;
  on(event: "afm_quit_requested", fn: (event: QuitRequested) => void): () => void;
  on(event: "afm_activity", fn: (a: Activity) => void): () => void;
  on(event: "afm_stem_model_progress", fn: (p: StemModelProgress) => void): () => void;
}

export type StemSeparationTier = "fast" | "quality" | "vocals";
export type StemSeparationMode = "four" | "vocals" | "instrumental";

export interface StemSeparationParams {
  clipId: string;
  tier?: StemSeparationTier;
  mode?: StemSeparationMode;
  quality?: "fast" | "high";
  lossless?: boolean;
}

export interface StemModelStatus {
  tier: StemSeparationTier;
  id: string;
  name: string;
  bytes: number;
  downloaded: boolean;
  bundled: boolean;
  estimatedSecondsPerMinute: number;
  estimatedMeasured: boolean;
}

export interface StemModelProgress {
  jobId: string;
  id: string;
  receivedBytes: number;
  totalBytes: number;
  state: "downloading" | "verifying" | "completed" | "failed" | "cancelled";
  error?: string;
}

export type StemModelDownloadJob = StemModelProgress & Job & {
  kind: "stem_model_download";
  progress: number;
};

/** file.save_text parameters. The native host always asks for the destination. */
export interface SaveTextParams { suggestedName: string; extension: string; text: string }
export type SaveTextResult = { path: string } | { cancelled: true };
export interface SaveBinaryParams { suggestedName: string; extension: "pdf"; base64: string }
export type ScoreExportFile = SaveBinaryParams | (SaveTextParams & { extension: "musicxml" });
export type SaveScoreBatchResult = { paths: string[]; error?: string } | { cancelled: true };

export interface LibraryItem {
  path: string;
  filename: string;
  folder: string;
  pack: string;
  category: string;
  kind: "oneshot" | "loop" | "midi";
  folderCategory?: string;
  bpm: number | null;
  key: string | null;
  durationSeconds: number;
  sampleRate: number;
  channels: number;
  favorite: boolean;
  tags: string[];
}

export interface LibrarySearch {
  query?: string;
  category?: string;
  pack?: string;
  kind?: LibraryItem["kind"];
  bpmMin?: number;
  bpmMax?: number;
  key?: string;
  folder?: string;
  recursive?: boolean;
  favorites?: boolean;
  sort?: "name" | "pack" | "bpm" | "duration" | "recent";
  limit?: number;
  offset?: number;
}

export interface LibraryScanStatus {
  jobId: string;
  kind: "library.scan";
  running: boolean;
  progress: number;
  scanned: number;
  result: null | { ok: true; scanned: number; cached: number; updated: number; removed: number; skipped: number;
    total: number; unavailableFolders: string[]; elapsedSeconds: number }
    | { ok: false; cancelled?: boolean; error?: string };
}

export interface LibraryPreviewState {
  active: boolean;
  path?: string | null;
  durationSeconds: number | null;
  synced?: boolean;
}

export interface LibraryCategory { category: string; count: number; packs: string[] }
export interface LibraryTreeNode { path: string; name: string; count: number; categories: Record<string, number> }
export interface LibraryTreeParams { folder?: string }
export interface LibraryTreeResult { folders: LibraryTreeNode[] }
export type LibraryKitPad = "kick" | "snare" | "clap" | "hihat_closed" | "hihat_open"
  | "tom_low" | "tom_mid" | "tom_high" | "crash" | "ride" | "perc" | "perc_aux";
export interface LibraryKit {
  id: string;
  name: string;
  pack: string;
  folder: string;
  pads: Partial<Record<LibraryKitPad, string>>;
  candidates: Partial<Record<LibraryKitPad, string[]>>;
}
export interface LibraryKitsParams { pack?: string }
export interface LoadFolderKitParams { trackId: string; kitId: string }
export interface LoadFolderKitResult { trackId: string; instanceId: string; kitId: string; pack: string; seed: number; pads: LibraryAssignment[] }
export interface LibraryAssignment { note: number; category: string; path: string | null; pack: string | null; fallback: boolean }
export type TrackView = ({ trackId: string } | { trackIds: string[] }) & { height: number | null };
