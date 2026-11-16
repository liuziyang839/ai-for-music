// Mock cue mixes. Mirrors the host rules and error texts in src/CueMix.cpp so the cue dock can be designed offline.
import type { Cue, CueSend, Session } from "./types";

type Handler = (p: any) => any;
const COLORS = ["#38bdf8", "#a78bfa", "#34d399", "#fbbf24"];
const uid = () => Math.random().toString(36).slice(2, 10);

export const MOCK_OUTPUT_CHANNELS = ["Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6"];

export function mockCueHandlers(state: () => Session, base: Record<string, Handler>, channels = () => MOCK_OUTPUT_CHANNELS) {
  const s = () => { const x = state(); x.cues ??= []; return x; };
  const cue = (id: string) => {
    if (id === "") throw new Error("Missing string: cueId");
    const c = s().cues!.find((x) => x.id === id);
    if (!c) throw new Error("Cue not found");
    return c;
  };
  const track = (id: string) => {
    const t = s().tracks.find((x) => x.id === id);
    if (!t) throw new Error("Track not found");
    return t;
  };
  const recording = () => !!s().recording;
  const range = (v: unknown, name: string, lo: number, hi: number) => {
    if (typeof v !== "number" || !Number.isFinite(v)) throw new Error(`Missing number: ${name}`);
    if (v < lo || v > hi) throw new Error(`Out of range: ${name}`);
    return v;
  };
  const checkName = (name: unknown) => {
    if (name === "") throw new Error("Missing string: name");
    const n = String(name).trim();
    if (!n || n.length > 100 || /[\r\n\t]/.test(n)) throw new Error("Cue name must be 1 to 100 characters on one line");
    return n;
  };
  const checkColor = (color: unknown) => {
    if (color === "") throw new Error("Missing string: color");
    if (!/^#[0-9a-f]{6}$/i.test(String(color))) throw new Error("Color must be #RRGGBB");
    return String(color).toLowerCase();
  };
  const order = (c: Cue) => { const ids = s().tracks.map((t) => t.id); c.sends.sort((a, b) => ids.indexOf(a.trackId) - ids.indexOf(b.trackId)); };

  const read: Record<string, Handler> = {
    "cue.get": (p) => p?.cueId != null ? structuredClone(cue(p.cueId))
      : { cues: structuredClone(s().cues), cueListen: s().cueListen ?? null, metronomeTarget: s().metronomeTarget ?? "both", outputChannelNames: channels() },
  };

  const write: Record<string, Handler> = {
    "cue.add": (p) => {
      if (recording()) throw new Error("Stop recording before adding or removing cues");
      const cues = s().cues!;
      if (cues.length >= 4) throw new Error("Project cue limit reached (maximum 4 cues)");
      let name = p.name;
      if (name === undefined) { let n = 1; while (cues.some((c) => c.name === `Cue ${n}`)) n++; name = `Cue ${n}`; }
      const c: Cue = { id: uid(), name: checkName(name), color: p.color === undefined ? COLORS[cues.length % 4] : checkColor(p.color),
        gainDb: 0, muted: false, output: null, clickDb: null, sends: [] };
      cues.push(c);
      return structuredClone(c);
    },
    "cue.set": (p) => {
      const c = cue(p.cueId);
      const keys = ["name", "color", "gainDb", "muted", "output", "clickDb"].filter((k) => k in p);
      if (!keys.length) throw new Error("Provide at least one cue setting to update");
      if ("output" in p && recording()) throw new Error("Stop recording before changing cue output routing");
      const next = { ...c };
      if ("name" in p) next.name = checkName(p.name);
      if ("color" in p) next.color = checkColor(p.color);
      if ("gainDb" in p) next.gainDb = range(p.gainDb, "gainDb", -100, 12);
      if ("muted" in p) { if (typeof p.muted !== "boolean") throw new Error("muted must be boolean"); next.muted = p.muted; }
      if ("clickDb" in p) next.clickDb = p.clickDb === null ? null : range(p.clickDb, "clickDb", -100, 12);
      if ("output" in p) {
        const o = p.output;
        if (o === null) next.output = null;
        else {
          if (typeof o !== "object" || !Array.isArray(o.channels)) throw new Error("Cue output must be null or {channels: [left, right]}");
          if (o.channels.length !== 2) throw new Error("Cue output channels must contain exactly 2 channel numbers");
          if (!o.channels.every(Number.isInteger)) throw new Error("Cue output channels must be integers");
          const [l, r] = o.channels as number[];
          if (l <= 0 || r <= 0 || l === r) throw new Error("Cue output channels must be two distinct positive channel numbers");
          if (l <= 2 || r <= 2) throw new Error("Cue output cannot use main output channels 1/2");
          if (Math.max(l, r) > channels().length) throw new Error("Selected cue output channels are not available on the current audio device");
          if (s().cues!.some((x) => x.id !== c.id && x.output?.channels.some((ch) => ch === l || ch === r))) throw new Error("Cue output channels conflict with another cue");
          next.output = { channels: [l, r] };
        }
      }
      Object.assign(c, next);
      return structuredClone(c);
    },
    "cue.remove": (p) => {
      if (recording()) throw new Error("Stop recording before adding or removing cues");
      const c = cue(p.cueId);
      s().cues = s().cues!.filter((x) => x !== c);
      if (s().cueListen === c.id) s().cueListen = null;
      return { removed: c.id };
    },
    "cue.send_set": (p) => {
      const c = cue(p.cueId);
      const t = track(p.trackId);
      if (t.kind === "vca") throw new Error("VCA tracks cannot send to cues; set cue sends on member tracks");
      if (t.kind === "folder" && t.folderType !== "summing") throw new Error("Organizational folders have no audio to send to cues");
      let send = c.sends.find((x) => x.trackId === t.id);
      const next: CueSend = send ? { ...send } : { id: uid(), trackId: t.id, db: 0, pan: 0, preFader: true, enabled: true };
      if ("db" in p) next.db = range(p.db, "db", -100, 12);
      if ("pan" in p) { const v = range(p.pan, "pan", -1, 1); next.pan = Math.abs(v) <= 0.005 ? 0 : v; }
      if ("preFader" in p) next.preFader = !!p.preFader;
      if ("enabled" in p) next.enabled = !!p.enabled;
      if (send) Object.assign(send, next); else { c.sends.push(next); send = next; order(c); }
      return { ...structuredClone(send), cueId: c.id, automated: false };
    },
    "cue.send_remove": (p) => {
      if (recording()) throw new Error("Stop recording before removing cue sends");
      const c = cue(p.cueId);
      track(p.trackId);
      if (!c.sends.some((x) => x.trackId === p.trackId)) throw new Error("Cue send not found");
      c.sends = c.sends.filter((x) => x.trackId !== p.trackId);
      return { removed: true };
    },
    "cue.copy_main": (p) => {
      if (recording()) throw new Error("Stop recording before copying main mix to cue");
      const c = cue(p.cueId);
      const soloing = s().tracks.some((t) => t.solo);
      for (const t of s().tracks) {
        if (!["audio", "instrument", "instrument_output"].includes(t.kind)) continue;
        const enabled = !t.muted && (!soloing || t.solo);
        const db = Math.max(-100, Math.min(12, t.gainDb));
        const send = c.sends.find((x) => x.trackId === t.id);
        if (send) Object.assign(send, { db, pan: t.pan, preFader: true, enabled });
        else c.sends.push({ id: uid(), trackId: t.id, db, pan: t.pan, preFader: true, enabled });
      }
      order(c);
      return structuredClone(c);
    },
    "cue.listen": (p) => {
      const id = p?.cueId ?? null;
      if (id !== null) cue(id);
      s().cueListen = id;
      return { cueListen: id };
    },
    "transport.metronome_target": (p) => {
      if (!p.target) throw new Error("Missing string: target");
      if (!["main", "cues", "both"].includes(p.target)) throw new Error("Metronome target must be main, cues or both");
      s().metronomeTarget = p.target;
      return { metronomeTarget: p.target };
    },
    "track.enable": (p) => {
      const t = track(p.trackId);
      if (t.kind === "vca") throw new Error("VCA tracks cannot be disabled");
      if (recording()) throw new Error("Stop recording before enabling or disabling tracks");
      t.enabled = !!p.enabled;
      return { trackId: t.id, enabled: t.enabled };
    },
    "render.cue": (p) => { cue(p.cueId); return base["render.start"]?.(p) ?? { jobId: uid() }; },
    // Deleting a track drops its cue sends; duplicating copies them.
    "track.delete": (p) => {
      const r = base["track.delete"]?.(p);
      for (const c of s().cues!) c.sends = c.sends.filter((x) => x.trackId !== p.trackId);
      return r;
    },
    "track.duplicate": (p) => {
      const r = base["track.duplicate"]?.(p);
      const copy = r?.trackId;
      if (copy) for (const c of s().cues!) {
        const src = c.sends.find((x) => x.trackId === p.trackId);
        if (src) { c.sends.push({ ...src, id: uid(), trackId: copy }); order(c); }
      }
      return r;
    },
  };
  return { read, write };
}

/** Rough cue meter: the sum of each enabled send's track meter scaled by send and cue gain. */
export function mockCueMeters(s: Session, tracks: Record<string, [number, number]>): Record<string, [number, number]> {
  const out: Record<string, [number, number]> = {};
  for (const c of s.cues ?? []) {
    let l = 0, r = 0;
    if (!c.muted) for (const x of c.sends) {
      const t = s.tracks.find((tr) => tr.id === x.trackId);
      if (!x.enabled || !t || t.enabled === false) continue;
      const v = tracks[x.trackId] ?? [0, 0];
      // tracks[] already includes the fader; undo it for pre-fader sends.
      const g = Math.pow(10, (x.db + c.gainDb - (x.preFader ? t.gainDb : 0)) / 20);
      l += v[0] * g * (1 - Math.max(0, x.pan) * 0.5); r += v[1] * g * (1 + Math.min(0, x.pan) * 0.5);
    }
    out[c.id] = [l * 0.7, r * 0.7];
  }
  return out;
}
