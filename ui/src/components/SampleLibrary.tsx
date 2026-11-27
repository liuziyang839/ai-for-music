// Sample library (Cubase MediaBay / Logic Loop Browser): scan your sample folders once, then search,
// filter by category, pack, tempo and key, audition (optionally in tempo) and drag into the project.
import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import { create } from "zustand";
import type { LibraryCategory, LibraryItem, LibraryTreeNode } from "../bridge/types";
import { backend, cmd, useStore } from "../store";
import * as I from "./Icons";
import { Select } from "./Select";
import "./sample-library.css";

export const SAMPLE_DRAG = "application/x-afm-sample";
export const CATEGORY_LABELS: Record<string, string> = {
  kick: "底鼓", snare: "军鼓", clap: "拍手", hihat_closed: "闭镲", hihat_open: "开镲", tom: "通鼓", crash: "强音镲", ride: "叮叮镲",
  cymbal: "镲片", perc: "打击乐", "808": "808", bass: "贝斯", synth: "合成器", keys: "键盘", guitar: "吉他", vocal: "人声", fx: "音效",
  fill: "加花", loop_drum: "鼓 Loop", loop_melodic: "旋律 Loop", other: "其他",
  brass: "铜管", strings: "弦乐", woodwind: "木管", drum: "鼓（其他）", melodic: "旋律", ambience: "氛围 / 自然音", pad: "铺底", lead: "主音",
};
export const categoryLabel = (c: string) => CATEGORY_LABELS[c] ?? c;
const KINDS: { id: "" | LibraryItem["kind"]; label: string }[] = [{ id: "", label: "全部" }, { id: "oneshot", label: "单发" }, { id: "loop", label: "Loop" }, { id: "midi", label: "MIDI" }];
const PAGE = 150;

/** Which browser page is showing; lets menus and shortcuts open the sample library directly. */
export const useBrowserPage = create<{ page: "plugins" | "samples" }>(() => ({ page: "plugins" }));
export const openSampleLibrary = () => { useBrowserPage.setState({ page: "samples" }); useStore.getState().set({ browserOpen: true, presetsOpen: false }); };

type Preview = { path: string; until: number } | null;
const usePreview = create<{ now: Preview }>(() => ({ now: null }));
let previewTimer = 0;
export async function previewSample(item: Pick<LibraryItem, "path" | "kind" | "bpm">, sync: boolean) {
  const cur = usePreview.getState().now;
  clearTimeout(previewTimer);
  if (cur?.path === item.path) { await stopPreview(); return; }
  const r = await backend.request<{ active: boolean; durationSeconds: number }>("library.preview",
    { path: item.path, on: true, ...(sync && item.kind === "loop" && item.bpm ? { syncToTempo: true } : {}) });
  if (!r.ok || !r.result) { useStore.getState().toast(r.error ?? "无法试听", "error"); return; }
  const ms = Math.max(200, r.result.durationSeconds * 1000);
  usePreview.setState({ now: { path: item.path, until: Date.now() + ms } });
  previewTimer = window.setTimeout(() => { if (usePreview.getState().now?.path === item.path) usePreview.setState({ now: null }); }, ms + 120);
}
export async function stopPreview() {
  clearTimeout(previewTimer);
  usePreview.setState({ now: null });
  await backend.request("library.preview", { on: false });
}
export const usePreviewing = (path: string) => usePreview((s) => s.now?.path === path);

/** Arranger drop: audio → audio track (or a new one), one-shot on an instrument track → sampler, MIDI → MIDI import. */
export async function dropSample(item: LibraryItem, target: { trackId: string | null; kind?: string; startBeat: number }) {
  if (item.kind === "midi") return cmd("midi.import", { path: item.path, startBeat: target.startBeat, ...(target.trackId ? { trackId: target.trackId } : {}) });
  if (target.kind === "instrument" && target.trackId) return cmd("sampler.load", { path: item.path, trackId: target.trackId, mode: item.kind === "loop" ? "classic" : "one_shot" });
  let trackId = target.kind === "audio" ? target.trackId : null;
  if (!trackId) {
    const r = await cmd<{ trackId: string }>("track.add", { name: item.filename.replace(/\.[^.]+$/, ""), kind: "audio" });
    if (!r) return;
    trackId = r.trackId;
  }
  return cmd("audio.import", { trackId, path: item.path, startBeat: target.startBeat });
}

export function useCategories(version: number) {
  const [list, setList] = useState<LibraryCategory[]>([]);
  useEffect(() => { void backend.request<{ categories: LibraryCategory[] }>("library.categories").then((r) => { if (r.ok && r.result) setList(r.result.categories); }); }, [version]);
  return list;
}

