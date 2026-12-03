// TOMI structure view: the project read back as a TOMI plan (He, Xia & Wang, ISMIR 2025).
// Columns are section occurrences in play order (width ∝ bars), rows are tracks, and each
// cell lists the clip + transformation links placed there. One clip keeps one colour
// everywhere it is reused; picking a clip or transformation highlights all its uses.
import { useEffect, useMemo, useRef, useState } from "react";
import { backend, cmd, useStore } from "../store";
import * as I from "./Icons";
import "./tomi.css";

type Section = [string, string, number];
type Track = [string, "Midi" | "Audio"];
type MidiClip = [string, "Midi", string, number, string, string | null, number[] | null];
type AudioClip = [string, "Audio", string, string[], boolean, boolean];
type Transform = [string, string, number[] | boolean | null];
export interface TomiPlan {
  Structure: string[]; Sections: Section[]; Tracks: Track[];
  Clips: (MidiClip | AudioClip)[]; Transformations: Transform[]; Links: string[];
}
export interface TomiExport {
  tomi: TomiPlan;
  warnings: string[];
  sameContent: { section: string; sameContentAs: string }[];
  occurrences: { section: string; markerId: string | null; startBeat: number; endBeat: number; bars: number }[];
  trackIds: Record<string, string>;
  context: { bpm: number; key: string; beatsPerBar: number; stepsPerBar: number };
}

const SECTION_COLORS: Record<string, string> = {
  Intro: "#5a7fe0", Verse: "#3fa9d8", PreChorus: "#9b6ee0", Chorus: "#e8913a", Bridge: "#3fbf9a", Outro: "#8b8f99",
};
const SECTION_NAMES: Record<string, string> = {
  Intro: "前奏", Verse: "主歌", PreChorus: "预副歌", Chorus: "副歌", Bridge: "桥段", Outro: "尾奏",
};
const CLIP_COLORS = ["#e8913a", "#5a7fe0", "#8cc84b", "#3fa9d8", "#d86cb4", "#e5c443", "#9b6ee0", "#3fbf9a",
  "#e0645a", "#4fb5b0", "#c9a14a", "#7f8ce8"];
const MIN_BAR_PX = 11;
const LABEL_W = 150;

const short = (name: string, prefix: string) => (name.startsWith(prefix) ? name.slice(prefix.length) : name).replace(/_/g, " ");

function transformLabel(t: Transform | undefined): string {
  if (!t) return "";
  if (t[1] === "fx_transform") return t[2] ? "效果 · 对齐段首" : "效果 · 对齐段尾";
  if (t[2] === null) return t[1] === "drum_transform" ? "单发一次" : "整段播放一次";
  const steps = t[2] as number[];
  const bars = steps.length / 16;
  return `${t[1] === "drum_transform" ? "鼓型" : "动作序列"} · ${Number.isInteger(bars) ? bars : bars.toFixed(2)} 小节循环`;
}

/** One-bar preview of an action sequence: 2 onset (tall), 1 sustain (low bar), 0 rest. */
function StepStrip({ t }: { t: Transform | undefined }) {
  if (!t) return null;
  if (t[1] === "fx_transform") return <span className="tomi-glyph">{t[2] ? "↘" : "↗"}</span>;
  if (t[2] === null) return <span className="tomi-glyph">▬</span>;
  const steps = (t[2] as number[]).slice(0, 16);
  return <svg className="tomi-strip" viewBox="0 0 32 8" aria-hidden="true">
    {steps.map((v, i) => v === 2 ? <rect key={i} x={i * 2} y={0} width={1.6} height={8} />
      : v === 1 ? <rect key={i} x={i * 2 - 0.4} y={5.5} width={2} height={2.5} className="sus" /> : null)}
  </svg>;
}

