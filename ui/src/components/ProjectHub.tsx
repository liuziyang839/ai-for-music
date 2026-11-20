// Project hub: a full-window start page. Layout borrows from Logic's project chooser and Finder
// (sidebar, toolbar, grid/list), Bitwig's dashboard (big cards), Studio One (covers), Cubase
// (template categories), Reaper (startup choice, backups) and Ableton (collect and save).
// Also hosts the project-lifecycle dialogs: unsaved changes, save-new, versions, media, templates.
import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import { create } from "zustand";
import type { ProjectCard, ProjectList, ProjectMedia, ProjectTemplate, ProjectTrashEntry, ProjectVersion, QuitRequested, StartupAction, UnsavedChoice } from "../bridge/types";
import { backend, cmd, refreshSession, translateError, useStore } from "../store";
import {
  allTags, baseName, bytesLabel, coverBars, dateTimeLabel, durationLabel, joinPath, keyLabel, metaLine, MODE_LABELS, nameHue, nameProblem,
  NOTE_NAMES, parentFolder, projectFolder, RECIPE_CATEGORIES, RECIPES, recipeOf, relativeTime, templateLabel, TEMPLATE_INFO, type Recipe,
} from "../lib/projectHub";
import * as I from "./Icons";
import { openMenu, type MenuItem } from "./Menu";
import { Select } from "./Select";
import "./project-hub.css";

type Section = "home" | "recent" | "all" | "templates" | "trash";
type Sort = "recent" | "modified" | "name" | "bpm";
type View = "grid" | "list";

interface HubState {
  open: boolean;
  section: Section;
  /** Right-side "new project" inspector; holds the preselected template id. */
  creating: string | null;
  /** Bumped after any change so lists reload. */
  version: number;
}
export const useHub = create<HubState>(() => ({ open: false, section: "home", creating: null, version: 0 }));
export const openHub = (section: Section = "home") => useHub.setState({ open: true, section });
export const closeHub = () => useHub.setState({ open: false, creating: null });
export const openNewProject = (template = "blank") => useHub.setState({ open: true, creating: template });
const reloadHub = () => useHub.setState(s => ({ version: s.version + 1 }));
const toast = (text: string, kind?: "error" | "info") => useStore.getState().toast(text, kind);
const pref = {
  get<T>(k: string, d: T): T { try { const v = localStorage.getItem(k); return v ? JSON.parse(v) as T : d; } catch { return d; } },
  set(k: string, v: unknown) { try { localStorage.setItem(k, JSON.stringify(v)); } catch { /* storage blocked */ } },
};

// ---------- requests ----------

async function request<T>(method: string, params: Record<string, unknown> = {}): Promise<T | undefined> {
  const r = await backend.request<T>(method, params);
  if (!r.ok) { toast(translateError(r.error ?? "未知错误"), "error"); return undefined; }
  return r.result;
}

/**
 * Runs a command that may leave the current project (open, create, close, restore…). When the host
 * answers `unsaved_changes`, asks "保存 / 不保存 / 取消" and retries with the choice.
 */
export async function projectAction<T = unknown>(method: string, params: Record<string, unknown> = {}, verb = "切换工程"): Promise<T | undefined> {
  let r = await backend.request<T>(method, params);
  if (!r.ok && r.errorCode === "unsaved_changes") {
    const choice = await askUnsaved(r.projectName ?? useStore.getState().session?.projectName ?? "", verb);
    if (!choice) return undefined;
    r = await backend.request<T>(method, { ...params, unsaved: choice });
  }
  if (!r.ok) { toast(translateError(r.error ?? "未知错误"), "error"); return undefined; }
  await refreshSession();
  reloadHub();
  return r.result ?? (true as T);
}

export async function openProjectPath(path: string) {
  const ok = await projectAction("project.open", { path }, "打开另一个工程");
  if (ok) { closeHub(); toast(`已打开 ${baseName(projectFolder(path))}`); }
  else reloadHub();
  return !!ok;
}

export async function browseAndOpenProject() {
  const path = await backend.dialog("open_project", "打开工程");
  if (path) await openProjectPath(path);
}

/** Ctrl+S: a scratch session asks where to save first (name + location), like Logic's first save. */
export async function saveProject() {
  const s = useStore.getState().session;
  if (s?.project?.scratch) { openSaveNew(); return; }
  const r = await request("project.save");
  if (r) { toast("工程已保存"); await refreshSession(); }
}

async function libraryRoot(): Promise<string> {
  const list = await request<ProjectList>("projects.list", { scope: "recent" });
  return list?.folders[0] ?? "";
}

/** Adds a recipe's tracks and instruments to the freshly created project, then saves once. */
async function applyRecipe(recipe: Recipe) {
  for (const t of recipe.tracks) {
    const r = await cmd<{ trackId: string }>("track.add", { name: t.name, kind: t.kind, color: t.color,
      ...(t.kind === "instrument" ? { instrument: t.instrument === "synth" } : {}) });
    if (!r) return false;
    if (t.kind === "instrument" && t.instrument && t.instrument !== "synth") await cmd("plugin.builtin", { trackId: r.trackId, type: t.instrument });
  }
  await cmd("project.save");
  return true;
}

// ---------- small modal helpers ----------

type Unsaved = { name: string; verb: string; resolve: (c: UnsavedChoice | null) => void } | null;
const useUnsaved = create<{ ask: Unsaved }>(() => ({ ask: null }));
export function askUnsaved(name: string, verb: string): Promise<UnsavedChoice | null> {
  return new Promise(resolve => useUnsaved.setState({ ask: { name, verb, resolve } }));
}

type TextAsk = { title: string; label: string; value: string; ok: string; hint?: string; validate?: (v: string) => string; resolve: (v: string | null) => void } | null;
const useTextAsk = create<{ ask: TextAsk }>(() => ({ ask: null }));
export function askText(o: Omit<NonNullable<TextAsk>, "resolve">): Promise<string | null> {
  return new Promise(resolve => useTextAsk.setState({ ask: { ...o, resolve } }));
}

type ConfirmAsk = { title: string; body: string; ok: string; danger?: boolean; resolve: (v: boolean) => void } | null;
const useConfirm = create<{ ask: ConfirmAsk }>(() => ({ ask: null }));
function askConfirm(o: Omit<NonNullable<ConfirmAsk>, "resolve">): Promise<boolean> {
  return new Promise(resolve => useConfirm.setState({ ask: { ...o, resolve } }));
}

const useSaveNew = create<{ open: boolean }>(() => ({ open: false }));
export const openSaveNew = () => useSaveNew.setState({ open: true });
const useVersions = create<{ path: string | null; name: string }>(() => ({ path: null, name: "" }));
export const openVersions = (path?: string, name?: string) => {
  const s = useStore.getState().session;
  const p = path ?? s?.projectPath ?? "";
  if (!p) { toast("这个草稿还没有保存过，没有历史版本"); return; }
  useVersions.setState({ path: p, name: name ?? baseName(projectFolder(p)) });
};
const useMedia = create<{ open: boolean }>(() => ({ open: false }));
export const openMediaManager = () => useMedia.setState({ open: true });
const useTemplateSave = create<{ open: boolean }>(() => ({ open: false }));
export const openTemplateSave = () => useTemplateSave.setState({ open: true });

export async function exportArchive() {
  const s = useStore.getState().session;
  if (!s || s.project?.scratch) { toast("先保存工程，再导出归档"); return; }
  const path = await backend.dialog("save_archive", "导出带素材的工程归档 (.zip)");
  if (!path) return;
  const zip = /\.zip$/i.test(path) ? path : path + ".zip";
  const r = await request<{ path: string; files: number; bytes: number }>("project.archive_export", { path: zip, includeMedia: true });
  if (r) toast(`已导出归档：${r.files} 个文件，${bytesLabel(r.bytes)}`);
}

export async function importArchive() {
  const zip = await backend.dialog("open_archive", "选择工程归档 (.zip)");
  if (!zip) return;
  const parent = await backend.dialog("choose_folder", "解压到哪个文件夹");
  if (!parent) return;
  const location = joinPath(parent, baseName(zip).replace(/\.zip$/i, ""));
  const r = await request<{ path: string; files: number }>("project.archive_import", { zip, location });
  if (r) { toast(`已导入 ${r.files} 个文件`); await openProjectPath(r.path); }
}

export async function closeProject() {
  const ok = await projectAction("project.close", {}, "关闭工程");
  if (ok) openHub();
}

// ---------- data ----------

function useProjectList(scope: "recent" | "all", query: string, tag: string, sort: Sort) {
  const version = useHub(s => s.version);
  const [data, setData] = useState<ProjectList | null>(null);
  useEffect(() => {
    let live = true;
    const t = setTimeout(async () => {
      const r = await backend.request<ProjectList>("projects.list", { scope, ...(query ? { query } : {}), ...(tag ? { tag } : {}), sort });
      if (live && r.ok && r.result) setData(r.result);
    }, query ? 120 : 0);
    return () => { live = false; clearTimeout(t); };
  }, [scope, query, tag, sort, version]);
  return data;
}

function useTemplates() {
  const version = useHub(s => s.version);
  const [list, setList] = useState<ProjectTemplate[]>([]);
  useEffect(() => {
    let live = true;
    void backend.request<ProjectTemplate[]>("templates.list").then(r => { if (live && r.ok && r.result) setList(r.result); });
    return () => { live = false; };
  }, [version]);
  return list;
}

