// Custom keyboard shortcuts. The app's shortcut handler keeps its built-in keys; this layer translates
// a user's key into the command's built-in key before the handler sees it (and blocks a built-in key
// that was moved to another command). Bindings live in localStorage and can be exported / imported.

export type Command = { id: string; label: string; group: string; key: string };

export const COMMANDS: Command[] = [
  { id: "play", group: "播放", label: "播放 / 暂停", key: "Space" },
  { id: "record", group: "播放", label: "录音", key: "R" },
  { id: "midiRecall", group: "播放", label: "MIDI 回溯录音", key: "Shift+R" },
  { id: "home", group: "播放", label: "回到开头", key: "Home" },
  { id: "loop", group: "播放", label: "循环开关", key: "L" },
  { id: "metronome", group: "播放", label: "节拍器开关", key: "C" },
  { id: "prevMarker", group: "播放", label: "上一个标记", key: "[" },
  { id: "nextMarker", group: "播放", label: "下一个标记", key: "]" },
  { id: "toolPointer", group: "工具", label: "选择工具", key: "1" },
  { id: "toolDraw", group: "工具", label: "画笔工具", key: "2" },
  { id: "toolSplit", group: "工具", label: "剪刀工具", key: "3" },
  { id: "toolErase", group: "工具", label: "橡皮工具", key: "4" },
  { id: "toolMute", group: "工具", label: "静音工具", key: "5" },
  { id: "toolRange", group: "工具", label: "范围工具", key: "6" },
  { id: "undo", group: "编辑", label: "撤销", key: "Ctrl+Z" },
  { id: "redo", group: "编辑", label: "重做", key: "Ctrl+Y" },
  { id: "duplicate", group: "编辑", label: "复制所选片段", key: "Ctrl+D" },
  { id: "copy", group: "编辑", label: "复制所选音符或片段", key: "Ctrl+C" },
  { id: "cut", group: "编辑", label: "剪切所选音符或片段", key: "Ctrl+X" },
  { id: "paste", group: "编辑", label: "粘贴到播放头（没有 MIDI 片段时自动新建）", key: "Ctrl+V" },
  { id: "delete", group: "编辑", label: "删除所选片段", key: "Delete" },
  { id: "split", group: "编辑", label: "在播放头处拆分", key: "S" },
  { id: "selectAll", group: "编辑", label: "全选片段", key: "Ctrl+A" },
  { id: "muteTrack", group: "编辑", label: "当前轨道静音", key: "M" },
  { id: "crossfade", group: "编辑", label: "交叉淡变", key: "X" },
  { id: "automation", group: "编辑", label: "显示自动化", key: "A" },
  { id: "addMarker", group: "编辑", label: "添加标记", key: "Ctrl+M" },
  { id: "midiMapping", group: "编辑", label: "MIDI 映射模式", key: "Ctrl+Shift+M" },
  { id: "mixer", group: "视图", label: "混音台", key: "F3" },
  { id: "devices", group: "视图", label: "设备", key: "F4" },
  { id: "samples", group: "视图", label: "采样库", key: "F5" },
  { id: "inspector", group: "视图", label: "检查器", key: "F6" },
  { id: "editor", group: "视图", label: "钢琴卷帘", key: "F7" },
  { id: "instrument", group: "视图", label: "打开当前音源窗口", key: "F8" },
  { id: "steps", group: "视图", label: "步进编辑", key: "F9" },
  { id: "scenes", group: "视图", label: "场景网格", key: "F10" },
  { id: "harmony", group: "视图", label: "和弦轨与调号", key: "F11" },
  { id: "help", group: "视图", label: "快捷键帮助", key: "F1" },
  { id: "dockMax", group: "视图", label: "底部编辑器全屏", key: "Ctrl+Shift+F" },
  { id: "zoomOutH", group: "视图", label: "水平缩小", key: "G" },
  { id: "zoomInH", group: "视图", label: "水平放大", key: "H" },
  { id: "zoomOutV", group: "视图", label: "垂直缩小", key: "Shift+G" },
  { id: "zoomInV", group: "视图", label: "垂直放大", key: "Shift+H" },
  { id: "zoomFit", group: "视图", label: "缩放到所选 / 全部", key: "Z" },
  { id: "hub", group: "文件", label: "工程中心", key: "Ctrl+Shift+O" },
  { id: "newProject", group: "文件", label: "新建工程", key: "Ctrl+N" },
  { id: "open", group: "文件", label: "打开工程", key: "Ctrl+O" },
  { id: "save", group: "文件", label: "保存", key: "Ctrl+S" },
  { id: "importAudio", group: "文件", label: "导入音频", key: "Ctrl+I" },
  { id: "exportMix", group: "文件", label: "导出混音", key: "Ctrl+E" },
  { id: "exportStems", group: "文件", label: "分轨导出", key: "Ctrl+Shift+E" },
  { id: "newInstrument", group: "文件", label: "新建乐器轨", key: "Ctrl+T" },
  { id: "newAudio", group: "文件", label: "新建音频轨", key: "Ctrl+Shift+T" },
];

export type Bindings = Record<string, string>;
const STORE = "afm.keymap";
let cache: Bindings | null = null;
const listeners = new Set<() => void>();

