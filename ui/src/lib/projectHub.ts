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