function useCounts() {
  const version = useHub(s => s.version);
  const [counts, setCounts] = useState<{ recent: number; trash: number }>({ recent: 0, trash: 0 });
  useEffect(() => {
    let live = true;
    void Promise.all([backend.request<ProjectList>("projects.list", { scope: "recent" }), backend.request<ProjectTrashEntry[]>("projects.trash_list")])
      .then(([a, b]) => { if (live) setCounts({ recent: a.ok ? a.result?.projects.length ?? 0 : 0, trash: b.ok ? b.result?.length ?? 0 : 0 }); });
    return () => { live = false; };
  }, [version]);
  return counts;
}

/** Up to three distinct track colours: the cover's palette, used for colour washes. */
function palette(card: Pick<ProjectCard, "name" | "metadata">): string[] {
  const colours = [...new Set((card.metadata?.cover ?? []).filter(t => t.clips.length && t.colour).map(t => t.colour!))];
  if (colours.length) return [colours[0], colours[1] ?? colours[0], colours[2] ?? colours[1] ?? colours[0]];
  const h = nameHue(card.name);
  return [`hsl(${h} 60% 55%)`, `hsl(${(h + 40) % 360} 55% 50%)`, `hsl(${(h + 300) % 360} 50% 50%)`];
}
const washStyle = (p: string[]) => ({ ["--wa" as string]: p[0], ["--wb" as string]: p[1], ["--wc" as string]: p[2] });

// ---------- cover ----------

export function Cover({ card, large }: { card: Pick<ProjectCard, "name" | "metadata" | "status">; large?: boolean }) {
  const w = large ? 320 : 160, h = large ? 150 : 90;
  const bars = useMemo(() => coverBars(card.metadata?.cover, card.metadata?.lengthSeconds ?? 0, w, h, "var(--accent)", large ? 18 : 12),
    [card.metadata, w, h, large]);
  return (
    <div className={"hub-cover" + (card.status !== "ok" ? " dim" : "")} style={washStyle(palette(card))}>
      <svg viewBox={`0 0 ${w} ${h}`} preserveAspectRatio="none" aria-hidden>
        {Array.from({ length: 7 }, (_, i) => <line key={i} x1={(w * (i + 1)) / 8} x2={(w * (i + 1)) / 8} y1={0} y2={h} className="hub-cover-grid" />)}
        {bars.map((b, i) => <rect key={i} x={b.x} y={b.y} width={b.w} height={b.h} rx={Math.min(2.2, b.h / 2.6)} fill={b.colour} className="hub-cover-clip" />)}
      </svg>
      {!bars.length && <span className="hub-cover-initial">{[...card.name.trim()][0]?.toUpperCase() ?? "♪"}</span>}
    </div>
  );
}

// ---------- card ----------

function statusBadge(card: ProjectCard) {
  if (card.status === "missing") return <span className="hub-badge bad" title="找不到工程文件，可能被移动或删除">失联</span>;
  if (card.status === "failed" || card.lastOpenResult === "failed") return <span className="hub-badge bad" title={card.error ?? "上次打开失败"}>打开失败</span>;
  if (card.recoverable) return <span className="hub-badge warn" title="有比上次保存更新的自动保存，打开时可以选择恢复">可恢复</span>;
  return null;
}

function cardMenu(card: ProjectCard, current: boolean): MenuItem[] {
  const missing = card.status === "missing";
  return [
    { label: current ? "返回工程" : "打开", disabled: missing, action: () => current ? closeHub() : void openProjectPath(card.path) },
    { label: "在资源管理器中显示", disabled: missing, action: () => void request("project.reveal", { path: card.path }) },
    { sep: true },
    { label: card.pinned ? "取消置顶" : "置顶", action: () => void request("projects.pin", { path: card.path, pinned: !card.pinned }).then(reloadHub) },
    { label: card.starred ? "取消星标" : "加星标", action: () => void request("projects.star", { path: card.path, starred: !card.starred }).then(reloadHub) },
    { label: "编辑标签…", action: () => void editTags(card) },
    { sep: true },
    { label: "复制为新工程…", disabled: missing, action: () => void duplicate(card) },
    { label: "重命名…", disabled: missing || current, note: current ? "先关闭工程再重命名" : undefined, action: () => void rename(card) },
    { label: "历史版本…", disabled: missing, action: () => openVersions(card.path, card.name) },
    ...(current ? [
      { sep: true } as MenuItem,
      { label: "收集素材并保存…", action: openMediaManager },
      { label: "导出带素材的 zip…", action: () => void exportArchive() },
      { label: "存为模板…", action: openTemplateSave },
    ] : []),
    { sep: true },
    { label: "从列表中移除", note: "不删除文件", action: () => void request("projects.forget", { path: card.path }).then(reloadHub) },
    { label: "移到回收站", danger: true, disabled: missing || current, note: current ? "先关闭工程再删除" : undefined, action: () => void trash(card) },
  ];
}

async function editTags(card: ProjectCard) {
  const v = await askText({ title: "编辑标签", label: "标签（用逗号或空格分隔）", value: card.tags.join(", "), ok: "保存" });
  if (v === null) return;
  const tags = [...new Set(v.split(/[,，\s]+/).map(x => x.trim()).filter(Boolean))];
  if (await request("projects.tag", { path: card.path, tags })) reloadHub();
}
async function duplicate(card: ProjectCard) {
  const name = await askText({ title: "复制为新工程", label: "新工程名称", value: `${card.name} 副本`, ok: "复制", validate: nameProblem,
    hint: "复制上次保存的内容，素材和设置一起带走。" });
  if (!name) return;
  if (await request<{ path: string }>("project.duplicate", { path: card.path, name: name.trim() })) { toast(`已复制为「${name.trim()}」`); reloadHub(); }
}
async function rename(card: ProjectCard) {
  const name = await askText({ title: "重命名工程", label: "新名称", value: card.name, ok: "重命名", validate: nameProblem, hint: "会同时重命名工程文件夹。" });
  if (!name || name.trim() === card.name) return;
  if (await request("project.rename", { path: card.path, name: name.trim() })) reloadHub();
}
async function trash(card: ProjectCard) {
  if (await request("project.trash", { path: card.path })) { toast(`「${card.name}」已移到回收站，可以在回收站恢复`); reloadHub(); }
}

let lastPointer = { clientX: 0, clientY: 0 };
if (typeof window !== "undefined") window.addEventListener("pointerdown", e => { lastPointer = { clientX: e.clientX, clientY: e.clientY }; }, true);

function missingMenu(card: ProjectCard): MenuItem[] {
  return [
    { header: "找不到这个工程" },
    { label: "定位工程文件…", note: "选择移动后的 project.aimusic", action: async () => {
      const path = await backend.dialog("open_project", `定位「${card.name}」`);
      if (path && await openProjectPath(path)) void request("projects.forget", { path: card.path }).then(reloadHub);
    } },
    { label: "在回收站中查找", action: () => openHub("trash") },
    { label: "从列表中移除", action: () => void request("projects.forget", { path: card.path }).then(reloadHub) },
  ];
}

function openCard(card: ProjectCard, current: boolean) {
  if (current) { closeHub(); return; }
  if (card.status === "missing") { openMenu(lastPointer, missingMenu(card)); return; }
  void openProjectPath(card.path);
}

function Flags({ card }: { card: ProjectCard }) {
  return <>
    <button type="button" className={"hub-flag" + (card.pinned ? " on" : "")} title={card.pinned ? "取消置顶" : "置顶"}
      onClick={e => { e.stopPropagation(); void request("projects.pin", { path: card.path, pinned: !card.pinned }).then(reloadHub); }}><PinIcon /></button>
    <button type="button" className={"hub-flag" + (card.starred ? " on star" : "")} title={card.starred ? "取消星标" : "加星标"}
      onClick={e => { e.stopPropagation(); void request("projects.star", { path: card.path, starred: !card.starred }).then(reloadHub); }}><StarIcon filled={card.starred} /></button>
  </>;
}

function ProjectTile({ card, current }: { card: ProjectCard; current: boolean }) {
  const meta = metaLine(card.metadata);
  const missing = card.status === "missing";
  return (
    <div className={"hub-card" + (current ? " current" : "") + (missing ? " missing" : "")} role="button" tabIndex={0}
      title={card.error ? `上次打开失败：${card.error}` : card.path}
      onClick={() => openCard(card, current)} onKeyDown={e => { if (e.key === "Enter") { e.preventDefault(); openCard(card, current); } }}
      onContextMenu={e => openMenu(e, cardMenu(card, current))}>
      <div className="hub-card-cover">
        <Cover card={card} />
        <div className="hub-card-flags">
          <Flags card={card} />
          <button type="button" className="hub-flag" title="更多" onClick={e => { e.stopPropagation(); openMenu(e, cardMenu(card, current)); }}><DotsIcon /></button>
        </div>
        {current && <span className="hub-now">正在编辑</span>}
      </div>
      <div className="hub-card-body">
        <div className="hub-card-title"><span className="hub-card-name">{card.name}</span>{statusBadge(card)}</div>
        <div className="hub-card-meta">{meta.length ? meta.slice(0, 3).join(" · ") : missing ? "找不到工程文件" : "—"}</div>
        <div className="hub-card-foot">
          <span>{card.metadata?.modifiedAt ? relativeTime(card.metadata.modifiedAt) : card.lastOpenedAt ? relativeTime(card.lastOpenedAt) : ""}</span>
          {card.metadata && <span className="hub-card-len">{durationLabel(card.metadata.lengthSeconds)} · {card.metadata.trackCount} 轨</span>}
        </div>
      </div>
    </div>
  );
}