export function SampleBrowser() {
  const [folders, setFolders] = useState<string[] | null>(null);
  const [version, setVersion] = useState(0);
  const [scan, setScan] = useState<{ jobId: string; progress: number; scanned: number } | null>(null);
  const [query, setQuery] = useState("");
  const [kind, setKind] = useState<"" | LibraryItem["kind"]>("");
  const [category, setCategory] = useState("");
  const [pack, setPack] = useState("");
  const [favorites, setFavorites] = useState(false);
  const [sync, setSync] = useState(true);
  const [items, setItems] = useState<LibraryItem[]>([]);
  const [total, setTotal] = useState(0);
  const [cursor, setCursor] = useState(-1);
  // Folder view (Splice / MediaBay style): browse the packs' own folder structure.
  const [view, setView] = useState<"cats" | "folders">(() => { try { return (localStorage.getItem("afm.lib.view") as "cats" | "folders") || "folders"; } catch { return "folders"; } });
  const [folder, setFolder] = useState<string | null>(null);
  const [crumbs, setCrumbs] = useState<{ path: string; name: string }[]>([]);
  const [children, setChildren] = useState<LibraryTreeNode[]>([]);
  const setViewKept = (v: "cats" | "folders") => { setView(v); try { localStorage.setItem("afm.lib.view", v); } catch { /* storage blocked */ } };
  useEffect(() => {
    if (view !== "folders") return;
    let live = true;
    void backend.request<{ folders: LibraryTreeNode[] }>("library.tree", folder ? { folder } : {}).then((r) => { if (live) setChildren(r.ok && r.result ? r.result.folders : []); });
    return () => { live = false; };
  }, [view, folder, version]);
  const enter = (node: LibraryTreeNode) => { setFolder(node.path); setCrumbs((c) => [...c, { path: node.path, name: node.name }]); setCategory(""); };
  const goTo = (index: number) => { if (index < 0) { setFolder(null); setCrumbs([]); } else { setFolder(crumbs[index].path); setCrumbs(crumbs.slice(0, index + 1)); } };
  const categories = useCategories(version);
  const packs = useMemo(() => [...new Set(categories.flatMap((c) => c.packs))].sort((a, b) => a.localeCompare(b)), [categories]);
  const listRef = useRef<HTMLDivElement>(null);

  useEffect(() => { void backend.request<{ folders: string[] }>("library.folders_get").then((r) => setFolders(r.ok && r.result ? r.result.folders : [])); }, []);
  const search = useCallback(async (offset: number) => {
    const r = await backend.request<{ total: number; items: LibraryItem[] }>("library.search", {
      ...(query.trim() ? { query: query.trim() } : {}), ...(kind ? { kind } : {}), ...(category ? { category } : {}),
      ...(favorites ? { favorites: true } : {}), ...(pack && view === "cats" ? { pack } : {}), ...(view === "folders" && folder ? { folder, recursive: true } : {}), limit: PAGE, offset,
    });
    if (!r.ok || !r.result) return;
    const result = r.result;
    setTotal(result.total);
    setItems((prev) => offset ? [...prev, ...result.items] : result.items);
    if (!offset) setCursor(-1);
  }, [query, kind, category, favorites, pack, view, folder]);
  useEffect(() => { const t = setTimeout(() => void search(0), query ? 140 : 0); return () => clearTimeout(t); }, [search, version, query]);
  useEffect(() => () => { void stopPreview(); }, []);

  const startScan = async (list?: string[]) => {
    const r = await backend.request<{ jobId: string; progress: number; scanned: number }>("library.scan", list ? { folders: list } : {});
    if (!r.ok || !r.result) { useStore.getState().toast(r.error ?? "无法扫描", "error"); return; }
    setScan({ jobId: r.result.jobId, progress: r.result.progress ?? 0, scanned: r.result.scanned ?? 0 });
  };
  useEffect(() => {
    if (!scan) return;
    const t = setInterval(async () => {
      const r = await backend.request<{ running: boolean; progress: number; scanned: number; result?: { ok: boolean; total?: number; error?: string; cancelled?: boolean } }>("jobs.get", { jobId: scan.jobId });
      if (!r.ok || !r.result) return;
      if (r.result.running) { setScan({ ...scan, progress: r.result.progress ?? 0, scanned: r.result.scanned ?? 0 }); return; }
      setScan(null);
      setVersion((v) => v + 1);
      const res = r.result.result;
      if (res?.ok) useStore.getState().toast(`采样库已更新：共 ${res.total ?? 0} 个文件`);
      else if (!res?.cancelled) useStore.getState().toast(res?.error ?? "扫描失败", "error");
    }, 500);
    return () => clearInterval(t);
  }, [scan]);

  const addFolder = async () => {
    const f = await backend.dialog("choose_folder", "选择采样文件夹（例如音色包所在的目录）");
    if (!f) return;
    const next = [...new Set([...(folders ?? []), f])];
    const r = await backend.request<{ folders: string[] }>("library.folders_set", { folders: next });
    if (r.ok && r.result) { setFolders(r.result.folders); await startScan(); }
  };
  const removeFolder = async (f: string) => {
    const r = await backend.request<{ folders: string[] }>("library.folders_set", { folders: (folders ?? []).filter((x) => x !== f) });
    if (r.ok && r.result) { setFolders(r.result.folders); setVersion((v) => v + 1); }
  };
  const toggleFavorite = async (item: LibraryItem) => {
    const r = await backend.request<LibraryItem>("library.favorite", { path: item.path, favorite: !item.favorite });
    if (r.ok && r.result) setItems((list) => list.map((x) => (x.path === item.path ? r.result! : x)));
  };
  const onKey = (e: React.KeyboardEvent) => {
    if (e.key !== "ArrowDown" && e.key !== "ArrowUp" && e.key !== "Enter" && e.key !== " ") return;
    e.preventDefault(); e.stopPropagation();
    if (e.key === "Enter" || e.key === " ") { const it = items[cursor]; if (it) void previewSample(it, sync); return; }
    const next = Math.max(0, Math.min(items.length - 1, cursor + (e.key === "ArrowDown" ? 1 : -1)));
    setCursor(next);
    const it = items[next];
    if (it) { void previewSample({ ...it, path: it.path }, sync).catch(() => undefined); listRef.current?.querySelector(`[data-i="${next}"]`)?.scrollIntoView({ block: "nearest" }); }
  };

  if (folders === null) return <div className="empty">正在读取采样库…</div>;
  if (!folders.length) return <div className="lib-empty">
    <div className="lib-empty-art"><I.Wave size={26} /></div>
    <strong>添加你的采样文件夹</strong>
    <span>选择放音色包的目录（比如下载的 Splice、Cymatics 音色包）。只读扫描，按文件夹和文件名自动分好类：底鼓、军鼓、镲、Loop、MIDI……</span>
    <button className="btn primary small" onClick={addFolder}><I.Plus size={12} />添加文件夹…</button>
  </div>;
  const catTop = categories.filter((c) => c.count > 0).sort((a, b) => b.count - a.count);
  return <div className="lib" onKeyDown={onKey}>
    <div className="search">
      <I.Search size={13} />
      <input className="input" placeholder="搜索采样：kick、808、Am、128…" value={query} onChange={(e) => setQuery(e.target.value)} onKeyDown={(e) => { if (e.key.length === 1 || e.key === "Backspace") e.stopPropagation(); }} />
    </div>
    <div className="lib-filters">
      <div className="seg lib-kinds" role="radiogroup" aria-label="类型">
        {KINDS.map((k) => <button key={k.id} type="button" role="radio" aria-checked={kind === k.id} className={"btn" + (kind === k.id ? " on" : "")} onClick={() => setKind(k.id)}>{k.label}</button>)}
      </div>
      <button type="button" className={"btn small icon" + (favorites ? " on" : "")} title="只看收藏" aria-pressed={favorites} onClick={() => setFavorites(!favorites)}>★</button>
      <button type="button" className={"btn small" + (sync ? " on" : "")} title="Loop 按工程速度试听（不改音高）" aria-pressed={sync} onClick={() => setSync(!sync)}><I.Metronome size={12} />同步</button>
    </div>
    <div className="seg lib-view" role="radiogroup" aria-label="浏览方式">
      <button type="button" role="radio" aria-checked={view === "folders"} className={"btn" + (view === "folders" ? " on" : "")} onClick={() => setViewKept("folders")}><I.Folder size={12} />文件夹</button>
      <button type="button" role="radio" aria-checked={view === "cats"} className={"btn" + (view === "cats" ? " on" : "")} onClick={() => setViewKept("cats")}>分类</button>
    </div>
    {view === "folders" && <div className="lib-tree">
      <div className="lib-crumbs">
        <button type="button" className={!crumbs.length ? "on" : ""} onClick={() => goTo(-1)}>全部</button>
        {crumbs.map((c, i) => <span key={c.path}><i>›</i><button type="button" className={i === crumbs.length - 1 ? "on" : ""} title={c.path} onClick={() => goTo(i)}>{c.name}</button></span>)}
      </div>
      {children.length > 0 && <div className="lib-folders">
        {children.map((node) => {
          const top = Object.entries(node.categories).sort((a, b) => b[1] - a[1]).slice(0, 3);
          return <button key={node.path} type="button" className="lib-folder" title={node.path} onClick={() => enter(node)}>
            <I.Folder size={13} /><span className="lib-folder-name">{node.name}</span>
            <span className="lib-folder-tags">{top.map(([c]) => categoryLabel(c)).join(" · ")}</span>
            <em>{node.count}</em>
          </button>;
        })}
      </div>}
    </div>}
    <div className="lib-cats">
      <button type="button" className={"lib-cat" + (!category ? " on" : "")} onClick={() => setCategory("")}>全部</button>
      {catTop.map((c) => <button key={c.category} type="button" className={"lib-cat" + (category === c.category ? " on" : "")}
        onClick={() => setCategory(category === c.category ? "" : c.category)}>{categoryLabel(c.category)}<em>{c.count}</em></button>)}
    </div>
    {view === "cats" && packs.length > 1 && <Select className="input lib-pack" aria-label="音色包" value={pack} onChange={(e) => setPack(e.target.value)}>
      <option value="">所有音色包</option>
      {packs.map((p) => <option key={p} value={p}>{p}</option>)}
    </Select>}
    <div className="scroll lib-list" ref={listRef} tabIndex={0} aria-label="采样列表（上下键逐个试听，拖到编曲区使用）">
      {items.map((it, i) => <SampleRow key={it.path} item={it} index={i} active={i === cursor} sync={sync}
        onSelect={() => setCursor(i)} onFavorite={() => void toggleFavorite(it)} />)}
      {!items.length && <div className="empty">{scan ? "正在扫描…" : "没有符合条件的采样"}</div>}
      {items.length < total && <button type="button" className="btn small lib-more" onClick={() => void search(items.length)}>再显示 {Math.min(PAGE, total - items.length)} 个（共 {total}）</button>}
    </div>
    <div className="browser-foot lib-foot">
      {scan ? <>
        <span className="lib-progress"><i style={{ width: `${Math.round((scan.progress ?? 0) * 100)}%` }} /></span>
        <span className="lib-foot-text">已扫描 {scan.scanned}</span>
        <button className="btn small" onClick={() => void backend.request("jobs.cancel", { jobId: scan.jobId })}>取消</button>
      </> : <>
        <span className="lib-foot-text">{total} 个结果 · {folders.length} 个文件夹</span>
        <button className="btn small" title="重新扫描（只读取有变化的文件）" onClick={() => void startScan()}><I.Scan size={12} />更新</button>
        <button className="btn small icon" title="管理采样文件夹" onClick={(e) => {
          void import("./Menu").then(({ openMenu }) => openMenu(e, [
            { header: "采样文件夹" },
            ...folders.map((f) => ({ label: f.split(/[\\/]/).filter(Boolean).pop() ?? f, note: f, action: () => void removeFolder(f), tip: "点击移除这个文件夹（不删除文件）" })),
            { sep: true }, { label: "添加文件夹…", action: () => void addFolder() },
          ]));
        }}><I.Folder size={12} /></button>
      </>}
    </div>
  </div>;
}

