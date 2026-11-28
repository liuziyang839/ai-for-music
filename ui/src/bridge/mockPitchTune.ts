import type { PitchTuneMidiSource, PitchTunePoint, PitchTuneTelemetry, Plugin, Session } from "./types";

export const pitchTuneType = "afm_pitch_tune";
export const pitchTuneName = "音高修正";

type Spec = [id: string, name: string, min: number, max: number, initial: number, step?: number, unit?: string, choices?: string[]];
type PreviewPlugin = Plugin & { pitchTuneValues?: Record<string, number>; pitchTuneTrackId?: string | null };
const pitches = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
const scaleNames = ["chromatic", "major", "minor", "harmonic_minor", "melodic_minor", "dorian", "phrygian", "lydian",
  "mixolydian", "locrian", "major_pentatonic", "minor_pentatonic", "custom"];
const scales = [0xfff, 0xab5, 0x5ad, 0x9ad, 0xaad, 0x6ad, 0x5ab, 0xad5, 0x6b5, 0x56b, 0x295, 0x4a9];
const specs: Spec[] = [
  ["scaleSource", "音阶来源", 0, 3, 0, 1, "", ["fixed", "project", "chords", "midi"]],
  ["root", "根音", 0, 11, 0, 1, "", pitches],
  ["scale", "音阶", 0, 12, 0, 1, "", scaleNames],
  ["chordScale", "加入调内音", 0, 1, 0, 1, "", ["off", "on"]],
  ["retuneMs", "修正速度", 0, 400, 25, 0, "ms"], ["humanize", "长音自然化", 0, 100, 0, 0, "%"],
  ["flexCents", "容差", 0, 100, 0, 0, "cent"], ["vibrato", "颤音", 0, 200, 0, 0, "%"],
  ["transpose", "移调", -24, 24, 0, 0, "st"], ["detune", "微调", -100, 100, 0, 0, "cent"],
  ["a4", "A4", 415, 466, 440, 0, "Hz"], ["formant", "共振峰保持", 0, 1, 1, 1, "", ["off", "on"]],
  ["formantShift", "共振峰移调", -12, 12, 0, 0, "st"],
  ["range", "输入音域", 0, 5, 4, 1, "", ["soprano", "alto", "tenor", "bass", "instrument", "custom"]],
  ["rangeMinHz", "音域下限", 40, 1400, 65, 0, "Hz"], ["rangeMaxHz", "音域上限", 45, 2000, 1100, 0, "Hz"],
  ["latencyMode", "延迟模式", 0, 1, 0, 1, "", ["low", "quality"]], ["mix", "干湿比", 0, 100, 100, 0, "%"],
  ...pitches.map((name, i): Spec => [`custom.${i}`, name, 0, 1, 1, 1]),
  ...pitches.map((name, i): Spec => [`bypass.${i}`, name, 0, 1, 0, 1]),
];

function describe(device: PreviewPlugin, spec: Spec) {
  const [id, name, minimum, maximum, defaultValue, step = 0, unit = "", choices = []] = spec;
  const requested = device.pitchTuneValues?.[id] ?? (defaultValue - minimum) / (maximum - minimum);
  const raw = minimum + requested * (maximum - minimum);
  const value = step ? Math.round(raw / step) * step : raw;
  const normalized = (value - minimum) / (maximum - minimum);
  const text = choices[value] ?? `${value.toFixed(step ? 0 : 2)}${unit ? ` ${unit}` : ""}`;
  return { id, name, normalized, value, text, label: unit, minimum, maximum, defaultValue, step, unit, choices };
}

export const mockPitchTuneParameters = (device: Plugin) => specs.map(spec => describe(device, spec));

export function mockPitchTuneSet(device: PreviewPlugin, id: string, normalized: number) {
  const spec = specs.find(row => row[0] === id);
  if (!spec || typeof normalized !== "number" || !Number.isFinite(normalized) || normalized < 0 || normalized > 1)
    throw new Error("Invalid Pitch Tune parameter");
  (device.pitchTuneValues ??= {})[id] = normalized;
  const value = describe(device, spec);
  return { normalized: value.normalized, text: value.text };
}

export function mockPitchTuneMidiSource(device: PreviewPlugin, session: Session, request?: { trackId?: string | null }): PitchTuneMidiSource {
  if (device.builtinType !== pitchTuneType) throw new Error("Choose an AI for Music Pitch Tune device");
  if (request) {
    const { trackId } = request;
    if (trackId !== null && !session.tracks.some(track => track.id === trackId && ["audio", "instrument"].includes(track.kind)))
      throw new Error("Choose a track with MIDI clips");
    device.pitchTuneTrackId = trackId;
  }
  return { instanceId: device.id, trackId: device.pitchTuneTrackId ?? null };
}