function ProjectRow({ card, current }: { card: ProjectCard; current: boolean }) {
  const m = card.metadata;
  return (
    <div className={"hub-row" + (current ? " current" : "") + (card.status === "missing" ? " missing" : "")} role="row" tabIndex={0}
      onDoubleClick={() => openCard(card, current)} onClick={e => { if (e.detail === 1 && (e.target as HTMLElement).closest(".hub-row-open")) openCard(card, current); }}
      onKeyDown={e => { if (e.key === "Enter") { e.preventDefault(); openCard(card, current); } }}
      onContextMenu={e => openMenu(e, cardMenu(card, current))} title={card.path}>
      <span className="hub-row-cover hub-row-open"><Cover card={card} /></span>
      <span className="hub-row-name hub-row-open"><b>{card.name}</b>{statusBadge(card)}{current && <span className="hub-badge accent">正在编辑</span>}
        {card.tags.length > 0 && <span className="hub-tags">{card.tags.slice(0, 3).map(t => <span key={t} className="hub-tag">{t}</span>)}</span>}</span>
      <span className="hub-row-num">{m ? `${Math.round(m.bpm * 100) / 100}` : "—"}</span>
      <span className="hub-row-key">{m ? keyLabel(m.key) || "—" : "—"}</span>
      <span className="hub-row-num">{m ? durationLabel(m.lengthSeconds) : "—"}</span>
      <span className="hub-row-num">{m ? m.trackCount : "—"}</span>
      <span className="hub-row-date">{m?.modifiedAt ? relativeTime(m.modifiedAt) : card.lastOpenedAt ? relativeTime(card.lastOpenedAt) : "—"}</span>
      <span className="hub-row-flags"><Flags card={card} />
        <button type="button" className="hub-flag" title="更多" onClick={e => { e.stopPropagation(); openMenu(e, cardMenu(card, current)); }}><DotsIcon /></button></span>
    </div>
  );
}

// ---------- icons (hub-only) ----------
const svg = (size: number) => ({ width: size, height: size, viewBox: "0 0 16 16", fill: "none", stroke: "currentColor", strokeWidth: 1.5, strokeLinecap: "round" as const, strokeLinejoin: "round" as const });
const PinIcon = () => <svg {...svg(13)}><path d="M9.5 2.5l4 4-2 1-2.5 2.5-.5 3-6-6 3-.5L8 4z" /><path d="M5.5 10.5 2.5 13.5" /></svg>;
const StarIcon = ({ filled }: { filled?: boolean }) => <svg {...svg(13)} fill={filled ? "currentColor" : "none"} strokeWidth={1.4}><path d="M8 2.2l1.8 3.7 4 .6-2.9 2.8.7 4-3.6-1.9-3.6 1.9.7-4L2.2 6.5l4-.6z" /></svg>;
const DotsIcon = () => <svg width="13" height="13" viewBox="0 0 16 16" fill="currentColor"><circle cx="3.5" cy="8" r="1.3" /><circle cx="8" cy="8" r="1.3" /><circle cx="12.5" cy="8" r="1.3" /></svg>;
const HomeIcon = ({ size = 15 }: { size?: number }) => <svg {...svg(size)}><path d="M2.5 7.5 8 3l5.5 4.5" /><path d="M4 6.5v6.5h3v-3.5h2V13h3V6.5" /></svg>;
const ClockIcon = () => <svg {...svg(15)}><circle cx="8" cy="8" r="5.5" /><path d="M8 5v3.2l2 1.3" /></svg>;
const TemplateIcon = () => <svg {...svg(15)}><rect x="2.5" y="2.5" width="11" height="11" rx="1.5" /><path d="M2.5 6h11M6 6v7.5" /></svg>;
const HistoryIcon = () => <svg {...svg(14)}><path d="M2.8 8a5.2 5.2 0 1 0 1.6-3.8" /><path d="M2.5 2.8v2.6h2.6" /><path d="M8 5.2v3l2 1.2" /></svg>;
const GridIcon = () => <svg {...svg(14)}><rect x="2.5" y="2.5" width="4.5" height="4.5" rx="1" /><rect x="9" y="2.5" width="4.5" height="4.5" rx="1" /><rect x="2.5" y="9" width="4.5" height="4.5" rx="1" /><rect x="9" y="9" width="4.5" height="4.5" rx="1" /></svg>;
const ListIcon = () => <svg {...svg(14)}><path d="M5.5 4h8M5.5 8h8M5.5 12h8" /><circle cx="2.8" cy="4" r=".6" fill="currentColor" /><circle cx="2.8" cy="8" r=".6" fill="currentColor" /><circle cx="2.8" cy="12" r=".6" fill="currentColor" /></svg>;
const ImportIcon = () => <svg {...svg(14)}><path d="M8 2.5V10M5 7l3 3 3-3" /><path d="M3 10.5v2.5h10v-2.5" /></svg>;
export { HomeIcon };

// ---------- hub ----------

const SORTS: { id: Sort; label: string }[] = [
  { id: "recent", label: "最近打开" }, { id: "modified", label: "修改时间" }, { id: "name", label: "名称" }, { id: "bpm", label: "速度" },
];

export function ProjectHub() {
  const open = useHub(s => s.open);
  const section = useHub(s => s.section);
  const creating = useHub(s => s.creating);
  const project = useStore(s => s.session?.project);
  const projectName = useStore(s => s.session?.projectName ?? "");
  const projectPath = useStore(s => s.session?.projectPath ?? "");
  const [query, setQuery] = useState("");
  const [tag, setTag] = useState("");
  const [sort, setSort] = useState<Sort>(() => pref.get("afm.hub.sort", "recent"));
  const [view, setView] = useState<View>(() => pref.get("afm.hub.view", "grid"));
  const search = useRef<HTMLInputElement>(null);

  useEffect(() => {
    if (!open) return;
    const onKey = (e: KeyboardEvent) => {
      if (document.querySelector(".modal-back, .menu, .sel-menu")) return;
      const ctrl = e.ctrlKey || e.metaKey;
      const k = e.key.toLowerCase();
      const go = (fn: () => void) => { e.preventDefault(); e.stopImmediatePropagation(); fn(); };
      if (e.key === "Escape") go(() => { if (useHub.getState().creating) useHub.setState({ creating: null }); else closeHub(); });
      else if (ctrl && k === "n") go(() => openNewProject());
      else if (ctrl && k === "f") go(() => search.current?.focus());
      else if (ctrl && k === "o" && !e.shiftKey) go(() => void browseAndOpenProject());
      else if (ctrl && e.shiftKey && k === "o") go(() => closeHub());
    };
    window.addEventListener("keydown", onKey, true);
    return () => window.removeEventListener("keydown", onKey, true);
  }, [open]);

  if (!open) return null;
  const hasProject = !!project && (!project.scratch || project.dirty);
  const scope = section === "all" ? "all" : "recent";
  const setSortKept = (v: Sort) => { setSort(v); pref.set("afm.hub.sort", v); };
  const setViewKept = (v: View) => { setView(v); pref.set("afm.hub.view", v); };
  const current = project?.scratch ? "" : projectPath;
  return (
    <div className={"hub" + (creating !== null ? " creating" : "")} role="region" aria-label="工程中心">
      <Sidebar section={section} hasProject={hasProject} projectName={project?.scratch ? "未命名草稿" : projectName} dirty={!!project?.dirty} />
      <main className="hub-main">
        {section === "home" ? <HomeSection currentPath={current} />
          : section === "templates" ? <TemplatesSection />
          : section === "trash" ? <TrashSection />
          : <ListSection scope={scope} title={scope === "all" ? "全部工程" : "最近"} query={query} setQuery={setQuery} tag={tag} setTag={setTag}
              sort={sort} setSort={setSortKept} view={view} setView={setViewKept} search={search} currentPath={current} />}
      </main>
      {creating !== null && <NewProjectPanel initialTemplate={creating} />}
    </div>
  );
}

function Sidebar({ section, hasProject, projectName, dirty }: { section: Section; hasProject: boolean; projectName: string; dirty: boolean }) {
  const counts = useCounts();
  const item = (id: Section, label: string, icon: JSX.Element, count?: number) => (
    <button key={id} type="button" className={"hub-nav-item" + (section === id ? " on" : "")} onClick={() => useHub.setState({ section: id })}>
      {icon}<span>{label}</span>{count ? <em>{count}</em> : null}
    </button>
  );
  return (
    <aside className="hub-rail">
      <div className="hub-brand"><div className="mark"><I.Wave size={15} /></div><div><b>AI for Music</b><span>工程中心</span></div></div>
      <button type="button" className="hub-new-btn" onClick={() => openNewProject()}><I.Plus size={14} /><span>新建工程</span><kbd>Ctrl N</kbd></button>
      <div className="hub-nav-label">工程</div>
      <nav className="hub-nav">
        {item("home", "继续", <HomeIcon />)}
        {item("recent", "最近", <ClockIcon />, counts.recent)}
        {item("all", "全部工程", <I.Folder size={15} />)}
      </nav>
      <div className="hub-nav-label">创作</div>
      <nav className="hub-nav">
        {item("templates", "模板", <TemplateIcon />)}
        {item("trash", "回收站", <I.Trash size={15} />, counts.trash)}
      </nav>
      <div className="hub-nav-label">更多</div>
      <nav className="hub-nav">
        <button type="button" className="hub-nav-item" onClick={() => void browseAndOpenProject()}><I.Folder size={15} /><span>打开其他工程…</span></button>
        <button type="button" className="hub-nav-item" onClick={() => void importArchive()}><ImportIcon /><span>导入归档 (.zip)…</span></button>
      </nav>
      <div className="hub-rail-spacer" />
      <StartupChoice />
      {hasProject && (
        <button type="button" className="hub-back" onClick={closeHub} title="回到正在编辑的工程 (Esc)">
          <span className={"hub-dirty" + (dirty ? " on" : "")} />
          <span className="hub-back-text"><small>{dirty ? "有未保存的改动" : "正在编辑"}</small><b>{projectName}</b></span>
          <span className="hub-back-go">返回</span>
        </button>
      )}
    </aside>
  );
}

