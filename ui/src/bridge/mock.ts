// In-browser stand-in for the native engine, used when the UI runs outside the
// desktop app (vite dev server in a normal browser). Implements the commands of
// docs/bridge-protocol.md closely enough to design and test the UI.
import type {
  Activity, AvailablePlugin, Backend, Clip, CountInStatus, EditHistory, ManagedPlugin, Meters, Note, Plugin,
  PluginManagerState, Response, Session, SongMarker, TempoPoint, TimeSignatureChange, Track, Transport,
} from "./types";
import { editNumber, mockClipSlice, mockRange, relocateMockClip, setMockClipGain, setMockCurves } from "./mockEditTools";
import type { MockRangeClipboard } from "./mockEditTools";
import { mockExportOptions, setControllerLane, setNoteExpression, setTrackMpe } from "./mockMidiExport";
import { mockProjectHub, MockUnsavedChanges } from "./mockProjectHub";
import { mockScoreHandlers, saveMockScoreFile } from "./mockScore";
import { barAt, isMixTrack } from "../lib/music";
import { mockDrumHandlers, mockDrumPads, mockDrumPattern, mockPlayer } from "./mockDrums";
import { mockSceneHandlers, mockScenes } from "./mockScenes";
import { mockPatternHandlers } from "./mockPatterns";
import { mockTomiExport } from "./mockTomi";
import { MOCK_OUTPUT_CHANNELS, mockCueHandlers, mockCueMeters } from "./mockCues";
import { mockLogicalHandlers } from "./mockLogical";
import { mockModulatorHandlers } from "./mockModulators";
import { mockLibraryHandlers } from "./mockLibrary";
import { mockStemModels } from "./mockStemModels";
import { MockSampleRangeUnmappable, mockSampleEditorHandlers } from "./mockSampleEditor";
import { mockChordPadHandlers } from "./mockChordPads";
import { mockMultisampleHandlers } from "./mockMultisample";
import { mockDrumSynthTelemetry } from "./mockDrumSynth";
import { mockEPianoTelemetry } from "./mockEPiano";
import { mockOrganTelemetry } from "./mockOrgan";
import { mockPhysModTelemetry } from "./mockPhysMod";
import { mockGranularTelemetry } from "./mockGranular";
import { mockChordBeat } from "./mockChordBeat";
import { mockLatencyReport } from "./mockLatency";
import { mockMonitorHandlers } from "./mockMonitor";
import { MOCK_BUILTINS, mockBuiltinParameters, mockBuiltinTelemetry, mockBuiltinText, mockSamplerContent, mockSynthWavetable } from "./mockBuiltins";
import { createPitchTuneMock, mockPitchTuneMidiSource, mockPitchTuneParameters, mockPitchTuneSet, pitchTuneName, pitchTuneType } from "./mockPitchTune";

const uid = () => Math.random().toString(36).slice(2, 10);
class MockPluginBlocked extends Error {}
const clone = <T,>(v: T): T => JSON.parse(JSON.stringify(v));
const palette = ["#e8913a", "#5a7fe0", "#8cc84b", "#3fa9d8", "#d86cb4", "#e5c443", "#9b6ee0", "#3fbf9a"];

const AVAILABLE: AvailablePlugin[] = [
  { id: "vst3-serum", name: "Serum", manufacturer: "Xfer Records", instrument: true, version: "1.3.6.8", path: "C:/Program Files/Common Files/VST3/Serum.vst3", category: "Instrument|Synth" },
  { id: "vst3-kontakt", name: "Kontakt 7", manufacturer: "Native Instruments", instrument: true, version: "7.10", path: "C:/Program Files/Common Files/VST3/Kontakt 7.vst3", category: "Instrument|Sampler" },
  { id: "vst3-omni", name: "Omnisphere", manufacturer: "Spectrasonics", instrument: true, version: "2.8", path: "C:/Program Files/Common Files/VST3/Omnisphere.vst3", category: "Instrument|Synth" },
  { id: "vst3-proq3", name: "Pro-Q 3", manufacturer: "FabFilter", instrument: false, version: "3.2.5.0", path: "C:/Program Files/Common Files/VST3/FabFilter/FabFilter Pro-Q 3.vst3", category: "Fx|EQ" },
  { id: "vst3-proc2", name: "Pro-C 2", manufacturer: "FabFilter", instrument: false, version: "2.1", path: "C:/Program Files/Common Files/VST3/FabFilter/FabFilter Pro-C 2.vst3", category: "Fx|Dynamics" },
  { id: "vst3-prol2", name: "Pro-L 2", manufacturer: "FabFilter", instrument: false, version: "2.1", path: "C:/Program Files/Common Files/VST3/FabFilter/FabFilter Pro-L 2.vst3", category: "Fx|Dynamics" },
  { id: "vst3-valhalla", name: "ValhallaRoom", manufacturer: "Valhalla DSP", instrument: false, version: "2.0", path: "C:/Program Files/Common Files/VST3/ValhallaRoom.vst3", category: "Fx|Reverb" },
];

const BUILTIN_NAMES: Record<string, [string, "instrument" | "effect"]> = {
  "4osc": ["4OSC 合成器", "instrument"], eq: ["均衡器", "effect"], reverb: ["混响", "effect"],
  delay: ["延迟", "effect"], compressor: ["压缩器", "effect"], chorus: ["合唱", "effect"],
};

function plugin(name: string, type: "instrument" | "effect", builtin: boolean, manufacturer = "AI for Music"): Plugin {
  const sidechainChannels = name === "压缩器" ? 1 : ["Pro-C 2", "Pro-Q 3"].includes(name) ? 2 : 0;
  const outputBuses = ["Kontakt 7", "Omnisphere"].includes(name) ? ["Main", "Out 3/4", "Out 5/6"].map((name, index) => ({
    index, name, channels: 2, enabled: index === 0, trackId: null,
  })) : [];
  return { id: uid(), name, manufacturer, type, builtin, enabled: true, ready: true, error: "", hasEditor: true,
    sidechainChannels, sidechainSourceId: null, outputBuses };
}

function demoNotes(): Note[] {
  const n: Note[] = [];
  const chords = [[57, 60, 64], [53, 57, 60], [48, 52, 55], [55, 59, 62]];
  chords.forEach((c, bar) => c.forEach((p) => n.push({ pitch: p, startBeat: bar * 4, lengthBeats: 3.5, velocity: 90 })));
  return n;
}
function drumNotes(): Note[] {
  const n: Note[] = [];
  for (let b = 0; b < 16; b++) {
    if (b % 4 === 0 || b % 4 === 2.5) n.push({ pitch: 36, startBeat: b, lengthBeats: 0.25, velocity: 110 });
    if (b % 2 === 1) n.push({ pitch: 38, startBeat: b, lengthBeats: 0.25, velocity: 100 });
    for (let s = 0; s < 2; s++) n.push({ pitch: 42, startBeat: b + s * 0.5, lengthBeats: 0.25, velocity: s ? 70 : 95 });
  }
  return n;
}
function bassNotes(): Note[] {
  const roots = [45, 41, 36, 43];
  const n: Note[] = [];
  roots.forEach((r, bar) => [0, 1.5, 2, 3].forEach((o, i) => n.push({ pitch: i === 2 ? r + 12 : r, startBeat: bar * 4 + o, lengthBeats: 0.5, velocity: 100 })));
  return n;
}

function initialSession(): Session {
  const mk = (name: string, i: number, clips: Clip[], plugins: Plugin[], kind: Track["kind"] = "instrument"): Track => ({
    id: uid(), name, color: palette[i], kind, muted: false, solo: false, armed: false, gainDb: -8 - i, pan: 0, clips, plugins, outputId: "master", sends: [],
  });
  const midi = (name: string, start: number, len: number, notes: Note[]): Clip => ({
    id: uid(), type: "midi", name, startBeat: start, lengthBeats: len, offsetBeats: 0, muted: false, notes,
  });
  return {
    revision: 1, projectName: "First Session", projectPath: "D:/Workplace/AI for Music/Examples/First Session/project.aimusic",
    bpm: 122, timeSig: { numerator: 4, denominator: 4 }, loop: { enabled: true, startBeat: 0, endBeat: 32 },
    tempoMap: [{ beat: 0, bpm: 122, seconds: 0, transition: "step" }],
    timeSignatureMap: [{ beat: 0, bar: 1, numerator: 4, denominator: 4 }], markers: [],
    punch: { enabled: false, startBeat: 0, endBeat: 4, preRollBars: 1, postRollBars: 0, countIn: false, midiMode: "replace", phase: "idle" },
    countIn: { bars: 0, active: false, remainingBeats: 0, currentBeat: 0 },
    metronome: false, metronomeAccent: true, undo: "", redo: "", canUndo: false, canRedo: false, playing: false,
    positionBeats: 0, positionSeconds: 0, lengthBeats: 96, audioDevice: "扬声器 (UU远程虚拟音频设备)",
    sampleRate: 48000, bufferSize: 256, aiEndpoint: true,
    master: { gainDb: 0, pan: 0, plugins: [plugin("Pro-L 2", "effect", false, "FabFilter")] },
    tracks: [
      mk("Drums", 0, [midi("Beat A", 0, 16, drumNotes()), midi("Beat A", 16, 16, drumNotes()), midi("Beat B", 32, 32, drumNotes())], [plugin("4OSC 合成器", "instrument", true)]),
      mk("Bass", 1, [midi("Bassline", 16, 16, bassNotes()), midi("Bassline", 32, 16, bassNotes()), midi("Bassline", 48, 16, bassNotes())], [plugin("Serum", "instrument", false, "Xfer Records"), plugin("Pro-C 2", "effect", false, "FabFilter")]),
      mk("Chords", 2, [midi("Chords", 0, 16, demoNotes()), midi("Chords", 32, 32, [...demoNotes(), ...demoNotes().map((n) => ({ ...n, startBeat: n.startBeat + 16 }))])], [plugin("Serum", "instrument", false, "Xfer Records"), plugin("Pro-Q 3", "effect", false, "FabFilter"), plugin("混响", "effect", true)]),
      { ...mk("Drum Kit", 4, [], [plugin("鼓组采样器", "instrument", true)]), drumRack: { instanceId: "rack-1", pads: mockDrumPads() } },
      mk("Session Drummer", 5, [{ ...midi("鼓手", 0, 32, drumNotes()), player: mockPlayer() }], [plugin("鼓机", "instrument", true)]),
      mk("Vocal", 3, [{ id: uid(), type: "audio", name: "Lead Vox", startBeat: 32, lengthBeats: 28, offsetBeats: 0, muted: false, file: "Assets/lead.wav", gainDb: 0 }], [plugin("Pro-Q 3", "effect", false, "FabFilter")], "audio"),
    ],
    jobs: [],
    drumPatterns: [(({ lanes: _lanes, ...rest }) => rest)(mockDrumPattern())],
    recording: false,
    inputs: [
      { id: "audio-in-1", name: "Input 1 + 2", type: "audio", channels: [1, 2] },
      { id: "audio-in-mono-1", name: "Input 1", type: "audio", channels: [1] },
      { id: "audio-in-mono-2", name: "Input 2", type: "audio", channels: [2] },
      { id: "midi-in-1", name: "MIDI 键盘", type: "midi" },
    ],
  };
}

type Handler = (p: any) => unknown;