const pitchClass = (note: number) => ((note % 12) + 12) % 12;
const unique = (values: number[]) => [...new Set(values)].sort((a, b) => a - b);
const blank: PitchTunePoint = { sequence: 0, seconds: 0, inputMidi: null, confidence: 0, targetMidi: null, correctionCents: 0, activeNotes: [] };

export function createPitchTuneMock() {
  const histories = new Map<string, { at: number; sequence: number; points: PitchTunePoint[] }>();
  return (device: PreviewPlugin, session: Session, seconds: number, beatAt: (time: number) => number, after = 0): PitchTuneTelemetry => {
    if (!Number.isSafeInteger(after) || after < 0) throw new Error("Expected an integer afterSequence");
    const values = Object.fromEntries(mockPitchTuneParameters(device).map(({ id, value }) => [id, value]));
    const now = performance.now();
    const history = histories.get(device.id) ?? { at: now - 10, sequence: 0, points: [] };
    histories.set(device.id, history);
    const elapsed = Math.floor((now - history.at) / 10);
    if (!session.playing || !device.enabled) history.at = now;
    else if (elapsed > 0) {
      history.at += elapsed * 10;
      const fixed = values.scale === 12 ? pitches.flatMap((_, i) => values[`custom.${i}`] ? [i] : [])
        : pitches.flatMap((_, i) => scales[values.scale] & (1 << i) ? [pitchClass(i + values.root)] : []);
      for (let i = Math.min(400, elapsed) - 1; i >= 0; i--) {
        const at = Math.max(0, seconds - i / 100);
        const beat = beatAt(at);
        const key = session.harmony?.keys.filter(row => row.beat <= beat).at(-1);
        const chord = session.harmony?.chords.find(row => row.startBeat <= beat && row.endBeat > beat);
        const keyed = key?.pitchClasses.length ? key.pitchClasses : fixed;
        const midiTrack = session.tracks.find(track => track.id === device.pitchTuneTrackId);
        const midi = midiTrack?.clips.flatMap(clip => {
          if (clip.type !== "midi" || clip.muted || beat < clip.startBeat || beat >= clip.startBeat + clip.lengthBeats) return [];
          const local = beat - clip.startBeat + clip.offsetBeats;
          return (clip.notes ?? []).filter(note => !note.muted && note.startBeat <= local && local < note.startBeat + note.lengthBeats)
            .map(note => note.pitch);
        }) ?? [];
        const scale = values.scaleSource === 3 ? midi.map(pitchClass) : values.scaleSource === 2 && chord
          ? [...chord.pitchClasses, ...(values.chordScale ? keyed : [])] : values.scaleSource ? keyed : fixed;
        const activeNotes = unique(scale).filter(note => !values[`bypass.${note}`]);
        const phase = at % 2.4;
        const inputMidi = phase > 2.18 ? null : 60 + Math.floor(phase * 3.6) + .33 + .16 * Math.sin(at * 32);
        const allowed = values.scaleSource === 3 ? midi.filter(note => activeNotes.includes(pitchClass(note)))
          : Array.from({ length: 128 }, (_, note) => note).filter(note => activeNotes.includes(pitchClass(note)));
        const target = inputMidi === null || values[`bypass.${pitchClass(Math.round(inputMidi))}`] ? null
          : allowed.reduce<number | null>((best, note) => best === null || Math.abs(note - inputMidi) < Math.abs(best - inputMidi) ? note : best, null);
        const targetMidi = target === null ? null : target + values.transpose + values.detune / 100;
        const offsetCents = target === null || inputMidi === null ? 0 : (target - inputMidi) * 100 + values.detune;
        const correctionCents = targetMidi === null ? 0 : (Math.abs(offsetCents) < values.flexCents ? 0 : offsetCents) + values.transpose * 100;
        history.points.push({ sequence: ++history.sequence, seconds: at, inputMidi, targetMidi, activeNotes, correctionCents,
          confidence: inputMidi === null ? 0 : .92 + .07 * Math.sin(at * 3) ** 2 });
      }
      history.points = history.points.slice(-400);
    }
    const first = history.points[0]?.sequence ?? 1;
    const restart = after > history.sequence;
    return { ...(history.points.at(-1) ?? blank), instanceId: device.id, type: pitchTuneType, sampleRate: 48000,
      latencySamples: values.latencyMode ? 1440 : 480, nextSequence: history.sequence,
      truncated: restart || (after !== 0 && after + 1 < first), history: history.points.filter(row => restart || row.sequence > after) };
  };
}