function StartupChoice() {
  const [action, setAction] = useState<StartupAction | null>(null);
  useEffect(() => { void backend.request<{ action: StartupAction }>("startup.get").then(r => { if (r.ok && r.result) setAction(r.result.action); }); }, []);
  if (!action) return null;
  return (
    <div className="hub-startup">
      <span>启动时</span>
      <Select className="input" aria-label="启动时" value={action} onChange={async e => {
        const r = await request<{ action: StartupAction }>("startup.set", { action: e.target.value as StartupAction });
        if (r) setAction(r.action);
      }}>
        <option value="hub">显示工程中心</option>
        <option value="last">打开上次的工程</option>
        <option value="new">新建空白工程</option>
      </Select>
    </div>
  );
}

function Toolbar({ title, sub, children }: { title: string; sub?: React.ReactNode; children?: React.ReactNode }) {
  return <header className="hub-toolbar">
    <div className="hub-title"><h1>{title}</h1>{sub && <span className="hub-sub">{sub}</span>}</div>
    <div className="hub-toolbar-tools">{children}</div>
  </header>;
}

function Segmented<T extends string>({ value, options, onChange, label }: { value: T; options: { id: T; label: React.ReactNode; title?: string }[]; onChange: (v: T) => void; label: string }) {
  return <div className="hub-seg" role="radiogroup" aria-label={label}>
    {options.map(o => <button key={o.id} type="button" role="radio" aria-checked={value === o.id} title={o.title}
      className={value === o.id ? "on" : ""} onClick={() => onChange(o.id)}>{o.label}</button>)}
  </div>;
}

function HomeSection({ currentPath }: { currentPath: string }) {
  const list = useProjectList("recent", "", "", "recent");
  const templates = useTemplates();
  const cards = list?.projects ?? [];
  const hero = (currentPath && cards.find(c => c.path === currentPath)) || cards.find(c => c.status === "ok") || null;
  const rest = cards.filter(c => c !== hero).slice(0, 8);
  const hour = new Date().getHours();
  const greet = hour < 5 ? "夜深了" : hour < 11 ? "早上好" : hour < 14 ? "中午好" : hour < 18 ? "下午好" : "晚上好";
  const quick = [...templates.filter(t => t.builtin).slice(0, 3).map(t => ({ id: t.id, t })), ...RECIPES.slice(0, 5).map(r => ({ id: r.id, r }))];
  if (!list) return <div className="hub-scroll"><div className="hub-loading">正在读取工程列表…</div></div>;
  return (
    <div className="hub-scroll">
      <Toolbar title={greet} sub={cards.length ? `${cards.length} 个最近工程` : "从一个模板开始吧"} />
      <div className="hub-content">
        {hero ? <Hero card={hero} current={hero.path === currentPath} /> : <EmptyWelcome />}
        {rest.length > 0 && <>
          <div className="hub-row-head"><h2>最近</h2><button type="button" className="hub-link" onClick={() => useHub.setState({ section: "recent" })}>全部显示</button></div>
          <div className="hub-grid">{rest.map(c => <ProjectTile key={c.path} card={c} current={c.path === currentPath} />)}</div>
        </>}
        <div className="hub-row-head"><h2>快速开始</h2><button type="button" className="hub-link" onClick={() => useHub.setState({ section: "templates" })}>全部模板</button></div>
        <div className="hub-templates quick">
          {quick.map(q => "t" in q && q.t ? <TemplateTile key={q.id} template={q.t} onPick={() => openNewProject(q.id)} />
            : <RecipeTile key={q.id} recipe={(q as { r: Recipe }).r} onPick={() => openNewProject(q.id)} />)}
        </div>
      </div>
    </div>
  );
}

function Hero({ card, current }: { card: ProjectCard; current: boolean }) {
  const m = card.metadata;
  const facts: [string, string][] = m ? [
    ["速度", `${Math.round(m.bpm * 100) / 100} BPM`], ["调号", keyLabel(m.key) || "未设"], ["拍号", `${m.timeSig.numerator}/${m.timeSig.denominator}`],
    ["时长", durationLabel(m.lengthSeconds)], ["轨道", `${m.trackCount}`], ["采样率", `${(m.sampleRate / 1000).toFixed(1).replace(/\.0$/, "")} kHz`],
  ] : [];
  const go = () => current ? closeHub() : void openProjectPath(card.path);
  return (
    <section className="hub-hero" style={washStyle(palette(card))} onContextMenu={e => openMenu(e, cardMenu(card, current))}>
      <div className="hub-hero-wash" aria-hidden />
      <div className="hub-hero-cover" onClick={go} role="button" tabIndex={-1}><Cover card={card} large /></div>
      <div className="hub-hero-info">
        <div className="hub-hero-kicker">{current ? "正在编辑" : "上次打开"} · {relativeTime(card.lastOpenedAt || m?.modifiedAt || 0)}</div>
        <h2 className="hub-hero-name">{card.name}{statusBadge(card)}</h2>
        {facts.length > 0 && <dl className="hub-facts">{facts.map(([k, v]) => <div key={k}><dt>{k}</dt><dd>{v}</dd></div>)}</dl>}
        {card.recoverable && <div className="hub-note warn">上次没有正常关闭，打开时可以选择恢复较新的自动保存。</div>}
        {card.lastOpenResult === "failed" && card.error && <div className="hub-note bad">上次打开失败：{translateError(card.error)}</div>}
        <div className="hub-hero-actions">
          <button type="button" className="hub-pill primary" onClick={go}><I.Play size={12} />{current ? "回到工程" : "继续工作"}</button>
          <button type="button" className="hub-pill" onClick={() => openVersions(card.path, card.name)}><HistoryIcon />历史版本</button>
          <button type="button" className="hub-pill ghost" onClick={() => void request("project.reveal", { path: card.path })}><I.Folder size={13} />在资源管理器中显示</button>
          <button type="button" className="hub-pill ghost icon" title="更多" onClick={e => openMenu(e, cardMenu(card, current))}><DotsIcon /></button>
        </div>
        <div className="hub-hero-path" title={card.path}>{projectFolder(card.path)}</div>
      </div>
    </section>
  );
}

function EmptyWelcome() {
  return (
    <section className="hub-welcome">
      <div className="hub-welcome-art"><I.Wave size={34} /></div>
      <div>
        <h2>还没有工程</h2>
        <p>选一个模板新建工程，或者打开电脑上已有的工程。工程会保存在“工程”文件夹里，以后都会出现在这里。</p>
        <div className="hub-hero-actions">
          <button type="button" className="hub-pill primary" onClick={() => openNewProject()}><I.Plus size={13} />新建工程</button>
          <button type="button" className="hub-pill" onClick={() => void browseAndOpenProject()}><I.Folder size={13} />打开工程…</button>
        </div>
      </div>
    </section>
  );
}

function ListSection(p: {
  scope: "recent" | "all"; title: string; query: string; setQuery: (v: string) => void; tag: string; setTag: (v: string) => void;
  sort: Sort; setSort: (v: Sort) => void; view: View; setView: (v: View) => void; search: React.RefObject<HTMLInputElement>; currentPath: string;
}) {
  const list = useProjectList(p.scope, p.query.trim(), p.tag, p.sort);
  const unfiltered = useProjectList(p.scope, "", "", "recent");
  const tags = allTags(unfiltered?.projects ?? []);
  const cards = list?.projects ?? [];
  const pinned = cards.filter(c => c.pinned || c.starred);
  const others = cards.filter(c => !(c.pinned || c.starred));
  const block = (rows: ProjectCard[]) => p.view === "grid"
    ? <div className="hub-grid">{rows.map(c => <ProjectTile key={c.path} card={c} current={c.path === p.currentPath} />)}</div>
    : <div className="hub-table" role="table">
        <div className="hub-row head" role="row"><span /><span>名称</span><span>速度</span><span>调号</span><span>时长</span><span>轨道</span><span>修改</span><span /></div>
        {rows.map(c => <ProjectRow key={c.path} card={c} current={c.path === p.currentPath} />)}
      </div>;
  return (
    <div className="hub-scroll">
      <Toolbar title={p.title} sub={list ? `${cards.length} 个工程` : undefined}>
        <div className="hub-search"><I.Search size={13} /><input ref={p.search} placeholder="搜索名称或标签" value={p.query}
          onChange={e => p.setQuery(e.target.value)} onKeyDown={e => { if (e.key === "Escape" && p.query) { e.stopPropagation(); e.preventDefault(); p.setQuery(""); } }} />
          {p.query && <button type="button" className="hub-search-clear" title="清除" onClick={() => p.setQuery("")}><I.X size={10} /></button>}</div>
        <Segmented label="排序" value={p.sort} onChange={p.setSort} options={SORTS} />
        <Segmented label="显示方式" value={p.view} onChange={p.setView}
          options={[{ id: "grid", label: <GridIcon />, title: "图标" }, { id: "list", label: <ListIcon />, title: "列表" }]} />
      </Toolbar>
      <div className="hub-content">
        {(tags.length > 0 || p.scope === "all") && <div className="hub-filters">
          {tags.length > 0 && <div className="hub-chips">
            <button type="button" className={"hub-chip" + (!p.tag ? " on" : "")} onClick={() => p.setTag("")}>全部</button>
            {tags.map(t => <button key={t} type="button" className={"hub-chip" + (p.tag === t ? " on" : "")} onClick={() => p.setTag(p.tag === t ? "" : t)}>{t}</button>)}
          </div>}
          {p.scope === "all" && list && <FolderBar folders={list.folders} />}
        </div>}
        {!list ? <div className="hub-loading">正在读取…</div>
          : !cards.length ? <div className="hub-empty">{p.query || p.tag ? "没有符合条件的工程" : p.scope === "all" ? "工程文件夹里还没有工程" : "还没有最近打开的工程"}</div>
          : <>
            {pinned.length > 0 && <><div className="hub-row-head"><h2>置顶与星标</h2></div>{block(pinned)}</>}
            {others.length > 0 && <>{pinned.length > 0 && <div className="hub-row-head"><h2>其他</h2></div>}{block(others)}</>}
          </>}
      </div>
    </div>
  );
}

