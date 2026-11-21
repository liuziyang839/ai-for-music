import type { Clip, MidiControllerLane, MidiPoint, Note, Track } from "./types";

function finite(value: unknown, name: string, low: number, high: number) {
  if (typeof value !== "number" || !Number.isFinite(value) || value < low || value > high)
    throw new Error(`${name} must be between ${low} and ${high}`);
  return value;
}

function integer(value: unknown, name: string, low: number, high: number) {
  const checked = finite(value, name, low, high);
  if (!Number.isInteger(checked)) throw new Error(`${name} must be an integer`);
  return checked;
}

function points(input: unknown, duration: number, low: number, high: number, whole: boolean): MidiPoint[] {
  if (!Array.isArray(input) || input.length > 200000) throw new Error("points must be an array of at most 200000 points");
  return input.map((point) => ({
    beat: finite(point?.beat, "beat", 0, duration),
    value: (whole ? integer : finite)(point?.value, "value", low, high),
  })).sort((a, b) => a.beat - b.beat);
}

export function sliceMidiPoints<Lane extends string>(lanes: Partial<Record<Lane, MidiPoint[]>>, from: number, to: number) {
  const result: Partial<Record<Lane, MidiPoint[]>> = {};
  for (const lane of Object.keys(lanes) as Lane[]) {
    const source = lanes[lane]!;
    const visible = source.filter((p) => p.beat >= from - 1e-9 && p.beat <= to + 1e-9)
      .map((p) => ({ beat: Math.max(0, Math.min(to - from, p.beat - from)), value: p.value }));
    const chase = source.filter((p) => p.beat < from - 1e-9).at(-1);
    if (chase && (!visible.length || visible[0].beat > 1e-9)) visible.unshift({ beat: 0, value: chase.value });
    if (visible.length) result[lane] = visible;
  }
  return result;
}

export function setControllerLane(clip: Clip, lane: MidiControllerLane, input?: unknown) {
  if (!/^cc(0|[1-9][0-9]?|1[01][0-9]|12[0-7])$/.test(lane) && !["pitchbend", "chanpressure", "program"].includes(lane))
    throw new Error("Invalid MIDI controller lane");
  const bend = lane === "pitchbend";
  const edited = input === undefined ? [] : points(input, clip.lengthBeats, bend ? -1 : 0, bend ? 1 : 127, !bend);
  if (bend) for (const p of edited) {
    const half = p.value < 0 ? 8192 : 8191;
    p.value = (Math.round(8192 + p.value * half) - 8192) / half;
  }
  clip.controllers ??= {};
  if (edited.length) clip.controllers[lane] = edited;
  else delete clip.controllers[lane];
  if (clip.looped && edited.length) {
    clip.looped = false;
    delete clip.sourceNotes;
    delete clip.loopStartBeat;
    delete clip.loopLengthBeats;
  }
  return true;
}

export function setNoteExpression(track: Track, clip: Clip, index: unknown, kind: keyof NonNullable<Note["expression"]>, input: unknown) {
  if (!["pitchbend", "pressure", "timbre"].includes(kind)) throw new Error("Invalid MIDI note expression kind");
  const note = clip.notes?.[integer(index, "noteIndex", 0, 200000)];
  if (!note) throw new Error("MIDI note index is outside the clip");
  const bend = kind === "pitchbend";
  const range = track.mpe?.pitchBendRange ?? 48;
  const edited = points(input, note.lengthBeats, bend ? -range : 0, bend ? range : 127, !bend);
  note.expression ??= {};
  if (edited.length) note.expression[kind] = edited;
  else delete note.expression[kind];
  if (!Object.keys(note.expression).length) delete note.expression;
  return true;
}

export function setTrackMpe(track: Track, enabled: unknown, zone: unknown, range: unknown) {
  if (typeof enabled !== "boolean") throw new Error("enabled must be a boolean");
  if (zone !== undefined && zone !== "lower") throw new Error("Only the lower MPE zone is supported");
  const pitchBendRange = range === undefined ? track.mpe?.pitchBendRange ?? 48 : integer(range, "pitchBendRange", 1, 96);
  return track.mpe = { enabled, zone: "lower", pitchBendRange };
}

export function mockExportOptions(payload: Record<string, unknown>, stems: boolean, projectRate: number) {
  const audioFormat = payload.format ?? "wav";
  if (!["wav", "aiff", "flac", "ogg", "mp3"].includes(audioFormat as string))
    throw new Error("Supported export formats are wav, aiff, flac, ogg and mp3");
  const pcm = audioFormat === "wav" || audioFormat === "aiff";
  const bitDepth = payload.bitDepth ?? (audioFormat === "flac" ? 24 : audioFormat === "ogg" ? 16 : audioFormat === "mp3" || stems ? 32 : 24);
  if (payload.bitDepth !== undefined && !pcm && audioFormat !== "flac") throw new Error("Bit depth is only available for PCM or FLAC");
  if ((pcm && ![16, 24, 32].includes(bitDepth as number)) || (audioFormat === "flac" && bitDepth !== 24))
    throw new Error("WAV and AIFF support 16-bit or 24-bit PCM or 32-bit float; FLAC supports 24-bit PCM");
  const sampleRate = payload.sampleRate ?? projectRate;
  if (![44100, 48000, 96000].includes(sampleRate as number)) throw new Error("Unsupported export sample rate");
  if (audioFormat === "mp3" && sampleRate === 96000) throw new Error("MP3 supports 44100 or 48000 Hz");
  if (payload.quality !== undefined) {
    if (audioFormat !== "ogg") throw new Error("quality requires Ogg Vorbis");
    integer(payload.quality, "quality", 0, 10);
  }
  if (payload.bitrateKbps !== undefined) {
    if (audioFormat !== "mp3") throw new Error("bitrateKbps requires MP3");
    if (![128, 160, 192, 224, 256, 320].includes(payload.bitrateKbps as number)) throw new Error("Unsupported MP3 CBR bitrate");
  }
  if (payload.dither !== undefined) {
    if (!pcm || bitDepth !== 16) throw new Error("Dither requires 16-bit WAV or AIFF");
    if (!["none", "tpdf", "shaped"].includes(payload.dither as string)) throw new Error("Dither must be none, tpdf or shaped");
  }
  let target: number | undefined, limit: number | undefined;
  if (payload.loudness !== undefined) {
    const request = payload.loudness as Record<string, unknown> | null;
    if (request?.mode !== "normalize") throw new Error("Loudness mode must be normalize");
    target = finite(request.targetLufs, "targetLufs", -70, 0);
    limit = finite(request.truePeakDb, "truePeakDb", -20, 0);
  }
  const before = { integratedLufs: -20, lra: 3, truePeakDb: -6 };
  const after = !stems && target !== undefined && limit !== undefined
    ? { ...before, integratedLufs: target, truePeakDb: Math.min(limit, before.truePeakDb + target - before.integratedLufs) } : before;
  const loudness = { before, after, appliedGainDb: after.integratedLufs - before.integratedLufs,
    ...(!stems && target !== undefined ? { targetLufs: target, truePeakLimitDb: limit, errorLu: 0 } : {}) };
  return { audioFormat, sampleRate: sampleRate as number, bitDepth, floatingPoint: bitDepth === 32 || audioFormat === "ogg", channels: 2, loudness };
}
