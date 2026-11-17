// Cross-track pattern dock (FL channel-rack idea on our one-track-one-channel model):
// library on the left, the open pattern's lanes on the right (one per instrument track,
// step row toggles the lane's main pitch), and where the pattern is used along the bottom.
import { useEffect, useMemo, useRef, useState } from "react";
import type { Note, PatternDetail } from "../bridge/types";
import { barAt, beatsPerBar, formatBBT, isMixTrack, noteName } from "../lib/music";
import { isDrumTrack, laneRows, laneSteps, patternInstances, patternLengthText, patternSubtitle, synthesizeBlocker, toggleStep, type PatternInstance } from "../lib/patterns";
import { backend, cmd, transportRef, useStore } from "../store";
import * as I from "./Icons";
import { openMenu } from "./Menu";
import { drumName } from "./DrumSteps";
import "./patterns.css";
import { Select } from "./Select";

const GRIDS = [{ v: 0.25, label: "1/16" }, { v: 0.5, label: "1/8" }, { v: 1, label: "1/4" }];
const CELL = 20;

export function Patterns() {
  const session = useStore((s) => s.session);
  const preferred = useStore((s) => s.patternEditId);
  const selectedClipIds = useStore((s) => s.selectedClipIds);
  const [loaded, setLoaded] = useState<{ value: PatternDetail; revision: number }>();
  const [grid, setGrid] = useState(0.25);
  const [draft, setDraft] = useState<{ trackId: string; notes: Note[] } | null>(null);
  const patterns = session?.patterns ?? [];
  const selectedPattern = useMemo(() => {
    const ids = new Set(selectedClipIds);
    return session?.tracks.flatMap((t) => t.clips).find((c) => ids.has(c.id) && c.patternId)?.patternId;
  }, [session, selectedClipIds]);
  const patternId = patterns.find((p) => p.id === (preferred ?? selectedPattern))?.id ?? patterns[0]?.id;
  const revision = session?.revision;
  const locked = !!session?.recording;

  useEffect(() => {
    if (!patternId) return;
    let live = true;
    void backend.request<PatternDetail>("pattern.get", { patternId }).then((r) => {
      if (live && r.ok && r.result) setLoaded({ value: r.result, revision: r.revision });
    });
    return () => { live = false; };
  }, [patternId, revision]);

  if (!session) return null;
  const bpb = beatsPerBar(session);
  const pattern = patternId && loaded && loaded.value.id === patternId ? loaded.value : undefined;
  const instances = patternId ? patternInstances(session, patternId) : [];
  const blocker = synthesizeBlocker(session, selectedClipIds);
  const choose = (id: string | null) => useStore.setState({ patternEditId: id });

  const create = async () => {
    const made = await cmd<PatternDetail>("pattern.save", { name: `Pattern ${patterns.length + 1}`, lengthBeats: bpb * 4 });
    if (made) choose(made.id);
  };
  const synthesize = async () => {
    const r = await cmd<{ patternId: string; clipIds: string[] }>("pattern.from_clips", { clipIds: selectedClipIds });
    if (r) { choose(r.patternId); useStore.getState().selectClips(r.clipIds); }
  };

  return <div className="pat">
    <aside className="pat-lib">
      <div className="pat-lib-head">
        <span>Pattern 库</span>
        <button className="btn small" onClick={create} disabled={locked} title="新建一个空 Pattern"><I.Plus size={12} />新建</button>
      </div>
      <div className="pat-lib-list" role="listbox" aria-label="Pattern 库">
        {patterns.map((p) => (
          <button key={p.id} role="option" aria-selected={p.id === patternId} className={"pat-item" + (p.id === patternId ? " on" : "")}
            style={{ "--pc": p.color } as React.CSSProperties} onClick={() => choose(p.id)}
            onContextMenu={(e) => openMenu(e, libraryMenu(p.id, p.instanceCount, choose))}>
            <span className="pat-item-name">{p.name}</span>
            <span className="pat-item-sub">{patternSubtitle(p, bpb)}</span>
          </button>
        ))}
        {!patterns.length && <div className="pat-lib-empty">还没有 Pattern。<br />在编曲里选中几条轨上同一段的 MIDI 片段，再点下面的按钮。</div>}
      </div>
      <button className="btn small pat-synth" disabled={!!blocker || locked} onClick={synthesize}
        title={blocker ?? "把所选片段合成一个 Pattern，原位替换为一次摆放"}>
        <I.Grid size={12} />所选片段合成 Pattern
      </button>
    </aside>
    {pattern ? <Editor key={pattern.id} pattern={pattern} instances={instances} grid={grid} setGrid={setGrid} bpb={bpb}
      locked={locked} draft={draft} setDraft={setDraft} choose={choose} onSaved={(v) => setLoaded({ value: v, revision: -1 })} />
      : <div className="pat-empty">
        <strong>跨轨 Pattern</strong>
        <span>一个 Pattern 同时包含几条乐器轨的音符（比如鼓、贝斯、和弦）。放到编曲里是一组联动的片段：在任一处改音符，所有放置处一起变；需要变化时可以独立成变奏或解除成普通 MIDI。</span>
        <span className="pat-empty-actions">
          <button className="btn small" onClick={create} disabled={locked}><I.Plus size={12} />新建 Pattern</button>
          <button className="btn small" onClick={synthesize} disabled={!!blocker || locked} title={blocker ?? undefined}>所选片段合成</button>
        </span>
      </div>}
  </div>;
}