export function loadBindings(): Bindings {
  if (cache) return cache;
  try { cache = JSON.parse(localStorage.getItem(STORE) ?? "{}") as Bindings; } catch { cache = {}; }
  return cache!;
}
export function saveBindings(next: Bindings) {
  const clean: Bindings = {};
  for (const c of COMMANDS) if (next[c.id] !== undefined && next[c.id] !== c.key) clean[c.id] = next[c.id];
  cache = clean;
  try { localStorage.setItem(STORE, JSON.stringify(clean)); } catch { /* storage blocked */ }
  for (const fn of listeners) fn();
}
export function onBindingsChange(fn: () => void) { listeners.add(fn); return () => { listeners.delete(fn); }; }

/** The key a command answers to now ("" = no key). */
export function effectiveKey(c: Command, b: Bindings = loadBindings()): string {
  return b[c.id] ?? c.key;
}

const MODIFIERS = new Set(["Control", "Shift", "Alt", "Meta", "AltGraph", "CapsLock"]);
const NAMES: Record<string, string> = { " ": "Space", ArrowUp: "↑", ArrowDown: "↓", ArrowLeft: "←", ArrowRight: "→", Esc: "Escape", Del: "Delete" };

/** "Ctrl+Shift+O", "Space", "F5", "[" … from a keyboard event; "" for a lone modifier. */
export function chordOf(e: Pick<KeyboardEvent, "key" | "ctrlKey" | "metaKey" | "altKey" | "shiftKey">): string {
  if (MODIFIERS.has(e.key)) return "";
  let key = NAMES[e.key] ?? e.key;
  if (key.length === 1) key = key.toUpperCase();
  return (e.ctrlKey || e.metaKey ? "Ctrl+" : "") + (e.altKey ? "Alt+" : "") + (e.shiftKey ? "Shift+" : "") + key;
}

/** Normalises user text like "ctrl + shift + o" into the canonical chord. */
export function normaliseChord(text: string): string {
  const parts = text.split("+").map(p => p.trim()).filter(Boolean);
  if (!parts.length) return "";
  const key = parts.pop()!;
  const mods = new Set(parts.map(p => p.toLowerCase()));
  const k = key.length === 1 ? key.toUpperCase() : key[0].toUpperCase() + key.slice(1);
  return (mods.has("ctrl") || mods.has("cmd") ? "Ctrl+" : "") + (mods.has("alt") ? "Alt+" : "") + (mods.has("shift") ? "Shift+" : "") + k;
}

type KeyLike = Pick<KeyboardEvent, "key" | "code" | "ctrlKey" | "metaKey" | "altKey" | "shiftKey" | "repeat" | "target" | "defaultPrevented"> & { preventDefault(): void };

/** A key event as if the given chord had been pressed (for the built-in handler). */
export function eventFor(chord: string, raw: KeyLike): KeyLike {
  const parts = chord.split("+");
  const name = parts.pop() ?? "";
  const back: Record<string, string> = { Space: " ", "↑": "ArrowUp", "↓": "ArrowDown", "←": "ArrowLeft", "→": "ArrowRight" };
  const key = back[name] ?? (name.length === 1 ? name.toLowerCase() : name);
  return {
    key, code: name === "Space" ? "Space" : "", ctrlKey: parts.includes("Ctrl"), metaKey: false, altKey: parts.includes("Alt"), shiftKey: parts.includes("Shift"),
    repeat: raw.repeat, target: raw.target, get defaultPrevented() { return raw.defaultPrevented; }, preventDefault: () => raw.preventDefault(),
  };
}

/**
 * Translates a key event through the user's bindings: returns the event to hand to the built-in
 * handler, or null when the key was taken away from its built-in command and nothing uses it now.
 */
export function applyKeymap<E extends KeyLike>(raw: E, b: Bindings = loadBindings()): E | KeyLike | null {
  if (!Object.keys(b).length) return raw;
  const chord = chordOf(raw);
  if (!chord) return raw;
  const owner = COMMANDS.find(c => effectiveKey(c, b) === chord);
  if (owner) return owner.key === chord ? raw : eventFor(owner.key, raw);
  if (COMMANDS.some(c => c.key === chord)) return null;
  return raw;
}

/** Commands other than `id` that already use `chord`. */
export function conflicts(id: string, chord: string, b: Bindings = loadBindings()): Command[] {
  return chord ? COMMANDS.filter(c => c.id !== id && effectiveKey(c, b) === chord) : [];
}

export function exportBindings(b: Bindings = loadBindings()) {
  return JSON.stringify({ format: "afm-keymap", version: 1, bindings: b }, null, 2);
}
export function parseBindings(text: string): Bindings {
  const data = JSON.parse(text) as { format?: string; bindings?: Record<string, unknown> };
  if (data.format !== "afm-keymap" || !data.bindings || typeof data.bindings !== "object") throw new Error("不是快捷键文件");
  const out: Bindings = {};
  for (const [id, v] of Object.entries(data.bindings)) if (COMMANDS.some(c => c.id === id) && typeof v === "string") out[id] = v ? normaliseChord(v) : "";
  return out;
}
