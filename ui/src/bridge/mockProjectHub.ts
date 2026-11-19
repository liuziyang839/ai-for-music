import type { ProjectCard, ProjectTemplate, ProjectTrashEntry, ProjectVersion, Session, StartupAction } from "./types";

const copy = <T>(value: T): T => structuredClone(value);
const id = () => crypto.randomUUID().replaceAll("-", "");
const parent = (path: string) => path.slice(0, path.lastIndexOf("/"));
const folderName = (path: string) => parent(path).split("/").at(-1) ?? "";
const library = "C:/Music/Projects";

type Revision = { row: ProjectVersion; state: Session };
type Handler = (p: any) => unknown;

export class MockUnsavedChanges extends Error {
  constructor(readonly projectName: string) { super("unsaved_changes"); }
}

export function mockProjectHub(context: {
  state: () => Session;
  replace: (state: Session) => void;
  build: (names: string[]) => Session;
}) {
  const saved = new Map<string, Session>();
  const cards = new Map<string, ProjectCard>();
  const history = new Map<string, Revision[]>();
  const trash = new Map<string, ProjectTrashEntry>();
  const archives = new Map<string, Session>();
  const customTemplates = new Map<string, { row: ProjectTemplate; state: Session }>();
  const initial = context.state();
  const builtin: (ProjectTemplate & { tracks: string[] })[] = [
    { id: "blank", name: "Blank", category: "General", builtin: true, tracks: [] },
    { id: "arrangement", name: "Arrangement", category: "Composition", builtin: true, tracks: ["Piano", "Bass", "Drums", "Chords"] },
    { id: "beat", name: "Beat", category: "Composition", builtin: true, tracks: ["Drum Machine", "808", "Sampler"] },
    { id: "vocals", name: "Vocal Recording", category: "Recording", builtin: true, tracks: ["Lead Vocal", "Backing Vocal"] },
    { id: "mix", name: "Mixing and Mastering", category: "Mixing", builtin: true, tracks: ["Instruments Bus", "Vocals Bus"] },
  ];
  let action: StartupAction = "hub";
  let folders: string[] = [];

  const card = (path: string): ProjectCard => {
    const current = cards.get(path);
    if (current) return current;
    const created: ProjectCard = { path, name: folderName(path), lastOpenedAt: 0, pinned: false, starred: false,
      tags: [], status: "ok", lastOpenResult: null, error: null, recoverable: false, metadata: null };
    cards.set(path, created);
    return created;
  };
  const metadata = (state: Session) => {
    const seconds = (beats: number) => beats * 60 / state.bpm;
    return {
      bpm: state.bpm, timeSig: state.timeSig, key: state.midiEditor ?? { root: 0, mode: "off" }, sampleRate: state.sampleRate,
      lengthBeats: state.lengthBeats, lengthSeconds: seconds(state.lengthBeats),
      trackCount: state.tracks.length, modifiedAt: Date.now(), hostVersion: "0.1.0",
      cover: state.tracks.map(t => ({ colour: t.color, clips: t.clips.map(c =>
        ({ startSeconds: seconds(c.startBeat), endSeconds: seconds(c.startBeat + c.lengthBeats) })) })),
    };
  };
  const identify = (state: Session, path: string) => {
    state.projectPath = path;
    state.projectName = path ? folderName(path) : "未命名";
    state.project = { path: path || null, scratch: !path, dirty: false };
  };
  const destination = (location = library, name?: string) => {
    if (!name) {
      let n = 1;
      while (saved.has(location + "/未命名 " + n + "/project.aimusic")) n++;
      name = "未命名 " + n;
    }
    if (/[/\\:*?"<>|]/.test(name) || name.trim() === "" || name === "." || name.endsWith(".")) throw new Error("Invalid project name");
    const path = location.replace(/\/+$/, "") + "/" + name + "/project.aimusic";
    if (saved.has(path)) throw new Error("Destination already exists");
    return path;
  };
  const store = (state: Session, version: boolean) => {
    const path = state.projectPath;
    saved.set(path, copy(state));
    const row = card(path);
    Object.assign(row, { status: "ok", metadata: metadata(state) });
    if (version) {
      const revised = { row: { id: id(), kind: "manual" as const, createdAt: Date.now(), bytes: JSON.stringify(state).length }, state: copy(state) };
      history.set(path, [revised, ...(history.get(path) ?? [])].slice(0, 50));
    }
  };
  identify(initial, initial.projectPath);
  store(initial, false);
  Object.assign(card(initial.projectPath), { lastOpenedAt: Date.now(), lastOpenResult: "ok" });
  // Browser preview: a few saved projects so the hub has something to show.
  const sample = initial.tracks.flatMap(t => t.clips)[0];
  const demos: [string, number, number, string[], Partial<ProjectCard>][] = [
    ["夜行列车", 92, 2, ["Keys", "Bass", "Drums", "Pad", "Vocal"], { starred: true, tags: ["demo", "lofi"] }],
    ["Paranoid Sketch", 136, 26, ["Guitar L", "Guitar R", "Bass", "Kit", "Strings", "Lead"], { tags: ["rock"] }],
    ["Bossa 练习", 128, 75, ["Nylon", "Upright", "Brush Kit"], { pinned: true, tags: ["jazz"] }],
    ["播客 第 12 期", 120, 170, ["Host", "Guest"], { recoverable: true }],
    ["旧电脑里的歌", 100, 400, [], { status: "missing", lastOpenResult: "failed", error: "Project manifest is missing" }],
  ];
  demos.forEach(([name, bpm, hoursAgo, tracks, extra], n) => {
    const state = context.build(tracks);
    state.bpm = bpm;
    if (sample) state.tracks.forEach((t, i) => {
      const count = 2 + ((i + n) % 3);
      t.clips = Array.from({ length: count }, (_, k) => ({ ...copy(sample), id: id(), trackId: t.id,
        startBeat: k * 24 + ((i * 7 + n * 3) % 8), lengthBeats: 8 + ((i + k) % 3) * 6 }));
    });
    state.lengthBeats = Math.max(16, ...state.tracks.flatMap(t => t.clips.map(c => c.startBeat + c.lengthBeats)));
    const path = `${library}/${name}/project.aimusic`;
    identify(state, path);
    if (extra.status !== "missing") store(state, true);
    Object.assign(card(path), { lastOpenedAt: Date.now() - hoursAgo * 3_600_000, lastOpenResult: "ok" }, extra);
    if (extra.status !== "missing") card(path).metadata!.modifiedAt = Date.now() - hoursAgo * 3_600_000;
  });

  const save = () => {
    const s = context.state();
    const scratch = !s.projectPath;
    identify(s, s.projectPath || destination());
    store(s, true);
    if (scratch) Object.assign(card(s.projectPath), { lastOpenedAt: Date.now(), lastOpenResult: "ok" });
    return { path: parent(s.projectPath) };
  };
  const choose = (params: { unsaved?: string } = {}) => {
    const s = context.state();
    if (!(s.project?.dirty || s.recording)) return;
    if (params.unsaved === "save") save();
    else if (params.unsaved !== "discard") throw new MockUnsavedChanges(s.projectName);
  };
  const activate = (state: Session, path: string) => {
    const next = copy(state);
    identify(next, path);
    if (path) Object.assign(card(path), { lastOpenedAt: Date.now(), lastOpenResult: "ok", error: null, status: "ok" });
    context.replace(next);
    return next;
  };
  const create: Handler = p => {
    const path = destination(p.location, p.name);
    const example = builtin.find(x => x.id === (p.template ?? "blank"));
    const custom = customTemplates.get(p.template);
    if (!example && !custom) throw new Error("Unknown project template");
    choose(p);
    const state = custom ? copy(custom.state) : context.build(example!.tracks);
    identify(state, path);
    state.bpm = p.bpm ?? state.bpm;
    state.tempoMap = [{ bpm: state.bpm, beat: 0, seconds: 0, transition: "step" }];
    state.timeSig = p.timeSig ?? state.timeSig;
    state.sampleRate = p.sampleRate ?? state.sampleRate;
    state.midiEditor = p.key ?? state.midiEditor;
    store(state, false);
    return activate(state, path);
  };
  const media = () => Array.from(new Set(context.state().tracks.flatMap(t => t.clips.flatMap(c => c.file ? [c.file] : []))))
    .map(path => ({ path, name: path.split("/").at(-1), status: path.startsWith("Assets/") ? "internal" : "external", bytes: null, references: 1 }));
  const relink = (map: (path: string) => string) => {
    let changed = 0;
    for (const track of context.state().tracks) for (const clip of track.clips) if (clip.file) {
      const replacement = map(clip.file);
      if (replacement !== clip.file) { clip.file = replacement; changed++; }
    }
    return { changed, media: media() };
  };
  const read: Record<string, Handler> = {
    "startup.get": () => ({ action }),
    "projects.list": (p = {}) => {
      const list = [...cards.values()].filter(c => (p.scope === "all" || c.lastOpenedAt || c.lastOpenResult
        || c.pinned || c.starred || c.tags.length) && (!p.tag || c.tags.includes(p.tag))
        && (!p.query || [c.name, ...c.tags].some(x => x.toLowerCase().includes(p.query.toLowerCase()))));
      list.sort((a, b) => Number(b.pinned) - Number(a.pinned) || (p.sort === "name" ? a.name.localeCompare(b.name)
        : p.sort === "bpm" ? (a.metadata?.bpm ?? 0) - (b.metadata?.bpm ?? 0)
        : p.sort === "modified" ? (b.metadata?.modifiedAt ?? 0) - (a.metadata?.modifiedAt ?? 0)
        : b.lastOpenedAt - a.lastOpenedAt));
      return { projects: copy(list), folders: [library, ...folders] };
    },
    "project.reveal": p => saved.has(p.path),
    "templates.list": () => [...builtin.map(({ tracks: _tracks, ...row }) => row), ...[...customTemplates.values()].map(x => x.row)],
    "projects.trash_list": () => [...trash.values()],
    "project.versions": p => (history.get(p.path ?? context.state().projectPath) ?? []).map(x => x.row),
    "project.media_report": media,
  };
  const write: Record<string, Handler> = {
    "startup.set": p => ({ action: action = p.action }),
    "projects.folders_set": p => folders = [...p.folders],
    "projects.pin": p => Object.assign(card(p.path), { pinned: !!p.pinned }),
    "projects.star": p => Object.assign(card(p.path), { starred: !!p.starred }),
    "projects.tag": p => Object.assign(card(p.path), { tags: [...p.tags] }),
    "projects.forget": p => { cards.delete(p.path); return true; },
    "project.create": create,
    "project.new": create,
    "project.open": p => {
      const state = saved.get(p.path);
      if (!state || [...trash.values()].some(x => x.path === p.path)) {
        const error = "Project manifest is missing";
        Object.assign(card(p.path), { status: "missing", lastOpenResult: "failed", error });
        throw new Error(error);
      }
      choose(p);
      return activate(state, p.path);
    },
    "project.close": p => { choose(p); return activate(context.build([]), ""); },
    "app.quit": p => { choose(p); return true; },
    "project.save": save,
    "project.save_as": p => {
      const path = p.path.replace(/\/+$/, "") + "/project.aimusic";
      if (saved.has(path)) throw new Error("Destination already exists");
      const state = copy(context.state());
      identify(state, path);
      store(state, true);
      activate(state, path);
      return { path: parent(path) };
    },
    "project.rename": p => {
      if (p.path === context.state().projectPath) throw new Error("Cannot move an open or trashed project");
      const state = saved.get(p.path);
      if (!state) throw new Error("Project manifest is missing");
      const path = destination(parent(parent(p.path)), p.name);
      const row = card(p.path);
      const versions = history.get(p.path);
      identify(state, path);
      saved.delete(p.path); cards.delete(p.path); history.delete(p.path);
      store(state, false);
      Object.assign(card(path), row, { path, name: p.name });
      if (versions) history.set(path, versions);
      return { path };
    },
    "project.duplicate": p => {
      const state = saved.get(p.path);
      if (!state) throw new Error("Project manifest is missing");
      const path = destination(p.location ?? parent(parent(p.path)), p.name);
      const duplicate = copy(state);
      identify(duplicate, path); store(duplicate, false);
      return { path };
    },
    "project.trash": p => {
      if (p.path === context.state().projectPath) throw new Error("Cannot move an open or trashed project");
      if (!saved.has(p.path)) throw new Error("Project manifest is missing");
      const row = { id: id(), path: p.path, name: folderName(p.path), trashedAt: Date.now() };
      trash.set(row.id, row); card(p.path).status = "missing";
      return row;
    },
    "project.restore_trash": p => {
      const row = trash.get(p.id);
      if (!row) throw new Error("Trash entry not found");
      trash.delete(p.id); card(row.path).status = "ok";
      return { path: row.path };
    },
    "projects.trash_empty": () => {
      for (const row of trash.values()) { saved.delete(row.path); history.delete(row.path); }
      trash.clear();
      return [];
    },
    "template.save_current": p => {
      const row = { id: id(), name: p.name, category: p.category, builtin: false };
      const state = copy(context.state());
      if (!p.includeMedia) for (const track of state.tracks) track.clips = track.clips.filter(c => c.type !== "audio");
      customTemplates.set(row.id, { row, state });
      return row;
    },
    "template.delete": p => {
      if (!customTemplates.delete(p.id)) throw new Error("Cannot delete template");
      return true;
    },
    "project.version_open": p => {
      const version = (history.get(p.path ?? context.state().projectPath) ?? []).find(v => v.row.id === p.id);
      if (!version) throw new Error("Project version not found");
      choose(p);
      const path = destination(p.location, p.name);
      const state = activate(version.state, path);
      store(state, false);
      return state;
    },
    "project.version_restore": p => {
      const path = p.path ?? context.state().projectPath;
      const version = (history.get(path) ?? []).find(v => v.row.id === p.id);
      if (!version) throw new Error("Project version not found");
      choose(p);
      const state = activate(version.state, path);
      store(state, true);
      return state;
    },
    "project.collect": p => relink(path => !path.startsWith("Assets/") && (!p.paths || p.paths.includes(path))
      ? "Assets/" + path.split("/").at(-1) : path),
    "project.relink": p => relink(path => path === p.from ? p.to : path),
    "project.relink_search": () => ({ changed: 0, media: media() }),
    "project.archive_export": p => {
      archives.set(p.path, copy(context.state()));
      return { path: p.path, files: 3 + (p.includeMedia ? media().length : 0), bytes: JSON.stringify(context.state()).length };
    },
    "project.archive_import": p => {
      const original = archives.get(p.zip);
      if (!original) throw new Error("Archive file not found");
      const state = copy(original);
      const path = p.location.replace(/\/+$/, "") + "/project.aimusic";
      identify(state, path); store(state, false);
      return { path, files: 3 };
    },
    "track.monitor": p => {
      const track = context.state().tracks.find(t => t.id === p.trackId);
      if (!track) throw new Error("Track not found");
      if (!["in", "auto", "off"].includes(p.mode)) throw new Error("Monitor mode must be in, auto or off");
      track.monitor = p.mode;
      return { mode: p.mode };
    },
  };
  return { read, write };
}