function FolderBar({ folders }: { folders: string[] }) {
  const extra = folders.slice(1);
  const set = async (next: string[]) => { if (await request("projects.folders_set", { folders: next })) reloadHub(); };
  return (
    <div className="hub-folders">
      <span className="hub-folders-label">扫描的文件夹</span>
      {folders.map((f, i) => (
        <span key={f} className="hub-folder" title={f}><I.Folder size={12} />{i === 0 ? "工程（默认）" : baseName(f)}
          {i > 0 && <button type="button" title="不再扫描这个文件夹" onClick={() => void set(extra.filter(x => x !== f))}><I.X size={10} /></button>}</span>
      ))}
      <button type="button" className="hub-link" onClick={async () => {
        const f = await backend.dialog("choose_folder", "添加要扫描的工程文件夹");
        if (f) await set([...extra, f]);
      }}><I.Plus size={12} />添加文件夹</button>
    </div>
  );
}

// ---------- templates ----------

const ART: Record<string, [string, string]> = {
  blank: ["#5b6170", "#3b3f49"], arrangement: ["#4d8dff", "#6e6ade"], beat: ["#f0864a", "#e5484d"], vocals: ["#e25f8f", "#a36bf2"], mix: ["#3fc2a2", "#3ea7d6"],
  custom: ["#a36bf2", "#6e6ade"], pop: ["#4d8dff", "#e25f8f"], ballad: ["#6e6ade", "#3ea7d6"], lofi: ["#c9a26a", "#8b6f4e"], trap: ["#e5484d", "#6b1f2a"],
  edm: ["#3ea7d6", "#a36bf2"], rock: ["#e5484d", "#f0864a"], jazz: ["#c99a3a", "#5d4a2a"], rnb: ["#a36bf2", "#e25f8f"], film: ["#3b4a6b", "#7d6a9c"],
  piano: ["#4b5563", "#1f2937"], songwriter: ["#e3b842", "#c2703d"], podcast: ["#46a758", "#2f6f4f"], bossa: ["#3fc2a2", "#e3b842"],
};

/** Template artwork: a gradient tile with the template's tracks drawn as lanes. */
function Art({ id, lanes }: { id: string; lanes: string[] }) {
  const [a, b] = ART[id] ?? ART.custom;
  const n = Math.max(1, Math.min(6, lanes.length));
  return <span className="hub-art" style={{ ["--ta" as string]: a, ["--tb" as string]: b }}>
    {lanes.length ? <svg viewBox="0 0 60 40" aria-hidden>
      {lanes.slice(0, 6).map((_, i) => {
        const y = 6 + i * (28 / n), seed = (id.charCodeAt(0) + i * 7) % 5;
        return <g key={i}>
          <rect x={6 + seed * 2} y={y} width={18 + (seed % 3) * 6} height={Math.max(2.4, 28 / n - 2)} rx={1.4} />
          <rect x={30 + (seed % 2) * 4} y={y} width={20 - (seed % 3) * 3} height={Math.max(2.4, 28 / n - 2)} rx={1.4} />
        </g>;
      })}
    </svg> : <svg viewBox="0 0 60 40" aria-hidden><path d="M30 13v14M23 20h14" strokeWidth={2.4} strokeLinecap="round" /></svg>}
  </span>;
}

function TemplateTile({ template, onPick, selected, onDelete, compact }: { template: ProjectTemplate; onPick: () => void; selected?: boolean; onDelete?: () => void; compact?: boolean }) {
  const info = templateLabel(template);
  const lanes = template.builtin ? TEMPLATE_INFO[template.id]?.tracks ?? [] : ["", "", ""];
  return (
    <button type="button" className={"hub-template" + (selected ? " on" : "") + (compact ? " compact" : "")} onClick={onPick} title={info.tip}
      onContextMenu={onDelete ? e => openMenu(e, [{ label: "删除模板", danger: true, action: onDelete }]) : undefined}>
      <Art id={template.builtin ? template.id : "custom"} lanes={lanes} />
      <span className="hub-template-text"><b>{info.name}</b><small>{info.tip}</small></span>
      {onDelete && <span className="hub-template-del" role="button" title="删除模板" onClick={e => { e.stopPropagation(); onDelete(); }}><I.Trash size={12} /></span>}
    </button>
  );
}

function RecipeTile({ recipe, onPick, selected, compact }: { recipe: Recipe; onPick: () => void; selected?: boolean; compact?: boolean }) {
  const facts = [`${recipe.bpm} BPM`, recipe.key ? keyLabel(recipe.key) : "", `${recipe.tracks.length} 轨`].filter(Boolean).join(" · ");
  return (
    <button type="button" className={"hub-template" + (selected ? " on" : "") + (compact ? " compact" : "")} onClick={onPick} title={`${recipe.tip}\n${facts}`}>
      <Art id={recipe.art} lanes={recipe.tracks.map(t => t.color)} />
      <span className="hub-template-text"><b>{recipe.name}</b><small>{compact ? facts : recipe.tip}</small>{!compact && <small className="hub-template-facts">{facts}</small>}</span>
    </button>
  );
}

function TemplatesSection() {
  const templates = useTemplates();
  const isScratch = useStore(s => !!s.session?.project?.scratch && !s.session?.project?.dirty);
  const builtin = templates.filter(t => t.builtin);
  const mine = templates.filter(t => !t.builtin);
  const remove = async (t: ProjectTemplate) => {
    if (!(await askConfirm({ title: "删除模板", body: `删除模板「${t.name}」？用它建好的工程不受影响。`, ok: "删除", danger: true }))) return;
    if (await request("template.delete", { id: t.id })) reloadHub();
  };
  return (
    <div className="hub-scroll">
      <Toolbar title="模板" sub={`${builtin.length + RECIPES.length + mine.length} 个模板`}>
        <button type="button" className="hub-pill" disabled={isScratch} title={isScratch ? "先打开或编辑一个工程" : undefined} onClick={openTemplateSave}><I.Save size={13} />把当前工程存为模板…</button>
      </Toolbar>
      <div className="hub-content">
        <div className="hub-row-head"><h2>基础</h2><span className="hub-sub">轨道、音色和路由都已搭好</span></div>
        <div className="hub-templates">{builtin.map(t => <TemplateTile key={t.id} template={t} onPick={() => openNewProject(t.id)} />)}</div>
        {RECIPE_CATEGORIES.map(cat => {
          const list = RECIPES.filter(r => r.category === cat);
          return list.length ? <div key={cat}>
            <div className="hub-row-head"><h2>{cat}</h2></div>
            <div className="hub-templates">{list.map(r => <RecipeTile key={r.id} recipe={r} onPick={() => openNewProject(r.id)} />)}</div>
          </div> : null;
        })}
        <div className="hub-row-head"><h2>我的模板</h2></div>
        {mine.length ? <div className="hub-templates">{mine.map(t => <TemplateTile key={t.id} template={t} onPick={() => openNewProject(t.id)} onDelete={() => void remove(t)} />)}</div>
          : <div className="hub-empty small">把常用的轨道、音色和路由存成模板，新建时就能直接用。</div>}
      </div>
    </div>
  );
}

function TrashSection() {
  const version = useHub(s => s.version);
  const [rows, setRows] = useState<ProjectTrashEntry[] | null>(null);
  useEffect(() => { void backend.request<ProjectTrashEntry[]>("projects.trash_list").then(r => { if (r.ok && r.result) setRows(r.result); }); }, [version]);
  const empty = async () => {
    if (!rows?.length) return;
    if (!(await askConfirm({ title: "清空回收站？", body: `回收站里的 ${rows.length} 个工程及其素材会被永久删除，这一步无法撤销。`, ok: "永久删除", danger: true }))) return;
    if (await request("projects.trash_empty")) { toast("回收站已清空"); reloadHub(); }
  };
  return (
    <div className="hub-scroll">
      <Toolbar title="回收站" sub={rows ? `${rows.length} 个工程` : undefined}>
        <button type="button" className="hub-pill danger" disabled={!rows?.length} onClick={() => void empty()}><I.Trash size={13} />清空回收站…</button>
      </Toolbar>
      <div className="hub-content">
        <p className="hub-sub block">删除的工程会先放在这里，包括素材和历史版本。恢复后回到原来的位置。</p>
        {!rows ? <div className="hub-loading">正在读取…</div> : !rows.length ? <div className="hub-empty">回收站是空的</div> : (
          <div className="hub-group">
            {rows.map(r => (
              <div key={r.id} className="hub-group-row">
                <span className="hub-trash-icon"><I.Folder size={16} /></span>
                <div className="hub-trash-text"><b>{r.name}</b><small title={r.path}>{projectFolder(r.path)}</small></div>
                <span className="hub-trash-time">删除于 {relativeTime(r.trashedAt)}</span>
                <button type="button" className="hub-pill small" onClick={async () => { if (await request("project.restore_trash", { id: r.id })) { toast(`已恢复「${r.name}」`); reloadHub(); } }}>恢复</button>
              </div>
            ))}
          </div>
        )}
      </div>
    </div>
  );
}

