// Project score: full score and parts as engraved pages (Cubase Score layouts / Logic Score Sets,
// simplified). Track notation settings and the page layout live in the project (score.* commands,
// each change one undo step). Pages are paper-white in every theme. Click a note or a bar to see
// what it is; double-click a note to open its clip in the clip score, a bar to move the playhead.
import { useEffect, useMemo, useRef, useState } from "react";
import { create } from "zustand";
import type { ScoreInstrumentId, ScorePageLayout, ScoreTrackSettings } from "../bridge/types";
import { createScorePageEngine, DEFAULT_SCORE_LAYOUT, getScoreTracks, SCORE_INSTRUMENTS, type ScorePage, type ScorePages, type ScoreRect, type ScoreView } from "../lib/scorePages";
import { saveScorePages, saveScoreSet, type ScoreExportFormat } from "../lib/scoreExport";
import { TICKS_PER_BEAT } from "../lib/notation";
import { prepareScoreGlyphs } from "../lib/scoreFonts";
import { backend, cmd, useStore } from "../store";
import * as I from "./Icons";
import { Select } from "./Select";
import "./score-book.css";

const useBook = create<{ open: boolean }>(() => ({ open: false }));
export const openScoreBook = () => useBook.setState({ open: true });

const INSTR_ZH = { ...Object.fromEntries(SCORE_INSTRUMENTS.map((ins) => [ins.id, ins.nameZh])), treble: "通用（高音谱表）" } as Record<ScoreInstrumentId, string>;
const MM = 96 / 25.4;
const PREFS = "afm.scoreBook";
type Prefs = { zoom: number; spread: boolean };
const readPrefs = (): Prefs => {
  try { return { zoom: 1, spread: false, ...JSON.parse(localStorage.getItem(PREFS) ?? "{}") }; } catch { return { zoom: 1, spread: false }; }
};

type Pick = { page: number; rect: ScoreRect; kind: "note" | "bar"; label: string; clipId?: string; beat?: number };
const contains = (r: ScoreRect, x: number, y: number) => x >= r.x && y >= r.y && x <= r.x + r.width && y <= r.y + r.height;
const NAMES = ["C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"];
const pitchLabel = (p: number) => NAMES[p % 12] + (Math.floor(p / 12) - 1);
const GM_DRUM: Record<number, string> = { 35: "底鼓", 36: "底鼓", 37: "鼓边", 38: "军鼓", 39: "拍手", 40: "军鼓", 41: "落地嗵鼓", 42: "闭镲", 43: "落地嗵鼓",
  44: "踩镲（脚）", 45: "低嗵鼓", 46: "开镲", 47: "中嗵鼓", 48: "高嗵鼓", 49: "吊镲", 50: "高嗵鼓", 51: "叮叮镲", 52: "中国镲", 53: "镲帽",
  54: "铃鼓", 55: "水镲", 56: "牛铃", 57: "吊镲", 59: "叮叮镲" };

export function ScoreBook() {
  const open = useBook((s) => s.open);
  if (!open) return null;
  return <ScoreBookDialog close={() => useBook.setState({ open: false })} />;
}