function libraryMenu(patternId: string, used: number, choose: (id: string | null) => void) {
  return [
    { label: "放到播放头", action: () => placeAtPlayhead(patternId) },
    { label: "复制为新 Pattern", action: () => copyPattern(patternId, choose) },
    { sep: true as const },
    { label: used ? `删除（先移除 ${used} 处放置）` : "删除 Pattern", danger: true, disabled: !!used,
      action: () => cmd("pattern.remove", { patternId }).then((r) => r && choose(null)) },
  ];
}

async function copyPattern(patternId: string, choose: (id: string | null) => void) {
  const r = await backend.request<PatternDetail>("pattern.get", { patternId });
  if (!r.ok || !r.result) return;
  const p = r.result;
  const made = await cmd<PatternDetail>("pattern.save", { name: `${p.name.slice(0, 74)} 副本`, color: p.color, lengthBeats: p.lengthBeats,
    lanes: p.lanes.map((l) => ({ trackId: l.trackId, notes: l.notes })) });
  if (made) choose(made.id);
}

async function placeAtPlayhead(patternId: string) {
  const st = useStore.getState();
  const s = st.session;
  if (!s) return;
  const bpb = beatsPerBar(s);
  const at = Math.max(0, Math.floor((transportRef.current?.positionBeats ?? 0) / bpb + 1e-6) * bpb);
  const r = await cmd<{ clipIds: string[] }>("pattern.place", { patternId, startBeat: at });
  if (r) st.selectClips(r.clipIds);
}

