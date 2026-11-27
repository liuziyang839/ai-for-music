import type {
  AvailablePlugin, Clip, Plugin, SampleDeviceSource, SampleEdit, SampleEditOp, SampleEditParams, SampleEditRequest, SampleEditorInfo,
  SampleEditorState, SamplePeaks, SamplePluginTargets, SamplePreviewRequest, SampleSelectionExport, SampleSelectionExportRequest,
  SampleStepResult, Session, Track,
} from "./types";

const rate = 48000;
const gain = (db: number) => 10 ** (db / 20);
const db = (value: number) => Math.max(-120, 20 * Math.log10(value));
const builtinTargets = [
  ["gain", "Gain"], ["eq", "EQ"], ["reverb", "Reverb"], ["delay", "Delay"], ["compressor", "Compressor"],
  ["chorus", "Chorus"], ["afm_spectral_eq", "Spectral EQ"], ["afm_limiter", "Limiter"], ["afm_gate", "Gate"],
  ["afm_saturator", "Saturator"], ["afm_multiband", "Multiband Compressor"],
].map(([builtin, name]) => ({ builtin, name }));
type Span = { start: number; end: number };
type Splice = { start: number; removed: number; inserted: number };
type Audio = Float32Array[];
export class MockSampleRangeUnmappable extends Error {
  constructor() { super("range_unmappable"); }
}
interface Context {
  state: () => Session;
  plugins: () => AvailablePlugin[];
  findClip: (id: string) => [Track, Clip];
  findTrack: (id: string) => Track;
  timeAt: (beat: number) => number;
  beatAt: (seconds: number) => number;
  uid: () => string;
  builtinForDevice: (plugin: Plugin) => string | undefined;
  deviceParameters: (instanceId: string) => Record<string, number>;
}

function integer(value: unknown, low: number, high: number, field: string): number {
  if (typeof value !== "number" || !Number.isInteger(value) || value < low || value > high)
    throw new Error(`Invalid ${field}`);
  return value;
}

function number(value: unknown, low: number, high: number, field: string): number {
  if (typeof value !== "number" || !Number.isFinite(value) || value < low || value > high)
    throw new Error(`Invalid ${field}`);
  return value;
}

function renderKey(path: string, edits: SampleEdit[]) {
  return JSON.stringify([path, edits.filter(edit => edit.enabled).map(({ op, start, end, params, pasteSourcePath }) =>
    [op, start, end, params, pasteSourcePath])]);
}

function renderPath(key: string) {
  let hash = 2166136261;
  for (let i = 0; i < key.length; i++) hash = Math.imul(hash ^ key.charCodeAt(i), 16777619);
  return `media/edits/${(hash >>> 0).toString(16)}.wav`;
}

function mergeEditParams(edit: SampleEdit, patch: SampleEditParams = {}): SampleEditParams {
  const next = { ...edit.params };
  if (edit.op === "paste") {
    if (patch.sourceClipId !== undefined) delete next.sourceSpace;
    else if (patch.sourceSpace !== undefined && patch.sourceSpace !== (next.sourceSpace ?? "original"))
      throw new Error("Changing paste sourceSpace requires sourceClipId");
  }
  if (edit.op === "normalize" && patch.mode === "lufs") delete next.targetDb;
  if (edit.op === "normalize" && patch.mode === "peak") {
    delete next.targetLufs;
    delete next.truePeakDb;
  }
  if (edit.op === "plugin" && !!patch.builtin !== !!patch.pluginId) {
    if ((patch.builtin ?? patch.pluginId) !== (next.builtin ?? next.pluginId) && patch.state === undefined)
      throw new Error("Supply state when changing the sample plugin");
    if (patch.builtin) delete next.pluginId;
    else delete next.builtin;
  }
  if (edit.op === "plugin" && patch.state !== undefined) {
    delete next.deviceParameters;
    delete next.deviceMix;
  }
  Object.assign(next, patch);
  if (patch.truePeakDb === null) delete next.truePeakDb;
  if (patch.tailSeconds === null) delete next.tailSeconds;
  return next;
}