// ---------- new project inspector ----------

const TIME_SIGS: [number, number][] = [[4, 4], [3, 4], [2, 4], [5, 4], [6, 8], [7, 8], [9, 8], [12, 8]];
const NEW_PREFS = "afm.hub.new";
type NewPrefs = { bpm: number; root: number; mode: string; ts: string; sampleRate: 44100 | 48000 | 96000; location: string };

function NewProjectPanel({ initialTemplate }: { initialTemplate: string }) {
  const templates = useTemplates();
  const saved = useMemo(() => pref.get<Partial<NewPrefs>>(NEW_PREFS, {}), []);
  const [template, setTemplate] = useState(initialTemplate || "blank");
  const [name, setName] = useState("");
  const [location, setLocation] = useState(saved.location ?? "");
  const [defaultLocation, setDefaultLocation] = useState("");
  const [bpm, setBpm] = useState(String(saved.bpm ?? 120));
  const [root, setRoot] = useState(saved.root ?? 0);
  const [mode, setMode] = useState(saved.mode ?? "off");
  const [ts, setTs] = useState(saved.ts ?? "4/4");
  const [sampleRate, setSampleRate] = useState<44100 | 48000 | 96000>(saved.sampleRate ?? 48000);
  const [busy, setBusy] = useState(false);
  const nameRef = useRef<HTMLInputElement>(null);
  const pick = (id: string) => {
    setTemplate(id);
    const r = recipeOf(id);
    if (r) {
      setBpm(String(r.bpm));
      if (r.key) { setRoot(r.key.root); setMode(r.key.mode); } else setMode("off");
      setTs(r.timeSig ? `${r.timeSig[0]}/${r.timeSig[1]}` : "4/4");
    }
  };
  useEffect(() => { pick(initialTemplate || "blank"); }, [initialTemplate]); // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { void libraryRoot().then(r => setDefaultLocation(r)); nameRef.current?.focus(); }, []);
  const listRef = useRef<HTMLDivElement>(null);
  useEffect(() => { listRef.current?.querySelector(".hub-template.on")?.scrollIntoView({ block: "nearest" }); }, [template, templates.length]);
  const where = location || defaultLocation;
  const bpmValue = Number(bpm);
  const bpmOk = Number.isFinite(bpmValue) && bpmValue >= 20 && bpmValue <= 999;
  const problem = nameProblem(name);
  const recipe = recipeOf(template);
  const create = async () => {
    if (busy || problem || !bpmOk) return;
    setBusy(true);
    const [numerator, denominator] = ts.split("/").map(Number);
    const params: Record<string, unknown> = {
      template: recipe ? "blank" : template, bpm: bpmValue, timeSig: { numerator, denominator }, sampleRate,
      ...(name.trim() ? { name: name.trim() } : recipe ? { name: recipe.name } : {}), ...(location ? { location } : {}),
      ...(mode !== "off" ? { key: { root, mode } } : {}),
    };
    let r = await projectAction("project.create", params, "新建工程");
    if (!r && recipe && !name.trim()) {
      // The recipe name may already be taken in this folder: fall back to automatic numbering.
      const { name: _drop, ...rest } = params;
      r = await backend.request("project.create", rest).then(async x => { if (x.ok) { await refreshSession(); reloadHub(); return x.result ?? true; } return undefined; });
    }
    if (r && recipe) await applyRecipe(recipe);
    setBusy(false);
    if (r) {
      pref.set(NEW_PREFS, { bpm: bpmValue, root, mode, ts, sampleRate, location });
      closeHub();
      toast(`已新建「${useStore.getState().session?.projectName ?? name}」`);
    }
  };
  const groups = [
    { label: "基础", items: templates.filter(t => t.builtin).map(t => ({ id: t.id, node: <TemplateTile key={t.id} compact template={t} selected={t.id === template} onPick={() => pick(t.id)} /> })) },
    ...RECIPE_CATEGORIES.map(c => ({ label: c, items: RECIPES.filter(r => r.category === c).map(r => ({ id: r.id, node: <RecipeTile key={r.id} compact recipe={r} selected={r.id === template} onPick={() => pick(r.id)} /> })) })),
    { label: "我的模板", items: templates.filter(t => !t.builtin).map(t => ({ id: t.id, node: <TemplateTile key={t.id} compact template={t} selected={t.id === template} onPick={() => pick(t.id)} /> })) },
  ].filter(g => g.items.length);
  return (
    <aside className="hub-new" aria-label="新建工程" onKeyDown={e => { if (e.key === "Enter" && (e.target as HTMLElement).tagName === "INPUT") { e.preventDefault(); void create(); } }}>
      <header className="hub-new-head"><h2>新建工程</h2><button type="button" className="hub-close" title="关闭 (Esc)" onClick={() => useHub.setState({ creating: null })}><I.X size={12} /></button></header>
      <div className="hub-new-body">
        <div className="hub-form-label">模板</div>
        <div className="hub-new-templates" ref={listRef}>
          {groups.map(g => <div key={g.label} className="hub-new-group"><div className="hub-new-group-label">{g.label}</div>{g.items.map(i => i.node)}</div>)}
        </div>
        {recipe && <div className="hub-recipe-tracks">{recipe.tracks.map((t, i) => <span key={i}><i style={{ background: t.color }} />{t.name}</span>)}</div>}
        <div className="hub-form-label">工程</div>
        <div className="hub-form">
          <label className="hub-form-row"><span>名称</span>
            <input ref={nameRef} className="hub-input" placeholder={recipe ? recipe.name : "未命名（自动编号）"} value={name} onChange={e => setName(e.target.value)} maxLength={120} /></label>
          {problem && <div className="hub-form-err">{problem}</div>}
          <div className="hub-form-row"><span>位置</span>
            <span className="hub-location" title={where}>{where ? baseName(where) : "工程文件夹"}</span>
            <button type="button" className="hub-pill small" onClick={async () => { const f = await backend.dialog("choose_folder", "新工程放在哪个文件夹"); if (f) setLocation(f); }}>更改…</button>
            {location && <button type="button" className="hub-pill small ghost" title="用默认工程文件夹" onClick={() => setLocation("")}>默认</button>}
          </div>
        </div>
        <div className="hub-form-label">音乐</div>
        <div className="hub-form">
          <label className="hub-form-row"><span>速度</span>
            <span className="hub-bpm"><input className={"hub-input num" + (bpmOk ? "" : " bad")} inputMode="decimal" value={bpm} onChange={e => setBpm(e.target.value)} aria-label="速度 BPM"
              onKeyDown={e => { if (e.key === "ArrowUp" || e.key === "ArrowDown") { e.preventDefault(); const d = (e.key === "ArrowUp" ? 1 : -1) * (e.shiftKey ? 10 : 1); setBpm(String(Math.min(999, Math.max(20, (bpmOk ? bpmValue : 120) + d)))); } }} />
              <em>BPM</em></span></label>
          <div className="hub-form-row"><span>拍号</span>
            <Select className="input" aria-label="拍号" value={ts} onChange={e => setTs(e.target.value)}>
              {TIME_SIGS.map(([n, d]) => <option key={`${n}/${d}`} value={`${n}/${d}`}>{n}/{d}</option>)}
            </Select></div>
          <div className="hub-form-row"><span>调号</span>
            <span className="hub-key">
              <Select className="input" aria-label="主音" value={root} disabled={mode === "off"} onChange={e => setRoot(Number(e.target.value))}>
                {NOTE_NAMES.map((n, i) => <option key={n} value={i}>{n}</option>)}
              </Select>
              <Select className="input" aria-label="调式" value={mode} onChange={e => setMode(e.target.value)}>
                <option value="off">不设</option>
                {["major", "minor", "dorian", "mixolydian", "phrygian", "lydian", "harmonic", "blues"].map(m => <option key={m} value={m}>{MODE_LABELS[m]}</option>)}
              </Select>
            </span></div>
          <div className="hub-form-row"><span>采样率</span>
            <Select className="input" aria-label="采样率" value={sampleRate} onChange={e => setSampleRate(Number(e.target.value) as 44100 | 48000 | 96000)}>
              <option value={44100}>44.1 kHz</option><option value={48000}>48 kHz</option><option value={96000}>96 kHz</option>
            </Select></div>
        </div>
        <p className="hub-form-hint">会在“{where ? baseName(where) : "工程"}”里新建一个以工程名命名的文件夹，点“创建”之前不会写入磁盘。采样率用于离线导出，实时播放按声卡设置。</p>
      </div>
      <footer className="hub-new-foot">
        <button type="button" className="hub-pill" onClick={() => useHub.setState({ creating: null })}>取消</button>
        <button type="button" className="hub-pill primary wide" disabled={busy || !!problem || !bpmOk} onClick={() => void create()}>{busy ? "正在创建…" : "创建"}</button>
      </footer>
    </aside>
  );
}

// ---------- dialogs (macOS alert / sheet style) ----------

