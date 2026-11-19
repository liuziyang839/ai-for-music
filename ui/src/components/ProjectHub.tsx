// Project hub: a full-window start page (Bitwig dashboard layout, Studio One covers, Cubase template
// categories, Logic's "set tempo/key before creating", Reaper startup choice and backups, Ableton collect).
// Also hosts the project-lifecycle dialogs: unsaved changes, save-new, versions, media, templates.
import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import { create } from "zustand";
import type { ProjectCard, ProjectList, ProjectMedia, ProjectTemplate, ProjectTrashEntry, ProjectVersion, QuitRequested, StartupAction, UnsavedChoice } from "../bridge/types";
import { backend, refreshSession, translateError, useStore } from "../store";
import {
  allTags, baseName, bytesLabel, coverBars, dateTimeLabel, durationLabel, joinPath, keyLabel, metaLine, MODE_LABELS, nameHue, nameProblem,
  NOTE_NAMES, parentFolder, projectFolder, relativeTime, templateLabel,
} from "../lib/projectHub";
import * as I from "./Icons";
import { openMenu, type MenuItem } from "./Menu";
import "./project-hub.css";

type Section = "home" | "recent" | "all" | "templates" | "trash";
type Sort = "recent" | "modified" | "name" | "bpm";

interface HubState {
  open: boolean;
  section: Section;
  /** Right-side "new project" panel; holds the preselected template id. */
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

// ---------- small modal helpers ----------

type Unsaved = { name: string; verb: string; resolve: (c: UnsavedChoice | null) => void } | null;
const useUnsaved = create<{ ask: Unsaved }>(() => ({ ask: null }));
export function askUnsaved(name: string, verb: string): Promise<UnsavedChoice | null> {
  return new Promise(resolve => useUnsaved.setState({ ask: { name, verb, resolve } }));
}

type TextAsk = { title: string; label: string; value: string; ok: string; hint?: string; validate?: (v: string) => string; resolve: (v: string | null) => void } | null;
const useTextAsk = create<{ ask: TextAsk }>(() => ({ ask: null }));
function askText(o: Omit<NonNullable<TextAsk>, "resolve">): Promise<string | null> {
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

// ---------- cover ----------

export function Cover({ card, large }: { card: Pick<ProjectCard, "name" | "metadata" | "status">; large?: boolean }) {
  const w = large ? 320 : 160, h = large ? 150 : 90;
  const bars = useMemo(() => coverBars(card.metadata?.cover, card.metadata?.lengthSeconds ?? 0, w, h, "var(--accent)", large ? 18 : 12),
    [card.metadata, w, h, large]);
  const hue = nameHue(card.name);
  return (
    <svg className={"hub-cover" + (card.status !== "ok" ? " dim" : "")} viewBox={`0 0 ${w} ${h}`} preserveAspectRatio="none" aria-hidden
      style={{ ["--cover-hue" as string]: hue }}>
      <rect width={w} height={h} className="hub-cover-bg" />
      {Array.from({ length: 7 }, (_, i) => <line key={i} x1={(w * (i + 1)) / 8} x2={(w * (i + 1)) / 8} y1={0} y2={h} className="hub-cover-grid" />)}
      {bars.length ? bars.map((b, i) => <rect key={i} x={b.x} y={b.y} width={b.w} height={b.h} rx={Math.min(2, b.h / 3)} fill={b.colour} className="hub-cover-clip" />)
        : <text x={w / 2} y={h / 2} className="hub-cover-initial" dominantBaseline="central" textAnchor="middle" fontSize={h * 0.42}>
            {[...card.name.trim()][0]?.toUpperCase() ?? "♪"}</text>}
    </svg>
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
  const name = card.name;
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
    { label: "历史版本…", disabled: missing, action: () => openVersions(card.path, name) },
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
  const r = await request<{ path: string }>("project.duplicate", { path: card.path, name: name.trim() });
  if (r) { toast(`已复制为「${name.trim()}」`); reloadHub(); }
}
async function rename(card: ProjectCard) {
  const name = await askText({ title: "重命名工程", label: "新名称", value: card.name, ok: "重命名", validate: nameProblem, hint: "会同时重命名工程文件夹。" });
  if (!name || name.trim() === card.name) return;
  if (await request("project.rename", { path: card.path, name: name.trim() })) reloadHub();
}
async function trash(card: ProjectCard) {
  if (await request("project.trash", { path: card.path })) { toast(`「${card.name}」已移到回收站，可以在回收站恢复`); reloadHub(); }
}

function ProjectTile({ card, current }: { card: ProjectCard; current: boolean }) {
  const meta = metaLine(card.metadata);
  const missing = card.status === "missing";
  const open = () => {
    if (current) { closeHub(); return; }
    if (missing) { openMenu(lastPointer, missingMenu(card)); return; }
    void openProjectPath(card.path);
  };
  return (
    <div className={"hub-card" + (current ? " current" : "") + (missing ? " missing" : "")} role="button" tabIndex={0}
      title={card.error ? `上次打开失败：${card.error}` : card.path}
      onClick={open} onKeyDown={e => { if (e.key === "Enter") { e.preventDefault(); open(); } }}
      onContextMenu={e => openMenu(e, cardMenu(card, current))}>
      <div className="hub-card-cover">
        <Cover card={card} />
        <div className="hub-card-flags">
          <button type="button" className={"hub-flag" + (card.pinned ? " on" : "")} title={card.pinned ? "取消置顶" : "置顶"}
            onClick={e => { e.stopPropagation(); void request("projects.pin", { path: card.path, pinned: !card.pinned }).then(reloadHub); }}><PinIcon /></button>
          <button type="button" className={"hub-flag" + (card.starred ? " on star" : "")} title={card.starred ? "取消星标" : "加星标"}
            onClick={e => { e.stopPropagation(); void request("projects.star", { path: card.path, starred: !card.starred }).then(reloadHub); }}><StarIcon filled={card.starred} /></button>
          <button type="button" className="hub-flag" title="更多" onClick={e => { e.stopPropagation(); openMenu(e, cardMenu(card, current)); }}><DotsIcon /></button>
        </div>
        {current && <span className="hub-badge now">当前</span>}
      </div>
      <div className="hub-card-body">
        <div className="hub-card-title"><span className="hub-card-name">{card.name}</span>{statusBadge(card)}</div>
        <div className="hub-card-meta">{meta.length ? meta.join(" · ") : missing ? "找不到工程文件" : "—"}</div>
        <div className="hub-card-foot">
          <span>{card.metadata?.modifiedAt ? `修改于 ${relativeTime(card.metadata.modifiedAt)}` : card.lastOpenedAt ? `打开于 ${relativeTime(card.lastOpenedAt)}` : ""}</span>
          {card.tags.length > 0 && <span className="hub-tags">{card.tags.slice(0, 3).map(t => <span key={t} className="hub-tag">{t}</span>)}</span>}
        </div>
      </div>
    </div>
  );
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

// ---------- icons (hub-only) ----------
const PinIcon = () => <svg width="13" height="13" viewBox="0 0 16 16" fill="none" stroke="currentColor" strokeWidth="1.5" strokeLinecap="round" strokeLinejoin="round"><path d="M9.5 2.5l4 4-2 1-2.5 2.5-.5 3-6-6 3-.5L8 4z" /><path d="M5.5 10.5 2.5 13.5" /></svg>;
const StarIcon = ({ filled }: { filled?: boolean }) => <svg width="13" height="13" viewBox="0 0 16 16" fill={filled ? "currentColor" : "none"} stroke="currentColor" strokeWidth="1.4" strokeLinejoin="round"><path d="M8 2.2l1.8 3.7 4 .6-2.9 2.8.7 4-3.6-1.9-3.6 1.9.7-4L2.2 6.5l4-.6z" /></svg>;
const DotsIcon = () => <svg width="13" height="13" viewBox="0 0 16 16" fill="currentColor"><circle cx="3.5" cy="8" r="1.3" /><circle cx="8" cy="8" r="1.3" /><circle cx="12.5" cy="8" r="1.3" /></svg>;
const HomeIcon = ({ size = 15 }: { size?: number }) => <svg width={size} height={size} viewBox="0 0 16 16" fill="none" stroke="currentColor" strokeWidth="1.5" strokeLinecap="round" strokeLinejoin="round"><path d="M2.5 7.5 8 3l5.5 4.5" /><path d="M4 6.5v6.5h3v-3.5h2V13h3V6.5" /></svg>;
const ClockIcon = () => <svg width="15" height="15" viewBox="0 0 16 16" fill="none" stroke="currentColor" strokeWidth="1.5" strokeLinecap="round"><circle cx="8" cy="8" r="5.5" /><path d="M8 5v3.2l2 1.3" /></svg>;
const TemplateIcon = () => <svg width="15" height="15" viewBox="0 0 16 16" fill="none" stroke="currentColor" strokeWidth="1.5" strokeLinejoin="round"><rect x="2.5" y="2.5" width="11" height="11" rx="1.5" /><path d="M2.5 6h11M6 6v7.5" /></svg>;
const HistoryIcon = () => <svg width="14" height="14" viewBox="0 0 16 16" fill="none" stroke="currentColor" strokeWidth="1.5" strokeLinecap="round" strokeLinejoin="round"><path d="M2.8 8a5.2 5.2 0 1 0 1.6-3.8" /><path d="M2.5 2.8v2.6h2.6" /><path d="M8 5.2v3l2 1.2" /></svg>;
export { HomeIcon };

// ---------- hub ----------

const SECTIONS: { id: Section; label: string; icon: JSX.Element }[] = [
  { id: "home", label: "继续", icon: <HomeIcon /> },
  { id: "recent", label: "最近", icon: <ClockIcon /> },
  { id: "all", label: "全部工程", icon: <I.Folder size={15} /> },
  { id: "templates", label: "模板", icon: <TemplateIcon /> },
  { id: "trash", label: "回收站", icon: <I.Trash size={15} /> },
];
const SORTS: { id: Sort; label: string }[] = [
  { id: "recent", label: "最近打开" }, { id: "modified", label: "修改时间" }, { id: "name", label: "名称" }, { id: "bpm", label: "BPM" },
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
  const [sort, setSort] = useState<Sort>("recent");
  const search = useRef<HTMLInputElement>(null);

  useEffect(() => {
    if (!open) return;
    const onKey = (e: KeyboardEvent) => {
      if (document.querySelector(".modal-back, .menu")) return;
      const ctrl = e.ctrlKey || e.metaKey;
      if (e.key === "Escape") {
        e.preventDefault(); e.stopImmediatePropagation();
        if (useHub.getState().creating) useHub.setState({ creating: null }); else closeHub();
      } else if (ctrl && e.key.toLowerCase() === "n") { e.preventDefault(); e.stopImmediatePropagation(); openNewProject(); }
      else if (ctrl && e.key.toLowerCase() === "f") { e.preventDefault(); e.stopImmediatePropagation(); search.current?.focus(); }
      else if (ctrl && e.key.toLowerCase() === "o" && !e.shiftKey) { e.preventDefault(); e.stopImmediatePropagation(); void browseAndOpenProject(); }
    };
    window.addEventListener("keydown", onKey, true);
    return () => window.removeEventListener("keydown", onKey, true);
  }, [open]);

  if (!open) return null;
  const hasProject = !!project && (!project.scratch || project.dirty);
  const scope = section === "all" ? "all" : "recent";
  return (
    <div className={"hub" + (creating ? " creating" : "")} role="region" aria-label="工程中心">
      <aside className="hub-rail">
        <div className="hub-brand"><div className="mark"><I.Wave size={14} /></div><div><b>AI for Music</b><span>工程中心</span></div></div>
        <button type="button" className="btn primary hub-new-btn" onClick={() => openNewProject()}><I.Plus size={14} />新建工程<kbd>Ctrl+N</kbd></button>
        <nav className="hub-nav">
          {SECTIONS.map(s => (
            <button key={s.id} type="button" className={"hub-nav-item" + (section === s.id ? " on" : "")}
              onClick={() => useHub.setState({ section: s.id })}>{s.icon}<span>{s.label}</span></button>
          ))}
        </nav>
        <div className="hub-rail-actions">
          <button type="button" className="hub-link" onClick={() => void browseAndOpenProject()}><I.Folder size={14} />打开其他工程…</button>
          <button type="button" className="hub-link" onClick={() => void importArchive()}><I.Export size={14} style={{ transform: "rotate(180deg)" }} />导入工程归档 (.zip)…</button>
        </div>
        <div className="hub-rail-spacer" />
        <StartupChoice />
        {hasProject && (
          <button type="button" className="hub-back" onClick={closeHub} title="回到正在编辑的工程 (Esc)">
            <span className={"hub-dirty" + (project?.dirty ? " on" : "")} />
            <span className="hub-back-text"><small>{project?.scratch ? "未保存的草稿" : "当前工程"}</small><b>{project?.scratch ? "未命名" : projectName}</b></span>
            <I.Chevron size={14} style={{ transform: "rotate(-90deg)" }} />
          </button>
        )}
      </aside>
      <main className="hub-main">
        {section === "home" ? <HomeSection currentPath={project?.scratch ? "" : projectPath} />
          : section === "templates" ? <TemplatesSection />
          : section === "trash" ? <TrashSection />
          : <ListSection scope={scope} title={scope === "all" ? "全部工程" : "最近"} query={query} setQuery={setQuery} tag={tag} setTag={setTag}
              sort={sort} setSort={setSort} search={search} currentPath={project?.scratch ? "" : projectPath} />}
      </main>
      {creating !== null && <NewProjectPanel initialTemplate={creating} />}
    </div>
  );
}

function StartupChoice() {
  const [action, setAction] = useState<StartupAction | null>(null);
  useEffect(() => { void backend.request<{ action: StartupAction }>("startup.get").then(r => { if (r.ok && r.result) setAction(r.result.action); }); }, []);
  if (!action) return null;
  return (
    <label className="hub-startup">
      <span>启动时</span>
      <select className="input" value={action} onChange={async e => {
        const next = e.target.value as StartupAction;
        const r = await request<{ action: StartupAction }>("startup.set", { action: next });
        if (r) setAction(r.action);
      }}>
        <option value="hub">显示工程中心</option>
        <option value="last">打开上次的工程</option>
        <option value="new">新建空白工程</option>
      </select>
    </label>
  );
}

function SectionHead({ title, count, children }: { title: string; count?: number; children?: React.ReactNode }) {
  return <header className="hub-head"><h1>{title}{count !== undefined && <span className="hub-count">{count}</span>}</h1><div className="hub-head-tools">{children}</div></header>;
}

function HomeSection({ currentPath }: { currentPath: string }) {
  const list = useProjectList("recent", "", "", "recent");
  const templates = useTemplates();
  const cards = list?.projects ?? [];
  const hero = (currentPath && cards.find(c => c.path === currentPath)) || cards.find(c => c.status === "ok") || null;
  const rest = cards.filter(c => c !== hero).slice(0, 8);
  const hour = new Date().getHours();
  const greet = hour < 5 ? "夜深了" : hour < 11 ? "早上好" : hour < 14 ? "中午好" : hour < 18 ? "下午好" : "晚上好";
  if (!list) return <div className="hub-scroll"><div className="hub-loading">正在读取工程列表…</div></div>;
  return (
    <div className="hub-scroll">
      <SectionHead title={greet}><span className="hub-sub">{cards.length ? `${cards.length} 个最近工程` : "从一个模板开始吧"}</span></SectionHead>
      {hero ? <Hero card={hero} current={hero.path === currentPath} /> : <EmptyWelcome />}
      {rest.length > 0 && <>
        <div className="hub-row-head"><h2>最近</h2><button type="button" className="hub-link" onClick={() => useHub.setState({ section: "recent" })}>查看全部 →</button></div>
        <div className="hub-grid">{rest.map(c => <ProjectTile key={c.path} card={c} current={c.path === currentPath} />)}</div>
      </>}
      <div className="hub-row-head"><h2>从模板开始</h2><button type="button" className="hub-link" onClick={() => useHub.setState({ section: "templates" })}>管理模板 →</button></div>
      <div className="hub-templates compact">{templates.map(t => <TemplateTile key={t.id} template={t} onPick={() => openNewProject(t.id)} />)}</div>
    </div>
  );
}

function Hero({ card, current }: { card: ProjectCard; current: boolean }) {
  const m = card.metadata;
  const facts: [string, string][] = m ? [
    ["速度", `${Math.round(m.bpm * 100) / 100} BPM`], ["调号", keyLabel(m.key) || "未设"], ["拍号", `${m.timeSig.numerator}/${m.timeSig.denominator}`],
    ["时长", durationLabel(m.lengthSeconds)], ["轨道", `${m.trackCount}`], ["采样率", `${(m.sampleRate / 1000).toFixed(1).replace(/\.0$/, "")} kHz`],
  ] : [];
  return (
    <section className="hub-hero" onContextMenu={e => openMenu(e, cardMenu(card, current))}>
      <div className="hub-hero-cover" onClick={() => current ? closeHub() : void openProjectPath(card.path)} role="button" tabIndex={-1}>
        <Cover card={card} large />
      </div>
      <div className="hub-hero-info">
        <div className="hub-hero-kicker">{current ? "正在编辑" : "上次打开"} · {relativeTime(card.lastOpenedAt || m?.modifiedAt || 0)}</div>
        <h2 className="hub-hero-name">{card.name}{statusBadge(card)}</h2>
        {facts.length > 0 && <dl className="hub-facts">{facts.map(([k, v]) => <div key={k}><dt>{k}</dt><dd>{v}</dd></div>)}</dl>}
        {card.recoverable && <div className="hub-note warn">上次没有正常关闭，打开时可以选择恢复较新的自动保存。</div>}
        {card.lastOpenResult === "failed" && card.error && <div className="hub-note bad">上次打开失败：{translateError(card.error)}</div>}
        <div className="hub-hero-actions">
          <button type="button" className="btn primary" onClick={() => current ? closeHub() : void openProjectPath(card.path)}>{current ? "回到工程" : "继续工作"}</button>
          <button type="button" className="btn" onClick={() => openVersions(card.path, card.name)}><HistoryIcon />历史版本</button>
          <button type="button" className="btn flat" onClick={() => void request("project.reveal", { path: card.path })}>在资源管理器中显示</button>
          <button type="button" className="btn flat icon" title="更多" onClick={e => openMenu(e, cardMenu(card, current))}><DotsIcon /></button>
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
          <button type="button" className="btn primary" onClick={() => openNewProject()}><I.Plus size={14} />新建工程</button>
          <button type="button" className="btn" onClick={() => void browseAndOpenProject()}><I.Folder size={14} />打开工程…</button>
        </div>
      </div>
    </section>
  );
}

function ListSection(p: {
  scope: "recent" | "all"; title: string; query: string; setQuery: (v: string) => void; tag: string; setTag: (v: string) => void;
  sort: Sort; setSort: (v: Sort) => void; search: React.RefObject<HTMLInputElement>; currentPath: string;
}) {
  const list = useProjectList(p.scope, p.query.trim(), p.tag, p.sort);
  const unfiltered = useProjectList(p.scope, "", "", "recent");
  const tags = allTags(unfiltered?.projects ?? []);
  const cards = list?.projects ?? [];
  const pinned = cards.filter(c => c.pinned || c.starred);
  const others = cards.filter(c => !(c.pinned || c.starred));
  return (
    <div className="hub-scroll">
      <SectionHead title={p.title} count={list ? cards.length : undefined}>
        <div className="hub-search"><I.Search size={14} /><input ref={p.search} className="input" placeholder="搜索名称或标签  Ctrl+F" value={p.query}
          onChange={e => p.setQuery(e.target.value)} onKeyDown={e => { if (e.key === "Escape" && p.query) { e.stopPropagation(); e.preventDefault(); p.setQuery(""); } }} />
          {p.query && <button type="button" className="hub-search-clear" title="清除" onClick={() => p.setQuery("")}><I.X size={12} /></button>}</div>
        <select className="input" value={p.sort} onChange={e => p.setSort(e.target.value as Sort)} title="排序">
          {SORTS.map(s => <option key={s.id} value={s.id}>{s.label}</option>)}
        </select>
      </SectionHead>
      {tags.length > 0 && <div className="hub-chips">
        <button type="button" className={"hub-chip" + (!p.tag ? " on" : "")} onClick={() => p.setTag("")}>全部</button>
        {tags.map(t => <button key={t} type="button" className={"hub-chip" + (p.tag === t ? " on" : "")} onClick={() => p.setTag(p.tag === t ? "" : t)}>{t}</button>)}
      </div>}
      {p.scope === "all" && list && <FolderBar folders={list.folders} />}
      {!list ? <div className="hub-loading">正在读取…</div>
        : !cards.length ? <div className="hub-empty">{p.query || p.tag ? "没有符合条件的工程" : p.scope === "all" ? "工程文件夹里还没有工程" : "还没有最近打开的工程"}</div>
        : <>
          {pinned.length > 0 && <><div className="hub-row-head"><h2>置顶与星标</h2></div>
            <div className="hub-grid">{pinned.map(c => <ProjectTile key={c.path} card={c} current={c.path === p.currentPath} />)}</div></>}
          {others.length > 0 && <>{pinned.length > 0 && <div className="hub-row-head"><h2>其他</h2></div>}
            <div className="hub-grid">{others.map(c => <ProjectTile key={c.path} card={c} current={c.path === p.currentPath} />)}</div></>}
        </>}
    </div>
  );
}

function FolderBar({ folders }: { folders: string[] }) {
  const extra = folders.slice(1);
  const set = async (next: string[]) => { if (await request("projects.folders_set", { folders: next })) reloadHub(); };
  return (
    <div className="hub-folders">
      <span className="label">扫描的文件夹</span>
      {folders.map((f, i) => (
        <span key={f} className="hub-folder" title={f}><I.Folder size={12} />{i === 0 ? "工程（默认）" : baseName(f)}
          {i > 0 && <button type="button" title="不再扫描这个文件夹" onClick={() => void set(extra.filter(x => x !== f))}><I.X size={11} /></button>}</span>
      ))}
      <button type="button" className="hub-link" onClick={async () => {
        const f = await backend.dialog("choose_folder", "添加要扫描的工程文件夹");
        if (f) await set([...extra, f]);
      }}><I.Plus size={12} />添加文件夹</button>
    </div>
  );
}

function TemplateTile({ template, onPick, selected, onDelete }: { template: ProjectTemplate; onPick: () => void; selected?: boolean; onDelete?: () => void }) {
  const info = templateLabel(template);
  return (
    <button type="button" className={"hub-template" + (selected ? " on" : "")} onClick={onPick} title={info.tip}
      onContextMenu={onDelete ? e => openMenu(e, [{ label: "删除模板", danger: true, action: onDelete }]) : undefined}>
      <span className="hub-template-art" data-id={template.builtin ? template.id : "custom"}><TemplateArt id={template.builtin ? template.id : "custom"} /></span>
      <span className="hub-template-text"><b>{info.name}</b><small>{info.tip}</small></span>
      {onDelete && <span className="hub-template-del" role="button" title="删除模板" onClick={e => { e.stopPropagation(); onDelete(); }}><I.Trash size={12} /></span>}
    </button>
  );
}

function TemplateArt({ id }: { id: string }) {
  const lanes: Record<string, [number, number, number][]> = {
    blank: [],
    arrangement: [[0, 0.9, 0], [0.1, 0.8, 1], [0, 1, 2], [0, 1, 3]],
    beat: [[0, 0.25, 0], [0.25, 0.5, 0], [0.5, 0.75, 0], [0.75, 1, 0], [0, 1, 1], [0.2, 0.6, 2]],
    vocals: [[0.15, 0.55, 0], [0.6, 0.95, 0], [0.2, 0.5, 1], [0.62, 0.9, 1]],
    mix: [[0, 1, 0], [0, 1, 1], [0, 1, 2]],
    custom: [[0, 0.6, 0], [0.3, 1, 1], [0.1, 0.8, 2]],
  };
  const rows = lanes[id] ?? lanes.custom;
  return <svg viewBox="0 0 48 32" width="48" height="32" aria-hidden>
    {id === "blank" ? <path d="M24 10v12M18 16h12" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" />
      : rows.map(([a, b, lane], i) => <rect key={i} x={4 + a * 40} y={5 + lane * 6} width={Math.max(2, (b - a) * 40 - 1)} height={4} rx={1.2} fill="currentColor" opacity={0.45 + 0.15 * (lane % 3)} />)}
  </svg>;
}

function TemplatesSection() {
  const templates = useTemplates();
  const isScratch = useStore(s => !!s.session?.project?.scratch && !s.session?.project?.dirty);
  const groups = useMemo(() => {
    const m = new Map<string, ProjectTemplate[]>();
    for (const t of templates) { const c = t.builtin ? templateLabel(t).category : "我的模板"; m.set(c, [...(m.get(c) ?? []), t]); }
    return [...m.entries()];
  }, [templates]);
  const remove = async (t: ProjectTemplate) => {
    if (!(await askConfirm({ title: "删除模板", body: `删除模板「${t.name}」？用它建好的工程不受影响。`, ok: "删除", danger: true }))) return;
    if (await request("template.delete", { id: t.id })) reloadHub();
  };
  return (
    <div className="hub-scroll">
      <SectionHead title="模板" count={templates.length}>
        <button type="button" className="btn" disabled={isScratch} title={isScratch ? "先打开或编辑一个工程" : undefined} onClick={openTemplateSave}><I.Save size={14} />把当前工程存为模板…</button>
      </SectionHead>
      {groups.map(([cat, list]) => (
        <div key={cat}>
          <div className="hub-row-head"><h2>{cat}</h2></div>
          <div className="hub-templates">{list.map(t => <TemplateTile key={t.id} template={t} onPick={() => openNewProject(t.id)} onDelete={t.builtin ? undefined : () => void remove(t)} />)}</div>
        </div>
      ))}
      {!templates.some(t => !t.builtin) && <div className="hub-empty small">把常用的轨道、音色和路由存成模板，新建时就能直接用。</div>}
    </div>
  );
}

function TrashSection() {
  const version = useHub(s => s.version);
  const [rows, setRows] = useState<ProjectTrashEntry[] | null>(null);
  useEffect(() => { void backend.request<ProjectTrashEntry[]>("projects.trash_list").then(r => { if (r.ok && r.result) setRows(r.result); }); }, [version]);
  const empty = async () => {
    if (!rows?.length) return;
    if (!(await askConfirm({ title: "清空回收站", body: `永久删除回收站里的 ${rows.length} 个工程及其素材？这一步无法撤销。`, ok: "永久删除", danger: true }))) return;
    if (await request("projects.trash_empty")) { toast("回收站已清空"); reloadHub(); }
  };
  return (
    <div className="hub-scroll">
      <SectionHead title="回收站" count={rows?.length}>
        <button type="button" className="btn danger" disabled={!rows?.length} onClick={() => void empty()}><I.Trash size={14} />清空回收站…</button>
      </SectionHead>
      <p className="hub-sub block">删除的工程会先放在这里，包括素材和历史版本。恢复后回到原来的位置。</p>
      {!rows ? <div className="hub-loading">正在读取…</div> : !rows.length ? <div className="hub-empty">回收站是空的</div> : (
        <div className="hub-trash">
          {rows.map(r => (
            <div key={r.id} className="hub-trash-row">
              <I.Folder size={16} />
              <div className="hub-trash-text"><b>{r.name}</b><small title={r.path}>{projectFolder(r.path)}</small></div>
              <span className="hub-trash-time">删除于 {relativeTime(r.trashedAt)}</span>
              <button type="button" className="btn" onClick={async () => { if (await request("project.restore_trash", { id: r.id })) { toast(`已恢复「${r.name}」`); reloadHub(); } }}>恢复</button>
            </div>
          ))}
        </div>
      )}
    </div>
  );
}

// ---------- new project panel ----------

const TIME_SIGS: [number, number][] = [[4, 4], [3, 4], [2, 4], [5, 4], [6, 8], [7, 8], [9, 8], [12, 8]];
const NEW_PREFS = "afm.hub.new";
type NewPrefs = { bpm: number; root: number; mode: string; ts: string; sampleRate: 44100 | 48000 | 96000; location: string };
function loadPrefs(): Partial<NewPrefs> { try { return JSON.parse(localStorage.getItem(NEW_PREFS) ?? "{}"); } catch { return {}; } }
function savePrefs(p: NewPrefs) { try { localStorage.setItem(NEW_PREFS, JSON.stringify(p)); } catch { /* storage blocked */ } }

function NewProjectPanel({ initialTemplate }: { initialTemplate: string }) {
  const templates = useTemplates();
  const saved = useMemo(loadPrefs, []);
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
  useEffect(() => { setTemplate(initialTemplate || "blank"); }, [initialTemplate]);
  useEffect(() => { void libraryRoot().then(r => setDefaultLocation(r)); nameRef.current?.focus(); }, []);
  const where = location || defaultLocation;
  const bpmValue = Number(bpm);
  const bpmOk = Number.isFinite(bpmValue) && bpmValue >= 20 && bpmValue <= 999;
  const problem = nameProblem(name);
  const create = async () => {
    if (busy || problem || !bpmOk) return;
    setBusy(true);
    const [numerator, denominator] = ts.split("/").map(Number);
    const params: Record<string, unknown> = {
      template, bpm: bpmValue, timeSig: { numerator, denominator }, sampleRate,
      ...(name.trim() ? { name: name.trim() } : {}), ...(location ? { location } : {}),
      ...(mode !== "off" ? { key: { root, mode } } : {}),
    };
    const r = await projectAction("project.create", params, "新建工程");
    setBusy(false);
    if (r) {
      savePrefs({ bpm: bpmValue, root, mode, ts, sampleRate, location });
      closeHub();
      toast(`已新建「${useStore.getState().session?.projectName ?? name}」`);
    }
  };
  return (
    <aside className="hub-new" aria-label="新建工程" onKeyDown={e => { if (e.key === "Enter" && (e.target as HTMLElement).tagName === "INPUT") { e.preventDefault(); void create(); } }}>
      <header className="hub-new-head"><h2>新建工程</h2><button type="button" className="btn flat icon" title="关闭 (Esc)" onClick={() => useHub.setState({ creating: null })}><I.X /></button></header>
      <div className="hub-new-body">
        <div className="label">模板</div>
        <div className="hub-new-templates">
          {templates.map(t => <TemplateTile key={t.id} template={t} selected={t.id === template} onPick={() => setTemplate(t.id)} />)}
        </div>
        <div className="hub-field">
          <label className="label" htmlFor="hub-name">名称</label>
          <input id="hub-name" ref={nameRef} className="input" placeholder="未命名（自动编号）" value={name} onChange={e => setName(e.target.value)} maxLength={120} />
          {problem && <div className="hub-field-err">{problem}</div>}
        </div>
        <div className="hub-field">
          <span className="label">位置</span>
          <div className="hub-location">
            <span className="hub-location-path" title={where}>{where ? where : "工程文件夹"}</span>
            <button type="button" className="btn small" onClick={async () => { const f = await backend.dialog("choose_folder", "新工程放在哪个文件夹"); if (f) setLocation(f); }}>更改…</button>
            {location && <button type="button" className="btn small flat" title="用默认工程文件夹" onClick={() => setLocation("")}>默认</button>}
          </div>
          <div className="hub-field-hint">会在这里新建一个以工程名命名的文件夹。点“创建”之前不会写入磁盘。</div>
        </div>
        <div className="hub-field-grid">
          <div className="hub-field">
            <label className="label" htmlFor="hub-bpm">速度 BPM</label>
            <input id="hub-bpm" className={"input" + (bpmOk ? "" : " bad")} inputMode="decimal" value={bpm} onChange={e => setBpm(e.target.value)}
              onKeyDown={e => { if (e.key === "ArrowUp" || e.key === "ArrowDown") { e.preventDefault(); const d = (e.key === "ArrowUp" ? 1 : -1) * (e.shiftKey ? 10 : 1); setBpm(String(Math.min(999, Math.max(20, (bpmOk ? bpmValue : 120) + d)))); } }} />
          </div>
          <div className="hub-field">
            <label className="label" htmlFor="hub-ts">拍号</label>
            <select id="hub-ts" className="input" value={ts} onChange={e => setTs(e.target.value)}>
              {TIME_SIGS.map(([n, d]) => <option key={`${n}/${d}`} value={`${n}/${d}`}>{n}/{d}</option>)}
            </select>
          </div>
          <div className="hub-field">
            <label className="label" htmlFor="hub-key">调号</label>
            <div className="hub-key">
              <select id="hub-key" className="input" value={root} disabled={mode === "off"} onChange={e => setRoot(Number(e.target.value))}>
                {NOTE_NAMES.map((n, i) => <option key={n} value={i}>{n}</option>)}
              </select>
              <select className="input" value={mode} onChange={e => setMode(e.target.value)} aria-label="调式">
                <option value="off">不设</option>
                {["major", "minor", "dorian", "mixolydian", "phrygian", "lydian", "harmonic", "blues"].map(m => <option key={m} value={m}>{MODE_LABELS[m]}</option>)}
              </select>
            </div>
          </div>
          <div className="hub-field">
            <label className="label" htmlFor="hub-sr">采样率</label>
            <select id="hub-sr" className="input" value={sampleRate} onChange={e => setSampleRate(Number(e.target.value) as 44100 | 48000 | 96000)}>
              <option value={44100}>44.1 kHz</option><option value={48000}>48 kHz</option><option value={96000}>96 kHz</option>
            </select>
          </div>
        </div>
        <div className="hub-field-hint">采样率用于离线导出；实时播放仍按声卡设置。</div>
      </div>
      <footer className="hub-new-foot">
        <button type="button" className="btn flat" onClick={() => useHub.setState({ creating: null })}>取消</button>
        <button type="button" className="btn primary" disabled={busy || !!problem || !bpmOk} onClick={() => void create()}>{busy ? "正在创建…" : "创建"}</button>
      </footer>
    </aside>
  );
}

// ---------- dialogs ----------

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

function UnsavedPrompt() {
  const ask = useUnsaved(s => s.ask);
  const saveRef = useRef<HTMLButtonElement>(null);
  useEffect(() => { if (ask) setTimeout(() => saveRef.current?.focus(), 0); }, [ask]);
  const done = useCallback((c: UnsavedChoice | null) => { ask?.resolve(c); useUnsaved.setState({ ask: null }); }, [ask]);
  if (!ask) return null;
  return (
    <Modal label="未保存的改动" className="hub-confirm" onClose={() => done(null)}>
      <div className="hub-confirm-body">
        <div className="hub-confirm-icon warn"><I.Save size={20} /></div>
        <div>
          <h3>保存对「{ask.name || "未命名"}」的改动吗？</h3>
          <p>{ask.verb}前，工程里还有没保存的改动。选“不保存”会保留上次手动保存的版本，自动保存的快照仍可在历史版本里找到。</p>
        </div>
      </div>
      <footer className="hub-confirm-foot">
        <button type="button" className="btn flat" onClick={() => done(null)}>取消</button>
        <span style={{ flex: 1 }} />
        <button type="button" className="btn" onClick={() => done("discard")}>不保存</button>
        <button type="button" ref={saveRef} className="btn primary" onClick={() => done("save")}>保存</button>
      </footer>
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
    <Modal label={ask.title} className="hub-confirm" onClose={() => done(null)}>
      <form onSubmit={e => { e.preventDefault(); if (!err && value.trim()) done(value); }}>
        <div className="hub-prompt-body">
          <h3>{ask.title}</h3>
          <label className="label" htmlFor="hub-prompt">{ask.label}</label>
          <input id="hub-prompt" ref={ref} className="input" value={value} onChange={e => setValue(e.target.value)} />
          {err ? <div className="hub-field-err">{err}</div> : ask.hint && <div className="hub-field-hint">{ask.hint}</div>}
        </div>
        <footer className="hub-confirm-foot"><span style={{ flex: 1 }} />
          <button type="button" className="btn flat" onClick={() => done(null)}>取消</button>
          <button type="submit" className="btn primary" disabled={!!err || !value.trim()}>{ask.ok}</button>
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
    <Modal label={ask.title} className="hub-confirm" onClose={() => done(false)}>
      <div className="hub-confirm-body">
        <div className={"hub-confirm-icon" + (ask.danger ? " bad" : "")}><I.Trash size={20} /></div>
        <div><h3>{ask.title}</h3><p>{ask.body}</p></div>
      </div>
      <footer className="hub-confirm-foot"><span style={{ flex: 1 }} />
        <button type="button" className="btn flat" onClick={() => done(false)}>取消</button>
        <button type="button" className={"btn " + (ask.danger ? "danger-solid" : "primary")} onClick={() => done(true)}>{ask.ok}</button>
      </footer>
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
    const saved = loadPrefs().location;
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
    <Modal label="保存工程" className="hub-confirm" onClose={close}>
      <form onSubmit={e => { e.preventDefault(); void submit(); }}>
        <div className="hub-prompt-body">
          <h3>保存工程</h3>
          <label className="label" htmlFor="hub-save-name">名称</label>
          <input id="hub-save-name" ref={ref} className="input" placeholder="给工程起个名字" value={name} onChange={e => setName(e.target.value)} maxLength={120} />
          {problem && <div className="hub-field-err">{problem}</div>}
          <span className="label" style={{ marginTop: 10 }}>位置</span>
          <div className="hub-location">
            <span className="hub-location-path" title={location}>{location || "工程文件夹"}</span>
            <button type="button" className="btn small" onClick={async () => { const f = await backend.dialog("choose_folder", "保存到哪个文件夹"); if (f) setLocation(f); }}>更改…</button>
          </div>
          <div className="hub-field-hint">{location && name.trim() && !problem ? `会保存到 ${joinPath(location, name.trim())}` : "会在所选位置新建一个以工程名命名的文件夹。"}</div>
        </div>
        <footer className="hub-confirm-foot"><span style={{ flex: 1 }} />
          <button type="button" className="btn flat" onClick={close}>取消</button>
          <button type="submit" className="btn primary" disabled={!name.trim() || !!problem || !location || busy}>{busy ? "正在保存…" : "保存"}</button>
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
    if (!(await askConfirm({ title: "恢复到这个版本", body: `用 ${dateTimeLabel(v.createdAt)} 的${v.kind === "manual" ? "手动保存" : "自动保存"}替换「${name}」并打开。之后保存就会以这个版本为准。`, ok: "恢复" }))) return;
    setBusy(true);
    const r = await projectAction("project.version_restore", { id: v.id, path }, "恢复历史版本");
    setBusy(false);
    if (r) { close(); closeHub(); toast(`已恢复到 ${dateTimeLabel(v.createdAt)}`); }
  };
  return (
    <Modal label="历史版本" className="hub-versions" onClose={close}>
      <header className="hub-dialog-head"><HistoryIcon /><h3>历史版本 · {name}</h3><span style={{ flex: 1 }} /><button type="button" className="btn flat icon" onClick={close} title="关闭"><I.X /></button></header>
      <div className="hub-dialog-body">
        <p className="hub-sub block">每次手动保存都会留一份；自动保存轮换保留最近几份（在设置里调整份数）。打开副本不会影响原工程。</p>
        {!rows ? <div className="hub-loading">正在读取…</div> : !rows.length ? <div className="hub-empty small">还没有历史版本。保存一次工程后就会出现在这里。</div>
          : [...groups.entries()].map(([day, list]) => (
            <div key={day} className="hub-ver-group">
              <div className="label">{day}</div>
              {list.map(v => (
                <div key={v.id} className="hub-ver-row">
                  <span className={"hub-ver-kind " + v.kind}>{v.kind === "manual" ? "手动" : "自动"}</span>
                  <span className="hub-ver-time">{dateTimeLabel(v.createdAt).slice(11)}</span>
                  <span className="hub-ver-size">{bytesLabel(v.bytes)}</span>
                  <span style={{ flex: 1 }} />
                  <button type="button" className="btn small" disabled={busy} onClick={() => void openCopy(v)}>作为副本打开</button>
                  <button type="button" className="btn small" disabled={busy} onClick={() => void restore(v)}>恢复</button>
                </div>
              ))}
            </div>
          ))}
        {path === currentPath && <div className="hub-field-hint">恢复当前工程时，如果有未保存的改动，会先问你是否保存。</div>}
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
    <div key={m.path} className={"hub-media-row " + m.status}>
      {m.status === "external" ? <input type="checkbox" checked={picked.has(m.path)} onChange={e => {
        const next = new Set(picked); if (e.target.checked) next.add(m.path); else next.delete(m.path); setPicked(next);
      }} aria-label={`收集 ${m.name}`} /> : <span className="hub-media-dot" />}
      <div className="hub-media-text"><b>{m.name}</b><small title={m.path}>{m.path}</small></div>
      <span className="hub-media-refs">{m.references > 1 ? `${m.references} 处` : ""}</span>
      <span className="hub-media-size">{bytesLabel(m.bytes)}</span>
      {m.status === "missing" && <button type="button" className="btn small" onClick={() => void locate(m)}>定位…</button>}
    </div>
  );
  return (
    <Modal label="工程素材" className="hub-media" onClose={close}>
      <header className="hub-dialog-head"><I.Wave size={15} /><h3>工程素材</h3><span style={{ flex: 1 }} /><button type="button" className="btn flat icon" onClick={close} title="关闭"><I.X /></button></header>
      <div className="hub-dialog-body">
        {!rows ? <div className="hub-loading">正在检查素材…</div> : !rows.length ? <div className="hub-empty small">工程里还没有引用音频文件。</div> : <>
          <div className="hub-media-summary">
            <span className="hub-badge ok">工程内 {internal.length}</span>
            <span className={"hub-badge" + (external.length ? " warn" : "")}>外部 {external.length}</span>
            <span className={"hub-badge" + (missing.length ? " bad" : "")}>失联 {missing.length}</span>
          </div>
          {missing.length > 0 && <section className="hub-media-sec">
            <div className="hub-media-sec-head"><h4>失联</h4><span className="hub-sub">文件被移动或删除，播放时会是静音</span><span style={{ flex: 1 }} />
              <button type="button" className="btn small" disabled={busy} onClick={() => void search()}><I.Search size={12} />在文件夹中批量查找…</button></div>
            {missing.map(row)}
          </section>}
          {external.length > 0 && <section className="hub-media-sec">
            <div className="hub-media-sec-head"><h4>工程外部</h4><span className="hub-sub">收集后会拷进工程的 Assets 文件夹，可以撤销</span></div>
            {external.map(row)}
          </section>}
          {internal.length > 0 && <section className="hub-media-sec">
            <div className="hub-media-sec-head"><h4>已在工程内</h4></div>
            {internal.map(row)}
          </section>}
        </>}
      </div>
      <footer className="hub-confirm-foot">
        <button type="button" className="btn flat" onClick={() => void exportArchive()}><I.Export size={13} />导出带素材的 zip…</button>
        <span style={{ flex: 1 }} />
        <button type="button" className="btn flat" onClick={close}>关闭</button>
        <button type="button" className="btn primary" disabled={busy || !picked.size} onClick={() => void collect()}>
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
    <Modal label="存为模板" className="hub-confirm" onClose={close}>
      <form onSubmit={e => { e.preventDefault(); void submit(); }}>
        <div className="hub-prompt-body">
          <h3>把当前工程存为模板</h3>
          <label className="label" htmlFor="hub-tpl-name">模板名称</label>
          <input id="hub-tpl-name" className="input" autoFocus value={name} onChange={e => setName(e.target.value)} maxLength={80} />
          <label className="label" htmlFor="hub-tpl-cat" style={{ marginTop: 10 }}>分类</label>
          <select id="hub-tpl-cat" className="input" value={category} onChange={e => setCategory(e.target.value)}>
            {["我的模板", "作曲", "录音", "混音", "现场"].map(c => <option key={c} value={c}>{c}</option>)}
          </select>
          <label className="hub-check"><input type="checkbox" checked={includeMedia} onChange={e => setIncludeMedia(e.target.checked)} />连同音频素材一起保存</label>
          <div className="hub-field-hint">默认只保存轨道、音色、效果和路由，去掉录音和音频片段。</div>
        </div>
        <footer className="hub-confirm-foot"><span style={{ flex: 1 }} />
          <button type="button" className="btn flat" onClick={close}>取消</button>
          <button type="submit" className="btn primary" disabled={!name.trim()}>保存模板</button>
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