export function TomiView() {
  const session = useStore((s) => s.session);
  const revision = session?.revision;
  const [data, setData] = useState<TomiExport>();
  const [error, setError] = useState<string>();
  const [focus, setFocus] = useState<{ kind: "clip" | "transform"; name: string } | null>(null);
  const [copied, setCopied] = useState(false);
  const [tab, setTab] = useState<"clips" | "transforms" | "notes">("clips");
  const scroller = useRef<HTMLDivElement>(null);
  const [available, setAvailable] = useState(0);
  useEffect(() => {
    const element = scroller.current;
    if (!element) return;
    const observer = new ResizeObserver(() => setAvailable(element.clientWidth));
    observer.observe(element);
    return () => observer.disconnect();
  });

  useEffect(() => {
    let live = true;
    void backend.request<TomiExport>("tomi.export", {}).then((r) => {
      if (!live) return;
      if (r.ok && r.result) { setData(r.result); setError(undefined); } else setError(r.error ?? "无法读取 TOMI 结构");
    });
    return () => { live = false; };
  }, [revision]);

  const model = useMemo(() => {
    if (!data) return undefined;
    const plan = data.tomi;
    const clips = new Map(plan.Clips.map((c) => [c[0], c] as const));
    const transforms = new Map(plan.Transformations.map((t) => [t[0], t] as const));
    const sections = new Map(plan.Sections.map((s) => [s[0], s] as const));
    const color = new Map(plan.Clips.map((c, i) => [c[0], CLIP_COLORS[i % CLIP_COLORS.length]] as const));
    const cells = new Map<string, { clip: string; transform: string }[]>();
    const uses = new Map<string, number>();
    for (const link of plan.Links) {
      const [section, transform, clip, track] = link.split("->");
      const key = section + "\u0000" + track;
      cells.set(key, [...(cells.get(key) ?? []), { clip, transform }]);
      uses.set(clip, (uses.get(clip) ?? 0) + 1);
      uses.set(transform, (uses.get(transform) ?? 0) + 1);
    }
    const rows = plan.Tracks.map(([name, type]) => {
      const depth = Math.max(1, ...plan.Structure.map((s) => cells.get(s + "\u0000" + name)?.length ?? 0));
      return { name, type, depth };
    });
    const repeats = new Map<string, number>();
    const occurrence = plan.Structure.map((name, i) => {
      const n = (repeats.get(name) ?? 0) + 1;
      repeats.set(name, n);
      return { name, n, row: data.occurrences[i], section: sections.get(name) };
    });
    return { plan, clips, transforms, color, cells, uses, rows, occurrence, repeats };
  }, [data]);

  if (!session) return null;
  if (error) return <div className="tomi-empty"><strong>无法读取 TOMI 结构</strong><span>{error}</span></div>;
  if (!model || !data) return <div className="tomi-empty">正在读取工程结构…</div>;
  const { plan } = model;
  if (!plan.Structure.length) return <div className="tomi-empty"><strong>还没有段落</strong>
    <span>用标记划分段落（或让 AI 通过 MCP 调用 tomi_build 生成整首歌），这里会把工程显示成 TOMI 的段落 × 轨道结构。</span></div>;

  const totalBars = model.occurrence.reduce((sum, o) => sum + (o.section?.[2] ?? o.row?.bars ?? 0), 0);
  // Fill the panel when the song is short; scroll horizontally when it is long.
  const BAR_PX = Math.max(MIN_BAR_PX, totalBars ? (available - LABEL_W - 2) / totalBars : MIN_BAR_PX);
  const gridWidth = LABEL_W + totalBars * BAR_PX;
  const isFocused = (clip: string, transform: string) => !focus || (focus.kind === "clip" ? focus.name === clip : focus.name === transform);
  const toggleFocus = (kind: "clip" | "transform", name: string) =>
    setFocus((f) => (f && f.kind === kind && f.name === name ? null : { kind, name }));
  const copy = async () => {
    try { await navigator.clipboard.writeText(JSON.stringify(plan, null, 2)); setCopied(true); setTimeout(() => setCopied(false), 1400); }
    catch { setCopied(false); }
  };

  return <div className="tomi">
    <div className="tomi-main">
      <div className="tomi-bar">
        <span className="tomi-title">TOMI 结构</span>
        <span className="tomi-meta">{data.context.key} · {Math.round(data.context.bpm * 100) / 100} BPM · {totalBars} 小节</span>
        <span className="tomi-sep" />
        <span className="tomi-count"><b>{plan.Sections.length}</b> 段落</span>
        <span className="tomi-count"><b>{plan.Tracks.length}</b> 轨道</span>
        <span className="tomi-count"><b>{plan.Clips.length}</b> 素材</span>
        <span className="tomi-count"><b>{plan.Transformations.length}</b> 变换</span>
        <span className="tomi-count"><b>{plan.Links.length}</b> 连接</span>
        <span className="tomi-fill" />
        {focus && <button className="btn small" onClick={() => setFocus(null)}>取消高亮</button>}
        <button className="btn small" onClick={copy} title="复制为 TOMI JSON，可交给 AI 修改后用 tomi_build 重新生成">
          <I.Export size={12} />{copied ? "已复制" : "复制 JSON"}</button>
      </div>
      <div className="tomi-scroll" ref={scroller}>
        <div className="tomi-grid" style={{ width: gridWidth }}>
          <div className="tomi-head">
            <div className="tomi-corner" style={{ width: LABEL_W }}>轨道 \ 段落</div>
            {model.occurrence.map((o, i) => {
              const type = o.section?.[1] ?? "Verse";
              const bars = o.section?.[2] ?? o.row?.bars ?? 1;
              const repeated = (model.repeats.get(o.name) ?? 1) > 1;
              return <button key={i} className="tomi-sec" style={{ width: bars * BAR_PX, ["--sc" as string]: SECTION_COLORS[type] }}
                title={`${o.name} · ${SECTION_NAMES[type] ?? type} · ${bars} 小节${repeated ? ` · 第 ${o.n} 次出现（内容与其它同名段落相同）` : ""}\n点击跳到这里`}
                onClick={() => o.row && cmd("transport.seek", { beat: o.row.startBeat })}>
                <span className="tomi-sec-name">{o.name}{repeated && <em>×{o.n}</em>}</span>
                <span className="tomi-sec-sub">{SECTION_NAMES[type] ?? type} · {bars}</span>
              </button>;
            })}
          </div>
          {model.rows.map((row) => <div key={row.name} className="tomi-row" style={{ minHeight: 8 + row.depth * 24 }}>
            <div className="tomi-track" style={{ width: LABEL_W }}>
              <span className="tomi-track-name" title={row.name}>{short(row.name, "track_")}</span>
              <span className={"tomi-badge " + (row.type === "Midi" ? "midi" : "audio")}>{row.type === "Midi" ? "MIDI" : "音频"}</span>
            </div>
            {model.occurrence.map((o, i) => {
              const bars = o.section?.[2] ?? o.row?.bars ?? 1;
              const items = model.cells.get(o.name + "\u0000" + row.name) ?? [];
              return <div key={i} className={"tomi-cell" + (o.n > 1 ? " repeat" : "")} style={{ width: bars * BAR_PX }}>
                {items.map(({ clip, transform }) => {
                  const node = model.clips.get(clip);
                  const t = model.transforms.get(transform);
                  const on = isFocused(clip, transform);
                  const align = t?.[1] === "fx_transform" ? (t[2] ? " fx-start" : " fx-end") : "";
                  return <button key={clip + transform} className={"tomi-chip" + align + (on ? "" : " dim")}
                    style={{ ["--cc" as string]: model.color.get(clip) }}
                    title={`${clip}\n${node?.[1] === "Midi" ? `${node[2]} · ${node[3]} 小节 · ${node[4]}` : `${node?.[2]} · ${(node?.[3] as string[] | undefined)?.join(", ") ?? ""}`}\n${transform}：${transformLabel(t)}`}
                    onClick={() => toggleFocus("clip", clip)}>
                    <span className="tomi-chip-name">{short(clip, "clip_")}</span>
                    <StepStrip t={t} />
                  </button>;
                })}
              </div>;
            })}
          </div>)}
        </div>
      </div>
    </div>
    <aside className="tomi-side">
      <div className="tomi-tabs">
        <button className={"btn small" + (tab === "clips" ? " on" : "")} onClick={() => setTab("clips")}>素材</button>
        <button className={"btn small" + (tab === "transforms" ? " on" : "")} onClick={() => setTab("transforms")}>变换</button>
        <button className={"btn small" + (tab === "notes" ? " on" : "")} onClick={() => setTab("notes")}>
          重复与提示{data.warnings.length + data.sameContent.length ? ` (${data.warnings.length + data.sameContent.length})` : ""}</button>
      </div>
      <div className="tomi-list">
        {tab === "clips" && plan.Clips.map((c) => <button key={c[0]} className={"tomi-item" + (focus?.kind === "clip" && focus.name === c[0] ? " on" : "")}
          style={{ ["--cc" as string]: model.color.get(c[0]) }} onClick={() => toggleFocus("clip", c[0])}>
          <span className="tomi-item-name">{short(c[0], "clip_")}<i>×{model.uses.get(c[0]) ?? 0}</i></span>
          <span className="tomi-item-sub">{c[1] === "Midi"
            ? `MIDI · ${c[2]} · ${c[3]} 小节 · ${c[4]}${c[6] ? ` · 级数 ${c[6].join("-")}` : ""}${c[5] ? ` · 跟随 ${short(c[5], "clip_")}` : ""}`
            : `音频 · ${c[2]}${c[4] ? " · Loop" : " · 单发"}${c[5] ? " · 反向" : ""}${c[3].length ? ` · ${c[3].join(" ")}` : ""}`}</span>
        </button>)}
        {tab === "transforms" && plan.Transformations.map((t) => <button key={t[0]} className={"tomi-item" + (focus?.kind === "transform" && focus.name === t[0] ? " on" : "")}
          onClick={() => toggleFocus("transform", t[0])}>
          <span className="tomi-item-name">{short(t[0], "transform_")}<i>×{model.uses.get(t[0]) ?? 0}</i></span>
          <span className="tomi-item-sub"><StepStrip t={t} /> {transformLabel(t)}</span>
        </button>)}
        {tab === "notes" && <div className="tomi-notes">
          {data.sameContent.map((s, i) => <p key={"s" + i}>「{s.section}」与「{s.sameContentAs}」内容完全相同，可以合并成同一个段落。</p>)}
          {data.warnings.map((w, i) => <p key={"w" + i} className="warn">{w}</p>)}
          {!data.warnings.length && !data.sameContent.length && <p>没有重复内容或不一致的段落。同名段落共享同一份内容。</p>}
        </div>}
      </div>
    </aside>
  </div>;
}
