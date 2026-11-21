// Pure helpers for the project hub (cards, covers, labels). Kept free of React so tests can import them.
import type { ProjectCard, ProjectMetadata, ProjectTemplate } from "../bridge/types";

export const NOTE_NAMES = ["C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"];
export const MODE_LABELS: Record<string, string> = {
  major: "大调", minor: "小调", dorian: "多利亚", phrygian: "弗里几亚", lydian: "利底亚", mixolydian: "混合利底亚",
  locrian: "洛克里亚", harmonic: "和声小调", melodic: "旋律小调", pentaMajor: "大调五声", pentaMinor: "小调五声", blues: "布鲁斯",
};

export function keyLabel(key: { root: number; mode: string } | null | undefined): string {
  if (!key || key.mode === "off" || !(key.mode in MODE_LABELS)) return "";
  return `${NOTE_NAMES[((key.root % 12) + 12) % 12]} ${MODE_LABELS[key.mode]}`;
}

export function durationLabel(seconds: number): string {
  if (!Number.isFinite(seconds) || seconds <= 0) return "0:00";
  const s = Math.round(seconds);
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), r = s % 60;
  return h ? `${h}:${String(m).padStart(2, "0")}:${String(r).padStart(2, "0")}` : `${m}:${String(r).padStart(2, "0")}`;
}

export function bytesLabel(bytes: number | null | undefined): string {
  if (bytes == null || !Number.isFinite(bytes)) return "—";
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 ** 2) return `${(bytes / 1024).toFixed(bytes < 10 * 1024 ? 1 : 0)} KB`;
  if (bytes < 1024 ** 3) return `${(bytes / 1024 ** 2).toFixed(bytes < 10 * 1024 ** 2 ? 1 : 0)} MB`;
  return `${(bytes / 1024 ** 3).toFixed(1)} GB`;
}

/** "刚刚", "5 分钟前", "昨天 14:20", "3 天前", "2026-10-02". */
export function relativeTime(ms: number, now = Date.now()): string {
  if (!ms) return "";
  const d = new Date(ms), n = new Date(now);
  const diff = now - ms;
  const hm = `${String(d.getHours()).padStart(2, "0")}:${String(d.getMinutes()).padStart(2, "0")}`;
  if (diff < 60_000 && diff > -60_000) return "刚刚";
  if (diff < 3_600_000 && diff > 0) return `${Math.floor(diff / 60_000)} 分钟前`;
  const day = (x: Date) => new Date(x.getFullYear(), x.getMonth(), x.getDate()).getTime();
  const days = Math.round((day(n) - day(d)) / 86_400_000);
  if (days === 0) return `今天 ${hm}`;
  if (days === 1) return `昨天 ${hm}`;
  if (days > 1 && days < 7) return `${days} 天前`;
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, "0")}-${String(d.getDate()).padStart(2, "0")}`;
}

export function dateTimeLabel(ms: number): string {
  const d = new Date(ms);
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, "0")}-${String(d.getDate()).padStart(2, "0")} `
    + `${String(d.getHours()).padStart(2, "0")}:${String(d.getMinutes()).padStart(2, "0")}`;
}

/** One line of facts under a card title: "120 BPM · C 大调 · 4/4 · 3:24 · 8 轨". */
export function metaLine(m: ProjectMetadata | null): string[] {
  if (!m) return [];
  const parts = [`${Math.round(m.bpm * 100) / 100} BPM`];
  const key = keyLabel(m.key);
  if (key) parts.push(key);
  if (m.timeSig) parts.push(`${m.timeSig.numerator}/${m.timeSig.denominator}`);
  parts.push(durationLabel(m.lengthSeconds));
  parts.push(`${m.trackCount} 轨`);
  return parts;
}

export type CoverBar = { x: number; y: number; w: number; h: number; colour: string };

/**
 * Lays out the cover thumbnail: one lane per track (merged when there are more lanes than fit),
 * clips as bars along the project length. Coordinates are in a w×h box.
 */
export function coverBars(cover: ProjectMetadata["cover"] | undefined, lengthSeconds: number, w: number, h: number, fallback: string, maxLanes = 14): CoverBar[] {
  const tracks = (cover ?? []).filter(t => t.clips.length);
  if (!tracks.length) return [];
  const end = Math.max(lengthSeconds || 0, ...tracks.flatMap(t => t.clips.map(c => c.endSeconds)), 1);
  const lanes = Math.min(tracks.length, maxLanes);
  const padX = w * 0.05, padY = h * 0.12;
  const laneH = (h - padY * 2) / lanes;
  const barH = Math.max(1, laneH * (lanes > 8 ? 0.72 : 0.62));
  const out: CoverBar[] = [];
  tracks.forEach((t, i) => {
    const lane = Math.min(lanes - 1, Math.floor(i * lanes / tracks.length));
    const y = padY + lane * laneH + (laneH - barH) / 2;
    for (const c of t.clips) {
      const x0 = padX + (Math.max(0, c.startSeconds) / end) * (w - padX * 2);
      const x1 = padX + (Math.min(end, Math.max(c.startSeconds, c.endSeconds)) / end) * (w - padX * 2);
      out.push({ x: x0, y, w: Math.max(1.2, x1 - x0 - 0.6), h: barH, colour: t.colour || fallback });
    }
  });
  return out;
}