function ScoreBookDialog({ close }: { close: () => void }) {
  const session = useStore((s) => s.session);
  const [view, setView] = useState<ScoreView>({ kind: "score" });
  const [prefs, setPrefsState] = useState(readPrefs);
  const setPrefs = (p: Partial<Prefs>) => setPrefsState((old) => {
    const next = { ...old, ...p };
    try { localStorage.setItem(PREFS, JSON.stringify(next)); } catch { /* convenience only */ }
    return next;
  });
  const engine = useRef(createScorePageEngine());
  const [pages, setPages] = useState<ScorePages | null>(null);
  const [error, setError] = useState("");
  const [pick, setPick] = useState<Pick | null>(null);
  const [missing, setMissing] = useState<number[]>([]);
  const [panel, setPanel] = useState<"" | "layout" | "export">("");
  const [focusTrack, setFocusTrack] = useState<string | null>(null);
  const scroller = useRef<HTMLDivElement>(null);

  const tracks = useMemo(() => session ? getScoreTracks(session, session.score) : [], [session]);
  const included = tracks.filter((t) => t.settings.included);
  const layout: ScorePageLayout = { ...DEFAULT_SCORE_LAYOUT, ...session?.score?.layout, marginsMm: { ...DEFAULT_SCORE_LAYOUT.marginsMm, ...session?.score?.layout.marginsMm } };

  // a part view whose track left the score falls back to the full score
  useEffect(() => {
    if (view.kind === "part" && !included.some((t) => t.track.id === view.trackId)) setView({ kind: "score" });
  }, [included, view]);

  // Engrave off the input event: the cold layout of a long project can take a second.
  useEffect(() => {
    if (!session) return;
    // Fetch outlines for Chinese (and other non-Latin) text first, so no page shows a stand-in glyph.
    let live = true;
    const id = window.setTimeout(async () => {
      try {
        const left = await prepareScoreGlyphs(backend, session, session.score, [view]).catch(() => null);
        if (!live) return;
        setMissing(left ? [...new Set([...left.regular, ...left.bold])] : []);
        setPages(engine.current.build(session, { settings: session.score, view })); setError("");
      } catch (e) { if (live) setError(e instanceof Error ? e.message : String(e)); }
    }, 0);
    return () => { live = false; window.clearTimeout(id); };
  }, [session, view]);
  useEffect(() => setPick(null), [view]);

  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.key === "Escape") { e.stopPropagation(); if (panel) setPanel(""); else if (pick) setPick(null); else close(); }
      if ((e.ctrlKey || e.metaKey) && (e.key === "=" || e.key === "+")) { e.preventDefault(); setPrefs({ zoom: Math.min(2, +(prefs.zoom + .1).toFixed(2)) }); }
      if ((e.ctrlKey || e.metaKey) && e.key === "-") { e.preventDefault(); setPrefs({ zoom: Math.max(.4, +(prefs.zoom - .1).toFixed(2)) }); }
    };
    window.addEventListener("keydown", key, true);
    return () => window.removeEventListener("keydown", key, true);
  });

  const setLayout = (patch: Partial<Record<keyof ScorePageLayout, unknown>>) => void cmd("score.set_layout", { patch });
  const setTrack = (trackId: string, patch: Partial<Record<keyof ScoreTrackSettings, unknown>>) => void cmd("score.set_track", { trackId, patch });
  const move = (trackId: string, by: number) => {
    const ids = tracks.map((t) => t.track.id), i = ids.indexOf(trackId), j = i + by;
    if (i < 0 || j < 0 || j >= ids.length) return;
    [ids[i], ids[j]] = [ids[j], ids[i]];
    void cmd("score.reorder", { trackIds: ids });
  };

  const fitWidth = () => {
    const el = scroller.current, page = pages?.pages[0];
    if (!el || !page) return;
    const avail = el.clientWidth - 48, per = prefs.spread ? (avail - 24) / 2 : avail;
    setPrefs({ zoom: Math.max(.4, Math.min(2, +(per / (page.widthMm * MM)).toFixed(2))) });
  };

  const locate = (page: ScorePage, e: React.MouseEvent<HTMLDivElement>): Pick | null => {
    const r = e.currentTarget.getBoundingClientRect();
    const x = (e.clientX - r.left) / r.width * page.width, y = (e.clientY - r.top) / r.height * page.height;
    const row = page.systems.find((s) => contains(s, x, y));
    if (!row) return null;
    const note = row.notes.filter((n) => contains(n, x, y)).sort((a, b) => Math.abs(a.y + a.height / 2 - y) - Math.abs(b.y + b.height / 2 - y))[0];
    const trackName = (id: string) => tracks.find((t) => t.track.id === id)?.track.name ?? "";
    const isDrums = (id: string) => tracks.find((t) => t.track.id === id)?.settings.instrument === "drums";
    if (note) {
      const ref = note.sourceIds.map((id) => page.sources.get(note.trackId)?.get(id)).find(Boolean);
      return { page: page.index, rect: note, kind: "note", clipId: ref?.clipId,
        label: `${trackName(note.trackId)} · 第 ${note.bar + 1} 小节 · ${isDrums(note.trackId) ? GM_DRUM[note.pitch] ?? pitchLabel(note.pitch) : pitchLabel(note.pitch)}` };
    }
    const staff = row.staves.find((s) => contains(s, x, y));
    const m = staff?.measures.find((mm) => contains(mm, x, y));
    if (!staff || !m) return null;
    return { page: page.index, rect: { x: m.x, y: staff.y, width: m.width, height: staff.height }, kind: "bar", beat: m.startTick / TICKS_PER_BEAT,
      label: `${trackName(staff.trackId)} · 第 ${m.bar + 1}${m.count > 1 ? `–${m.bar + m.count}` : ""} 小节` };
  };
  const onDouble = (p: Pick | null) => {
    if (!p) return;
    if (p.kind === "note" && p.clipId) {
      useStore.setState({ dock: "score", dockOpen: true, editClipId: p.clipId, selectedClipIds: [p.clipId] });
      close();
    } else if (p.kind === "bar" && p.beat !== undefined) void cmd("transport.seek", { beat: p.beat });
  };

  const doExport = async (what: "view" | "all", format: ScoreExportFormat) => {
    if (!session || !pages) return;
    setPanel("");
    try {
      if (what === "view") {
        const r = await saveScorePages(backend, pages, format);
        if (r.error) useStore.getState().toast(`导出失败：${r.error}`, "error");
        else if (r.result && "path" in r.result) useStore.getState().toast(`已导出：${r.result.path}`);
      } else {
        const r = await saveScoreSet(backend, session, format, { settings: session.score });
        const res = r.result as { paths?: string[]; error?: string; cancelled?: boolean } | undefined;
        if (r.error || res?.error) useStore.getState().toast(`导出失败：${res?.error ?? r.error ?? ""}`, "error");
        else if (res?.paths?.length) useStore.getState().toast(`已导出 ${res.paths.length} 个文件（总谱 + ${res.paths.length - 1} 份分谱）`);
      }
    } catch (e) { useStore.getState().toast(`导出失败：${e instanceof Error ? e.message : String(e)}`, "error"); }
  };

  if (!session) return null;
  const viewName = view.kind === "score" ? "总谱" : `分谱 · ${tracks.find((t) => t.track.id === view.trackId)?.track.name ?? ""}`;
  const pageCount = pages?.pages.length ?? 0;
  const bars = pages?.score.bars.length ?? 0;

  return <div className="modal-back" onPointerDown={close}>
    <div className="modal sbook" role="dialog" aria-modal="true" aria-label="乐谱排版" onPointerDown={(e) => e.stopPropagation()}>
      <div className="phead">
        <span className="title">乐谱排版</span>
        <span className="sbook-sub">{viewName}</span>
        <div className="song-an-seg sm" role="group" aria-label="音高显示" title="移调乐器（单簧管、圆号、萨克斯等）写成演奏者看的音，或按实际发音写">
          <button type="button" className={layout.pitch === "written" ? "on" : ""} onClick={() => setLayout({ pitch: "written" })}>移调谱</button>
          <button type="button" className={layout.pitch === "concert" ? "on" : ""} onClick={() => setLayout({ pitch: "concert" })}>实际音高</button>
        </div>
        <div className="sbook-zoom" role="group" aria-label="缩放">
          <button type="button" className="btn flat icon small" aria-label="缩小" title="缩小 (Ctrl -)" disabled={prefs.zoom <= .4} onClick={() => setPrefs({ zoom: Math.max(.4, +(prefs.zoom - .1).toFixed(2)) })}>−</button>
          <button type="button" className="sbook-zoom-val" title="适合宽度" onClick={fitWidth}>{Math.round(prefs.zoom * 100)}%</button>
          <button type="button" className="btn flat icon small" aria-label="放大" title="放大 (Ctrl +)" disabled={prefs.zoom >= 2} onClick={() => setPrefs({ zoom: Math.min(2, +(prefs.zoom + .1).toFixed(2)) })}>+</button>
        </div>
        <button type="button" className={"btn flat small" + (prefs.spread ? " on" : "")} title="两页并排" onClick={() => setPrefs({ spread: !prefs.spread })}>双页</button>
        <div className="sbook-pop-anchor">
          <button type="button" className={"btn small" + (panel === "layout" ? " on" : "")} aria-expanded={panel === "layout"} onClick={() => setPanel(panel === "layout" ? "" : "layout")}><I.Sliders size={12} />版面</button>
          {panel === "layout" && <LayoutPanel layout={layout} set={setLayout} />}
        </div>
        <div className="sbook-pop-anchor">
          <button type="button" className={"btn small primary" + (panel === "export" ? " on" : "")} aria-expanded={panel === "export"} disabled={!pageCount} onClick={() => setPanel(panel === "export" ? "" : "export")}><I.Export size={12} />导出</button>
          {panel === "export" && <div className="sbook-pop sbook-export" role="menu">
            <div className="sbook-pop-h">{viewName}</div>
            <button type="button" role="menuitem" onClick={() => void doExport("view", "pdf")}>PDF<small>打印、发给乐手</small></button>
            <button type="button" role="menuitem" onClick={() => void doExport("view", "musicxml")}>MusicXML<small>在 MuseScore、Dorico、Sibelius 里继续改</small></button>
            <div className="sbook-pop-h">总谱 + 全部 {included.length} 份分谱</div>
            <button type="button" role="menuitem" disabled={!included.length} onClick={() => void doExport("all", "pdf")}>PDF<small>选一个文件夹，同名文件不覆盖</small></button>
            <button type="button" role="menuitem" disabled={!included.length} onClick={() => void doExport("all", "musicxml")}>MusicXML</button>
          </div>}
        </div>
        <button type="button" className="btn flat icon small" aria-label="关闭" title="关闭 (Esc)" onClick={close}><I.X size={12} /></button>
      </div>

      <div className="sbook-body" onPointerDown={() => panel && setPanel("")}>
        <aside className="sbook-side">
          <div className="sbook-h">视图</div>
          <div className="sbook-views">
            <button type="button" className={view.kind === "score" ? "on" : ""} onClick={() => setView({ kind: "score" })}>
              <span>总谱</span><small>{included.length} 件乐器</small></button>
            {included.map(({ track }) => <button type="button" key={track.id} className={view.kind === "part" && view.trackId === track.id ? "on" : ""}
              onClick={() => setView({ kind: "part", trackId: track.id })}><span>{track.name}</span><small>分谱</small></button>)}
          </div>
          <div className="sbook-h">乐器<small>勾选进总谱，顺序即谱表从上到下</small></div>
          <ol className="sbook-tracks">
            {tracks.map(({ track, settings }, i) => {
              const exp = focusTrack === track.id;
              return <li key={track.id} className={(settings.included ? "" : "off") + (exp ? " exp" : "")}>
                <div className="sbook-trow">
                  <input type="checkbox" aria-label={`${track.name} 进总谱`} checked={settings.included} onChange={(e) => setTrack(track.id, { included: e.target.checked })} />
                  <button type="button" className="sbook-tname" onClick={() => setFocusTrack(exp ? null : track.id)} aria-expanded={exp}>
                    <b>{track.name}</b><small>{INSTR_ZH[settings.instrument]}</small></button>
                  <span className="sbook-move">
                    <button type="button" aria-label="上移" disabled={i === 0} onClick={() => move(track.id, -1)}>▲</button>
                    <button type="button" aria-label="下移" disabled={i === tracks.length - 1} onClick={() => move(track.id, 1)}>▼</button>
                  </span>
                </div>
                {exp && <div className="sbook-tset">
                  <label><span>乐器</span><Select className="input" aria-label="乐器" value={settings.instrument} onChange={(e) => setTrack(track.id, { instrument: e.target.value })}>
                    {SCORE_INSTRUMENTS.map((ins) => <option key={ins.id} value={ins.id}>{INSTR_ZH[ins.id]}</option>)}
                  </Select></label>
                  <label title="谱上和分谱文件名用的名字；留空用乐器名"><span>显示名</span><input className="input" key={"n" + (settings.name ?? "")} defaultValue={settings.name ?? ""} placeholder={INSTR_ZH[settings.instrument]}
                    onBlur={(e) => { const v = e.target.value.trim(); if (v !== (settings.name ?? "")) setTrack(track.id, { name: v || null, abbreviation: !v ? null : /^[ -~]+$/.test(v) ? v.split(/\s+/)[0].slice(0, 4) + "." : v.slice(0, 2) }); }}
                    onKeyDown={(e) => e.key === "Enter" && e.currentTarget.blur()} /></label>
                  <label><span>括号</span><div className="song-an-seg sm">
                    {([["none", "无"], ["bracket", "方括号"], ["brace", "大括号"]] as const).map(([id, l]) =>
                      <button type="button" key={id} className={settings.groupSymbol === id ? "on" : ""} onClick={() => setTrack(track.id, { groupSymbol: id })}>{l}</button>)}
                  </div></label>
                  <label title="同一组名的相邻乐器共用括号，比如「弦乐」"><span>分组</span><input className="input" defaultValue={settings.group} placeholder="不分组"
                    onBlur={(e) => e.target.value !== settings.group && setTrack(track.id, { group: e.target.value })} onKeyDown={(e) => e.key === "Enter" && e.currentTarget.blur()} /></label>
                  <label title="只影响谱上怎么写，不改 MIDI"><span>显示量化</span><Select className="input" aria-label="显示量化" value={settings.grid} onChange={(e) => setTrack(track.id, { grid: e.target.value })}>
                    {["auto", "1/4", "1/8", "1/16", "1/32", "1/8T", "1/16T"].map((g) => <option key={g} value={g}>{g === "auto" ? "自动" : g.replace("T", " 三连")}</option>)}
                  </Select></label>
                  {settings.instrument === "piano" && <label title="高于这个音写在上谱表"><span>分手音</span><input className="input" type="number" min={36} max={84} defaultValue={settings.splitPitch}
                    onBlur={(e) => { const v = Math.round(e.target.valueAsNumber); if (v >= 36 && v <= 84 && v !== settings.splitPitch) setTrack(track.id, { splitPitch: v }); }} /><em>{pitchLabel(settings.splitPitch)}</em></label>}
                  <label><span>小节线</span><span className="sbook-check"><input type="checkbox" checked={settings.connectBarlines} onChange={(e) => setTrack(track.id, { connectBarlines: e.target.checked })} />和下一件乐器连起来</span></label>
                </div>}
              </li>;
            })}
          </ol>
          {!tracks.length && <p className="sbook-empty">工程里还没有轨道。</p>}
        </aside>

        <div className="sbook-main" ref={scroller}>
          {error ? <div className="sbook-msg error">排版失败：{error}</div>
            : !pages ? <div className="sbook-msg">正在排版…</div>
            : !included.length ? <div className="sbook-msg">左边勾选要进总谱的乐器。</div>
            : <div className={"sbook-pages" + (prefs.spread ? " spread" : "")}>
              {pages.pages.map((page) => <figure key={page.index} className="sbook-page-wrap">
                <div className="sbook-page" style={{ width: page.widthMm * MM * prefs.zoom, height: page.heightMm * MM * prefs.zoom }}
                  onClick={(e) => setPick(locate(page, e))} onDoubleClick={(e) => onDouble(locate(page, e))}>
                  <div className="sbook-svg" dangerouslySetInnerHTML={{ __html: page.svg }} />
                  {pick?.page === page.index && <span className={"sbook-pick " + pick.kind} style={{
                    left: `${pick.rect.x / page.width * 100}%`, top: `${pick.rect.y / page.height * 100}%`,
                    width: `${pick.rect.width / page.width * 100}%`, height: `${pick.rect.height / page.height * 100}%` }} />}
                </div>
                <figcaption>{page.index + 1} / {pageCount}</figcaption>
              </figure>)}
            </div>}
        </div>
      </div>

      <div className="sbook-status">
        {pick ? <span>{pick.label}<em>{pick.kind === "note" ? "双击在片段乐谱里编辑" : "双击把播放头移到这里"}</em></span>
          : <span>点音符或小节查看 · 双击音符去编辑 · Ctrl +/− 缩放</span>}
        <span className="sbook-fill" />
        {missing.length > 0 && <span className="sbook-warn" title="系统字体里也没有这些字，谱上会显示成替代符号">缺字：{String.fromCodePoint(...missing.slice(0, 12))}{missing.length > 12 ? " …" : ""}</span>}
        {pages && <span>{bars} 小节 · {pageCount} 页{view.kind === "part" && layout.multiMeasureRests ? " · 空小节已合并" : ""}</span>}
      </div>
    </div>
  </div>;
}