function SampleRow({ item, index, active, sync, onSelect, onFavorite }: { item: LibraryItem; index: number; active: boolean; sync: boolean; onSelect: () => void; onFavorite: () => void }) {
  const playing = usePreviewing(item.path);
  const facts = [item.pack, categoryLabel(item.category), item.bpm ? `${Math.round(item.bpm)} BPM` : "", item.key ?? "", item.kind !== "midi" ? `${item.durationSeconds < 10 ? item.durationSeconds.toFixed(1) : Math.round(item.durationSeconds)}s` : "MIDI"].filter(Boolean);
  return <div className={"lib-row" + (active ? " active" : "") + (playing ? " playing" : "")} data-i={index} draggable
    title={item.path + "\n拖到编曲区：音频轨导入、乐器轨装进采样器、空白处新建音频轨"}
    onDragStart={(e) => { e.dataTransfer.setData(SAMPLE_DRAG, JSON.stringify(item)); e.dataTransfer.effectAllowed = "copy"; }}
    onClick={() => { onSelect(); void previewSample(item, sync); }}>
    <span className={"lib-play" + (playing ? " on" : "")}>{playing ? <I.Stop size={10} /> : <I.Play size={10} />}</span>
    <span className={"lib-kind " + item.kind}>{item.kind === "loop" ? "L" : item.kind === "midi" ? "M" : "1"}</span>
    <span className="lib-text"><b>{item.filename.replace(/\.[^.]+$/, "")}</b><small>{facts.join(" · ")}</small></span>
    <button type="button" className={"lib-fav" + (item.favorite ? " on" : "")} title={item.favorite ? "取消收藏" : "收藏"} onClick={(e) => { e.stopPropagation(); onFavorite(); }}>★</button>
  </div>;
}