export function createMockBackend(): Backend {
  let s = initialSession();
  { const demo = mockScenes(s); s.scenes = demo.scenes; s.sceneFollowSeed = demo.seed; }
  const audioDefaults = (value: any): void => {
    if (!value || typeof value !== "object") return;
    if (value.type === "audio" && typeof value.lengthBeats === "number") {
      Object.assign(value, { transpose: 0, reversed: false, polarityInverted: false, channels: "stereo", pan: 0, sourceChannels: 2, ...value });
    }
    for (const child of Object.values(value)) if (child && typeof child === "object") audioDefaults(child);
  };
  audioDefaults(s);
  let rangeClipboard: MockRangeClipboard | undefined;
  type History = { label: string; at: number; state: Session; rangeClipboard?: MockRangeClipboard };
  const undoStack: History[] = [];
  const redoStack: History[] = [];
  const listeners: Record<string, Set<(p: any) => void>> = {};
  const emit = (e: string, p: unknown) => listeners[e]?.forEach((fn) => fn(p));
  const stemModels = mockStemModels(uid, emit);
  let position = 0;
  let lastTick = performance.now();
  let countIn: { start: number; end: number; clicks: number[]; beatsPerBar: number } | undefined;
  const managedStates = new Map<string, PluginManagerState>();
  const managedPlugin = (entry: AvailablePlugin): ManagedPlugin => {
    const state = managedStates.get(entry.id) ?? "ok";
    return { key: entry.id, name: entry.name, path: entry.path, manufacturer: entry.manufacturer,
      format: entry.format ?? "VST3", state, reason: state === "ok" ? null : "user",
      scanError: null, crashCount: 0, lastCrashAt: null, suggestBlock: false };
  };
  const peaks = new Map<string, [number, number]>();
  const paramValues = new Map<string, Record<string, number>>();
  const PARAM_NAMES = ["Cutoff", "Resonance", "Attack", "Decay", "Sustain", "Release", "Drive", "Mix", "Width", "Detune", "Glide", "Volume"];
  const pluginParams = (id: string) => {
    if (!paramValues.has(id)) paramValues.set(id, Object.fromEntries(PARAM_NAMES.map((n, i) => [n.toLowerCase(), ((i * 37) % 100) / 100])));
    return paramValues.get(id)!;
  };
  const builtinState = new Map<string, Record<string, number>>();
  // afm_synth preview: drawn LFO curves and custom wavetable names per instance.
  type SynthTuning = { name: string; degrees: number; rootNote: number; rootFrequency: number } | null;
  type SynthMatch = { started: number; source: string; cancelled?: boolean };
  const synthExtras = new Map<string, { userTables: (string | null)[]; lfoCurves: (number[][] | null)[]; tuning?: SynthTuning;
    fxOrder?: string[]; match?: SynthMatch }>();
  const synthExtra = (id: string) => {
    if (!synthExtras.has(id)) synthExtras.set(id, { userTables: [null, null, null], lfoCurves: [null, null, null, null] });
    return synthExtras.get(id)!;
  };
  /** Preview of plugin.synth_match: four seconds of progress, then "applied". */
  const mockSynthMatch = (id: string) => {
    const match = synthExtras.get(id)?.match;
    if (!match) return null;
    const progress = match.cancelled ? 0 : Math.min(1, (Date.now() - match.started) / 4000);
    const running = !match.cancelled && progress < 1;
    return { running, progress, distance: 18 - 12 * progress, source: match.source, applied: !running && !match.cancelled,
      ...(running ? {} : { startDistance: 18, note: 57, frequency: 220, cents: 0, evaluations: 2000, startedFrom: "拨弦", holdSeconds: 1 }) };
  };
  const multisample = mockMultisampleHandlers();
  const builtinValues = (id: string) => {
    if (!builtinState.has(id)) builtinState.set(id, {});
    return builtinState.get(id)!;
  };
  const fmt = (n: string, v: number) => (n === "cutoff" ? `${Math.round(20 * Math.pow(1000, v))} Hz` : n === "volume" ? `${(v * 66 - 60).toFixed(1)} dB` : `${Math.round(v * 100)} %`);

  const findTrack = (id: string) => {
    const t = s.tracks.find((t) => t.id === id);
    if (!t) throw new Error("Track not found");
    return t;
  };
  const findClip = (id: string): [Track, Clip] => {
    for (const t of s.tracks) for (const c of t.clips) if (c.id === id) return [t, c];
    throw new Error("Clip not found");
  };
  const findAudio = (id: string, editing = false): [Track, Clip] => {
    for (const scene of s.scenes ?? []) for (const cell of scene.cells) if (cell.clip.id === id) {
      if (editing && s.playing) throw new Error("Stop playback before editing a scene cell");
      const track = findTrack(cell.trackId);
      if (editing && track.frozen) throw new Error("Unfreeze the track to edit clips");
      return [track, cell.clip];
    }
    const found = findClip(id);
    if (editing && found[0].frozen) throw new Error("Unfreeze the track to edit clips");
    return found;
  };
  const findMidiEdit = (id: string) => {
    if (s.recording) throw new Error("Stop recording before editing MIDI expression");
    const [track, clip] = findAudio(id, true);
    if (clip.type !== "midi") throw new Error("MIDI clip required");
    if (clip.player || clip.harmonyPart || clip.drumPatternId || clip.patternId || clip.patternInstanceId)
      throw new Error("Detach the linked clip before editing MIDI expression");
    return [track, clip] as const;
  };
  const findPlugin = (id: string): [Plugin[], Plugin] => {
    for (const list of [s.master.plugins, ...s.tracks.map((t) => t.plugins)]) {
      const p = list.find((p) => p.id === id);
      if (p) return [list, p];
    }
    throw new Error("Plugin instance not found");
  };
  const slope = (point: TempoPoint, next?: TempoPoint) =>
    next && point.transition === "linear" ? ((point.endBpm ?? next.bpm) - point.bpm) / (next.beat - point.beat) : 0;
  const elapsed = (bpm: number, rate: number, beats: number) =>
    rate === 0 ? beats * 60 / bpm : 60 * Math.log1p(rate * beats / bpm) / rate;
  const locate = (value: number, units: "beat" | "seconds") => {
    const points = s.tempoMap!;
    let i = points.length - 1;
    while (i > 0 && points[i][units] > value) --i;
    const point = points[i];
    const rate = slope(point, points[i + 1]);
    const time = value - point.seconds;
    const beats = units === "beat" ? value - point.beat
      : rate === 0 ? time * point.bpm / 60 : point.bpm * Math.expm1(rate * time / 60) / rate;
    return { beat: point.beat + beats, bpm: point.bpm + rate * beats,
      seconds: units === "seconds" ? value : point.seconds + elapsed(point.bpm, rate, beats) };
  };
  const timeAt = (beat: number) => locate(beat, "beat").seconds;
  const beatAt = (seconds: number) => locate(seconds, "seconds").beat;
  const currentCountIn = (now = performance.now()): CountInStatus => {
    const bars = s.countIn?.bars ?? 0;
    if (!countIn || now >= countIn.end) return { bars, active: false, remainingBeats: 0, currentBeat: 0 };
    const elapsed = Math.max(0, countIn.clicks.filter((click) => click <= now).length - 1);
    return { bars, active: true, remainingBeats: countIn.clicks.length - elapsed,
      currentBeat: elapsed % countIn.beatsPerBar + 1 };
  };
  // Logic-style recording on the selected track when nothing is armed (CommandsRecording.cpp): armed for one pass.
  let autoArmed: string | null = null;
  let recordStart = -1;
  const stopTransport = () => {
    if (countIn) position = countIn.start;
    countIn = undefined;
    s.countIn = currentCountIn();
    s.playing = s.recording = false;
    recordStart = -1;
    if (autoArmed) { const t = s.tracks.find((x) => x.id === autoArmed); if (t) t.armed = false; autoArmed = null; emit("afm_state", stateSnapshot()); }
  };
  const crossfade = (p: Record<string, any>, apply: boolean) => {
    const [trackA, a] = findClip(p.leftClipId), [trackB, b] = findClip(p.rightClipId);
    if (trackA !== trackB || a === b || a.type !== "audio" || b.type !== "audio") throw new Error("Choose two audio clips on the same track");
    const [left, right] = a.startBeat <= b.startBeat ? [a, b] : [b, a];
    const aEnd = left.startBeat + left.lengthBeats, bEnd = right.startBeat + right.lengthBeats;
    if (left.startBeat === right.startBeat || aEnd >= bEnd) throw new Error("Crossfade needs two consecutive clips without containment");
    const aTime = timeAt(aEnd), bTime = timeAt(right.startBeat);
    const overlap = aTime - bTime;
    if (overlap < -1e-7) throw new Error("Bring the two clips together before crossfading");
    const requestedMs = p.lengthMs ?? (overlap > 1e-7 ? overlap * 1000 : 20);
    // The browser preview has clip geometry but no decoded source files or unused handles.
    const lengthMs = Math.min(requestedMs, Math.max(0, overlap) * 1000);
    if (lengthMs <= 1e-4 && requestedMs > 0) throw new Error("The clips need more unused source audio for this crossfade");
    const startSeconds = (aTime + bTime) / 2 - lengthMs / 2000, endSeconds = startSeconds + lengthMs / 1000;
    const startBeat = beatAt(startSeconds), endBeat = beatAt(endSeconds);
    const curve = p.curve ?? "equal_power";
    if (apply) {
      Object.assign(left, { lengthBeats: endBeat - left.startBeat, fadeOutMs: lengthMs, fadeOutCurve: curve });
      Object.assign(right, { offsetBeats: right.offsetBeats + startBeat - right.startBeat,
        startBeat, lengthBeats: bEnd - startBeat, fadeInMs: lengthMs, fadeInCurve: curve });
    }
    return { leftClipId: left.id, rightClipId: right.id, startBeat, endBeat, startSeconds, endSeconds,
      lengthMs, requestedMs, curve, clamped: Math.abs(lengthMs - requestedMs) > 1e-4 };
  };
  const setTempos = (points: TempoPoint[]) => {
    points.sort((a, b) => a.beat - b.beat);
    if (points[0]?.beat !== 0) throw new Error("Keep the opening tempo at beat 0");
    let time = 0;
    s.tempoMap = points.map((point, i) => {
      const previous = points[i - 1];
      if (previous) {
        if (point.beat - previous.beat < 1 / 960 - 1e-8) throw new Error("Tempo points must be at least one MIDI tick apart");
        time += elapsed(previous.bpm, slope(previous, point), point.beat - previous.beat);
      }
      if (point.bpm < 20 || point.bpm > 300) throw new Error("bpm out of range");
      return { ...point, seconds: time };
    });
    s.bpm = points[0].bpm;
  };
  const recompute = () => {
    for (const track of s.tracks) for (const clip of track.clips) if (clip.type === "audio") {
      const start = timeAt(clip.startBeat), end = timeAt(clip.startBeat + clip.lengthBeats);
      Object.assign(clip, { startSeconds: start, lengthSeconds: end - start,
        fadeInEndBeat: clip.fadeInRange?.endBeat ?? beatAt(Math.min(end, start + (clip.fadeInMs ?? 0) / 1000)),
        fadeOutStartBeat: clip.fadeOutRange?.startBeat ?? beatAt(Math.max(start, end - (clip.fadeOutMs ?? 0) / 1000)) });
    }
    s.lengthBeats = Math.max(0, ...s.tracks.flatMap((t) => t.clips.map((c) => c.startBeat + c.lengthBeats)));
    s.canUndo = undoStack.length > 0; s.canRedo = redoStack.length > 0;
    s.undo = undoStack.at(-1)?.label ?? ""; s.redo = redoStack.at(-1)?.label ?? "";
  };
  const rollBeat = (beat: number, bars: number) => {
    let bar = barAt(beat, s);
    const offset = beat - bar.start;
    for (let i = 0; i < Math.abs(bars); i++) {
      if (bars < 0 && bar.start === 0) return 0;
      bar = barAt(bars > 0 ? bar.end : bar.start - 1e-6, s);
    }
    return Math.min(bar.end, bar.start + offset);
  };
  const findMarker = (id: string) => {
    const marker = s.markers?.find((m) => m.id === id);
    if (!marker) throw new Error("Marker not found");
    return marker;
  };
  const setSignatures = (points: TimeSignatureChange[]) => {
    points.sort((a, b) => a.beat - b.beat);
    let bar = 1;
    s.timeSignatureMap = points.map((point, index) => {
      const prev = points[index - 1];
      if (prev) bar += Math.max(1, Math.ceil((point.beat - prev.beat) * prev.denominator / (4 * prev.numerator) - 1e-8));
      return { ...point, bar };
    });
    s.timeSig = { numerator: points[0].numerator, denominator: points[0].denominator };
    return true;
  };
  const arrangeSection = (p: Record<string, any>, apply: boolean) => {
    if (s.playing || s.recording) throw new Error("Stop playback and recording before rearranging sections");
    if (s.tracks.some((track) => track.frozen)) throw new Error("Unfreeze tracks before rearranging sections");
    const source = findMarker(p.markerId);
    const start = source.startBeat, end = source.endBeat, before: number = p.beforeBeat;
    if (end === null) throw new Error("Choose a range marker to rearrange");
    const copying = p.operation === "copy";
    if (!copying && before >= start && before <= end) throw new Error("Choose an insertion position outside the current section");
    const pieces: { from: number; to: number; at: number; copy: boolean }[] = [];
    let at = 0;
    const add = (from: number, to: number, copy = false) => {
      if (to > from) { pieces.push({ from, to, at, copy }); at += to - from; }
    };
    if (copying) { add(0, before); add(start, end, true); add(before, Infinity); }
    else if (before < start) { add(0, before); add(start, end); add(before, start); add(end, Infinity); }
    else { add(0, start); add(end, before); add(start, end); add(before, Infinity); }
    const fragments = (from: number, to: number) => pieces.flatMap((piece) => {
      const first = Math.max(from, piece.from), last = Math.min(to, piece.to);
      return last <= first ? [] : [{ first, last, start: piece.at + first - piece.from, copy: piece.copy }];
    });
    const resultStart = copying || before < start ? before : before - (end - start);
    const plan = { operation: p.operation, beforeBeat: before, startBeat: resultStart, endBeat: resultStart + end - start,
      bar: barAt(resultStart, s).number, affectedClips: 0, splitClips: 0, newClips: 0, addedMarkers: 0, automationLanes: 0 };
    const nextClips = s.tracks.map((track) => track.clips.flatMap((clip) => {
      const parts = fragments(clip.startBeat, clip.startBeat + clip.lengthBeats);
      if (parts.length === 1 && parts[0].start === clip.startBeat) return [clip];
      ++plan.affectedClips;
      plan.newClips += parts.length - 1;
      if (parts.filter((part) => !part.copy).length > 1) ++plan.splitClips;
      const original = parts.find((part) => !part.copy && part.first === clip.startBeat);
      return parts.map((part) => {
        const offset = part.first - clip.startBeat;
        const lengthBeats = part.last - part.first;
        const notes = clip.notes?.flatMap((note) => {
          const first = Math.max(offset, note.startBeat), last = Math.min(offset + lengthBeats, note.startBeat + note.lengthBeats);
          return last <= first ? [] : [{ ...note, startBeat: first - offset, lengthBeats: last - first }];
        });
        return { ...clip, id: part === original ? clip.id : uid(), startBeat: part.start,
          lengthBeats, offsetBeats: clip.offsetBeats + offset, notes };
      });
    }));
    const nextMarkers: SongMarker[] = [];
    let resultMarker = source;
    for (const marker of s.markers ?? []) {
      if (marker.endBeat === null) {
        for (const piece of pieces) if (marker.startBeat >= piece.from && marker.startBeat < piece.to) {
          nextMarkers.push({ ...marker, id: piece.copy ? uid() : marker.id, startBeat: piece.at + marker.startBeat - piece.from });
        }
        continue;
      }
      const parts = fragments(marker.startBeat, marker.endBeat);
      const kept = parts.find((part) => !part.copy && part.first === marker.startBeat);
      for (const part of parts) {
        if (part.copy && (marker.startBeat < start || marker.endBeat > end)) continue;
        if (part !== kept) ++plan.addedMarkers;
        const item = { ...marker, id: part === kept ? marker.id : uid(), name: marker.name + (part.copy ? "（副本）" : ""),
          startBeat: part.start, endBeat: part.start + part.last - part.first };
        if (marker.id === source.id && (copying ? part.copy : part === kept)) resultMarker = item;
        nextMarkers.push(item);
      }
    }
    plan.automationLanes = s.tracks.reduce((total, track) => total + (track.automation?.length ?? 0), 0);
    if (!apply) return plan;
    const nextMeters = pieces.flatMap((piece) => {
      const bar = barAt(piece.from, s);
      const within = s.timeSignatureMap!.filter((point) => point.beat > piece.from && point.beat < piece.to);
      const mapped = within.map((point) => ({ ...point, beat: piece.at + point.beat - piece.from }));
      if (piece.from > bar.start && bar.end < (within[0]?.beat ?? piece.to)) {
        mapped.unshift({ beat: piece.at + bar.end - piece.from, bar: 1, numerator: bar.numerator, denominator: bar.denominator });
      }
      return [{ beat: piece.at, bar: 1, numerator: bar.numerator, denominator: bar.denominator }, ...mapped];
    });
    const nextAutomation = s.tracks.map((track) => track.automation?.map((lane) => {
      if (!lane.points.length) return lane;
      const valueAt = (beat: number) => {
        const index = lane.points.findIndex((point) => point.beat >= beat);
        if (index <= 0) return (index === 0 ? lane.points[0] : lane.points.at(-1)!).value;
        const left = lane.points[index - 1], right = lane.points[index];
        return left.value + (right.value - left.value) * (timeAt(beat) - timeAt(left.beat)) / (timeAt(right.beat) - timeAt(left.beat));
      };
      return { ...lane, points: pieces.flatMap((piece) => {
        const middle = lane.points.filter((point) => point.beat >= piece.from && point.beat < piece.to)
          .map((point) => ({ ...point, beat: piece.at + point.beat - piece.from }));
        if (middle[0]?.beat !== piece.at) middle.unshift({ beat: piece.at, value: valueAt(piece.from) });
        if (Number.isFinite(piece.to)) middle.push({ beat: piece.at + piece.to - piece.from, value: valueAt(piece.to) });
        return middle;
      }) };
    }));
    if (s.tempoMap!.length > 1) {
      const tempos: TempoPoint[] = [];
      for (const piece of pieces) s.tempoMap!.forEach((point, index) => {
        const next = s.tempoMap![index + 1];
        const first = Math.max(point.beat, piece.from), last = Math.min(next?.beat ?? Infinity, piece.to);
        if (first >= last) return;
        const rate = slope(point, next);
        tempos.push({ beat: piece.at + first - piece.from, bpm: point.bpm + rate * (first - point.beat),
          transition: rate === 0 ? "step" : "linear", endBpm: rate === 0 ? undefined : point.bpm + rate * (last - point.beat), seconds: 0 });
      });
      setTempos(tempos);
    }
    setSignatures(nextMeters);
    s.tracks.forEach((track, i) => {
      track.clips = nextClips[i].sort((a, b) => a.startBeat - b.startBeat);
      track.automation = nextAutomation[i];
    });
    s.markers = nextMarkers.sort((a, b) => a.startBeat - b.startBeat);
    position = plan.startBeat;
    return { ...plan, marker: resultMarker };
  };
  const feedsInto = (from: string, to: string) => {
    const pending = [from], seen = new Set<string>();
    while (pending.length) {
      const id = pending.pop()!;
      if (id === to) return true;
      if (id === "master" || seen.has(id)) continue;
      seen.add(id);
      const track = findTrack(id);
      pending.push(track.outputId ?? "master", ...(track.sends ?? []).map((send) => send.returnId));
      pending.push(...s.tracks.filter((t) => t.instrumentOutput?.trackId === id || t.plugins.some((p) => p.sidechainSourceId === id)).map((t) => t.id));
    }
    return false;
  };
  const addTrack = (p: { name: string; kind?: Track["kind"]; color?: string; instrument?: boolean; index?: number }) => {
    const kind = p.kind ?? "instrument";
    const t: Track = {
      id: uid(), name: p.name, color: p.color ?? palette[s.tracks.length % palette.length], kind, muted: false, solo: false,
      armed: false, gainDb: isMixTrack(kind) ? 0 : -12, pan: 0, clips: [], outputId: "master", sends: [],
      plugins: kind === "instrument" && p.instrument !== false ? [plugin("4OSC 合成器", "instrument", true)] : [],
    };
    s.tracks.splice(p.index ?? s.tracks.length, 0, t);
    return { trackId: t.id };
  };
  const insertPlugin = (p: Record<string, any>, inst: Plugin) => {
    const trackId = p.newTrack ? addTrack({
      name: p.name ?? inst.name, kind: inst.type === "instrument" ? "instrument" : "audio", color: p.color, instrument: false,
    }).trackId : p.trackId;
    const list = trackId === "master" ? s.master.plugins : findTrack(trackId).plugins;
    if (inst.outputBuses?.length) inst.outputBuses[0].trackId = trackId;
    list.splice(p.index ?? (inst.type === "instrument" ? 0 : list.length), 0, inst);
    return { instanceId: inst.id, name: inst.name, trackId };
  };

  const audio = {
    type: "Windows Audio", output: "扬声器 (UU远程虚拟音频设备)", input: "", sampleRate: 48000, bufferSize: 480,
  };
  const AUDIO_TYPES = [
    { name: "Windows Audio", outputs: ["扬声器 (UU远程虚拟音频设备)", "UGREEN (NVIDIA High Definition Audio)", "Realtek Digital Output (Realtek(R) Audio)"], inputs: ["麦克风 (Realtek(R) Audio)"] },
    { name: "Windows Audio (Exclusive Mode)", outputs: ["UGREEN (NVIDIA High Definition Audio)", "Realtek Digital Output (Realtek(R) Audio)"], inputs: ["麦克风 (Realtek(R) Audio)"] },
    { name: "DirectSound", outputs: ["Primary Sound Driver", "UGREEN (NVIDIA High Definition Audio)"], inputs: ["Primary Sound Capture Driver"] },
  ];
  const stateSnapshot = () => sampleEditor.snapshot(clone(s));
  const pitchTuneTelemetry = createPitchTuneMock();
  const monitorMock = mockMonitorHandlers(() => s);
  // Global recording preferences (CommandsRecording.cpp recording.settings / _set): outside project history.
  const recordingPrefs = { returnToStart: true, bitDepth: 24, offsetMs: 0, audioFolder: true };
  const read: Record<string, Handler> = {
    "recording.settings": () => ({ ...recordingPrefs }),
    "recording.settings_set": (p) => {
      if (s.recording) throw new Error("Stop recording before changing the recording settings");
      if (typeof p.returnToStart === "boolean") recordingPrefs.returnToStart = p.returnToStart;
      if (p.bitDepth !== undefined) { if (![16, 24, 32].includes(p.bitDepth)) throw new Error("bitDepth must be 16, 24 or 32"); recordingPrefs.bitDepth = p.bitDepth; }
      if (typeof p.offsetMs === "number") recordingPrefs.offsetMs = Math.max(-200, Math.min(200, p.offsetMs));
      if (typeof p.audioFolder === "boolean") recordingPrefs.audioFolder = p.audioFolder;
      return { ...recordingPrefs };
    },
    "note.preview": () => ({ played: false }),
    "mix.get_plan": () => ({ available: false, audition: s.mixAudition ?? null }),
    "audio.devices": () => ({
      types: AUDIO_TYPES,
      current: { ...audio, availableSampleRates: [44100, 48000, 96000], availableBufferSizes: [128, 256, 480, 512, 1024],
        outputLatencyMs: audio.bufferSize / audio.sampleRate * 1000 + 3, inputLatencyMs: audio.bufferSize / audio.sampleRate * 1000 + 2,
        systemDefaultOutput: "扬声器 (UU远程虚拟音频设备)", outputChannelNames: MOCK_OUTPUT_CHANNELS, isVirtual: /虚拟|virtual/i.test(audio.output) },
    }),
    "section.preview": (p) => arrangeSection(p, false),
    "clip.crossfade_preview": (p) => crossfade(p, false),
    // Strip Silence preview: a synthetic level picture (phrases with gaps) and the regions above the threshold.
    "audio.silence_detect": (p) => {
      const [, clip] = findClip(p.clipId);
      const threshold = p.thresholdDb ?? -40, n = 200;
      const levels = Array.from({ length: n }, (_, i) => { const t = i / n; const phrase = Math.sin(t * Math.PI * 7) > -.2; return phrase ? -12 - 10 * Math.abs(Math.sin(t * 40)) : -58 + 4 * Math.sin(t * 90); });
      const regions: [number, number][] = [];
      for (let i = 0; i < n;) { if (levels[i] < threshold) { i++; continue; } let j = i; while (j < n && levels[j] >= threshold) j++;
        regions.push([clip.startBeat + i / n * clip.lengthBeats, clip.startBeat + j / n * clip.lengthBeats]); i = j; }
      const sounding = regions.reduce((sum, [a, b]) => sum + b - a, 0);
      return { clipId: clip.id, startBeat: clip.startBeat, lengthBeats: clip.lengthBeats, regions, silentFraction: 1 - sounding / clip.lengthBeats, levels };
    },
    "tempo.convert": (p) => p.beats ? p.beats.map((beat: number) => locate(beat, "beat"))
      : p.seconds.map((seconds: number) => locate(seconds, "seconds")),
    "session.get": stateSnapshot,
    "plugins.list": () => clone(AVAILABLE.filter((entry) => managedPlugin(entry).state === "ok")),
    "plugins.manager_list": () => AVAILABLE.map(managedPlugin),
    "edit.history": (): EditHistory => {
      const limit = 100;
      const entries = (stack: History[]) => stack.slice(-limit).reverse().map(({ label, at }, index) => ({ label, at, index }));
      return { undo: entries(undoStack), redo: entries(redoStack), limit };
    },
    "routing.latency": () => mockLatencyReport(s),
    ...monitorMock.read,
    "plugin.telemetry": (p) => {
      const [, found] = findPlugin(p.instanceId);
      if (found.builtinType === pitchTuneType) return pitchTuneTelemetry(found, s, timeAt(position), beatAt, p.afterSequence);
      if (found.builtinType === "afm_multisample") return multisample.telemetry(found.id);
      if (found.builtinType === "afm_drumsynth") return mockDrumSynthTelemetry(found.id);
      if (found.builtinType === "afm_epiano") return mockEPianoTelemetry(found.id);
      if (found.builtinType === "afm_organ") return mockOrganTelemetry(found.id);
      if (found.builtinType === "afm_physmod") return mockPhysModTelemetry(found.id);
      if (found.builtinType === "afm_granular") return mockGranularTelemetry(found.id);
      if (found.builtinType === "afm_synth" && p.wavetable !== undefined) return mockSynthWavetable(p.wavetable, p.frames, p.points);
      if (found.builtinType === "afm_synth") {
        const extras = synthExtras.get(found.id);
        return { ...mockBuiltinTelemetry("afm_synth", found.id, builtinValues(found.id)),
          userTables: extras?.userTables ?? [null, null, null], lfoCurves: extras?.lfoCurves ?? [null, null, null, null], tuning: extras?.tuning ?? null,
          fxOrder: extras?.fxOrder ?? ["dist", "comp", "eq", "chorus", "phaser", "delay", "reverb"], match: mockSynthMatch(found.id) };
      }
      return mockBuiltinTelemetry(found.builtinType ?? "", found.id, builtinValues(found.id));
    },
    "plugin.pitch_tune_get": (p) => mockPitchTuneMidiSource(findPlugin(p.instanceId)[1], s),
    "plugin.parameters": (p) => {
      const [, found] = findPlugin(p.instanceId);
      if (found.builtinType === pitchTuneType) return mockPitchTuneParameters(found);
      if (found.builtinType && MOCK_BUILTINS[found.builtinType]) return mockBuiltinParameters(found.builtinType, builtinValues(found.id));
      return Object.entries(pluginParams(p.instanceId)).map(([id, v]) => ({ id, name: PARAM_NAMES.find((n) => n.toLowerCase() === id)!, label: "", normalized: v, text: fmt(id, v) }));
    },
    "automation.params": (p) => {
      const t = findTrack(p.trackId);
      const list = [{ param: "volume", name: "音量", value: Math.pow(10, t.gainDb / 40) * 0.77 }, { param: "pan", name: "声像", value: (t.pan + 1) / 2 }];
      for (const send of t.sends ?? []) list.push({ param: `send:${send.id}`, name: `发送到 ${findTrack(send.returnId).name}`, value: Math.exp((send.db - 6) / 20) });
      for (const pl of t.plugins) {
        if (pl.builtinType === pitchTuneType) {
          for (const { id, name, normalized } of mockPitchTuneParameters(pl))
            list.push({ param: `${pl.id}:${id}`, name: `${pl.name} · ${name}`, value: normalized });
        } else {
          for (const [id, v] of Object.entries(pluginParams(pl.id)))
            list.push({ param: `${pl.id}:${id}`, name: `${pl.name} · ${PARAM_NAMES.find((n) => n.toLowerCase() === id)}`, value: v });
        }
      }
      return list;
    },
    // Vocal pitch editing (preview only): a sung phrase of eight notes with drift and vibrato, edited in memory.
    "pitch.get": (p) => {
      const [, c] = findAudio(p.clipId, false);
      if (c.type !== "audio") throw new Error("Audio clip required");
      const model = mockPitchModel(p.clipId, (c.lengthSeconds ?? (c.lengthBeats * 60 / s.bpm)));
      return { clipId: p.clipId, model, pending: false, ready: true, error: "", sourceFirstSeconds: 0, visibleSeconds: model.duration, warning: "" };
    },
    "pitch.edit": (p) => {
      const model = mockPitchModels.get(p.clipId);
      if (!model) throw new Error("Analyze pitch before editing note blobs");
      const ids: string[] = p.blobIds ?? Object.keys(p.transposeCentsById ?? {});
      for (const blob of model.blobs.filter((b: any) => ids.includes(b.id))) {
        if (p.transposeCents !== undefined) blob.transpose = p.transposeCents / 100;
        if (p.transposeCentsById?.[blob.id] !== undefined) blob.transpose = p.transposeCentsById[blob.id] / 100;
        if (p.driftStrength !== undefined) blob.drift = p.driftStrength;
        if (p.vibratoScale !== undefined) blob.vibrato = p.vibratoScale;
        if (p.formantSemitones !== undefined) blob.formant = p.formantSemitones;
        if (p.preserveFormants !== undefined) blob.preserveFormants = p.preserveFormants;
        if (p.targetFirstSeconds !== undefined || p.targetEndSeconds !== undefined) {
          const first = p.targetFirstSeconds ?? blob.time[0].target, end = p.targetEndSeconds ?? blob.time.at(-1).target;
          blob.time = [{ source: blob.first, target: first }, { source: blob.end, target: end }];
        }
      }
      model.version++; s.revision++;
      return { ready: true };
    },
    "pitch.reset": (p) => {
      const model = mockPitchModels.get(p.clipId);
      for (const blob of model?.blobs ?? []) if (!p.blobIds || p.blobIds.includes(blob.id))
        Object.assign(blob, { transpose: 0, quantize: 0, quantizeShift: 0, drift: 0, vibrato: 1, formant: 0, time: [{ source: blob.first, target: blob.first }, { source: blob.end, target: blob.end }] });
      s.revision++;
      return { ready: true };
    },
    "pitch.analyze": (p) => { mockPitchModels.delete(p.clipId); s.revision++; return { ready: true }; },
    "audio.peaks": (p) => {
      const [, c] = findAudio(p.clipId, false);
      if (c.type !== "audio") throw new Error("Audio clip required");
      const n = p.points ?? 256;
      const out: number[] = [];
      for (let i = 0; i < n; i++) {
        const at = c.reversed ? n - 1 - i : i;
        const left = 0.25 * (0.3 + 0.7 * Math.abs(Math.sin(at / 23)));
        const right = 0.2 * (0.3 + 0.7 * Math.abs(Math.sin(at / 17)));
        const v = c.channels === "left" ? left : c.channels === "right" ? right : c.channels === "mono" ? (left + right) / 2 : Math.max(left, right);
        const low = -v * 0.8, high = v;
        out.push(c.polarityInverted ? -high : low, c.polarityInverted ? -low : high);
      }
      return { channels: 1, peaks: out };
    },
    "jobs.get": (p) => s.jobs.find((j) => j.jobId === p.jobId),
  };

  const write: Record<string, Handler> = {
    ...monitorMock.write,
    "transport.play": () => { s.playing = true; lastTick = performance.now(); },
    "transport.stop": stopTransport,
    "transport.toggle": () => { if (s.playing) stopTransport(); else s.playing = true; lastTick = performance.now(); },
    "transport.seek": (p) => { position = p.beat ?? locate(p.seconds, "seconds").beat; },
    "transport.loop": (p) => {
      Object.assign(s.loop, Object.fromEntries(Object.entries(p).filter(([, v]) => v !== undefined)));
      if (s.loop.enabled) s.punch.enabled = false;
    },
    "transport.midi_cycle": (p) => {
      s.midiCycleMode = p.mode === "takes" ? "takes" : "overdub";
      return { mode: s.midiCycleMode };
    },
    "transport.punch": (p) => {
      const update = { ...s.punch, ...p };
      if (timeAt(update.endBeat) - timeAt(update.startBeat) < 0.02) throw new Error("Punch range must be at least 20 milliseconds");
      s.punch = update;
      if (s.punch.enabled) s.loop.enabled = false;
      return s.punch;
    },
    "transport.count_in": (p) => {
      if (s.recording) throw new Error("Stop recording before changing the count-in");
      if (![0, 1, 2, 4].includes(p.bars)) throw new Error("Count-in bars must be 0, 1, 2 or 4");
      s.countIn = { ...currentCountIn(), bars: p.bars };
      return s.countIn;
    },
    "transport.metronome": (p) => {
      if (p.enabled !== undefined) s.metronome = p.enabled;
      if (p.accentBars !== undefined) s.metronomeAccent = p.accentBars;
    },
    "tempo.set": (p) => {
      const beat = p.beat ?? 0, from = p.fromBeat ?? beat;
      const existing = s.tempoMap!.find((point) => point.beat === from);
      setTempos([...s.tempoMap!.filter((point) => point.beat !== from),
        { beat, bpm: p.bpm, transition: p.transition ?? existing?.transition ?? "step",
          endBpm: p.transition === "step" ? undefined : "endBpm" in p ? p.endBpm ?? undefined : existing?.endBpm, seconds: 0 }]);
    },
    "tempo.remove": (p) => setTempos(s.tempoMap!.filter((point) => point.beat !== p.beat)),
    "tempo.replace": (p) => setTempos(p.points.map((point: TempoPoint) => ({ ...point, transition: point.transition ?? "step" }))),
    "section.apply": (p) => arrangeSection(p, true),
    "timesig.set": (p) => {
      const beat = p.beat ?? 0, from = p.fromBeat ?? beat;
      const remaining = s.timeSignatureMap!.filter((point) => point.beat !== from);
      if ((from === 0 && beat !== 0) || remaining.some((point) => Math.abs(point.beat - beat) < 1 / 960))
        throw new Error("Choose an unused position and keep the first time signature at beat 0");
      return setSignatures([...remaining, { beat, bar: 1, numerator: p.numerator, denominator: p.denominator }]);
    },
    "timesig.remove": (p) => {
      if (!p.beat) throw new Error("Choose a time signature change after the beginning of the song");
      return setSignatures(s.timeSignatureMap!.filter((point) => point.beat !== p.beat));
    },
    "marker.set": (p) => {
      const list = s.markers ?? [];
      const old = p.markerId ? findMarker(p.markerId) : undefined;
      const marker: SongMarker = {
        id: old?.id ?? uid(), name: p.name ?? old?.name ?? "定位点",
        color: p.color ?? old?.color ?? "#5a7fe0",
        startBeat: p.startBeat ?? old?.startBeat ?? 0,
        endBeat: "endBeat" in p ? p.endBeat : old?.endBeat ?? null,
      };
      if (marker.endBeat !== null && marker.endBeat <= marker.startBeat) throw new Error("Marker end must be after its start");
      s.markers = [...list.filter((m) => m.id !== marker.id), marker].sort((a, b) => a.startBeat - b.startBeat);
      return marker;
    },
    "marker.remove": (p) => { s.markers = (s.markers ?? []).filter((m) => m.id !== p.markerId); return true; },
    "marker.jump": (p) => {
      const list = s.markers ?? [];
      const marker = p.markerId ? findMarker(p.markerId) : p.direction === "next"
        ? list.find((m) => m.startBeat > position + 1e-8) : list.filter((m) => m.startBeat < position - 1e-8).at(-1);
      if (!marker) throw new Error(p.direction === "next" ? "No later marker" : "No earlier marker");
      if (p.edge === "end" && marker.endBeat === null) throw new Error("Choose an available marker edge");
      position = p.edge === "end" ? marker.endBeat! : marker.startBeat;
      return marker;
    },
    "marker.loop": (p) => {
      const marker = findMarker(p.markerId);
      if (marker.endBeat === null) throw new Error("Choose a range marker with a start and end");
      s.loop = { enabled: true, startBeat: marker.startBeat, endBeat: marker.endBeat };
      s.punch.enabled = false;
      position = marker.startBeat;
      return marker;
    },
    "track.add": addTrack,
    "track.delete": (p) => {
      const removed = findTrack(p.trackId);
      s.tracks = s.tracks.filter((t) => t !== removed);
      for (const t of s.tracks) {
        if (t.outputId === removed.id) t.outputId = removed.outputId;
        if (t.instrumentOutput?.trackId === removed.id) t.instrumentOutput = null;
        for (const p of t.plugins) for (const bus of p.outputBuses ?? [])
          if (bus.trackId === removed.id) { bus.trackId = null; bus.enabled = false; }
        const send = t.sends?.find((x) => x.returnId === removed.id);
        if (send) {
          t.sends = t.sends?.filter((x) => x !== send);
          t.automation = t.automation?.filter((lane) => lane.param !== `send:${send.id}`);
        }
      }
      for (const plugin of [...s.master.plugins, ...s.tracks.flatMap((t) => t.plugins)])
        if (plugin.sidechainSourceId === removed.id) plugin.sidechainSourceId = null;
    },
    "track.rename": (p) => { findTrack(p.trackId).name = p.name; },
    "track.color": (p) => { findTrack(p.trackId).color = p.color; },
    "track.color_batch": (p) => {
      if (s.recording) throw new Error("Stop recording before recoloring tracks");
      if (!Array.isArray(p.tracks) || !p.tracks.length || p.tracks.length > 128) throw new Error("Supply 1 to 128 track colors");
      const seen = new Set<string>();
      const colors = p.tracks.map(({ trackId, color }: { trackId: string; color: unknown }) => {
        const track = findTrack(trackId);
        if (seen.has(trackId)) throw new Error("Track color batch contains a duplicate track");
        if (typeof color !== "string" || !/^#[0-9a-f]{6}$/i.test(color)) throw new Error("color must be #rrggbb");
        seen.add(trackId);
        return { track, color: color.toLowerCase() };
      });
      let changed = 0;
      for (const { track, color } of colors) if (track.color.toLowerCase() !== color) {
        track.color = color;
        changed++;
      }
      return { changed };
    },
    "track.move": (p) => {
      const t = findTrack(p.trackId);
      s.tracks = s.tracks.filter((x) => x !== t);
      s.tracks.splice(Math.max(0, Math.min(s.tracks.length, p.index)), 0, t);
    },
    "track.gain": (p) => { if (p.trackId === "master") s.master.gainDb = p.db; else findTrack(p.trackId).gainDb = p.db; },
    "track.pan": (p) => { if (p.trackId === "master") s.master.pan = p.pan; else findTrack(p.trackId).pan = p.pan; },
    "track.polarity": (p) => {
      const inverted = Boolean(p.inverted);
      if (p.trackId === "master") s.master.polarityInverted = inverted;
      else findTrack(p.trackId).polarityInverted = inverted;
      return { trackId: p.trackId, polarityInverted: inverted };
    },
    "mix.audition_stop": () => { s.mixAudition = null; return { playing: false, mode: "off" }; },
    "track.mute": (p) => { findTrack(p.trackId).muted = p.enabled; },
    "track.solo": (p) => { findTrack(p.trackId).solo = p.enabled; },
    "track.arm": (p) => { findTrack(p.trackId).armed = p.enabled; },
    "routing.output_set": (p) => {
      const sources = (p.trackIds as string[]).map(findTrack);
      if (p.outputId !== "master") {
        if (findTrack(p.outputId).kind !== "group" || sources.some((t) => t.kind === "return"))
          throw new Error("Output must be the master or a group track");
        if (sources.some((t) => feedsInto(p.outputId, t.id))) throw new Error("This route would create a feedback loop");
      }
      for (const track of sources) track.outputId = p.outputId;
      return true;
    },
    "routing.sidechain_set": (p) => {
      const [list, effect] = findPlugin(p.instanceId);
      const owner = s.tracks.find((track) => track.plugins === list);
      if (Array.isArray(p.sources)) {
        // Extended form: several sources, each with gain and pre/post-fader tap.
        if (p.sources.length && !effect.sidechainChannels) throw new Error("This plugin does not have a supported sidechain input");
        for (const source of p.sources) {
          findTrack(source.trackId);
          if (owner && (source.trackId === owner.id || feedsInto(owner.id, source.trackId))) throw new Error("This route would create a feedback loop");
        }
        effect.sidechainSources = p.sources.map((source: { trackId: string; gainDb?: number; preFader?: boolean }) =>
          ({ trackId: source.trackId, gainDb: source.gainDb ?? 0, preFader: !!source.preFader }));
        effect.sidechainSourceId = effect.sidechainSources?.[0]?.trackId ?? null;
        return { instanceId: effect.id, sourceTrackId: effect.sidechainSourceId, sources: effect.sidechainSources };
      }
      effect.sidechainSources = p.sourceTrackId ? [{ trackId: p.sourceTrackId, gainDb: 0, preFader: false }] : [];
      if (p.sourceTrackId !== null) {
        if (!effect.sidechainChannels) throw new Error("This plugin does not have a supported sidechain input");
        const source = findTrack(p.sourceTrackId);
        if (owner && feedsInto(owner.id, source.id)) throw new Error("This route would create a feedback loop");
      }
      effect.sidechainSourceId = p.sourceTrackId;
      return { instanceId: effect.id, sourceTrackId: effect.sidechainSourceId };
    },
    "routing.instrument_outputs_set": (p) => {
      const [list, instrument] = findPlugin(p.instanceId);
      const owner = s.tracks.find((track) => track.plugins === list);
      const buses = instrument.outputBuses ?? [];
      if (!owner || buses.length < 2) throw new Error("Choose a ready instrument with additional mono or stereo outputs");
      const selected = new Set<number>(p.busIndices);
      if ([...selected].some((i) => i < 1 || !buses.some((b) => b.index === i))) throw new Error("Instrument output is unavailable");
      let index = s.tracks.indexOf(owner) + 1;
      for (const bus of buses.filter((b) => b.index > 0)) {
        bus.enabled = selected.has(bus.index);
        if (bus.enabled && !bus.trackId) bus.trackId = addTrack({
          name: instrument.name + " / " + bus.name, kind: "instrument_output", index: index++,
        }).trackId;
        if (bus.trackId) findTrack(bus.trackId).instrumentOutput = { trackId: owner.id, busIndex: bus.index, enabled: bus.enabled };
      }
      return { instanceId: instrument.id, outputBuses: buses };
    },
    "routing.send_set": (p) => {
      const source = findTrack(p.trackId);
      if (findTrack(p.returnId).kind !== "return") throw new Error("Choose an existing return track");
      if (feedsInto(p.returnId, source.id)) throw new Error("This route would create a feedback loop");
      const sends = (source.sends ??= []);
      let send = sends.find((x) => x.returnId === p.returnId);
      if (!send) {
        send = { id: uid(), returnId: p.returnId, db: -18, enabled: true, preFader: false };
        sends.push(send);
      }
      if (p.db !== undefined) send.db = p.db;
      if (p.enabled !== undefined) send.enabled = p.enabled;
      if (p.preFader !== undefined) send.preFader = p.preFader;
      return { sendId: send.id };
    },
    "routing.send_remove": (p) => {
      const track = findTrack(p.trackId);
      const send = track.sends?.find((x) => x.returnId === p.returnId);
      if (!send) throw new Error("Send not found");
      track.sends = track.sends?.filter((x) => x !== send);
      track.automation = track.automation?.filter((lane) => lane.param !== `send:${send.id}`);
      return true;
    },
    "midi.add": (p) => {
      const t = findTrack(p.trackId);
      const c: Clip = { id: uid(), type: "midi", name: p.name || "MIDI", startBeat: p.startBeat, lengthBeats: p.lengthBeats, offsetBeats: 0, muted: false, notes: p.notes ?? [], midiChannel: p.midiChannel ?? 1 };
      t.clips.push(c);
      return { clipId: c.id };
    },
    "midi.channel_set": (p) => {
      const [, clip] = findClip(p.clipId);
      if (clip.type !== "midi") throw new Error("MIDI clip required");
      clip.midiChannel = p.midiChannel;
    },
    "clip.move": (p) => {
      const [t, c] = findClip(p.clipId);
      relocateMockClip(c, Math.max(0, p.startBeat), timeAt, beatAt);
      if (p.trackId && p.trackId !== t.id) {
        t.clips = t.clips.filter((x) => x !== c);
        findTrack(p.trackId).clips.push(c);
      }
    },
    "clip.resize": (p) => {
      const [, c] = findClip(p.clipId);
      if (c.type === "audio") c.offsetBeats = Math.max(0, c.offsetBeats + (p.startBeat - c.startBeat));
      else if (c.notes && p.startBeat !== c.startBeat) {
        const d = p.startBeat - c.startBeat;
        c.notes = c.notes.map((n) => ({ ...n, startBeat: n.startBeat - d })).filter((n) => n.startBeat >= 0);
      }
      c.startBeat = p.startBeat; c.lengthBeats = Math.max(0.0625, p.lengthBeats);
      if (c.notes) c.notes = c.notes.filter((n) => n.startBeat < c.lengthBeats);
    },
    "clip.delete": (p) => { for (const t of s.tracks) t.clips = t.clips.filter((c) => !p.clipIds.includes(c.id)); },
    "clip.duplicate": (p) => {
      const [t, c] = findClip(p.clipId);
      const copy = { ...clone(c), id: uid() };
      relocateMockClip(copy, p.startBeat ?? c.startBeat + c.lengthBeats, timeAt, beatAt);
      (p.trackId ? findTrack(p.trackId) : t).clips.push(copy);
      return { clipId: copy.id };
    },
    "clip.repeat": (p) => {
      const [t, c] = findClip(p.clipId);
      const clipIds: string[] = [];
      let from = c;
      for (let i = 0; i < p.count; i++) {
        const copy = { ...clone(from), id: uid() };
        relocateMockClip(copy, from.startBeat + from.lengthBeats, timeAt, beatAt);
        t.clips.push(copy); clipIds.push(copy.id); from = copy;
      }
      return { clipIds };
    },
    "clip.split": (p) => {
      const [t, c] = findClip(p.clipId);
      if (p.beat <= c.startBeat || p.beat >= c.startBeat + c.lengthBeats) throw new Error("Split point outside clip");
      const left = mockClipSlice(c, c.startBeat, p.beat, c.id, timeAt, beatAt);
      const right = mockClipSlice(c, p.beat, c.startBeat + c.lengthBeats, uid(), timeAt, beatAt);
      t.clips.splice(t.clips.indexOf(c), 1, left, right);
      return { clipIds: [c.id, right.id] };
    },
    "clip.gain_envelope_set": (p) => {
      if (s.recording) throw new Error("Stop recording before editing clip gain");
      const [, clip] = findClip(p.clipId);
      return setMockClipGain(clip, p.points);
    },
    "clip.rename": (p) => { findClip(p.clipId)[1].name = p.name; },
    "clip.mute": (p) => { findClip(p.clipId)[1].muted = p.enabled; },
    "clip.audio_set": (p) => {
      const [, c] = findAudio(p.clipId, true);
      if (c.type !== "audio") throw new Error("Audio clip required");
      if (p.gainDb !== undefined && (typeof p.gainDb !== "number" || !Number.isFinite(p.gainDb) || p.gainDb < -100 || p.gainDb > 12)) throw new Error("gainDb must be between -100 and 12");
      for (const key of ["fadeInCurve", "fadeOutCurve"]) if (p[key] !== undefined && !["linear", "equal_power", "smooth", "slow"].includes(p[key])) throw new Error("Unknown fade curve");
      for (const [key, lo, hi, error] of [["transpose", -24, 24, "transpose must be between -24 and 24 semitones"], ["pan", -1, 1, "pan must be between -1 and 1"]] as const) {
        if (p[key] !== undefined && (typeof p[key] !== "number" || !Number.isFinite(p[key]) || p[key] < lo || p[key] > hi)) throw new Error(error);
      }
      for (const key of ["reversed", "polarityInverted"]) if (p[key] !== undefined && typeof p[key] !== "boolean") throw new Error(`${key} must be boolean`);
      if (p.channels !== undefined) {
        if (!["stereo", "left", "right", "mono", "swap"].includes(p.channels)) throw new Error("channels must be stereo, left, right, mono or swap");
        if ((c.sourceChannels ?? 2) === 1 && p.channels !== "stereo") throw new Error("This audio file is mono");
      }
      const start = timeAt(c.startBeat), end = timeAt(c.startBeat + c.lengthBeats);
      const fadeInMs = p.fadeInEndBeat !== undefined ? (timeAt(p.fadeInEndBeat) - start) * 1000 : p.fadeInMs ?? c.fadeInMs ?? 0;
      const fadeOutMs = p.fadeOutStartBeat !== undefined ? (end - timeAt(p.fadeOutStartBeat)) * 1000 : p.fadeOutMs ?? c.fadeOutMs ?? 0;
      if (fadeInMs < 0 || fadeOutMs < 0 || fadeInMs + fadeOutMs > (end - start) * 1000 + 1e-6) throw new Error("Fades cannot overlap inside the clip");
      for (const key of ["transpose", "reversed", "polarityInverted", "channels", "pan"] as const)
        if (p[key] !== undefined) Object.assign(c, { [key]: key === "transpose" ? Math.sign(p[key]) * Math.round(Math.abs(p[key]) * 100) / 100 : key === "pan" && Math.abs(p[key]) < 0.01 ? 0 : p[key] });
      if (p.fadeInMs !== undefined || p.fadeInEndBeat !== undefined) delete c.fadeInRange;
      if (p.fadeOutMs !== undefined || p.fadeOutStartBeat !== undefined) delete c.fadeOutRange;
      Object.assign(c, { fadeInMs, fadeOutMs, gainDb: p.gainDb ?? c.gainDb,
        fadeInCurve: p.fadeInCurve ?? c.fadeInCurve, fadeOutCurve: p.fadeOutCurve ?? c.fadeOutCurve });
      return true;
    },
    "clip.normalize": (p) => {
      const [, c] = findAudio(p.clipId, true);
      if (c.type !== "audio") throw new Error("Audio clip required");
      const target = p.targetDb ?? -0.1;
      if (typeof target !== "number" || !Number.isFinite(target) || target < -24 || target > 0) throw new Error("targetDb must be between -24 and 0");
      if (p.mode !== undefined && p.mode !== "peak") throw new Error("mode must be peak");
      // Browser demo assets use a modeled -12 dBFS source peak.
      const peakDb = -12;
      c.gainDb = Math.max(-60, Math.min(24, target - peakDb));
      return { gainDb: c.gainDb, peakDb };
    },
    "clip.crossfade": (p) => crossfade(p, true),
    "midi.cc_set": (p) => setControllerLane(findMidiEdit(p.clipId)[1], p.lane, p.points ?? null),
    "midi.cc_clear": (p) => setControllerLane(findMidiEdit(p.clipId)[1], p.lane),
    "midi.note_expression_set": (p) => {
      const [track, clip] = findMidiEdit(p.clipId);
      return setNoteExpression(track, clip, p.noteIndex, p.kind, p.points);
    },
    "track.mpe": (p) => {
      if (s.recording) throw new Error("Stop recording before editing MIDI expression");
      const track = findTrack(p.trackId);
      if (track.frozen) throw new Error("Unfreeze the track to edit clips");
      return setTrackMpe(track, p.enabled, p.zone, p.pitchBendRange);
    },
    "midi.set_notes": (p) => { findClip(p.clipId)[1].notes = clone(p.notes); },
    "midi.step_set": (p) => {
      const [, c] = findClip(p.clipId);
      if (c.type !== "midi" || c.looped) throw new Error("Edit a non-looped MIDI clip in the step grid");
      const notes = c.notes ?? [];
      const matches = (n: Note) => !n.startsBeforeClip && n.pitch === p.pitch && Math.abs(n.startBeat - p.startBeat) < 1e-6;
      if (!p.enabled) c.notes = notes.filter((n) => !matches(n));
      else if (notes.some(matches)) {
        if (p.velocity !== undefined) c.notes = notes.map((n) => matches(n) ? { ...n, velocity: p.velocity } : n);
      } else {
        c.notes = [...notes, { pitch: p.pitch, startBeat: p.startBeat, lengthBeats: p.lengthBeats, velocity: p.velocity ?? 96 }];
      }
      return true;
    },
    "midi.quantize": (p) => {
      const [, c] = findClip(p.clipId);
      const g = p.grid, k = p.strength ?? 1;
      c.notes = (c.notes ?? []).map((n) => ({ ...n, startBeat: n.startBeat + (Math.round(n.startBeat / g) * g - n.startBeat) * k }));
    },
    "audio.import": (p) => {
      const t = findTrack(p.trackId);
      const name = String(p.path).split(/[\\/]/).pop()!.replace(/\.[^.]+$/, "");
      const c: Clip = { id: uid(), type: "audio", name, startBeat: p.startBeat ?? 0, lengthBeats: 16, offsetBeats: 0, muted: false, file: p.path, gainDb: 0, transpose: 0, reversed: false, polarityInverted: false, channels: "stereo", pan: 0, sourceChannels: 2 };
      t.clips.push(c);
      return { clipId: c.id };
    },
    "plugin.load": (p) => {
      const d = AVAILABLE.find((a) => a.id === p.pluginId);
      if (!d) throw new Error("Plugin unavailable; scan it first");
      if (managedPlugin(d).state === "blocked") throw new MockPluginBlocked("Plugin is blocked");
      return insertPlugin(p, plugin(d.name, d.instrument ? "instrument" : "effect", false, d.manufacturer));
    },
    "plugin.builtin": (p) => {
      if (p.type === pitchTuneType) {
        const created = plugin(pitchTuneName, "effect", true, "AI for Music");
        created.builtinType = pitchTuneType;
        created.presetKey = `builtin:${pitchTuneType}`;
        return insertPlugin(p, created);
      }
      const device = MOCK_BUILTINS[p.type];
      if (device) {
        const created = plugin(device.name, device.instrument ? "instrument" : "effect", true, "内置");
        created.builtinType = p.type;
        if (p.type === "afm_sampler" || p.type === "afm_drum_machine") created.sampler = mockSamplerContent(p.type, created.id);
        return insertPlugin(p, created);
      }
      const [name, type] = BUILTIN_NAMES[p.type ?? "4osc"];
      return insertPlugin(p, plugin(name, type, true));
    },
    "plugin.synth_lfo_shape": (p) => {
      const extra = synthExtra(p.instanceId), index = p.lfo - 1;
      const steps: number[] | undefined = p.steps;
      extra.lfoCurves[index] = p.clear ? null : p.points ?? steps!.flatMap((y, i) => [[i / steps!.length, y, 0], [(i + 1) / steps!.length - .0001, y, 0]]);
      if (!p.clear && p.select !== false) builtinValues(p.instanceId)[`lfo${p.lfo}.shape`] = 1;
      return { lfo: p.lfo };
    },
    "plugin.synth_controls": () => ({ ok: true }),
    "plugin.synth_fx_order": (p) => {
      const extra = synthExtra(p.instanceId);
      extra.fxOrder = p.reset ? undefined : p.order;
      return { order: extra.fxOrder ?? ["dist", "comp", "eq", "chorus", "phaser", "delay", "reverb"] };
    },
    "plugin.synth_randomize": (p) => {
      // Preview: move a few timbre parameters (the native host runs the constrained randomiser and level balance).
      const values = builtinValues(p.instanceId), amount = p.amount ?? 1;
      for (const id of ["a.table", "a.position", "a.warpAmount", "f1.cutoff", "f1.resonance", "env1.attack", "env1.decay", "env1.sustain",
        "env1.release", "b.on", "b.position", "chorus.on", "reverb.on", "lfo1.rate"])
        values[id] = Math.max(0, Math.min(1, (values[id] ?? .5) + amount * (Math.random() - (values[id] ?? .5))));
      return { seed: 1, style: p.style ?? "any", amount };
    },
    "plugin.synth_match": (p) => {
      const extra = synthExtra(p.instanceId);
      if (p.action === "cancel" && extra.match) extra.match.cancelled = true;
      if (p.action === "start") extra.match = { started: Date.now(), source: String(p.path ?? "audio").split(/[\/]/).pop()! };
      return mockSynthMatch(p.instanceId);
    },
    "plugin.synth_tuning": (p) => {
      const extra = synthExtra(p.instanceId);
      extra.tuning = p.clear ? null : { name: p.edo ? `${p.edo}-EDO` : String(p.scala ?? "Scala").split("\n").find((l: string) => l.trim() && !l.startsWith("!")) ?? "Scala",
        degrees: p.edo ?? 12, rootNote: p.rootNote ?? 60, rootFrequency: p.rootFrequency ?? 261.6256 };
      return extra.tuning ?? { cleared: true };
    },
    "plugin.synth_wavetable": (p) => {
      const extra = synthExtra(p.instanceId), index = typeof p.oscillator === "string" ? "abc".indexOf(p.oscillator) : p.oscillator;
      extra.userTables[index] = p.action === "clear" ? null : p.name ?? (p.path ? String(p.path).split(/[\\/]/).pop()!.replace(/\.[^.]+$/, "") : "harmonics");
      if (p.action !== "clear" && p.select !== false) builtinValues(p.instanceId)[`${"abc"[index]}.table`] = 1;
      return { oscillator: index, name: extra.userTables[index], frames: 31 };
    },
    "plugin.remove": (p) => {
      const [list, pl] = findPlugin(p.instanceId);
      for (const bus of pl.outputBuses ?? []) if (bus.index > 0 && bus.trackId) findTrack(bus.trackId).instrumentOutput = null;
      list.splice(list.indexOf(pl), 1);
    },
    "plugin.enable": (p) => { findPlugin(p.instanceId)[1].enabled = p.enabled; },
    "plugin.move": (p) => { const [list, pl] = findPlugin(p.instanceId); list.splice(list.indexOf(pl), 1); list.splice(p.index, 0, pl); },
    "plugin.parameter_set": (p) => {
      const [, found] = findPlugin(p.instanceId);
      if (found.builtinType === pitchTuneType) return mockPitchTuneSet(found, p.parameterId, p.normalized);
      if (found.builtinType && MOCK_BUILTINS[found.builtinType]) {
        builtinValues(found.id)[p.parameterId] = p.normalized;
        return { normalized: p.normalized, text: mockBuiltinText(found.builtinType, p.parameterId, p.normalized) };
      }
      const vals = pluginParams(p.instanceId);
      vals[p.parameterId] = p.normalized;
      return { normalized: p.normalized, text: fmt(p.parameterId, p.normalized) };
    },
    "plugin.pitch_tune_set_midi_source": (p) => mockPitchTuneMidiSource(findPlugin(p.instanceId)[1], s, p),
    "automation.set": (p) => {
      const t = findTrack(p.trackId);
      if (!Array.isArray(p.points) || p.points.length > 10000)
        throw new Error("points must be an array of at most 10000 points");
      const points = p.points.map((point: { beat: number; value: number; curve?: number }) => ({
        beat: editNumber(point?.beat, "beat", 0, Number.MAX_VALUE),
        value: editNumber(point?.value, "value", 0, 1),
        curve: point?.curve === undefined ? 0 : editNumber(point.curve, "curve", -1, 1),
      })).sort((a: { beat: number }, b: { beat: number }) => a.beat - b.beat);
      const lanes = (t.automation ??= []);
      const i = lanes.findIndex((a) => a.param === p.param);
      if (!points.length) {
        if (i >= 0) lanes.splice(i, 1);
      } else {
        const name = p.param === "volume" ? "\u97f3\u91cf" : p.param === "pan" ? "\u58f0\u50cf" : p.param;
        const lane = { param: p.param, name, points };
        if (i >= 0) lanes[i] = lane; else lanes.push(lane);
      }
      return true;
    },
    "automation.point_curve": (p) => {
      if (s.recording) throw new Error("Stop recording before editing automation curves");
      return setMockCurves(findTrack(p.trackId), p.param, [p]);
    },
    "automation.point_curve_batch": (p) => {
      if (s.recording) throw new Error("Stop recording before editing automation curves");
      return setMockCurves(findTrack(p.trackId), p.param, p.points);
    },
    "track.duplicate": (p) => {
      const t = findTrack(p.trackId);
      const copy: Track = { ...clone(t), id: uid(), name: t.name + " 2" };
      copy.clips = copy.clips.map((c) => ({ ...c, id: uid() }));
      copy.plugins = copy.plugins.map((pl) => ({ ...pl, id: uid(), outputBuses: pl.outputBuses?.map((bus) => ({
        ...bus, trackId: bus.index === 0 ? copy.id : null, enabled: bus.index === 0,
      })) }));
      copy.instrumentOutput = null;
      for (const send of copy.sends ?? []) {
        const old = send.id;
        send.id = uid();
        for (const lane of copy.automation ?? []) if (lane.param === `send:${old}`) lane.param = `send:${send.id}`;
      }
      s.tracks.splice(s.tracks.indexOf(t) + 1, 0, copy);
      return { trackId: copy.id };
    },
    "track.input": (p) => { findTrack(p.trackId).input = p.inputId; return true; },
    "transport.record": (p) => {
      if (s.recording) { stopTransport(); return true; }
      if (!s.tracks.some((t) => t.armed)) {
        const chosen = s.tracks.find((t) => t.id === p?.trackId && (t.kind === "audio" || t.kind === "instrument") && !t.frozen);
        if (!chosen) throw new Error("No armed tracks. Arm a track with an input device before recording.");
        chosen.armed = true;
        autoArmed = chosen.id;
      }
      s.playing = s.recording = true;
      lastTick = performance.now();
      if (s.punch.enabled) position = rollBeat(s.punch.startBeat, -s.punch.preRollBars);
      else if (s.countIn?.bars) {
        const start = s.loop.enabled ? s.loop.startBeat : position;
        const { numerator, denominator } = barAt(start, s);
        const count = s.countIn.bars * numerator;
        const secondsAt = (beat: number) => beat < 0 ? beat * 60 / s.bpm : timeAt(beat);
        const times = Array.from({ length: count }, (_, i) => secondsAt(start - (count - i) * 4 / denominator));
        const end = lastTick + (timeAt(start) - times[0]) * 1000;
        countIn = { start, end, beatsPerBar: numerator, clicks: times.map((time) => lastTick + (time - times[0]) * 1000) };
        position = times[0] < 0 ? 0 : beatAt(times[0]);
        s.countIn = currentCountIn(lastTick);
      }
      return true;
    },
    "plugin.editor": () => true,
    "audio.set": (p) => {
      if (p.type) { const t = AUDIO_TYPES.find((x) => x.name === p.type); if (!t) throw new Error("Unknown device type"); audio.type = t.name; if (!t.outputs.includes(audio.output)) audio.output = t.outputs[0]; }
      if (p.output !== undefined) audio.output = p.output;
      if (p.input !== undefined) audio.input = p.input;
      if (p.sampleRate) audio.sampleRate = p.sampleRate;
      if (p.bufferSize) audio.bufferSize = p.bufferSize;
      s.audioDevice = audio.output; s.sampleRate = audio.sampleRate; s.bufferSize = audio.bufferSize;
      return { ...audio };
    },
    "audio.test_tone": () => ({ played: true, device: audio.output }),
    "plugins.scan": () => ({ jobId: uid() }),
    "plugins.scan_folder": () => ({ jobId: uid() }),
    "plugins.set_state": (p) => {
      const entry = AVAILABLE.find((item) => item.id === p.key);
      if (!entry) throw new Error("Plugin catalog key not found");
      if (!["ok", "hidden", "blocked"].includes(p.state)) throw new Error("Plugin state must be ok, hidden or blocked");
      managedStates.set(entry.id, p.state);
      return managedPlugin(entry);
    },
    "plugins.rescan": (p) => {
      const entry = AVAILABLE.find((item) => item.id === p.key);
      if (!entry) throw new Error("Plugin catalog key not found");
      const jobId = uid();
      managedStates.delete(entry.id);
      s.jobs.unshift({ jobId, kind: "scan", running: false, result: { ok: true } });
      return { jobId };
    },
    "render.start": (p) => {
      const format = mockExportOptions(p, false, s.sampleRate ?? 48000);
      const seconds = p.seconds ?? timeAt(p.endBeat ?? 4) - timeAt(p.startBeat ?? 0);
      const { audioFormat } = format;
      const jobId = uid();
      s.jobs.unshift({ jobId, kind: "render", running: true, result: null });
      setTimeout(() => {
        const j = s.jobs.find((j) => j.jobId === jobId);
        if (j?.running) { j.running = false; j.result = { ok: true, path: `Exports/Mix.${audioFormat}`,
          frames: Math.round(seconds * format.sampleRate), peak: 0.81, rms: 0.17, ...format }; s.revision++; emit("afm_state", stateSnapshot()); }
      }, 2500);
      return { jobId };
    },
    "render.stems": (p) => {
      const format = mockExportOptions(p, true, s.sampleRate ?? 48000);
      const tracks = p.trackIds ? p.trackIds.map((id: string) => findTrack(id)) : s.tracks.filter((track) => {
        if (track.kind === "vca" || (track.kind === "folder" && track.folderType !== "summing")) return false;
        return p.mode === "tracks" ? !["group", "return", "folder"].includes(track.kind)
          : !track.outputId || track.outputId === "master";
      });
      const targets = [...(p.includeMix ? [{ id: "master", name: "Main Mix", kind: "master" }] : []), ...tracks];
      const frames = Math.round((timeAt(p.endBeat ?? 4) - timeAt(p.startBeat ?? 0) + (p.tailSeconds ?? 0)) * format.sampleRate);
      const jobId = uid(), total = targets.length;
      s.jobs.unshift({ jobId, kind: "stems", running: true, result: { completed: 0, total } });
      setTimeout(() => {
        const j = s.jobs.find((item) => item.jobId === jobId && item.running);
        if (!j) return;
        j.running = false;
        const { loudness, ...audio } = format;
        const path = "Exports/Stems-Demo";
        j.result = { ok: true, path, ...audio, frames, files: targets.map((track: Pick<Track, "name" | "id"> & { kind: string }) => {
          const fileName = `${track.name}.${audio.audioFormat}`;
          return { trackId: track.id, name: track.name, kind: track.kind, fileName, path: `${path}/${fileName}`, loudness };
        }) };
        s.revision++;
        emit("afm_state", stateSnapshot());
      }, 1600);
      return { jobId, total };
    },
    "jobs.cancel": (p) => {
      const job = s.jobs.find((j) => j.jobId === p.jobId && (j.kind === "stems" || j.kind === "render") && j.running);
      if (!job) throw new Error("No running export for this job");
      job.running = false;
      job.result = { ok: false, cancelled: true };
      return true;
    },
  };
  const drums = mockDrumHandlers(() => s);
  Object.assign(read, drums.read);
  Object.assign(write, drums.write);
  Object.assign(write, mockSceneHandlers(() => s));
  const patterns = mockPatternHandlers(() => s, { ...write });
  Object.assign(read, patterns.read);
  Object.assign(write, patterns.write);
  { // Demo: a two-lane groove placed twice after the existing arrangement.
    const kit = s.tracks.find((t) => t.drumRack), keys = s.tracks.find((t) => t.name === "Chords");
    if (kit && keys) {
      const beat = (pitch: number, at: number[], len = 0.25, velocity = 100) => at.map((startBeat) => ({ pitch, startBeat, lengthBeats: len, velocity }));
      const made = patterns.write["pattern.save"]({ name: "Groove A", color: "#e8955a", lengthBeats: 16, lanes: [
        { trackId: kit.id, notes: [...beat(36, [0, 2.5, 4, 8, 10.5, 12]), ...beat(38, [1, 3, 5, 7, 9, 11, 13, 15]), ...beat(42, Array.from({ length: 32 }, (_, i) => i / 2), 0.25, 70)] },
        { trackId: keys.id, notes: [[60, 64, 67], [57, 60, 64], [53, 57, 60], [55, 59, 62]].flatMap((ch, i) => ch.map((pitch) => ({ pitch, startBeat: i * 4, lengthBeats: 3.5, velocity: 90 }))) },
      ] }) as { id: string };
      patterns.write["pattern.place"]({ patternId: made.id, startBeat: 64 });
      patterns.write["pattern.place"]({ patternId: made.id, startBeat: 80 });
    }
  }
  const cues = mockCueHandlers(() => s, { ...write });
  Object.assign(read, cues.read);
  Object.assign(write, cues.write);
  { // Demo: the singer's headphones hear vocal and drums, louder vocal.
    const vox = s.tracks.find((t) => t.name === "Vocal"), kit = s.tracks.find((t) => t.drumRack);
    const booth = cues.write["cue.add"]({ name: "人声棚" }) as { id: string };
    if (vox) cues.write["cue.send_set"]({ cueId: booth.id, trackId: vox.id, db: 3 });
    if (kit) cues.write["cue.send_set"]({ cueId: booth.id, trackId: kit.id, db: -6, pan: -0.2 });
    cues.write["cue.set"]({ cueId: booth.id, output: { channels: [3, 4] }, clickDb: -12 });
  }
  const logical = mockLogicalHandlers(() => s, barAt);
  Object.assign(read, { "logical.presets": logical.read["logical.presets"] });
  Object.assign(write, logical.write);
  const trackOfPlugin = (instanceId: string) => s.tracks.find((t) => t.plugins.some((p) => p.id === instanceId))?.id;
  const rawParameters = read["plugin.parameters"];
  const modulators = mockModulatorHandlers({
    state: () => s, beat: () => position, bpm: () => locate(position, "beat").bpm, trackOf: trackOfPlugin,
    param: (instanceId, parameterId) => {
      try { return (rawParameters({ instanceId }) as { id: string; normalized: number; macroId?: string }[]).find((x) => x.id === parameterId); }
      catch { return undefined; }
    },
  });
  Object.assign(read, modulators.read, {
    "plugin.parameters": (p: any) => (rawParameters(p) as { id: string }[]).map((x) => {
      const ids = modulators.modulatorIds(trackOfPlugin(p.instanceId), p.instanceId, x.id);
      return ids ? { ...x, modulatorIds: ids } : x;
    }),
  });
  Object.assign(write, modulators.write);
  const sampleEditor = mockSampleEditorHandlers({ state: () => s,
    plugins: () => read["plugins.list"]({}) as AvailablePlugin[], findClip, findTrack, timeAt, beatAt, uid,
    builtinForDevice: device => device.builtinType ?? Object.keys(BUILTIN_NAMES).find(key => BUILTIN_NAMES[key][0] === device.name),
    deviceParameters: instanceId => Object.fromEntries(
      (read["plugin.parameters"]({ instanceId }) as { id: string; normalized: number }[]).map(p => [p.id, p.normalized])),
  });
  Object.assign(read, sampleEditor.read);
  Object.assign(write, sampleEditor.write);
  Object.assign(read, multisample.read);
  Object.assign(write, multisample.write);
  const chordPads = mockChordPadHandlers({ state: () => s });
  Object.assign(read, chordPads.read, chordPads.live);
  Object.assign(write, chordPads.edit);
  const score = mockScoreHandlers(() => s);
  Object.assign(read, score.read);
  Object.assign(read, { "tomi.export": () => mockTomiExport() });
  Object.assign(write, score.write);
  const projectHub = mockProjectHub({
    state: () => s,
    replace(next) {
      s = { ...next, revision: s.revision };
      position = 0;
      countIn = undefined;
      undoStack.length = redoStack.length = 0;
      rangeClipboard = undefined;
    },
    build(names) {
      const state = initialSession();
      state.bpm = 120;
      state.lengthBeats = 0;
      state.tracks = names.map((name, index) => ({ id: uid(), name, color: palette[index % palette.length],
        kind: "audio", clips: [], plugins: [], muted: false, solo: false, armed: false, gainDb: -12, pan: 0 }));
      state.master.plugins = [];
      state.loop.enabled = false;
      return state;
    },
  });
  Object.assign(read, projectHub.read);
  Object.assign(write, projectHub.write);
  for (const action of ["copy", "cut", "paste", "delete", "split", "duplicate", "insert_silence"]) {
    const method = "range." + action;
    write[method] = (p) => {
      rangeClipboard = mockRange(s, method, p, rangeClipboard, uid, timeAt, beatAt,
        (trackId, param) => (read["automation.params"]({ trackId }) as { param: string }[])
          .some((target) => target.param === param), isMixTrack);
      return true;
    };
  }
  const library = mockLibraryHandlers((id) => {
    const track = s.tracks.find((t) => t.id === id);
    if (!track) throw new Error("Track not found");
    return track;
  }, () => locate(position, "beat").bpm);
  const exportJob = read["jobs.get"];
  const song = mockChordBeat({ session: () => s, beatAt, timeAt, bpmAt: seconds => locate(seconds, "seconds").bpm,
    setTempos, setSignatures, id: uid });
  Object.assign(read, library.read, song.read, {
    ...stemModels.read,
    "jobs.get": (p: any) => song.job(p.jobId) ?? stemModels.job(p.jobId) ?? library.job(p.jobId) ?? exportJob(p),
    "drum.rack_get": (p: any) => s.tracks.find(t => t.id === p.trackId)?.drumRack,
  });
  Object.assign(write, library.write, song.write);
  // batch.apply: ordered edit commands as one undo step, all-or-nothing, with "$ref:<step>.<path>" results (Batch.cpp).
  write["batch.apply"] = (p) => {
    const steps = p.steps as { method: string; params?: Record<string, unknown> }[];
    if (!Array.isArray(steps) || !steps.length) throw new Error("steps must be an array of 1 to 20000 commands");
    const results: unknown[] = [];
    const resolve = (v: unknown): unknown => {
      if (typeof v === "string" && v.startsWith("$$ref:")) return v.slice(1);
      if (typeof v === "string" && v.startsWith("$ref:")) {
        const [step, ...path] = v.slice(5).split(".");
        return path.reduce<unknown>((o, k) => (o as Record<string, unknown>)?.[k], results[Number(step)]);
      }
      if (Array.isArray(v)) return v.map(resolve);
      if (v && typeof v === "object") return Object.fromEntries(Object.entries(v).map(([k, x]) => [k, resolve(x)]));
      return v;
    };
    const backup = clone(s);
    try {
      steps.forEach((step, i) => {
        const h = write[step.method];
        if (!h || step.method === "batch.apply") throw new Error(`Batch step ${i}: ${step.method} is not allowed in batch.apply`);
        results.push(h(resolve(step.params ?? {})) ?? true);
      });
    } catch (e) {
      s = backup;
      throw e;
    }
    return { count: steps.length, results };
  };
  const noUndo = new Set(["logical.preset_save", "logical.preset_delete", "audio.set", "audio.test_tone", "project.new", "project.open", "project.save", "transport.play", "transport.stop", "transport.toggle", "transport.seek", "transport.record", "plugin.editor", "plugins.scan", "plugins.scan_folder", "render.start", "render.stems", "jobs.cancel", "cue.listen", "render.cue"]);

  function exec(method: string, params: any, expectedRevision?: number): Response {
    const id = uid();
    try {
      if (method === "jobs.cancel" && library.job(params.jobId))
        return { id, ok: true, revision: s.revision, result: library.cancel(params.jobId) };
      if (method === "track.view") {
        const { trackId, trackIds, height } = params;
        if ((trackId === undefined) === (trackIds === undefined)) throw new Error("Supply trackId or trackIds");
        if (height !== null && (!Number.isInteger(height) || height < 24 || height > 400))
          throw new Error("height must be an integer from 24 to 400 or null");
        const ids = trackIds === undefined ? [trackId] : trackIds;
        if (!Array.isArray(ids) || !ids.length || ids.length > 512) throw new Error("Invalid track IDs");
        const selected = new Set(ids);
        for (const id of selected)
          if (!s.tracks.some((track) => track.id === id)) throw new Error("Track not found");
        for (const snapshot of [s, ...undoStack.map((entry) => entry.state), ...redoStack.map((entry) => entry.state)]) {
          for (const track of snapshot.tracks) {
            if (!selected.has(track.id)) continue;
            if (height === null) delete track.height;
            else track.height = height;
          }
        }
        emit("afm_state", stateSnapshot());
        return { id, ok: true, revision: s.revision, result: { height, updated: selected.size } };
      }
      if (read[method]) return { id, ok: true, revision: s.revision, result: read[method](params) };
      if (method === "plugins.set_state" || method === "plugins.rescan")
        return { id, ok: true, revision: s.revision, result: write[method](params) };
      if (logical.readOnly(method, params)) return { id, ok: true, revision: s.revision, result: logical.read["midi.logical:readonly"](params) };
      if (expectedRevision !== undefined && expectedRevision !== s.revision) throw new Error("Project changed; read state again");
      if (method === "edit.undo" || method === "edit.redo") {
        const [from, to] = method === "edit.undo" ? [undoStack, redoStack] : [redoStack, undoStack];
        const requested = params.steps === undefined ? 1 : params.steps;
        if (!Number.isInteger(requested) || requested < 1 || requested > 100) throw new Error("steps must be an integer from 1 to 100");
        let applied = 0;
        while (applied < requested && from.length) {
          const entry = from.pop()!;
          to.push({ label: entry.label, at: entry.at, state: clone(s), rangeClipboard });
          rangeClipboard = entry.rangeClipboard;
          const keep = { playing: s.playing, revision: s.revision };
          s = { ...entry.state, ...keep };
          if (s.project && entry.label !== "range.copy") s.project.dirty = true;
          applied++;
        }
        s.revision++; recompute(); emit("afm_state", stateSnapshot());
        emit("afm_activity", { source: "ui", method, ok: true, revision: s.revision, at: Date.now() } satisfies Activity);
        return { id, ok: true, revision: s.revision, result: applied };
      } else {
        const h = write[method];
        if (!h) throw new Error("Unknown method: " + method);
        const before = clone(s);
        const previousClipboard = rangeClipboard;
        const result = h(params);
        audioDefaults(s);
        const projectDataOnly = method in projectHub.write && !["track.monitor", "project.collect", "project.relink", "project.relink_search"].includes(method);
        const unchangedCountIn = method === "transport.count_in" && s.countIn?.bars === before.countIn?.bars;
        if (!projectDataOnly && !noUndo.has(method) && !unchangedCountIn) {
          undoStack.push({ label: method, at: Date.now(), state: before, rangeClipboard: previousClipboard }); redoStack.length = 0;
          if (s.project && method !== "range.copy") s.project.dirty = true;
        }
        s.revision++;
        recompute();
        emit("afm_state", stateSnapshot());
        emit("afm_activity", { source: "ui", method, ok: true, revision: s.revision, at: Date.now() } satisfies Activity);
        return { id, ok: true, revision: s.revision, result };
      }
    } catch (e) {
      emit("afm_activity", { source: "ui", method, ok: false, error: String((e as Error).message), revision: s.revision, at: Date.now() });
      const details = e instanceof MockUnsavedChanges ? { errorCode: "unsaved_changes" as const, projectName: e.projectName } : {};
      if (e instanceof MockPluginBlocked)
        return { id, ok: false, revision: s.revision, error: e.message, errorCode: "plugin_blocked" };
      if (e instanceof MockSampleRangeUnmappable)
        return { id, ok: false, revision: s.revision, error: e.message, errorCode: "range_unmappable" };
      return { id, ok: false, revision: s.revision, error: (e as Error).message, ...details };
    }
  }

  // Transport + meters at ~30 Hz.
  setInterval(() => {
    const now = performance.now();
    if (countIn) {
      position = beatAt(Math.max(0, timeAt(countIn.start) + (now - countIn.end) / 1000));
      s.countIn = currentCountIn(now);
      if (!s.countIn.active) countIn = undefined;
    } else if (s.playing) {
      position = locate(timeAt(position) + (now - lastTick) / 1000, "seconds").beat;
      if (s.loop.enabled && position >= s.loop.endBeat) position = s.loop.startBeat + (position - s.loop.endBeat);
      const punchStop = rollBeat(s.punch.endBeat, s.punch.postRollBars);
      if (s.punch.enabled && s.recording && position >= punchStop) {
        position = punchStop;
        s.playing = s.recording = false;
        s.punch.phase = "idle";
        emit("afm_state", stateSnapshot());
      }
    }
    lastTick = now;
    s.punch.phase = !s.recording || !s.punch.enabled ? "idle" : position < s.punch.startBeat ? "pre_roll"
      : position < s.punch.endBeat ? "capturing" : "post_roll";
    s.positionBeats = position;
    s.positionSeconds = timeAt(position);
    const t: Transport = { playing: s.playing, recording: !!s.recording, punchPhase: s.punch.phase, countIn: s.countIn, positionBeats: position,
      positionSeconds: timeAt(position), bpm: locate(position, "beat").bpm, cpu: s.playing ? 0.12 + Math.random() * 0.05 : 0.02 };
    emit("afm_transport", t);
    const m: Meters = { master: [0, 0], tracks: {} };
    let ml = 0;
    for (const tr of s.tracks) {
      const active = s.playing && !tr.muted && tr.clips.some((c) => position >= c.startBeat && position < c.startBeat + c.lengthBeats);
      const prev = peaks.get(tr.id) ?? [0, 0];
      const beatPhase = position % 1;
      const target = active ? Math.pow(10, tr.gainDb / 20) * (0.9 + 0.8 * (1 - beatPhase)) * (0.8 + Math.random() * 0.3) : 0;
      const v: [number, number] = [Math.max(target * (1 - Math.max(0, tr.pan) * 0.5), prev[0] * 0.82), Math.max(target * (1 + Math.min(0, tr.pan) * 0.5), prev[1] * 0.82)];
      peaks.set(tr.id, v);
      m.tracks[tr.id] = v;
      ml = Math.max(ml, v[0], v[1]);
    }
    m.master = [ml * 1.1, ml * 1.05];
    m.cues = mockCueMeters(s, m.tracks);
    // Armed tracks: a synthetic input (a phrase that breathes); recording adds the capture start and played notes.
    const armed = s.tracks.filter((tr) => tr.armed);
    if (armed.length) {
      const phrase = (Math.sin(now / 900) * .5 + .5) * (.35 + .65 * Math.abs(Math.sin(now / 130))) * (.8 + Math.random() * .2);
      m.recording = { inputs: Object.fromEntries(armed.map((tr) => [tr.id, Math.round((tr.kind === "audio" ? phrase * .8 : 0) * 1000) / 1000])) };
      if (s.recording && !s.countIn?.active) {
        if (recordStart < 0) recordStart = position;
        m.recording.startBeat = recordStart;
        const notes: Record<string, [number, number, number | null, number][]> = {};
        for (const tr of armed) if (tr.kind === "instrument") {
          const list: [number, number, number | null, number][] = [];
          for (let b = Math.ceil(recordStart * 2) / 2; b < position; b += .5) {
            const pitch = 48 + [0, 4, 7, 12, 7, 4][Math.round(b * 2) % 6];
            list.push([pitch, b, b + .4 <= position ? b + .4 : null, 96]);
          }
          notes[tr.id] = list;
        }
        m.recording.notes = notes;
      }
    }
    emit("afm_meters", m);
  }, 33);

  // Simulate an AI client editing the project now and then (so the activity feed has life).
  return {
    native: false,
    async request(method, params = {}, expectedRevision) {
      if (method === "file.save_binary" || method === "file.save_score_batch") {
        const id = uid(), revision = s.revision;
        try { return { id, revision, ok: true, result: await saveMockScoreFile(method, params) }; }
        catch (e) { return { id, revision, ok: false, error: (e as Error).message }; }
      }
      if (method === "file.save_text") {
        const extension = String(params.extension ?? "").replace(/^\./, "");
        if (!/^[a-z0-9]{1,16}$/i.test(extension) || typeof params.text !== "string" || new TextEncoder().encode(params.text).length > 16 * 1024 * 1024) return { id: uid(), ok: false, revision: s.revision, error: "Invalid text export" };
        const name = String(params.suggestedName ?? "Score").replace(/[<>:"/\\|?*]/g, "_").replace(/\.[^.]+$/, "") + "." + extension;
        const url = URL.createObjectURL(new Blob([params.text], { type: "text/plain;charset=utf-8" }));
        const a = document.createElement("a"); a.href = url; a.download = name; a.click();
        setTimeout(() => URL.revokeObjectURL(url), 1000);
        return { id: uid(), ok: true, revision: s.revision, result: { path: name } } as Response;
      }
      await new Promise((r) => setTimeout(r, 4));
      return exec(method, params, expectedRevision);
    },
    async dialog(kind) {
      if (kind === "import_audio") return "C:/Users/Admin/Music/Samples/guitar_loop.wav";
      if (kind === "open_project") return s.projectPath;
      if (kind === "choose_folder") return "C:/Music/Projects";
      if (kind === "save_archive") return "C:/Music/Archives/" + (s.projectName || "project") + ".zip";
      if (kind === "open_archive") return "C:/Music/Archives/" + (s.projectName || "project") + ".zip";
      return null;
    },
    async revealExport() { return false; },
    async uiZoom(factor?: number) {
      // Browser preview only: approximate the host's WebView zoom with CSS zoom.
      let z = 1;
      try { z = Number(localStorage.getItem("afm.mock.zoom")) || 1; } catch { /* storage blocked */ }
      if (factor !== undefined) { z = factor; try { localStorage.setItem("afm.mock.zoom", String(z)); } catch { /* storage blocked */ } }
      (document.documentElement.style as any).zoom = z === 1 ? "" : String(z);
      return z;
    },
    on(event: string, fn: (p: any) => void) {
      (listeners[event] ??= new Set()).add(fn);
      return () => listeners[event].delete(fn);
    },
  } as Backend;
}


// ---- vocal pitch editing mock (browser preview) ----
const mockPitchModels = new Map<string, any>();
function mockPitchModel(clipId: string, seconds: number) {
  const cached = mockPitchModels.get(clipId);
  if (cached) return cached;
  const melody = [64, 67, 69, 67, 64, 62, 60, 62];
  const length = Math.max(2, Math.min(seconds || 8, 16)), step = length / melody.length;
  const blobs = melody.map((note, i) => {
    const first = i * step + .04, end = (i + 1) * step - .06, curve = [];
    for (let t = first; t <= end; t += .02) {
      const x = (t - first) / (end - first);
      const drift = (i % 2 ? .3 : -.25) * (1 - x) + .12 * Math.sin(x * 3);
      const vibrato = x > .4 ? .35 * Math.sin(t * 2 * Math.PI * 5.5) * Math.min(1, (x - .4) * 4) : 0;
      const midi = note + .15 * (i % 3 - 1) + drift + vibrato;
      curve.push({ seconds: t, nativeMidi: midi, baseMidi: midi, baseFormant: 0 });
    }
    return { id: `blob-${i}`, first, end, centre: note + .15 * (i % 3 - 1), transpose: 0, quantize: 0, quantizeShift: 0, drift: 0, vibrato: 1,
      formant: 0, preserveFormants: true, curve, time: [{ source: first, target: first }, { source: end, target: end }] };
  });
  const model = { version: 1, sampleRate: 48000, duration: length, monophonic: true, blobs };
  mockPitchModels.set(clipId, model);
  return model;
}