function span(start: unknown, end: unknown, length: number, point = false): Span {
  const first = integer(start, 0, length, "start sample");
  return { start: first, end: integer(end, first + (point ? 0 : 1), length, "end sample") };
}

function map(frame: number, splices: Splice[], right = false): number {
  for (const { start, removed, inserted } of splices) {
    if (frame < start) continue;
    if (!removed && frame === start) frame += right ? inserted : 0;
    else if (frame >= start + removed) frame += inserted - removed;
    else frame = start + (frame - start) * inserted / removed;
  }
  return frame;
}

function inverse(splices: Splice[]): Splice[] {
  return [...splices].reverse().map(({ start, removed, inserted }) => ({ start, removed: inserted, inserted: removed }));
}

function originalSpan(range: Span, originalLength: number, splices: Splice[]): Span {
  const reversed = inverse(splices);
  const boundary = (frame: number, right: boolean) => {
    const forward = (source: number) => Math.round(map(source, splices, right));
    const nearest = Math.max(0, Math.min(originalLength, Math.round(map(frame, reversed, right))));
    if (forward(nearest) === frame) return nearest;
    let first = 0, last = originalLength;
    while (first < last) {
      const middle = Math.floor((first + last) / 2);
      if (forward(middle) < frame) first = middle + 1;
      else last = middle;
    }
    if (forward(first) !== frame) throw new MockSampleRangeUnmappable();
    return first;
  };
  const start = boundary(range.start, true);
  return { start, end: range.start === range.end ? start : boundary(range.end, false) };
}

function splice(audio: Audio, { start, removed, inserted }: Splice, replacement?: Audio): Audio {
  return audio.map((speaker, channel) => {
    const result = new Float32Array(speaker.length - removed + inserted);
    if (!result.length || result.length > 33554432) throw new Error("Sample edit would leave an unsupported audio length");
    result.set(speaker.subarray(0, start));
    if (replacement) result.set(replacement[Math.min(channel, replacement.length - 1)], start);
    result.set(speaker.subarray(start + removed), start + inserted);
    return result;
  });
}

function curve(alpha: number, shape: SampleEditParams["curve"]): number {
  if (shape === "equal_power") return Math.sin(alpha * Math.PI / 2);
  if (shape === "slow" || shape === "exponential") return 1 - Math.cos(alpha * Math.PI / 2);
  if (shape === "smooth") return (1 - alpha) * curve(alpha, "slow") + alpha * curve(alpha, "equal_power");
  if (shape === undefined || shape === "linear") return alpha;
  throw new Error("Unknown sample fade curve");
}

function resample(input: Float32Array, frames: number, rateRatio: number, wrap = false) {
  return Float32Array.from({ length: frames }, (_, i) => {
    const at = wrap ? i * rateRatio % input.length : Math.min(input.length - 1, i * rateRatio);
    const left = Math.floor(at);
    return input[left] + (input[Math.min(left + 1, input.length - 1)] - input[left]) * (at - left);
  });
}