/** Stable hue for placeholder covers. */
export function nameHue(name: string): number {
  let h = 0;
  for (const ch of name) h = (h * 31 + ch.codePointAt(0)!) % 360;
  return h;
}

export const TEMPLATE_INFO: Record<string, { name: string; category: string; tip: string; tracks: string[] }> = {
  blank: { name: "空白", category: "通用", tip: "什么都没有，从零开始", tracks: [] },
  arrangement: { name: "编曲", category: "作曲", tip: "钢琴、贝斯、鼓和一条和弦轨", tracks: ["钢琴", "贝斯", "鼓", "和弦"] },
  beat: { name: "Beat 制作", category: "作曲", tip: "鼓机、808 和采样器", tracks: ["鼓机", "808", "采样器"] },
  vocals: { name: "人声录音", category: "录音", tip: "两条录音轨，耳返和节拍器已开好", tracks: ["主唱", "和声"] },
  mix: { name: "混音与母带", category: "混音", tip: "乐器与人声编组，母带链已就位", tracks: ["乐器编组", "人声编组"] },
};
const CATEGORY_LABELS: Record<string, string> = { General: "通用", Composition: "作曲", Recording: "录音", Mixing: "混音" };

export function templateLabel(t: ProjectTemplate): { name: string; category: string; tip: string; tracks: string[] } {
  const info = t.builtin ? TEMPLATE_INFO[t.id] : undefined;
  return info ?? { name: t.name, category: CATEGORY_LABELS[t.category] ?? (t.category || "我的模板"), tip: "我的模板", tracks: [] };
}

export function allTags(cards: ProjectCard[]): string[] {
  return [...new Set(cards.flatMap(c => c.tags))].sort((a, b) => a.localeCompare(b, "zh"));
}

/** Joins a parent folder and a child name with the separator the parent already uses. */
export function joinPath(parent: string, name: string): string {
  const sep = parent.includes("\\") && !parent.includes("/") ? "\\" : "/";
  return parent.replace(/[\\/]+$/, "") + sep + name;
}

export function parentFolder(path: string): string {
  const i = Math.max(path.lastIndexOf("/"), path.lastIndexOf("\\"));
  return i > 0 ? path.slice(0, i) : path;
}

/** The project folder for a manifest path ("…/Song/project.aimusic" → "…/Song"). */
export function projectFolder(manifest: string): string {
  return /\.aimusic$/i.test(manifest) ? parentFolder(manifest) : manifest;
}

export function baseName(path: string): string {
  return path.split(/[\\/]/).filter(Boolean).at(-1) ?? path;
}