function Editor({ pattern, instances, grid, setGrid, bpb, locked, draft, setDraft, choose, onSaved }: {
  pattern: PatternDetail; instances: PatternInstance[]; grid: number; setGrid: (g: number) => void; bpb: number; locked: boolean;
  draft: { trackId: string; notes: Note[] } | null; setDraft: (d: { trackId: string; notes: Note[] } | null) => void;
  choose: (id: string | null) => void; onSaved: (p: PatternDetail) => void;
}) {
  const session = useStore((s) => s.session)!;
  const [name, setName] = useState(pattern.name);
  useEffect(() => setName(pattern.name), [pattern.name]);
  const paint = useRef<{ trackId: string; on: boolean; pitch: number; velocity: number } | null>(null);
  const tracks = session.tracks;
  const trackOf = (id: string) => tracks.find((t) => t.id === id);
  const free = tracks.filter((t) => t.kind === "instrument" && !t.frozen && !isMixTrack(t.kind) && !pattern.lanes.some((l) => l.trackId === t.id));
  const cells = Math.max(1, Math.round(pattern.lengthBeats / grid));
  const scenes = session.scenes ?? [];

  const save = async (patch: Record<string, unknown>) => {
    const r = await cmd<PatternDetail>("pattern.save", { patternId: pattern.id, ...patch });
    if (r) onSaved(r);
  };
  const commitName = () => { const v = name.trim(); if (v && v !== pattern.name) void save({ name: v }); else setName(pattern.name); };
  const setLength = (bars: number) => {
    const beats = Math.max(1, Math.min(256, bars)) * bpb;
    if (beats !== pattern.lengthBeats) void save({ lengthBeats: beats });
  };
  const laneSet = async (trackId: string, notes: Note[]) => {
    const r = await cmd<PatternDetail>("pattern.lane_set", { patternId: pattern.id, trackId, notes });
    if (r) onSaved(r);
  };

  // Paint steps: press decides on/off, drag across cells, one lane_set on release.
  useEffect(() => {
    const up = () => {
      const p = paint.current;
      paint.current = null;
      if (p && draft && draft.trackId === p.trackId) void laneSet(p.trackId, draft.notes).finally(() => setDraft(null));
    };
    window.addEventListener("pointerup", up);
    return () => window.removeEventListener("pointerup", up);
  });
  const applyStep = (notes: Note[], i: number) => {
    const p = paint.current!;
    const steps = laneSteps(notes, pattern.lengthBeats, grid, p.pitch);
    if (steps[i].on === p.on) return notes;
    return toggleStep(notes, i, grid, p.pitch, pattern.lengthBeats, p.velocity);
  };
  const press = (trackId: string, notes: Note[], pitch: number, i: number, e: React.PointerEvent) => {
    if (locked || e.button !== 0) return;
    const steps = laneSteps(notes, pattern.lengthBeats, grid, pitch);
    const same = notes.filter((n) => n.pitch === pitch).map((n) => n.velocity).sort((a, b) => a - b);
    paint.current = { trackId, on: !steps[i].on, pitch, velocity: same.length ? same[same.length >> 1] : 100 };
    setDraft({ trackId, notes: applyStep(notes, i) });
  };
  const enter = (trackId: string, i: number) => {
    const p = paint.current;
    if (!p || !draft || draft.trackId !== trackId) return;
    setDraft({ trackId, notes: applyStep(draft.notes, i) });
  };

  const editInRoll = (trackId: string) => {
    const inst = instances.find((x) => x.trackIds.includes(trackId));
    if (!inst) { useStore.getState().toast("先把 Pattern 放到编曲或场景里，再用钢琴卷帘编辑这条声部", "info"); return; }
    const clipId = inst.clipIds[inst.trackIds.indexOf(trackId)];
    useStore.setState({ editClipId: clipId, dock: "editor", dockOpen: true, selectedTrackId: trackId, ...(inst.where === "timeline" ? { selectedClipIds: inst.clipIds } : {}) });
  };
  const goTo = (inst: PatternInstance) => {
    const st = useStore.getState();
    if (inst.where === "scene") { useStore.setState({ dock: "scenes" }); return; }
    st.selectClips(inst.clipIds);
    void cmd("transport.seek", { beat: inst.startBeat });
  };
  const useMenu = (inst: PatternInstance, e: React.MouseEvent) => openMenu(e, [
    { header: inst.where === "scene" ? `场景「${inst.sceneName}」` : `${formatBBT(inst.startBeat, session)} 处` },
    ...(inst.where === "timeline" ? [{ label: "定位到这里", action: () => goTo(inst) }] : [{ label: "打开场景", action: () => goTo(inst) }]),
    { label: "独立为变奏", note: "这一处改用一份新复制的 Pattern，之后各改各的", disabled: locked,
      action: () => cmd<{ patternId: string }>("pattern.make_unique", { instanceId: inst.instanceId, name: `${pattern.name.slice(0, 72)} 变奏` }).then((r) => r && choose(r.patternId)) },
    { label: "解除为普通 MIDI", note: "音符保留，不再跟随 Pattern", disabled: locked, action: () => cmd("pattern.detach", { instanceId: inst.instanceId }) },
    { sep: true },
    { label: "删除这一处", danger: true, disabled: locked, action: () => cmd("pattern.remove_instance", { instanceId: inst.instanceId }) },
  ]);

  const bars = pattern.lengthBeats / bpb;
  const rulerMarks = Array.from({ length: Math.ceil(pattern.lengthBeats) }, (_, b) => b);
  return <div className="pat-main" style={{ "--pc": pattern.color, "--cell": CELL + "px" } as React.CSSProperties}>
    <div className="pat-bar">
      <label className="pat-swatch" title="颜色">
        <input type="color" value={pattern.color} disabled={locked} onChange={(e) => void save({ color: e.target.value })} />
      </label>
      <input className="pat-name" value={name} disabled={locked} maxLength={80} aria-label="Pattern 名称"
        onChange={(e) => setName(e.target.value)} onBlur={commitName}
        onKeyDown={(e) => { if (e.key === "Enter") (e.target as HTMLInputElement).blur(); if (e.key === "Escape") { setName(pattern.name); (e.target as HTMLInputElement).blur(); } }} />
      <span className="pat-sep" />
      <span className="pat-label">长度</span>
      <span className="pat-stepper">
        <button disabled={locked || bars <= 1} onClick={() => setLength(Math.ceil(bars) - 1)} aria-label="缩短一小节">−</button>
        <span title={`${pattern.lengthBeats} 拍`}>{patternLengthText(pattern, bpb)}</span>
        <button disabled={locked} onClick={() => setLength(Math.floor(bars) + 1)} aria-label="加长一小节">+</button>
      </span>
      <span className="pat-label">步长</span>
      <span className="seg pat-grid">
        {GRIDS.map((g) => <button key={g.v} className={"btn small" + (grid === g.v ? " on" : "")} onClick={() => setGrid(g.v)}>{g.label}</button>)}
      </span>
      <span className="pat-fill" />
      <button className="btn small" disabled={locked || !pattern.lanes.length} onClick={() => placeAtPlayhead(pattern.id)} title="在播放头所在小节放一处">
        <I.Plus size={12} />放到播放头
      </button>
      {scenes.length > 0 && <Select className="pat-scene" disabled={locked || !pattern.lanes.length} value=""
        onChange={(e) => { if (e.target.value) void cmd("pattern.place", { patternId: pattern.id, sceneId: e.target.value }); }} aria-label="放到场景">
        <option value="">放到场景…</option>
        {scenes.map((r) => <option key={r.id} value={r.id} disabled={pattern.lanes.some((l) => r.cells.some((c) => c.trackId === l.trackId))}>{r.name}</option>)}
      </Select>}
      <button className="btn small flat icon" title="更多" onClick={(e) => openMenu(e, libraryMenu(pattern.id, pattern.instanceCount, choose))}>⋯</button>
    </div>

    <div className="pat-rack-scroll">
      <div className="pat-rack" style={{ width: 196 + cells * CELL }}>
        <div className="pat-ruler">
          <div className="pat-corner">{pattern.lanes.length ? `${pattern.lanes.length} 条轨 · 改动同步到 ${instances.length} 处` : "添加轨道开始编写"}</div>
          <div className="pat-ruler-beats">
            {rulerMarks.map((b) => <span key={b} className={b % bpb === 0 ? "bar" : ""} style={{ left: (b / grid) * CELL }}>
              {b % bpb === 0 ? b / bpb + 1 : (grid <= 0.5 ? `.${(b % bpb) + 1}` : "")}</span>)}
          </div>
        </div>
        {pattern.lanes.map((lane) => {
          const t = trackOf(lane.trackId);
          const notes = draft?.trackId === lane.trackId ? draft.notes : lane.notes;
          const drum = isDrumTrack(t);
          const rows = laneRows(lane.notes, drum, t?.drumRack?.pads.map((p) => p.note));
          const others = drum ? 0 : new Set(notes.filter((n) => n.pitch !== rows[0]).map((n) => n.pitch)).size;
          const laneMenu = (e: React.MouseEvent) => openMenu(e, [
            { label: "在钢琴卷帘中编辑", kbd: "双击", action: () => editInRoll(lane.trackId) },
            { label: "清空这条声部", disabled: locked || !lane.notes.length, action: () => laneSet(lane.trackId, []) },
            { sep: true },
            { label: "从 Pattern 移除这条轨", danger: true, disabled: locked, note: "所有放置处的这条轨片段一起删除",
              action: async () => { const r = await cmd<PatternDetail>("pattern.lane_remove", { patternId: pattern.id, trackId: lane.trackId }); if (r) onSaved(r); } },
          ]);
          return <div key={lane.trackId} className={"pat-lane" + (drum ? " drum" : "")} style={{ "--lane": t?.color ?? "#888" } as React.CSSProperties}>
            {rows.map((pitch, r) => {
              const steps = laneSteps(notes, pattern.lengthBeats, grid, pitch);
              return <div key={pitch} className={"pat-row" + (r ? " sub" : "")}>
                <div className="pat-row-head">
                  <button className="pat-row-name" onDoubleClick={() => editInRoll(lane.trackId)} onClick={() => useStore.getState().selectTrack(lane.trackId)}
                    title="双击在钢琴卷帘中编辑这条声部" onContextMenu={laneMenu}>
                    {r === 0 && <i className="pat-led" />}
                    {r === 0 && <span className="pat-row-track">{t?.name ?? "已删除的轨道"}</span>}
                    {drum ? <span className="pat-row-pitch">{drumName(pitch, t)}</span>
                      : <span className="pat-row-meta" title={`步进格编辑 ${noteName(pitch)}${others ? `；另有 ${others} 个音高在钢琴卷帘里编辑` : ""}`}>
                        {noteName(pitch)}{others ? ` +${others}` : ""}</span>}
                  </button>
                  {r === 0 ? <button className="pat-row-roll" onClick={() => editInRoll(lane.trackId)} title="在钢琴卷帘中编辑"><I.Piano size={12} /></button>
                    : <span className="pat-row-roll ghost" />}
                </div>
                <div className="pat-steps" role="group" aria-label={`${t?.name ?? ""} ${drum ? drumName(pitch, t) : ""} 步进`}>
                  {steps.map((st, i) => (
                    <button key={i} className={"pat-step" + (st.on ? " on" : "") + (st.other && !drum ? " other" : "") + (Math.floor(i * grid / bpb) % 2 ? " alt" : "")}
                      style={{ left: i * CELL }} disabled={locked} aria-pressed={st.on} aria-label={`第 ${i + 1} 步`}
                      onPointerDown={(e) => press(lane.trackId, notes, pitch, i, e)} onPointerEnter={(e) => e.buttons === 1 && enter(lane.trackId, i)}>
                      {st.on && <i className="pat-vel" style={{ height: `${Math.round(st.velocity / 127 * 100)}%` }} />}
                    </button>
                  ))}
                </div>
              </div>;
            })}
          </div>;
        })}
        <div className="pat-row pat-row-add">
          <Select className="pat-add" value="" disabled={locked || !free.length} aria-label="添加轨道"
            onChange={(e) => { if (e.target.value) void laneSet(e.target.value, []); }}>
            <option value="">{free.length ? "+ 添加轨道…" : "没有可添加的乐器轨"}</option>
            {free.map((t) => <option key={t.id} value={t.id}>{t.name}</option>)}
          </Select>
        </div>
      </div>
    </div>

    <div className="pat-uses">
      <span className="pat-label">用在</span>
      {instances.map((inst) => (
        <button key={inst.instanceId} className={"pat-use" + (inst.where === "scene" ? " scene" : "")} onClick={() => goTo(inst)}
          onContextMenu={(e) => useMenu(inst, e)} title="点击定位；右键可独立为变奏、解除或删除">
          {inst.where === "scene" ? `场景 · ${inst.sceneName}` : `第 ${barAt(inst.startBeat, session).number} 小节`}
          {inst.trimmed && <em>已裁剪</em>}
          <span className="pat-use-more" onClick={(e) => { e.stopPropagation(); useMenu(inst, e); }}>⋯</span>
        </button>
      ))}
      {!instances.length && <span className="pat-uses-empty">还没有放置。点「放到播放头」，或在场景里放一整行。</span>}
    </div>
  </div>;
}