export function mockSampleEditorHandlers({ state, plugins, findClip, findTrack, timeAt, beatAt, uid, builtinForDevice, deviceParameters }: Context) {
  const sources = new Map<string, { length: number; channels: number }>();
  const materialised = new Map<string, Audio>();
  const exports = new Set<string>();
  const renders = new Map<string, { audio: Audio; splices: Splice[]; diagnostics: (SampleStepResult | undefined)[] }>();
  const targets = (): SamplePluginTargets => ({ builtins: builtinTargets, plugins: plugins().filter(p => !p.instrument)
    .map(p => ({ pluginId: p.id, name: p.name, manufacturer: p.manufacturer,
      format: p.format === "VST2" ? "VST2" : "VST3", isolation: "worker" })) });

  const info = (clip: Clip): SampleEditorInfo => {
    if (clip.sampleEditor) return clip.sampleEditor;
    const sourcePath = clip.file || `Assets/${clip.id}.wav`;
    const length = Math.max(1, Math.round((timeAt(clip.startBeat + clip.lengthBeats) - timeAt(clip.startBeat)) * rate));
    if (!sources.has(sourcePath)) sources.set(sourcePath, { length, channels: clip.sourceChannels ?? 2 });
    const sourceLength = sources.get(sourcePath)!.length;
    return { sourcePath, renderPath: sourcePath, sourceSampleRate: rate, sourceLength, renderLength: sourceLength, renderStatus: "ready" };
  };
  const describe = (clip: Clip): SampleEditorState => ({ clipId: clip.id, ...info(clip), sampleEdits: clip.sampleEdits ?? [] });
  const audioClip = (id: string, editing = false): [Track, Clip] => {
    const [track, clip] = findClip(id);
    if (clip.type !== "audio" || clip.takeStack) throw new Error("Sample editor requires an individual waveform clip");
    if (editing && (track.frozen || clip.reversed || clip.looped || state().recording))
      throw new Error("Sample source is unavailable for editing");
    return [track, clip];
  };
  const deviceSources = (first: Track) => {
    const catalog = targets().plugins;
    const tracks = [first, ...state().tracks.filter(track => track.id !== first.id),
      { id: "master", name: "Master", plugins: state().master.plugins }];
    return tracks.flatMap(track => track.plugins.flatMap(slot => slot.branches?.flatMap(branch => branch.devices) ?? [slot])
      .flatMap(device => {
        if (!device.ready || device.type !== "effect") return [];
        const builtin = builtinForDevice(device);
        const external = device.builtin ? undefined : catalog.find(entry => entry.name === device.name && entry.manufacturer === device.manufacturer);
        if (!builtinTargets.some(entry => entry.builtin === builtin) && !external) return [];
        const row: SampleDeviceSource = { trackId: track.id, trackName: track.name, pluginId: device.id, name: device.name,
          kind: external ? (external.format === "VST2" ? "vst2" : "vst3") : "builtin", bypassed: !device.enabled };
        return [{ row, builtin, external }];
      }));
  };
  const original = (path: string): Audio => {
    const existing = materialised.get(path);
    if (existing) return existing.map(channel => channel.slice());
    const { length, channels } = sources.get(path)!;
    return Array.from({ length: channels }, (_, channel) => Float32Array.from({ length }, (_, i) => {
      const t = i / rate;
      const envelope = (0.1 + 0.7 * Math.abs(Math.sin(t * 17))) * (0.55 + 0.45 * Math.cos(t * 2));
      return envelope * (Math.sin(t * (1380 + 13 * channel)) + 0.3 * Math.sin(t * 5423)) / 1.3;
    }));
  };
  const plan = (clip: Clip, edits: SampleEdit[]) => {
    const path = info(clip).sourcePath;
    const key = renderKey(path, edits);
    const cached = renders.get(key);
    if (cached) return cached;
    const splices: Splice[] = [];
    const diagnostics: (SampleStepResult | undefined)[] = [];
    let audio = original(path);
    for (const { op, enabled, start, end, params, pasteSourcePath } of edits) {
      if (!enabled) continue;
      const resultIndex = diagnostics.push(undefined) - 1;
      const first = Math.round(map(start, splices, true));
      const last = Math.max(first, Math.round(map(end, splices)));
      const frames = audio[0].length;
      const count = last - first;
      const change = (delta: Splice, data?: Audio) => { audio = splice(audio, delta, data); splices.push(delta); };
      if (op === "crop") {
        if (!count) throw new Error("Crop selection was removed by an earlier edit");
        change({ start: last, removed: frames - last, inserted: 0 });
        change({ start: 0, removed: first, inserted: 0 });
      } else if (op === "delete" || op === "insert_silence") {
        change({ start: first, removed: op === "delete" ? count : 0, inserted: params.samples ?? 0 });
      } else if (op === "paste" && pasteSourcePath) {
        const section = original(pasteSourcePath).map(channel => channel.slice(params.sourceStart, params.sourceEnd));
        const removed = params.mode === "overwrite" ? Math.min(section[0].length, frames - first) : 0;
        audio = splice(audio, { start: first, removed, inserted: section[0].length }, section);
        if (section[0].length !== removed) splices.push({ start: first + removed, removed: 0, inserted: section[0].length - removed });
      } else if (op === "plugin" && count) {
        const snapshot = params.builtin && params.state
          ? JSON.parse(new TextDecoder().decode(Uint8Array.from(atob(params.state), c => c.charCodeAt(0)))) : {};
        const multiplier = params.builtin === "gain" ? gain(snapshot.gainDb ?? 0)
          : params.builtin === "eq" && snapshot.parameters ? gain(((snapshot.parameters["Mid gain 1"] ?? snapshot.parameters.gain ?? .5) - .5) * 40)
          : params.deviceParameters?.gain ?? .75;
        const tailSeconds = params.tailSeconds ?? 0;
        const tail = Math.min(Math.round(tailSeconds * rate), last === frames ? 33554432 - frames : frames - last);
        if (last === frames && tail) change({ start: frames, removed: 0, inserted: tail });
        for (const channel of audio) {
          for (let i = first; i < last; i++) channel[i] *= multiplier;
          const level = channel[last - 1] * .25;
          for (let i = 0; i < tail; i++) channel[last + i] += level * (1 - i / tail);
        }
        diagnostics[resultIndex] = { kind: "plugin", tailSeconds, tailFrames: tail, latencyFrames: 0, isolation: "worker" };
      } else if (count) {
        if (op === "time_stretch" || op === "pitch_shift") {
          const length = op === "time_stretch" ? Math.max(1, Math.round(count * (params.ratio ?? 1))) : count;
          const scale = op === "time_stretch" ? count / length : 2 ** (((params.semitones ?? 0) + (params.cents ?? 0) / 100) / 12);
          change({ start: first, removed: count, inserted: length },
            audio.map(channel => resample(channel.slice(first, last), length, scale, op === "pitch_shift")));
          continue;
        }
        let multiplier = op === "gain" ? gain(params.db ?? 0) : 1;
        if (op === "normalize") {
          let peak = 0, squares = 0;
          for (const channel of audio) for (let i = first; i < last; i++) {
            peak = Math.max(peak, Math.abs(channel[i]));
            squares += channel[i] ** 2;
          }
          if (params.mode === "lufs") {
            const measuredLufs = db(Math.sqrt(squares / (count * audio.length))) - .691;
            if (count < .4 * rate || measuredLufs < -70) throw new Error("Choose at least 400 ms of audio above the loudness gate");
            const measuredTruePeakDb = db(peak);
            const desired = (params.targetLufs ?? -14) - measuredLufs;
            const appliedGainDb = Math.min(desired, params.truePeakDb == null ? desired : params.truePeakDb - measuredTruePeakDb);
            multiplier = gain(appliedGainDb);
            diagnostics[resultIndex] = { kind: "lufs", measuredLufs, measuredTruePeakDb, appliedGainDb, truePeakLimited: appliedGainDb < desired };
          } else if (peak) multiplier = gain(params.targetDb ?? 0) / peak;
        }
        for (const channel of audio) {
          if (op === "reverse") { channel.subarray(first, last).reverse(); continue; }
          const mean = op === "dc_remove" ? channel.subarray(first, last).reduce((a, b) => a + b, 0) / count : 0;
          for (let i = first; i < last; i++) {
            if (op === "silence") channel[i] = 0;
            else if (op === "invert") channel[i] = -channel[i];
            else if (op === "fade_in" || op === "fade_out") {
              const alpha = (op === "fade_in" ? i - first : last - 1 - i) / Math.max(1, count - 1);
              channel[i] *= curve(alpha, params.curve);
            } else channel[i] = (channel[i] - mean) * multiplier;
          }
        }
      } else if (op === "plugin" || (op === "normalize" && params.mode === "lufs")) {
        diagnostics[resultIndex] = { kind: op === "plugin" ? "plugin" : "lufs", skipped: true };
      }
    }
    const result = { audio, splices, diagnostics };
    if (renders.size >= 6) renders.delete(renders.keys().next().value!);
    renders.set(key, result);
    return result;
  };
  const makeEdit = (clip: Clip, op: SampleEditOp, start: number, end: number, params: SampleEditParams, id = uid(), existingPath?: string): SampleEdit => {
    const range = span(start, end, info(clip).sourceLength, op === "paste" || op === "insert_silence");
    const step = { ...range, id, op, enabled: true, params: { ...params } };
    switch (op) {
      case "gain": number(params.db, -120, 48, "dB"); return step;
      case "normalize":
        if (params.mode === "lufs") {
          if (params.targetDb !== undefined) throw new Error("Use targetLufs for LUFS normalization");
          step.params = { mode: "lufs", targetLufs: number(params.targetLufs, -70, 0, "target LUFS") };
          if (params.truePeakDb !== undefined) step.params.truePeakDb = number(params.truePeakDb, -120, 0, "true peak dB");
        } else {
          if (params.mode !== undefined && params.mode !== "peak") throw new Error("Normalize mode must be peak or lufs");
          if (params.targetLufs !== undefined || params.truePeakDb !== undefined) throw new Error("LUFS options require mode:lufs");
          step.params = { targetDb: number(params.targetDb, -100, 0, "target dB") };
        }
        return step;
      case "plugin":
        if (params.fromDevice !== undefined) throw new Error("fromDevice is only available when appending or previewing a sample effect");
        if (!!params.builtin === !!params.pluginId || typeof params.state !== "string") throw new Error("Choose a sample plugin and state");
        if (params.builtin && !builtinTargets.some(p => p.builtin === params.builtin)) throw new Error("Unknown built-in sample effect");
        if (params.pluginId && !targets().plugins.some(p => p.pluginId === params.pluginId)) throw new Error("Sample plugin is unavailable");
        if (params.state.length > 1048576 || btoa(atob(params.state)) !== params.state) throw new Error("Invalid sample plugin base64 state");
        if (params.tailSeconds !== undefined) number(params.tailSeconds, 0, 60, "tail seconds");
        return step;
      case "pitch_shift":
        number(params.semitones ?? 0, -24, 24, "semitones");
        number(params.cents ?? 0, -100, 100, "cents");
        return step;
      case "time_stretch": number(params.ratio, .25, 4, "ratio"); return step;
      case "silence": case "reverse": case "invert": case "dc_remove": case "delete": case "crop":
        return step;
      case "fade_in": case "fade_out": curve(0, params.curve); return step;
      case "insert_silence": integer(params.samples, 1, 33554432, "samples"); return step;
      case "paste": {
        if (params.sourceSpace !== undefined && params.sourceSpace !== "render" && params.sourceSpace !== "original")
          throw new Error("sourceSpace must be original or render");
        const mode = params.mode ?? "insert";
        if (mode !== "insert" && mode !== "overwrite") throw new Error("Invalid paste mode");
        let path = existingPath;
        const sourceSpace = params.sourceSpace === "render" ? params.sourceSpace : undefined;
        let sourceStart = params.sourceStart, sourceEnd = params.sourceEnd;
        if (params.sourceClipId !== undefined) {
          const [, source] = audioClip(params.sourceClipId);
          path = info(source).sourcePath;
          if (sourceSpace === "render") {
            const { audio } = plan(source, source.sampleEdits ?? []);
            const section = span(sourceStart, sourceEnd, audio[0].length);
            const frozen = audio.map(channel => channel.slice(section.start, section.end));
            let hash = Math.imul(2166136261 ^ frozen.length, 16777619);
            for (const channel of frozen)
              for (const bits of new Uint32Array(channel.buffer)) hash = Math.imul(hash ^ bits, 16777619);
            path = `media/sample-paste/${(hash >>> 0).toString(16)}.wav`;
            sourceStart = 0;
            sourceEnd = section.end - section.start;
            if (!materialised.has(path)) {
              materialised.set(path, frozen);
              sources.set(path, { channels: frozen.length, length: sourceEnd });
            }
          }
        }
        if (!path) throw new Error("Paste requires sourceClipId");
        span(sourceStart, sourceEnd, sources.get(path)!.length);
        return { ...step, params: { sourceStart, sourceEnd, mode, ...(sourceSpace ? { sourceSpace } : {}) }, pasteSourcePath: path };
      }
      default: throw new Error("Unknown sample edit operation");
    }
  };
  const requestedEdit = (clip: Clip, p: SamplePreviewRequest) => {
    const length = info(clip).sourceLength;
    const point = p.op === "paste" || p.op === "insert_silence";
    let range: Span;
    if (p.space === "render") {
      const { audio, splices } = plan(clip, clip.sampleEdits ?? []);
      range = originalSpan(span(p.start, p.end, audio[0].length, point), length, splices);
    } else {
      if (p.space !== undefined && p.space !== "original") throw new Error("space must be original or render");
      range = span(p.start, p.end, length, point);
    }
    const params = p.params ?? {};
    if (p.op !== "plugin" || params.fromDevice === undefined)
      return makeEdit(clip, p.op, range.start, range.end, params);
    const { fromDevice, builtin, pluginId, state: suppliedState, tailSeconds } = params;
    if (builtin !== undefined || pluginId !== undefined || suppliedState !== undefined
        || params.deviceParameters !== undefined || params.deviceMix !== undefined)
      throw new Error("Use fromDevice or an explicit sample plugin and state");
    if (!fromDevice || typeof fromDevice.trackId !== "string" || typeof fromDevice.pluginId !== "string")
      throw new Error("fromDevice must contain trackId and pluginId");
    const captured = deviceSources(audioClip(clip.id)[0]).find(({ row }) =>
      row.trackId === fromDevice.trackId && row.pluginId === fromDevice.pluginId);
    if (!captured) throw new Error("Sample device instance not found on that track");
    const parameters = deviceParameters(fromDevice.pluginId);
    const state = btoa(Array.from(new TextEncoder().encode(JSON.stringify({ parameters })), byte => String.fromCharCode(byte)).join(""));
    const saved = captured.external ? { pluginId: captured.external.pluginId, deviceParameters: parameters }
      : { builtin: captured.builtin };
    return { ...makeEdit(clip, p.op, range.start, range.end, { ...saved, state, tailSeconds }), deviceName: captured.row.name };
  };
  const prepare = (clip: Clip, edits: SampleEdit[]) => {
    if (edits.length > 128) throw new Error("A sample edit list can contain at most 128 steps");
    const metadata = info(clip);
    const { audio, splices, diagnostics } = plan(clip, edits);
    const former = plan(clip, clip.sampleEdits ?? []).splices;
    const reversed = inverse(former);
    const originalLength = metadata.sourceLength;
    const length = audio[0].length;
    const offset = (timeAt(clip.startBeat + clip.offsetBeats) - timeAt(clip.startBeat)) * rate;
    const trackLength = (timeAt(clip.startBeat + clip.lengthBeats) - timeAt(clip.startBeat)) * rate;
    const first = map(offset <= 1 ? 0 : map(offset, reversed), splices);
    const last = map(Math.abs(offset + trackLength - metadata.renderLength) <= 1 ? originalLength
      : map(offset + trackLength, reversed, true), splices, true);
    if (last <= first) throw new Error("Sample edit would leave an empty clip");
    const rendered = edits.some(edit => edit.enabled) ? renderPath(renderKey(metadata.sourcePath, edits)) : metadata.sourcePath;
    let i = 0;
    const renderedSteps = edits.map(edit => ({ ...edit, result: edit.enabled ? diagnostics[i++] : undefined }));
    return () => {
      clip.sampleEdits = renderedSteps;
      clip.sampleEditor = { ...metadata, renderLength: length, renderPath: rendered };
      clip.file = rendered;
      clip.offsetBeats = beatAt(timeAt(clip.startBeat) + first / rate) - clip.startBeat;
      clip.lengthBeats = beatAt(timeAt(clip.startBeat) + (last - first) / rate) - clip.startBeat;
    };
  };
  const update = (method: string, p: any) => {
    const [, clip] = audioClip(p.clipId, true);
    const existing = clip.sampleEdits ?? [];
    if (method === "clear") {
      prepare(clip, [])();
      return { ...describe(clip), updatedClipIds: [clip.id] };
    }
    if (method === "edit") {
      const step = requestedEdit(clip, p);
      const scope = p.scope ?? "clip";
      if (scope !== "all" && scope !== "clip") throw new Error("Sample edit scope must be clip or all");
      const targets = scope === "all" ? state().tracks.flatMap(track => track.clips).filter(c =>
        c.type === "audio" && info(c).sourcePath === info(clip).sourcePath) : [clip];
      const commits = targets.map(c => prepare(audioClip(c.id, true)[1], [...(c.sampleEdits ?? []), step]));
      commits.forEach(commit => commit());
      return { ...describe(clip), updatedClipIds: targets.map(c => c.id) };
    }
    const old = existing.find(edit => edit.id === p.id);
    if (!old) throw new Error("Sample edit ID not found");
    const next = method === "remove" ? existing.filter(edit => edit !== old) : existing.map(edit => edit === old
      ? { ...makeEdit(clip, edit.op, edit.start, edit.end, mergeEditParams(edit, p.params), edit.id, edit.pasteSourcePath),
        deviceName: p.params?.state === undefined ? edit.deviceName : undefined, enabled: p.enabled ?? edit.enabled } : edit);
    prepare(clip, next)();
    return { ...describe(clip), updatedClipIds: [clip.id] };
  };
  const current = (id: string) => {
    const [track, clip] = audioClip(id);
    return { track, clip, ...plan(clip, clip.sampleEdits ?? []) };
  };

  return {
    snapshot(session: Session) {
      for (const track of session.tracks) for (const clip of track.clips)
        if (clip.type === "audio" && !clip.takeStack) {
          clip.sampleEditor = info(clip);
          clip.sampleEdits ??= [];
        }
      return session;
    },
    read: {
      "sample.plugin_targets": targets,
      "sample.device_sources": (p: { clipId: string }) => deviceSources(audioClip(p.clipId)[0]).map(({ row }) => row),
      "sample.get": (p: any) => describe(audioClip(p.clipId)[1]),
      "sample.peaks": (p: any): SamplePeaks => {
        const { audio } = current(p.clipId);
        const { start, end } = span(p.startSample, p.endSample, audio[0].length);
        const width = Math.min(integer(p.width, 1, 65536, "width"), end - start);
        const channels = p.channel === undefined ? audio : [audio[integer(p.channel, 0, audio.length - 1, "channel")]];
        const exact = width === end - start;
        const values: number[] = [];
        for (let i = 0; i < width; i++) {
          const lo = start + Math.floor(i * (end - start) / width);
          const hi = start + Math.floor((i + 1) * (end - start) / width);
          if (exact) { for (const channel of channels) values.push(channel[lo]); continue; }
          let min = Infinity, max = -Infinity;
          for (const channel of channels) for (let j = lo; j < hi; j++) {
            min = Math.min(min, channel[j]); max = Math.max(max, channel[j]);
          }
          values.push(min, max);
        }
        return { mode: exact ? "samples" : "peaks", values, width, startSample: start, endSample: end, sampleRate: rate,
          channels: audio.length, valueChannels: exact ? channels.length : 1 };
      },
      "sample.zero_crossing": (p: any) => {
        const { audio } = current(p.clipId);
        const length = audio[0].length;
        const frame = integer(p.sample, 0, length, "sample");
        const mono = (i: number) => audio.reduce((sum, values) => sum + values[i], 0);
        const crossing = (i: number) => i > 0 && i < length && mono(i - 1) * mono(i) <= 0;
        if (!["nearest", "forward", "backward"].includes(p.direction)) throw new Error("Unknown zero-crossing direction");
        for (let d = 0; d < length; d++) {
          if (p.direction !== "forward" && crossing(frame - d)) return { found: true, sample: frame - d };
          if (p.direction !== "backward" && crossing(frame + d)) return { found: true, sample: frame + d };
        }
        return { found: false, sample: null };
      },
      "sample.measure": (p: any) => {
        const { audio } = current(p.clipId);
        const { start, end } = span(p.start, p.end, audio[0].length);
        let energy = 0, peak = 0;
        const dcOffset = audio.map(channel => channel.subarray(start, end).reduce((sum, value) => {
          energy += value * value; peak = Math.max(peak, Math.abs(value)); return sum + value;
        }, 0) / (end - start));
        const rms = Math.sqrt(energy / ((end - start) * audio.length));
        return { peak, peakDb: db(peak), truePeakDb: db(peak), rms, rmsDb: db(rms), integratedLufs: db(rms) - 0.691, dcOffset };
      },
      "sample.audition": (p: any) => {
        const { audio } = current(p.clipId);
        const { start, end } = span(p.start, p.end, audio[0].length);
        return { clipId: p.clipId, playing: true, loop: p.loop ?? false, frames: end - start };
      },
      "sample.preview": (p: SamplePreviewRequest) => {
        const { clip, audio, splices } = current(p.clipId);
        const step = requestedEdit(clip, p);
        const preview = plan(clip, [...(clip.sampleEdits ?? []), step]);
        const next = preview.splices.slice(splices.length);
        const result = preview.diagnostics.at(-1);
        const tail = result?.kind === "plugin" && "tailFrames" in result ? result.tailFrames : 0;
        const first = Math.max(0, Math.round(map(step.start, splices, true)) - rate / 2);
        const last = Math.min(audio[0].length, Math.round(map(step.end, splices)) + tail + rate / 2);
        return { clipId: clip.id, playing: true, frames: Math.round(map(last, next, true) - map(first, next)), result };
      },
      "sample.preview_stop": () => true,
      "sample.export": (p: SampleSelectionExportRequest): SampleSelectionExport => {
        const { audio } = current(p.clipId);
        const { start, end } = span(p.start, p.end, audio[0].length);
        const sampleRate = p.sampleRate ?? rate;
        let file: string = p.path.replace(/\\/g, "/");
        if (!/^(?:\/|[a-z]:\/)/i.test(file)) {
          const project = state().projectPath.replace(/\\/g, "/").replace(/\/[^/]*$/, "");
          const segments: string[] = [];
          for (const segment of file.split("/")) {
            if (segment === "..") {
              if (!segments.length) throw new Error("Sample export path must stay within the project");
              segments.pop();
            } else if (segment && segment !== ".") segments.push(segment);
          }
          file = `${project}/${segments.join("/")}`;
        }
        const format = p.format ?? "wav";
        const ext = file.lastIndexOf(".");
        if (file.slice(ext + 1).toLowerCase() !== format || ext <= file.lastIndexOf("/"))
          throw new Error("Choose an output path matching the format");
        let path = file;
        for (let suffix = 2; exports.has(path.toLowerCase()); suffix++)
          path = `${file.slice(0, ext)} (${suffix})${file.slice(ext)}`;
        exports.add(path.toLowerCase());
        return { path, format, sampleRate, frames: Math.round((end - start) * sampleRate / rate) };
      },
    },
    write: {
      "sample.edit": (p: SampleEditRequest) => update("edit", p),
      "sample.update": (p: any) => update("update", p),
      "sample.remove": (p: any) => update("remove", p),
      "sample.clear": (p: any) => update("clear", p),
      "sample.to_clip": (p: any) => {
        const { track, clip, audio } = current(p.clipId);
        const { start, end } = span(p.start, p.end, audio[0].length);
        const target = p.trackId ? findTrack(p.trackId) : track;
        const beat = p.beat ?? beatAt(Math.max(0, timeAt(clip.startBeat) + start / rate
          - (timeAt(clip.startBeat + clip.offsetBeats) - timeAt(clip.startBeat))));
        const id = uid();
        const path = `Assets/Sample-${id}.wav`;
        materialised.set(path, audio.map(channel => channel.slice(start, end)));
        sources.set(path, { channels: audio.length, length: end - start });
        target.clips.push({ id, name: clip.name + " selection", type: "audio", file: path, muted: false, startBeat: beat,
          lengthBeats: beatAt(timeAt(beat) + (end - start) / rate) - beat, offsetBeats: 0 });
        return { clipId: id, trackId: target.id };
      },
    },
  };
}