function Modal({ label, className, onClose, children }: { label: string; className?: string; onClose: () => void; children: React.ReactNode }) {
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => { if (e.key === "Escape") { e.preventDefault(); e.stopImmediatePropagation(); onClose(); } };
    window.addEventListener("keydown", onKey, true);
    return () => window.removeEventListener("keydown", onKey, true);
  }, [onClose]);
  return <div className="modal-back hub-modal-back" onPointerDown={e => { if (e.target === e.currentTarget) onClose(); }}>
    <div className={"modal hub-modal " + (className ?? "")} role="dialog" aria-modal="true" aria-label={label}>{children}</div>
  </div>;
}

function Alert({ icon, tone, title, body, children }: { icon: React.ReactNode; tone?: "warn" | "bad"; title: React.ReactNode; body?: React.ReactNode; children: React.ReactNode }) {
  return <div className="hub-alert">
    <div className={"hub-alert-icon" + (tone ? " " + tone : "")}>{icon}</div>
    <h3>{title}</h3>
    {body && <p>{body}</p>}
    <div className="hub-alert-buttons">{children}</div>
  </div>;
}

function UnsavedPrompt() {
  const ask = useUnsaved(s => s.ask);
  const saveRef = useRef<HTMLButtonElement>(null);
  useEffect(() => { if (ask) setTimeout(() => saveRef.current?.focus(), 0); }, [ask]);
  const done = useCallback((c: UnsavedChoice | null) => { ask?.resolve(c); useUnsaved.setState({ ask: null }); }, [ask]);
  if (!ask) return null;
  return (
    <Modal label="未保存的改动" className="hub-alert-modal" onClose={() => done(null)}>
      <Alert icon={<I.Save size={22} />} tone="warn" title={<>要保存对「{ask.name || "未命名"}」的改动吗？</>}
        body={<>{ask.verb}前还有没保存的改动。选“不保存”会保留上次手动保存的版本，自动保存的快照仍可在历史版本里找到。</>}>
        <button type="button" ref={saveRef} className="hub-pill primary" onClick={() => done("save")}>保存</button>
        <button type="button" className="hub-pill" onClick={() => done("discard")}>不保存</button>
        <button type="button" className="hub-pill" onClick={() => done(null)}>取消</button>
      </Alert>
    </Modal>
  );
}

function TextPrompt() {
  const ask = useTextAsk(s => s.ask);
  const [value, setValue] = useState("");
  const ref = useRef<HTMLInputElement>(null);
  useEffect(() => { if (ask) { setValue(ask.value); setTimeout(() => { ref.current?.focus(); ref.current?.select(); }, 0); } }, [ask]);
  if (!ask) return null;
  const err = ask.validate?.(value) ?? "";
  const done = (v: string | null) => { ask.resolve(v); useTextAsk.setState({ ask: null }); };
  return (
    <Modal label={ask.title} className="hub-sheet" onClose={() => done(null)}>
      <form onSubmit={e => { e.preventDefault(); if (!err && value.trim()) done(value); }}>
        <div className="hub-sheet-body">
          <h3>{ask.title}</h3>
          <label className="hub-form-label" htmlFor="hub-prompt">{ask.label}</label>
          <input id="hub-prompt" ref={ref} className="hub-input full" value={value} onChange={e => setValue(e.target.value)} />
          {err ? <div className="hub-form-err">{err}</div> : ask.hint && <div className="hub-form-hint">{ask.hint}</div>}
        </div>
        <footer className="hub-sheet-foot">
          <button type="button" className="hub-pill" onClick={() => done(null)}>取消</button>
          <button type="submit" className="hub-pill primary wide" disabled={!!err || !value.trim()}>{ask.ok}</button>
        </footer>
      </form>
    </Modal>
  );
}

function ConfirmPrompt() {
  const ask = useConfirm(s => s.ask);
  if (!ask) return null;
  const done = (v: boolean) => { ask.resolve(v); useConfirm.setState({ ask: null }); };
  return (
    <Modal label={ask.title} className="hub-alert-modal" onClose={() => done(false)}>
      <Alert icon={<I.Trash size={22} />} tone={ask.danger ? "bad" : undefined} title={ask.title} body={ask.body}>
        <button type="button" className={"hub-pill " + (ask.danger ? "danger-solid" : "primary")} onClick={() => done(true)}>{ask.ok}</button>
        <button type="button" className="hub-pill" autoFocus onClick={() => done(false)}>取消</button>
      </Alert>
    </Modal>
  );
}

function SaveNewDialog() {
  const open = useSaveNew(s => s.open);
  const [name, setName] = useState("");
  const [location, setLocation] = useState("");
  const [busy, setBusy] = useState(false);
  const ref = useRef<HTMLInputElement>(null);
  useEffect(() => {
    if (!open) return;
    setName(""); setBusy(false);
    const saved = pref.get<Partial<NewPrefs>>(NEW_PREFS, {}).location;
    if (saved) setLocation(saved); else void libraryRoot().then(setLocation);
    setTimeout(() => ref.current?.focus(), 0);
  }, [open]);
  if (!open) return null;
  const close = () => useSaveNew.setState({ open: false });
  const problem = nameProblem(name);
  const submit = async () => {
    if (!name.trim() || problem || !location || busy) return;
    setBusy(true);
    const r = await request("project.save_as", { path: joinPath(location, name.trim()) });
    setBusy(false);
    if (r) { close(); await refreshSession(); reloadHub(); toast(`已保存为「${name.trim()}」`); }
  };
  return (
    <Modal label="保存工程" className="hub-sheet" onClose={close}>
      <form onSubmit={e => { e.preventDefault(); void submit(); }}>
        <div className="hub-sheet-body">
          <h3>保存工程</h3>
          <div className="hub-form">
            <label className="hub-form-row"><span>名称</span>
              <input ref={ref} className="hub-input" placeholder="给工程起个名字" value={name} onChange={e => setName(e.target.value)} maxLength={120} /></label>
            <div className="hub-form-row"><span>位置</span>
              <span className="hub-location" title={location}>{location ? baseName(location) : "工程文件夹"}</span>
              <button type="button" className="hub-pill small" onClick={async () => { const f = await backend.dialog("choose_folder", "保存到哪个文件夹"); if (f) setLocation(f); }}>更改…</button>
            </div>
          </div>
          {problem ? <div className="hub-form-err">{problem}</div>
            : <div className="hub-form-hint">{location && name.trim() ? `会保存到 ${joinPath(location, name.trim())}` : "会在所选位置新建一个以工程名命名的文件夹。"}</div>}
        </div>
        <footer className="hub-sheet-foot">
          <button type="button" className="hub-pill" onClick={close}>取消</button>
          <button type="submit" className="hub-pill primary wide" disabled={!name.trim() || !!problem || !location || busy}>{busy ? "正在保存…" : "保存"}</button>
        </footer>
      </form>
    </Modal>
  );
}

function VersionsDialog() {
  const { path, name } = useVersions();
  const [rows, setRows] = useState<ProjectVersion[] | null>(null);
  const [busy, setBusy] = useState(false);
  const currentPath = useStore(s => s.session?.projectPath);
  useEffect(() => {
    if (!path) return;
    setRows(null);
    void backend.request<ProjectVersion[]>("project.versions", { path }).then(r => setRows(r.ok && r.result ? r.result : []));
  }, [path]);
  if (!path) return null;
  const close = () => useVersions.setState({ path: null });
  const groups = new Map<string, ProjectVersion[]>();
  for (const v of [...(rows ?? [])].sort((a, b) => b.createdAt - a.createdAt)) {
    const day = relativeTime(v.createdAt).replace(/ \d\d:\d\d$/, "");
    const key = /分钟前|刚刚/.test(day) ? "今天" : day;
    groups.set(key, [...(groups.get(key) ?? []), v]);
  }
  const stamp = (ms: number) => { const d = new Date(ms); return `${String(d.getMonth() + 1).padStart(2, "0")}${String(d.getDate()).padStart(2, "0")}-${String(d.getHours()).padStart(2, "0")}${String(d.getMinutes()).padStart(2, "0")}`; };
  const openCopy = async (v: ProjectVersion) => {
    setBusy(true);
    const r = await projectAction("project.version_open", { id: v.id, path, name: `${name} 版本 ${stamp(v.createdAt)}` }, "打开历史版本");
    setBusy(false);
    if (r) { close(); closeHub(); toast("已把历史版本作为副本打开"); }
  };
  const restore = async (v: ProjectVersion) => {
    if (!(await askConfirm({ title: "恢复到这个版本？", body: `用 ${dateTimeLabel(v.createdAt)} 的${v.kind === "manual" ? "手动保存" : "自动保存"}替换「${name}」并打开。之后保存就会以这个版本为准。`, ok: "恢复" }))) return;
    setBusy(true);
    const r = await projectAction("project.version_restore", { id: v.id, path }, "恢复历史版本");
    setBusy(false);
    if (r) { close(); closeHub(); toast(`已恢复到 ${dateTimeLabel(v.createdAt)}`); }
  };
  return (
    <Modal label="历史版本" className="hub-panel-modal hub-versions" onClose={close}>
      <header className="hub-dialog-head"><span className="hub-dialog-icon"><HistoryIcon /></span><div><h3>历史版本</h3><small>{name}</small></div>
        <span style={{ flex: 1 }} /><button type="button" className="hub-close" onClick={close} title="关闭"><I.X size={12} /></button></header>
      <div className="hub-dialog-body">
        <p className="hub-sub block">每次手动保存都会留一份；自动保存轮换保留最近几份（在设置里调整份数）。打开副本不会影响原工程。</p>
        {!rows ? <div className="hub-loading">正在读取…</div> : !rows.length ? <div className="hub-empty small">还没有历史版本。保存一次工程后就会出现在这里。</div>
          : [...groups.entries()].map(([day, list]) => (
            <div key={day} className="hub-ver-group">
              <div className="hub-form-label">{day}</div>
              <div className="hub-group">
                {list.map(v => (
                  <div key={v.id} className="hub-group-row">
                    <span className={"hub-ver-kind " + v.kind}>{v.kind === "manual" ? "手动" : "自动"}</span>
                    <span className="hub-ver-time">{dateTimeLabel(v.createdAt).slice(11)}</span>
                    <span className="hub-ver-size">{bytesLabel(v.bytes)}</span>
                    <span style={{ flex: 1 }} />
                    <button type="button" className="hub-pill small" disabled={busy} onClick={() => void openCopy(v)}>作为副本打开</button>
                    <button type="button" className="hub-pill small" disabled={busy} onClick={() => void restore(v)}>恢复</button>
                  </div>
                ))}
              </div>
            </div>
          ))}
        {path === currentPath && <div className="hub-form-hint">恢复当前工程时，如果有未保存的改动，会先问你是否保存。</div>}
      </div>
    </Modal>
  );
}