function LayoutPanel({ layout, set }: { layout: ScorePageLayout; set: (p: Partial<Record<keyof ScorePageLayout, unknown>>) => void }) {
  const text = (k: "title" | "subtitle" | "composer" | "arranger", label: string, ph: string) =>
    <label className="sbook-f"><span>{label}</span><input className="input" key={k + layout[k]} defaultValue={layout[k]} placeholder={ph}
      onBlur={(e) => e.target.value !== layout[k] && set({ [k]: e.target.value })} onKeyDown={(e) => e.key === "Enter" && e.currentTarget.blur()} /></label>;
  const seg = <T extends string>(k: keyof ScorePageLayout, opts: readonly (readonly [T, string])[]) =>
    <div className="song-an-seg sm">{opts.map(([id, l]) => <button type="button" key={id} className={layout[k] === id ? "on" : ""} onClick={() => set({ [k]: id })}>{l}</button>)}</div>;
  const check = (k: "showChords" | "showRehearsal" | "showTempo" | "multiMeasureRests", label: string, hint: string) =>
    <label className="sbook-c" title={hint}><input type="checkbox" checked={layout[k]} onChange={(e) => set({ [k]: e.target.checked })} />{label}</label>;
  return <div className="sbook-pop sbook-layout" role="dialog" aria-label="版面" onPointerDown={(e) => e.stopPropagation()}>
    <div className="sbook-pop-h">标题</div>
    {text("title", "标题", "工程名")}
    {text("subtitle", "副标题", "")}
    {text("composer", "作曲", "")}
    {text("arranger", "编曲", "")}
    <div className="sbook-pop-h">页面</div>
    <div className="sbook-f"><span>纸张</span>{seg("paper", [["a4", "A4"], ["letter", "Letter"]] as const)}</div>
    <div className="sbook-f"><span>方向</span>{seg("orientation", [["portrait", "纵向"], ["landscape", "横向"]] as const)}</div>
    <label className="sbook-f" title="五线谱从第一线到第五线的高度。总谱常用 5–6 mm，分谱 6.5–7 mm"><span>谱表大小</span>
      <input className="input" type="number" min={3} max={9} step={0.1} key={"s" + layout.staffSizeMm} defaultValue={layout.staffSizeMm}
        onBlur={(e) => { const v = e.target.valueAsNumber; if (v >= 3 && v <= 9 && v !== layout.staffSizeMm) set({ staffSizeMm: v }); }} /><em>mm</em></label>
    <label className="sbook-f"><span>每行小节</span>
      <input className="input" type="number" min={1} max={16} placeholder="自动" key={"b" + layout.barsPerSystem} defaultValue={layout.barsPerSystem ?? ""}
        onBlur={(e) => { const raw = e.target.value.trim(); const v = Math.round(Number(raw));
          if (!raw) { if (layout.barsPerSystem !== undefined) set({ barsPerSystem: null }); } else if (v >= 1 && v <= 16 && v !== layout.barsPerSystem) set({ barsPerSystem: v }); }} /><em>最多</em></label>
    <div className="sbook-f" title="谱表左边写什么"><span>乐器名</span>{seg("instrumentNames", [["zh", "中文"], ["en", "英文"], ["track", "轨道名"]] as const)}</div>
    <label className="sbook-f"><span>小节号</span><Select className="input" aria-label="小节号" value={String(layout.barNumbers)} onChange={(e) => set({ barNumbers: Number(e.target.value) })}>
      <option value="-1">每行开头</option><option value="1">每小节</option><option value="5">每 5 小节</option><option value="10">每 10 小节</option><option value="0">不显示</option>
    </Select></label>
    <div className="sbook-pop-h">内容</div>
    <div className="sbook-checks">
      {check("showChords", "和弦符号", "来自和弦轨")}
      {check("showRehearsal", "排练号", "来自编曲段落标记")}
      {check("showTempo", "速度标记", "来自速度图")}
      {check("multiMeasureRests", "合并空小节", "分谱里连续的空小节写成一个多小节休止")}
    </div>
    <p className="sbook-note">分谱沿用这里的版面。</p>
  </div>;
}