/** Characters Windows won't accept in a folder name. Returns an error string, or "" when fine. */
export function nameProblem(name: string): string {
  const n = name.trim();
  if (!n) return "";
  if (/[\\/:*?"<>|]/.test(n)) return "名称不能包含 \\ / : * ? \" < > |";
  if (n.endsWith(".") || n === "." || n === "..") return "名称不能以点结尾";
  if (n.length > 120) return "名称太长";
  return "";
}

// ---------- template recipes ----------
// Extra starting points built on the host's blank template: the hub creates the project, then adds
// these tracks and instruments, and saves once. Built-in host templates stay as they are.

export type RecipeTrack = { name: string; kind: "instrument" | "audio"; instrument?: "synth" | "afm_drum_machine" | "afm_sampler" | null; color: string };
export type Recipe = {
  id: string; name: string; category: string; tip: string; art: string;
  bpm: number; key?: { root: number; mode: string }; timeSig?: [number, number]; tracks: RecipeTrack[];
};
const C = { red: "#e5484d", orange: "#f0864a", amber: "#e3b842", green: "#46a758", teal: "#3fc2a2", cyan: "#3ea7d6", blue: "#4d8dff", indigo: "#6e6ade", violet: "#a36bf2", pink: "#e25f8f", gray: "#8b8d98" };
const inst = (name: string, color: string, instrument: RecipeTrack["instrument"] = "synth"): RecipeTrack => ({ name, kind: "instrument", instrument, color });
const audio = (name: string, color: string): RecipeTrack => ({ name, kind: "audio", color });
const drums = (name = "鼓") => inst(name, C.orange, "afm_drum_machine");

export const RECIPES: Recipe[] = [
  { id: "r:pop", name: "流行歌曲", category: "作曲", art: "pop", tip: "钢琴、贝斯、鼓、弦乐铺底和人声", bpm: 100, key: { root: 0, mode: "major" },
    tracks: [inst("钢琴", C.blue), inst("贝斯", C.indigo), drums(), inst("弦乐 Pad", C.teal), audio("主唱", C.pink), audio("和声", C.violet)] },
  { id: "r:ballad", name: "华语抒情", category: "作曲", art: "ballad", tip: "慢速钢琴主导，弦乐和人声", bpm: 72, key: { root: 3, mode: "major" },
    tracks: [inst("钢琴", C.blue), inst("弦乐", C.teal), inst("贝斯", C.indigo), drums(), audio("主唱", C.pink)] },
  { id: "r:lofi", name: "Lo-fi Hip Hop", category: "节拍", art: "lofi", tip: "电钢、贝斯、鼓机、采样切片", bpm: 82, key: { root: 9, mode: "minor" },
    tracks: [inst("电钢 Keys", C.amber), inst("贝斯", C.indigo), drums("鼓机"), inst("采样切片", C.green, "afm_sampler"), audio("黑胶底噪", C.gray)] },
  { id: "r:trap", name: "Trap", category: "节拍", art: "trap", tip: "808、鼓机、旋律和铺底", bpm: 140, key: { root: 5, mode: "minor" },
    tracks: [inst("808", C.red, "afm_sampler"), drums("鼓机"), inst("旋律", C.violet), inst("Pad", C.teal), audio("人声", C.pink)] },
  { id: "r:edm", name: "EDM / House", category: "电子", art: "edm", tip: "四拍底鼓、贝斯、Lead、Pluck、Pad", bpm: 126, key: { root: 9, mode: "minor" },
    tracks: [drums("鼓"), inst("贝斯", C.indigo), inst("Lead", C.cyan), inst("Pluck", C.green), inst("Pad", C.teal), audio("FX", C.gray)] },
  { id: "r:rock", name: "摇滚乐队", category: "乐队", art: "rock", tip: "两把电吉他、贝斯、鼓和主唱", bpm: 120, key: { root: 4, mode: "minor" },
    tracks: [audio("吉他 L", C.red), audio("吉他 R", C.orange), audio("贝斯", C.indigo), drums(), audio("主唱", C.pink)] },
  { id: "r:jazz", name: "爵士三重奏", category: "乐队", art: "jazz", tip: "钢琴、低音提琴、鼓刷", bpm: 132, key: { root: 10, mode: "major" },
    tracks: [inst("钢琴", C.blue), inst("低音提琴", C.indigo), drums("鼓刷")] },
  { id: "r:rnb", name: "R&B / Neo Soul", category: "作曲", art: "rnb", tip: "Rhodes、贝斯、鼓、铺底和多层人声", bpm: 88, key: { root: 3, mode: "major" },
    tracks: [inst("Rhodes", C.amber), inst("贝斯", C.indigo), drums(), inst("Pad", C.teal), audio("主唱", C.pink), audio("和声", C.violet)] },
  { id: "r:film", name: "影视配乐", category: "配乐", art: "film", tip: "弦乐、铜管、木管、打击乐、钢琴", bpm: 90, key: { root: 2, mode: "minor" },
    tracks: [inst("弦乐", C.teal), inst("铜管", C.amber), inst("木管", C.green), drums("打击乐"), inst("钢琴", C.blue), inst("氛围 Pad", C.violet)] },
  { id: "r:piano", name: "钢琴独奏", category: "作曲", art: "piano", tip: "一条钢琴轨，适合即兴和练习", bpm: 72, key: { root: 0, mode: "major" },
    tracks: [inst("钢琴", C.blue)] },
  { id: "r:songwriter", name: "弹唱小样", category: "录音", art: "songwriter", tip: "木吉他和人声，录完就能听", bpm: 96, key: { root: 7, mode: "major" },
    tracks: [audio("木吉他", C.amber), audio("人声", C.pink), drums("节奏")] },
  { id: "r:podcast", name: "播客 / 有声书", category: "录音", art: "podcast", tip: "主持、嘉宾两条人声和背景音乐", bpm: 120,
    tracks: [audio("主持", C.blue), audio("嘉宾", C.green), audio("背景音乐", C.gray)] },
  { id: "r:bossa", name: "波萨诺瓦", category: "乐队", art: "bossa", tip: "尼龙吉他、贝斯、轻打击", bpm: 128, key: { root: 2, mode: "major" },
    tracks: [inst("尼龙吉他", C.amber), inst("贝斯", C.indigo), drums("轻打击"), audio("人声", C.pink)] },
];
export const RECIPE_CATEGORIES = ["作曲", "节拍", "电子", "乐队", "配乐", "录音"];
export const recipeOf = (id: string) => RECIPES.find(r => r.id === id);