function MediaDialog() {
  const open = useMedia(s => s.open);
  const [rows, setRows] = useState<ProjectMedia[] | null>(null);
  const [picked, setPicked] = useState<Set<string>>(new Set());
  const [busy, setBusy] = useState(false);
  const load = useCallback(async () => {
    const r = await backend.request<ProjectMedia[]>("project.media_report");
    const list = r.ok && r.result ? r.result : [];
    setRows(list);
    setPicked(new Set(list.filter(m => m.status === "external").map(m => m.path)));
  }, []);
  useEffect(() => { if (open) { setRows(null); void load(); } }, [open, load]);
  if (!open) return null;
  const close = () => useMedia.setState({ open: false });
  const external = rows?.filter(m => m.status === "external") ?? [];
  const missing = rows?.filter(m => m.status === "missing") ?? [];
  const internal = rows?.filter(m => m.status === "internal") ?? [];
  const after = (r: { changed: number; media: ProjectMedia[] } | undefined, what: string) => {
    if (!r) return;
    toast(r.changed ? `${what} ${r.changed} 个引用` : "没有需要更改的引用");
    setRows(r.media);
    setPicked(new Set(r.media.filter(m => m.status === "external").map(m => m.path)));
    void refreshSession();
  };
  const collect = async () => {
    setBusy(true);
    const r = await request<{ changed: number; media: ProjectMedia[] }>("project.collect", { paths: [...picked] });
    setBusy(false);
    after(r, "已收集");
    if (r?.changed) void saveProject();
  };
  const locate = async (m: ProjectMedia) => {
    const to = await backend.dialog("import_audio", `定位「${m.name}」`);
    if (!to) return;
    after(await request("project.relink", { from: m.path, to }), "已重新链接");
  };
  const search = async () => {
    const folder = await backend.dialog("choose_folder", "在哪个文件夹里查找失联的素材");
    if (!folder) return;
    setBusy(true);
    after(await request("project.relink_search", { folder }), "已重新链接");
    setBusy(false);
  };
  const totalExternal = external.reduce((a, m) => a + (picked.has(m.path) ? m.bytes ?? 0 : 0), 0);
  const row = (m: ProjectMedia) => (
    <div key={m.path} className={"hub-group-row hub-media-row " + m.status}>
      {m.status === "external" ? <input type="checkbox" checked={picked.has(m.path)} onChange={e => {
        const next = new Set(picked); if (e.target.checked) next.add(m.path); else next.delete(m.path); setPicked(next);
      }} aria-label={`收集 ${m.name}`} /> : <span className="hub-media-dot" />}
      <div className="hub-media-text"><b>{m.name}</b><small title={m.path}>{m.path}</small></div>
      <span className="hub-media-refs">{m.references > 1 ? `${m.references} 处` : ""}</span>
      <span className="hub-media-size">{bytesLabel(m.bytes)}</span>
      {m.status === "missing" && <button type="button" className="hub-pill small" onClick={() => void locate(m)}>定位…</button>}
    </div>
  );
  return (
    <Modal label="工程素材" className="hub-panel-modal hub-media" onClose={close}>
      <header className="hub-dialog-head"><span className="hub-dialog-icon"><I.Wave size={15} /></span><div><h3>工程素材</h3><small>收集、重新链接和归档</small></div>
        <span style={{ flex: 1 }} /><button type="button" className="hub-close" onClick={close} title="关闭"><I.X size={12} /></button></header>
      <div className="hub-dialog-body">
        {!rows ? <div className="hub-loading">正在检查素材…</div> : !rows.length ? <div className="hub-empty small">工程里还没有引用音频文件。</div> : <>
          <div className="hub-media-summary">
            <div><b>{internal.length}</b><span>工程内</span></div>
            <div className={external.length ? "warn" : ""}><b>{external.length}</b><span>外部</span></div>
            <div className={missing.length ? "bad" : ""}><b>{missing.length}</b><span>失联</span></div>
          </div>
          {missing.length > 0 && <section className="hub-media-sec">
            <div className="hub-media-sec-head"><span className="hub-form-label">失联 · 文件被移动或删除，播放时会是静音</span><span style={{ flex: 1 }} />
              <button type="button" className="hub-pill small" disabled={busy} onClick={() => void search()}><I.Search size={12} />在文件夹中批量查找…</button></div>
            <div className="hub-group">{missing.map(row)}</div>
          </section>}
          {external.length > 0 && <section className="hub-media-sec">
            <div className="hub-media-sec-head"><span className="hub-form-label">工程外部 · 收集后拷进工程的 Assets 文件夹，可以撤销</span></div>
            <div className="hub-group">{external.map(row)}</div>
          </section>}
          {internal.length > 0 && <section className="hub-media-sec">
            <div className="hub-media-sec-head"><span className="hub-form-label">已在工程内</span></div>
            <div className="hub-group">{internal.map(row)}</div>
          </section>}
        </>}
      </div>
      <footer className="hub-sheet-foot">
        <button type="button" className="hub-pill ghost" onClick={() => void exportArchive()}><I.Export size={13} />导出带素材的 zip…</button>
        <span style={{ flex: 1 }} />
        <button type="button" className="hub-pill" onClick={close}>关闭</button>
        <button type="button" className="hub-pill primary" disabled={busy || !picked.size} onClick={() => void collect()}>
          {picked.size ? `收集 ${picked.size} 个文件并保存${totalExternal ? `（${bytesLabel(totalExternal)}）` : ""}` : "没有要收集的文件"}</button>
      </footer>
    </Modal>
  );
}

function TemplateSaveDialog() {
  const open = useTemplateSave(s => s.open);
  const projectName = useStore(s => s.session?.projectName ?? "");
  const [name, setName] = useState("");
  const [category, setCategory] = useState("我的模板");
  const [includeMedia, setIncludeMedia] = useState(false);
  useEffect(() => { if (open) { setName(projectName === "未命名" ? "" : projectName); setIncludeMedia(false); } }, [open, projectName]);
  if (!open) return null;
  const close = () => useTemplateSave.setState({ open: false });
  const submit = async () => {
    if (!name.trim()) return;
    const r = await request<ProjectTemplate>("template.save_current", { name: name.trim(), category, includeMedia });
    if (r) { close(); reloadHub(); toast(`已存为模板「${r.name}」`); }
  };
  return (
    <Modal label="存为模板" className="hub-sheet" onClose={close}>
      <form onSubmit={e => { e.preventDefault(); void submit(); }}>
        <div className="hub-sheet-body">
          <h3>把当前工程存为模板</h3>
          <div className="hub-form">
            <label className="hub-form-row"><span>名称</span><input className="hub-input" autoFocus value={name} onChange={e => setName(e.target.value)} maxLength={80} /></label>
            <div className="hub-form-row"><span>分类</span>
              <Select className="input" aria-label="分类" value={category} onChange={e => setCategory(e.target.value)}>
                {["我的模板", "作曲", "录音", "混音", "现场"].map(c => <option key={c} value={c}>{c}</option>)}
              </Select></div>
            <label className="hub-form-row check"><span>素材</span><span className="hub-check"><input type="checkbox" checked={includeMedia} onChange={e => setIncludeMedia(e.target.checked)} />连同音频素材一起保存</span></label>
          </div>
          <div className="hub-form-hint">默认只保存轨道、音色、效果和路由，去掉录音和音频片段。</div>
        </div>
        <footer className="hub-sheet-foot">
          <button type="button" className="hub-pill" onClick={close}>取消</button>
          <button type="submit" className="hub-pill primary wide" disabled={!name.trim()}>保存模板</button>
        </footer>
      </form>
    </Modal>
  );
}

/** Mounted once in App. Also opens the hub for a scratch start and answers the native quit request. */
export function ProjectDialogs() {
  const scratchStart = useStore(s => s.session?.project?.scratch === true && !s.session?.project?.dirty);
  const started = useRef(false);
  useEffect(() => {
    if (started.current) return;
    started.current = true;
    if (scratchStart) openHub();
  }, [scratchStart]);
  useEffect(() => backend.on("afm_quit_requested", async (e: QuitRequested) => {
    const choice = await askUnsaved(e.projectName, "退出");
    if (choice) await backend.request("app.quit", { unsaved: choice });
  }), []);
  return <><ProjectHub /><UnsavedPrompt /><TextPrompt /><ConfirmPrompt /><SaveNewDialog /><VersionsDialog /><MediaDialog /><TemplateSaveDialog /></>;
}

/** Settings rows: startup behaviour lives here too, next to autosave. */
export function StartupSettings() {
  return <div className="hub-settings"><div className="label">启动</div><StartupChoice /></div>;
}

export { parentFolder };
