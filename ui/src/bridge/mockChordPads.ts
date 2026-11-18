// Browser-mock implementation of chord pads (chordpads.get / set / suggest /
// trigger / activity). Validation follows the host brief; the host is authoritative.
import {
  DEFAULT_SETTINGS, LIMITS, MAX_PADS, QUALITIES, chordSymbol, suggestPads, toneCount, voicePad,
  type ChordPad, type ChordPadSettings,
} from "../lib/chordPads";

type Ctx = { state: () => any };

const range = (name: string, v: unknown, [lo, hi]: readonly [number, number]) => {
  if (typeof v !== "number" || !Number.isInteger(v) || v < lo || v > hi) throw new Error(`${name} must be an integer between ${lo} and ${hi}`);
};

function validPad(p: any): ChordPad {
  if (!p || typeof p !== "object") throw new Error("Each pad must be an object");
  range("Pad root", p.root, [0, 11]);
  if (!QUALITIES[p.quality]) throw new Error("Unknown chord quality");
  const inversion = p.inversion ?? 0;
  range("Pad inversion", inversion, [0, toneCount(p.quality) - 1]);
  const bass = p.bass ?? null;
  if (bass !== null) range("Pad bass", bass, [0, 11]);
  const pad = { root: p.root, quality: p.quality, inversion, bass };
  return { ...pad, symbol: chordSymbol(pad) };
}

export function mockChordPadHandlers(ctx: Ctx) {
  const track = (trackId: string) => {
    const t = ctx.state().tracks.find((x: any) => x.id === trackId);
    if (!t) throw new Error(`Track not found: ${trackId}`);
    return t;
  };
  const settingsOf = (t: any): ChordPadSettings =>
    t.chordPads ?? { ...DEFAULT_SETTINGS, pads: suggestPads(0, "major", "triads") };
  // Sounding pads per track: pad index -> notes.
  const sounding = new Map<string, Map<number, number[]>>();
  const lastChord = new Map<string, number[]>();
  const voices = (trackId: string) => {
    let m = sounding.get(trackId);
    if (!m) sounding.set(trackId, m = new Map());
    return m;
  };

  const read = {
    "chordpads.get": (p: any) => ({ trackId: p.trackId, ...settingsOf(track(p.trackId)) }),
    "chordpads.suggest": (p: any) => {
      range("Key root", p.root, [0, 11]);
      if (p.scale !== "major" && p.scale !== "minor") throw new Error("scale must be major or minor");
      const style = p.style ?? "triads";
      if (style !== "triads" && style !== "sevenths") throw new Error("style must be triads or sevenths");
      return { pads: suggestPads(p.root, p.scale, style) };
    },
    "chordpads.activity": (p: any) => {
      const m = voices(p.trackId);
      return { active: [...m.keys()].filter((k) => k >= 0).sort((a, b) => a - b), notes: [...new Set([...m.values()].flat())].sort((a, b) => a - b) };
    },
  };

  const edit = {
    "chordpads.set": (p: any) => {
      const t = track(p.trackId);
      if (t.kind !== "instrument") throw new Error("Chord pads need an instrument track");
      if (t.frozen) throw new Error("Unfreeze the track before editing chord pads");
      const next: ChordPadSettings = { ...settingsOf(t) };
      if ("enabled" in p) { if (typeof p.enabled !== "boolean") throw new Error("enabled must be true or false"); next.enabled = p.enabled; }
      if ("pads" in p) {
        if (!Array.isArray(p.pads) || p.pads.length < 1 || p.pads.length > MAX_PADS) throw new Error(`Use between 1 and ${MAX_PADS} pads`);
        next.pads = p.pads.map(validPad);
      }
      if ("triggerNote" in p) { range("triggerNote", p.triggerNote, LIMITS.triggerNote); next.triggerNote = p.triggerNote; }
      if ("octave" in p) { range("octave", p.octave, LIMITS.octave); next.octave = p.octave; }
      if ("strumMs" in p) { range("strumMs", p.strumMs, LIMITS.strumMs); next.strumMs = p.strumMs; }
      if ("voiceLeading" in p) next.voiceLeading = !!p.voiceLeading;
      if ("bass" in p) next.bass = !!p.bass;
      if ("spread" in p) { if (p.spread !== "close" && p.spread !== "open") throw new Error("spread must be close or open"); next.spread = p.spread; }
      if (next.triggerNote + next.pads.length - 1 > 127) throw new Error("Trigger range must end at or below MIDI note 127");
      t.chordPads = next;
      return { trackId: t.id, ...next };
    },
  };

  const live: Record<string, (p: any) => unknown> = {
    "chordpads.trigger": (p: any) => {
      const t = track(p.trackId);
      const s = settingsOf(t);
      if (typeof p.pad !== "number" || p.pad < 0 || p.pad >= s.pads.length) throw new Error("Pad index out of range");
      const m = voices(t.id);
      if (!p.on) { m.delete(p.pad); return { pad: p.pad, notes: [] }; }
      const notes = voicePad(s.pads[p.pad], s, s.voiceLeading ? lastChord.get(t.id) ?? [] : []);
      lastChord.set(t.id, s.bass ? notes.slice(1) : notes);
      m.set(p.pad, notes);
      return { pad: p.pad, notes };
    },
  };
  // chordpads.audition: named voices (negative keys in the activity map so they never collide with pads).
  const auditionKeys = new Map<string, number>();
  live["chordpads.audition"] = (p: any) => {
    const t = track(p.trackId);
    if (t.kind !== "instrument") throw new Error("Choose an instrument track to audition chords");
    const m = voices(t.id);
    if (p.stopAll) { for (const k of auditionKeys.values()) m.delete(k); auditionKeys.clear(); return { voices: 0 }; }
    if (typeof p.voice !== "string" || !p.voice) throw new Error("voice must be a non-empty string");
    const k = auditionKeys.get(p.voice) ?? -2 - auditionKeys.size;
    auditionKeys.set(p.voice, k);
    m.delete(k);
    if (!p.on) return { voice: p.voice, pitches: [] };
    if (!Array.isArray(p.pitches) || !p.pitches.length || p.pitches.length > 12) throw new Error("pitches must be an array of 1 to 12 MIDI notes");
    m.set(k, [...p.pitches]);
    return { voice: p.voice, pitches: p.pitches };
  };
  // harmony.audition (explicit pitches or stop) — mirrored here so the chord assistant shows what it plays.
  live["harmony.audition"] = (p: any) => {
    const t = track(p.trackId);
    if (t.kind !== "instrument") throw new Error("Choose an instrument track to audition harmony");
    const m = voices(t.id);
    if (p.stop) { m.delete(-1); return { pitches: [] }; }
    if (!Array.isArray(p.pitches) || !p.pitches.length || p.pitches.length > 12) throw new Error("pitches must be an array of 1 to 12 MIDI notes");
    if (!p.pitches.every((n: unknown) => Number.isInteger(n) && (n as number) >= 0 && (n as number) <= 127)) throw new Error("pitches must be MIDI note numbers 0 to 127");
    m.set(-1, [...p.pitches]);
    return { pitches: p.pitches };
  };
  return { read, edit, live };
}
