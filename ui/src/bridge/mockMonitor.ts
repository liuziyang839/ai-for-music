// Browser mock of the monitor section (monitor.*, engine-level, no undo) and mixer snapshots (mixer.snapshot*,
// stored in the project like the host's AFM_MIX_SNAPSHOTS so the mock's undo covers them).
import type { Session, Track } from "./types";
import type { MixerSnapshotChange, MixerSnapshotList, MonitorState } from "../lib/monitor";

type Handler = (p: any) => unknown;
type Strip = { gainDb: number; pan: number; muted?: boolean; solo?: boolean; polarityInverted?: boolean; delayMs?: number;
  sends?: { returnId: string; db: number; enabled: boolean; preFader: boolean }[]; plugins: { instanceId: string; name: string; enabled: boolean }[] };
type Stored = { id: string; name: string; createdAt: number; tracks: (Strip & { trackId: string; name: string })[]; master: Strip };
type WithSnapshots = Session & { mixSnapshots?: { active?: string; items: Stored[] } };

const SCOPES = ["levels", "pans", "mutes", "polarity", "delay", "sends", "plugins"];

export function mockMonitorHandlers(session: () => Session): { read: Record<string, Handler>; write: Record<string, Handler> } {
  const monitor: MonitorState = { mode: "stereo", levelDb: 0, dim: false, dimDb: -20, cut: false, referenceOn: false, referenceMatch: true,
    referenceOffsetSeconds: 0, reference: null, mixLufs: null, referenceGainDb: 0, listenMode: "afl", listening: [] };
  // Match EQ learning, per equaliser: start time while learning, accumulated seconds afterwards.
  const learning: Record<string, number> = {}, learnt: Record<string, number> = {};
  const learnedSeconds = (id: string) => (learnt[id] ?? 0) + (learning[id] ? (Date.now() - learning[id]) / 1000 : 0);
  const store = () => {
    const s = session() as WithSnapshots;
    return (s.mixSnapshots ??= { items: [] });
  };
  const strip = (t: Pick<Track, "gainDb" | "pan" | "plugins"> & Partial<Track>): Strip => ({
    gainDb: t.gainDb, pan: t.pan, muted: t.muted, solo: t.solo, polarityInverted: !!t.polarityInverted, delayMs: t.delayMs ?? 0,
    sends: (t.sends ?? []).map((x) => ({ returnId: x.returnId, db: x.db, enabled: x.enabled !== false, preFader: !!x.preFader })),
    plugins: t.plugins.map((p) => ({ instanceId: p.id, name: p.name, enabled: p.enabled })),
  });
  const find = (id: string) => {
    const found = store().items.find((x) => x.id === id);
    if (!found) throw new Error("Mixer snapshot not found");
    return found;
  };
  const changes = (stored: Stored, p: any) => {
    const scope: string[] = p.include ?? SCOPES;
    const only: string[] | undefined = p.trackIds;
    const s = session();
    const out: (MixerSnapshotChange & { apply: () => void })[] = [];
    const compare = (id: string, name: string, now: Track | Session["master"], old: Strip, master: boolean) => {
      const add = (field: string, current: unknown, value: unknown, apply: () => void) =>
        out.push({ trackId: id, trackName: name, field, current, stored: value, apply });
      if (scope.includes("levels") && Math.abs(now.gainDb - old.gainDb) > .005) add("gainDb", now.gainDb, old.gainDb, () => { now.gainDb = old.gainDb; });
      if (scope.includes("pans") && Math.abs(now.pan - old.pan) > .0005) add("pan", now.pan, old.pan, () => { now.pan = old.pan; });
      if (scope.includes("polarity") && !!now.polarityInverted !== !!old.polarityInverted)
        add("polarityInverted", !!now.polarityInverted, !!old.polarityInverted, () => { now.polarityInverted = old.polarityInverted; });
      if (!master && scope.includes("delay") && Math.abs(((now as Track).delayMs ?? 0) - (old.delayMs ?? 0)) > .005)
        add("delayMs", (now as Track).delayMs ?? 0, old.delayMs ?? 0, () => { (now as Track).delayMs = old.delayMs ?? 0; });
      if (!master && scope.includes("mutes")) {
        const t = now as Track;
        if (!!t.muted !== !!old.muted) add("muted", !!t.muted, !!old.muted, () => { t.muted = !!old.muted; });
        if (!!t.solo !== !!old.solo) add("solo", !!t.solo, !!old.solo, () => { t.solo = !!old.solo; });
      }
      if (!master && scope.includes("sends")) for (const send of old.sends ?? []) {
        const cur = (now as Track).sends?.find((x) => x.returnId === send.returnId);
        if (cur && (Math.abs(cur.db - send.db) > .005 || (cur.enabled !== false) !== send.enabled || !!cur.preFader !== send.preFader))
          add("send:" + send.returnId, cur.db, send.db, () => Object.assign(cur, send));
      }
      if (scope.includes("plugins")) for (const plugin of old.plugins) {
        const cur = now.plugins.find((x) => x.id === plugin.instanceId);
        if (cur && cur.enabled !== plugin.enabled)
          add(`plugin:${plugin.instanceId}:enabled`, cur.enabled, plugin.enabled, () => { cur.enabled = plugin.enabled; });
      }
    };
    for (const old of stored.tracks) {
      if (only && !only.includes(old.trackId)) continue;
      const now = s.tracks.find((t) => t.id === old.trackId);
      if (now) compare(now.id, now.name, now, old, false);
    }
    if (!only || only.includes("master")) compare("master", "Master", s.master, stored.master, true);
    return out;
  };
  const list = (): MixerSnapshotList => ({
    activeId: store().active ?? null,
    snapshots: store().items.map((x) => ({ id: x.id, name: x.name, createdAt: x.createdAt, tracks: x.tracks.length,
      plugins: x.tracks.reduce((n, t) => n + t.plugins.length, x.master.plugins.length) })),
  });
  const capture = () => {
    const s = session();
    return { tracks: s.tracks.filter((t) => t.kind !== "folder" || t.folderType !== "organizational")
      .map((t) => ({ trackId: t.id, name: t.name, ...strip(t) })), master: strip(s.master) };
  };
  return {
    read: {
      "monitor.get": () => ({ ...monitor }),
      "eq.match_status": (p) => ({ instanceId: p.instanceId, learning: !!learning[p.instanceId], learnedSeconds: learnedSeconds(p.instanceId),
        monitorReference: monitor.reference?.name ?? null }),
      "eq.match_learn": (p) => {
        if (p.enabled && !learning[p.instanceId]) learning[p.instanceId] = Date.now();
        if (!p.enabled && learning[p.instanceId]) { learnt[p.instanceId] = learnedSeconds(p.instanceId); delete learning[p.instanceId]; }
        return { instanceId: p.instanceId, learning: !!learning[p.instanceId], learnedSeconds: learnedSeconds(p.instanceId), monitorReference: monitor.reference?.name ?? null };
      },
      "monitor.listen": (p) => {
        if (p.clear) monitor.listening = [];
        if (p.trackId) {
          const t = session().tracks.find((x) => x.id === p.trackId);
          if (!t) throw new Error("Track not found");
          if (t.kind === "vca" || (t.kind === "folder" && t.folderType !== "summing")) throw new Error("This track has no audio of its own to listen to");
          const others = p.exclusive ? [] : (monitor.listening ?? []).filter((id) => id !== p.trackId);
          monitor.listening = p.enabled ? [...others, p.trackId] : others;
        }
        return { ...monitor };
      },
      "monitor.set": (p) => {
        if (p.listenMode && !["afl", "pfl"].includes(p.listenMode)) throw new Error("listenMode must be afl or pfl");
        if (p.mode && !["stereo", "mono", "side", "left", "right", "swap"].includes(p.mode)) throw new Error("mode must be stereo, mono, side, left, right or swap");
        if (p.referenceOn && !monitor.reference) throw new Error("Load a reference file first");
        Object.assign(monitor, p);
        monitor.mixLufs = session().playing ? -12.4 : monitor.mixLufs;
        monitor.referenceGainDb = monitor.reference && monitor.referenceMatch && monitor.mixLufs !== null ? monitor.mixLufs - monitor.reference.lufs : 0;
        return { ...monitor };
      },
      "monitor.reference_load": (p) => {
        monitor.reference = { name: String(p.path).split(/[\\/]/).pop() ?? "reference.wav", path: p.path, durationSeconds: 214.5,
          lufs: -8.9, sampleRate: 48000, sampleRateMismatch: false };
        monitor.mixLufs ??= -12.4;
        monitor.referenceGainDb = monitor.referenceMatch ? monitor.mixLufs - monitor.reference.lufs : 0;
        return { ...monitor };
      },
      "monitor.reference_clear": () => { Object.assign(monitor, { reference: null, referenceOn: false, referenceGainDb: 0 }); return { ...monitor }; },
      "mixer.snapshots": list,
      "mixer.snapshot_diff": (p) => {
        const rows = changes(find(p.snapshotId), p).map(({ apply: _apply, ...row }) => row);
        return { snapshotId: p.snapshotId, changes: rows, steps: rows.length, skipped: [], matches: rows.length === 0 };
      },
    },
    write: {
      "eq.match_apply": (p) => {
        if (learnedSeconds(p.instanceId) < 3) throw new Error("Let the equaliser learn at least 3 seconds of this track first (eq.match_learn, then play)");
        if (!p.referencePath && !monitor.reference) throw new Error("Load a reference in the monitor section, or give referencePath");
        const gains = [-1.5, .8, -2.1, .4, 1.2, -.6, 1.9, 2.4];
        return { instanceId: p.instanceId, learning: false, learnedSeconds: learnedSeconds(p.instanceId), monitorReference: monitor.reference?.name ?? null,
          reference: p.referencePath ? String(p.referencePath).split(/[\/]/).pop() : monitor.reference?.name, amount: p.amount ?? 75, levelOffsetDb: 3.2,
          bands: gains.map((g, i) => ({ band: i + 1, gainDb: g * (p.amount ?? 75) / 100 })) };
      },
      "track.delay": (p) => {
        const t = session().tracks.find((x) => x.id === p.trackId);
        if (!t) throw new Error("Track not found");
        if (typeof p.ms !== "number" || p.ms < -250 || p.ms > 250) throw new Error("ms must be between -250 and 250");
        t.delayMs = Math.round(p.ms * 100) / 100;
        return { trackId: t.id, delayMs: t.delayMs };
      },
      "track.solo_safe": (p) => {
        const t = session().tracks.find((x) => x.id === p.trackId);
        if (!t) throw new Error("Track not found");
        if (!p.enabled && t.kind === "return") throw new Error("Return tracks always stay safe so they follow their soloed sources");
        t.soloSafe = !!p.enabled;
        return { trackId: t.id, soloSafe: t.soloSafe };
      },
      "mixer.snapshot_save": (p) => {
        const root = store();
        if (p.snapshotId) {
          const existing = find(p.snapshotId);
          Object.assign(existing, capture(), p.name ? { name: p.name } : {});
          root.active = existing.id;
          return { snapshotId: existing.id, name: existing.name };
        }
        if (root.items.length >= 32) throw new Error("A project holds at most 32 mixer snapshots");
        const id = "mix-" + Math.random().toString(36).slice(2, 10);
        const name = p.name ?? `快照 ${root.items.length + 1}`;
        root.items.push({ id, name, createdAt: Date.now(), ...capture() });
        root.active = id;
        return { snapshotId: id, name };
      },
      "mixer.snapshot_recall": (p) => {
        const stored = find(p.snapshotId);
        const pending = changes(stored, p);
        pending.forEach((c) => c.apply());
        store().active = stored.id;
        return { snapshotId: stored.id, name: stored.name, applied: pending.length, skipped: [] };
      },
      "mixer.snapshot_rename": (p) => { const x = find(p.snapshotId); x.name = p.name; return { snapshotId: x.id, name: x.name }; },
      "mixer.snapshot_delete": (p) => {
        const root = store();
        find(p.snapshotId);
        root.items = root.items.filter((x) => x.id !== p.snapshotId);
        if (root.active === p.snapshotId) root.active = undefined;
        return true;
      },
    },
  };
}
