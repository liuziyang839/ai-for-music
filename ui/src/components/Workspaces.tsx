// Workspaces (Cubase "Workspaces", Logic "Screensets"): named window layouts — which panels are open,
// which dock page, sizes and track height — switched from the top bar or with Alt+1…9.
import { useEffect } from "react";
import { useStore, type DockTab } from "../store";
import { saveSizes, type PanelSizes } from "../lib/layout";
import * as I from "./Icons";
import { openMenu, type MenuItem } from "./Menu";
import { askText } from "./ProjectHub";
import { useBrowserPage } from "./SampleLibrary";

export type Layout = {
  browserOpen: boolean; inspectorOpen: boolean; dockOpen: boolean; dock: DockTab; dockMax: boolean;
  dockHeight?: number; panelSizes?: PanelSizes; trackHeight?: number; browserPage?: "plugins" | "samples";
};
type Saved = { id: string; name: string; layout: Layout };
const KEY = "afm.workspaces.v1";

export const BUILTIN: Saved[] = [
  { id: "arrange", name: "编曲", layout: { browserOpen: true, inspectorOpen: true, dockOpen: true, dock: "editor", dockMax: false, browserPage: "plugins" } },
  { id: "mix", name: "混音", layout: { browserOpen: false, inspectorOpen: true, dockOpen: true, dock: "mixer", dockMax: true } },
  { id: "record", name: "录音", layout: { browserOpen: false, inspectorOpen: true, dockOpen: false, dock: "takes", dockMax: false } },
  { id: "compose", name: "作曲", layout: { browserOpen: false, inspectorOpen: false, dockOpen: true, dock: "chordpads", dockMax: false } },
  { id: "beat", name: "节拍", layout: { browserOpen: true, inspectorOpen: false, dockOpen: true, dock: "drums", dockMax: false, browserPage: "samples" } },
];

function loadMine(): Saved[] {
  try { const v = JSON.parse(localStorage.getItem(KEY) ?? "[]"); return Array.isArray(v) ? v : []; } catch { return []; }
}
function saveMine(list: Saved[]) { try { localStorage.setItem(KEY, JSON.stringify(list)); } catch { /* convenience only */ } }

export function captureLayout(): Layout {
  const s = useStore.getState();
  return { browserOpen: s.browserOpen, inspectorOpen: s.inspectorOpen, dockOpen: s.dockOpen, dock: s.dock, dockMax: s.dockMax,
    dockHeight: s.dockHeight, panelSizes: s.panelSizes, trackHeight: s.trackHeight, browserPage: useBrowserPage.getState().page };
}

export function applyLayout(l: Layout, name?: string) {
  const s = useStore.getState();
  const sizes = l.panelSizes ? { ...s.panelSizes, ...l.panelSizes, dock: { ...s.panelSizes.dock, ...l.panelSizes.dock } } : s.panelSizes;
  s.set({ browserOpen: l.browserOpen, inspectorOpen: l.inspectorOpen, dockOpen: l.dockOpen, dock: l.dock, dockMax: l.dockOpen && l.dockMax,
    presetsOpen: false, panelSizes: sizes, ...(l.dockHeight ? { dockHeight: l.dockHeight } : {}), ...(l.trackHeight ? { trackHeight: l.trackHeight } : {}) });
  if (l.panelSizes) saveSizes(sizes);
  if (l.browserPage) useBrowserPage.setState({ page: l.browserPage });
  if (name) s.toast(`工作区：${name}`);
}

const all = () => [...BUILTIN, ...loadMine()];

async function saveCurrent() {
  const name = await askText({ title: "保存工作区", label: "名称", value: `我的布局 ${loadMine().length + 1}`, ok: "保存", hint: "记住哪些面板打开、底部显示哪一页、面板大小和轨道高度。" });
  if (!name?.trim()) return;
  const mine = loadMine();
  const existing = mine.find((w) => w.name === name.trim());
  const entry = { id: existing?.id ?? `w${Date.now().toString(36)}`, name: name.trim(), layout: captureLayout() };
  saveMine(existing ? mine.map((w) => (w.id === entry.id ? entry : w)) : [...mine, entry]);
  useStore.getState().toast(`已保存工作区「${entry.name}」`);
}

export function workspaceMenu(): MenuItem[] {
  const mine = loadMine();
  return [
    { header: "工作区" },
    ...all().map((w, i) => ({ label: w.name, kbd: i < 9 ? `Alt+${i + 1}` : undefined, action: () => applyLayout(w.layout, w.name) })),
    { sep: true },
    { label: "把当前布局存为工作区…", action: () => void saveCurrent() },
    ...(mine.length ? [{ sep: true } as MenuItem, { header: "删除我的工作区" } as MenuItem,
      ...mine.map((w) => ({ label: w.name, danger: true, action: () => { saveMine(loadMine().filter((x) => x.id !== w.id)); useStore.getState().toast(`已删除工作区「${w.name}」`); } }))] : []),
  ];
}

/** Top-bar button and Alt+1…9. */
export function WorkspaceButton() {
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if (!e.altKey || e.ctrlKey || e.metaKey || e.shiftKey) return;
      const t = e.target as HTMLElement | null;
      if (t?.matches?.("input, textarea, select, [contenteditable=true]")) return;
      const n = /^Digit([1-9])$/.exec(e.code);
      if (!n) return;
      const w = all()[Number(n[1]) - 1];
      if (!w) return;
      e.preventDefault();
      applyLayout(w.layout, w.name);
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, []);
  return <button className="btn icon" title="工作区：切换或保存面板布局 (Alt+1…9)" onClick={(e) => {
    const r = (e.currentTarget as HTMLElement).getBoundingClientRect();
    openMenu({ clientX: r.right - 220, clientY: r.bottom + 2 }, workspaceMenu());
  }}><I.Layers size={15} /></button>;
}
