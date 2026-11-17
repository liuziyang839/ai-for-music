import { useEffect, useRef, useState } from "react";
import type { PlaybackOrder, PlaybackPlan, PlaybackStep, Session } from "../bridge/types";
import { formatBBT, formatTime } from "../lib/music";
import { backend, cmd, translateError, useStore } from "../store";
import { openStemExport } from "./StemExport";
import { openMixExport } from "./FileExchange";
import * as I from "./Icons";
import { Select } from "./Select";

interface Draft {
  id?: string;
  baseline: string;
  name: string;
  steps: PlaybackStep[];
}

const fromOrder = (order: PlaybackOrder): Draft =>
  ({ id: order.id, baseline: JSON.stringify(order), name: order.name, steps: order.steps });

export function PlaybackOrders({ session, initialChainId, initialMarkerId }: {
  session: Session;
  initialChainId?: string;
  initialMarkerId?: string;
}) {
  const chains = session.chains ?? [];
  const ranges = (session.markers ?? []).filter((marker) => marker.endBeat !== null);
  const [draft, setDraft] = useState<Draft>(() => {
    const initial = chains.find((chain) => chain.id === initialChainId) ?? chains[0];
    return initial && !initialMarkerId ? fromOrder(initial) : { baseline: "", name: "",
      steps: initialMarkerId ? [{ markerId: initialMarkerId, repeats: 1 }] : [] };
  });
  const [planned, setPlanned] = useState<{ revision: number; plan?: PlaybackPlan; error?: string } | null>(null);
  const [busy, setBusy] = useState(false);
  const [copyPath, setCopyPath] = useState("");
  const dragging = useRef<number | null>(null);
  const audition = useStore((s) => s.transport.chainPlayback);
  const saved = chains.find((chain) => chain.id === draft.id);
  const savedKey = JSON.stringify(saved);
  const conflict = !!draft.id && draft.baseline !== savedKey;
  const dirty = !saved || draft.name !== saved.name || JSON.stringify(draft.steps) !== JSON.stringify(saved.steps);
  const valid = draft.name.trim().length > 0 && draft.steps.length > 0 &&
    draft.steps.reduce((total, step) => total + step.repeats, 0) <= 256 &&
    draft.steps.every((step) => Number.isInteger(step.repeats) && step.repeats >= 1 && step.repeats <= 32
      && ranges.some((range) => range.id === step.markerId));
  const locked = busy || !!session.recording;
  const exporting = session.jobs.some((job) => job.running);
  const savedId = saved?.id;
  const plan = planned?.revision === session.revision && planned.plan?.chainId === savedId ? planned?.plan : undefined;
  const current = audition?.chainId === savedId ? audition : null;
  const ready = !dirty && !conflict && !!plan && !locked;

  useEffect(() => {
    if (!savedId || dirty) { setPlanned(null); return; }
    let live = true;
    backend.request<PlaybackPlan>("chain.preview", { chainId: savedId }).then((r) => {
      if (live) setPlanned({ revision: r.revision, plan: r.result, error: r.ok ? undefined : translateError(r.error ?? "无法读取播放顺序") });
    });
    return () => { live = false; };
  }, [savedId, dirty, session.revision]);

  async function act<T>(method: string, params: Record<string, unknown> = {}) {
    setBusy(true);
    try { return await cmd<T>(method, params, session.revision); }
    finally { setBusy(false); }
  }

  async function save(asCopy = false) {
    if (!valid || locked || (!asCopy && conflict)) return;
    let name = draft.name.trim();
    if (asCopy && chains.some((chain) => chain.name.toLowerCase() === name.toLowerCase())) {
      const base = name.slice(0, 85);
      name = base + " 副本";
      for (let index = 2; chains.some((chain) => chain.name === name); ++index) name = `${base} 副本 ${index}`;
    }
    const result = await act<PlaybackOrder>("chain.save", { ...(!asCopy && draft.id ? { chainId: draft.id } : {}), name, steps: draft.steps });
    if (result) setDraft(fromOrder(result));
  }

  function select(id: string) {
    const next = chains.find((chain) => chain.id === id);
    setDraft(next ? fromOrder(next) : { baseline: "", name: "", steps: [] });
    setCopyPath("");
  }

  function move(from: number, to: number) {
    if (locked || to === from || from < 0 || to < 0 || to >= draft.steps.length) return;
    setDraft((d) => {
      const steps = [...d.steps];
      const [step] = steps.splice(from, 1);
      if (!step) return d;
      steps.splice(to, 0, step);
      return { ...d, steps };
    });
  }
  function updateStep(index: number, step: Partial<PlaybackStep>) {
    setDraft((d) => ({ ...d, steps: d.steps.map((entry, i) => i === index ? { ...entry, ...step } : entry) }));
  }
  function play(occurrence = 0) {
    if (ready && !session.playing) void act("chain.play", { chainId: savedId, occurrence });
  }

  async function saveProject() {
    const path = await backend.dialog("save_project_as", "为播放顺序选择一个空文件夹");
    if (!path) return;
    const result = await act<{ path: string }>("chain.flatten", { chainId: savedId, path });
    if (result) {
      setCopyPath(result.path);
      useStore.getState().toast("播放顺序已另存为工程");
    }
  }

  if (!backend.native) return <div className="empty map-empty">在桌面版中编辑、试听和导出播放顺序。</div>;
  return <div className="order-content">
    <div className="order-fields">
      <label className="order-field">选择方案
        <Select className="input" value={draft.id ?? ""} onChange={(e) => select(e.target.value)} disabled={busy}>
          <option value="">新建方案</option>
          {chains.map((chain) => <option key={chain.id} value={chain.id}>{chain.name}</option>)}
        </Select>
      </label>
      <label className="order-field">方案名称
        <input className="input" value={draft.name} maxLength={100} placeholder="例如 演出版"
          onChange={(e) => setDraft({ ...draft, name: e.target.value })} disabled={locked} />
      </label>
    </div>
    <div className="order-rows" aria-label="播放顺序段落">
      {draft.steps.map((step, index) => {
        const marker = ranges.find((range) => range.id === step.markerId);
        const active = current && plan?.occurrences[current.occurrence]?.step === index;
        return <div key={index} className={"order-row" + (active ? " active" : "")}
          onDragOver={(e) => { if (dragging.current !== null) e.preventDefault(); }}
          onDrop={(e) => { e.preventDefault(); if (dragging.current !== null) move(dragging.current, index); dragging.current = null; }}>
          <span className="order-grab" draggable={!locked} title="拖动调整顺序"
            onDragStart={(e) => { dragging.current = index; e.dataTransfer.effectAllowed = "move"; e.dataTransfer.setData("text/plain", String(index)); }}
            onDragEnd={() => { dragging.current = null; }}>{String(index + 1).padStart(2, "0")}</span>
          <i className="order-color" style={{ backgroundColor: marker?.color }} />
          <Select className="input" aria-label={`第 ${index + 1} 步段落`} value={step.markerId}
            onChange={(e) => updateStep(index, { markerId: e.target.value })} disabled={locked}>
            {!marker && <option value={step.markerId}>原段落已删除或改为定位点</option>}
            {ranges.map((range) => <option key={range.id} value={range.id}>
              {range.name} · {formatBBT(range.startBeat, session)}
            </option>)}
          </Select>
          <label className="order-repeat">遍
            <input className="input" aria-label={`第 ${index + 1} 步重复次数`} type="number" min={1} max={32}
              value={step.repeats || ""} disabled={locked} onChange={(e) => updateStep(index, { repeats: Number(e.target.value) })} />
          </label>
          <button className="btn small flat" aria-label={`上移第 ${index + 1} 步`} disabled={locked || index === 0}
            onClick={() => move(index, index - 1)}>↑</button>
          <button className="btn small flat" aria-label={`下移第 ${index + 1} 步`} disabled={locked || index + 1 === draft.steps.length}
            onClick={() => move(index, index + 1)}>↓</button>
          <button className="btn small flat icon" title={`移除第 ${index + 1} 步`} disabled={locked}
            onClick={() => setDraft({ ...draft, steps: draft.steps.filter((_, i) => i !== index) })}><I.X size={13} /></button>
        </div>;
      })}
      {!draft.steps.length && <p className="order-hint">{ranges.length
        ? "添加主歌、副歌或其他范围段落，再调整顺序与遍数。"
        : "先在「段落标记」创建有起点和终点的段落。"}</p>}
    </div>
    <div className="order-buttons">
      <button className="btn small" disabled={locked || !ranges.length || draft.steps.length >= 64}
        onClick={() => setDraft({ ...draft, steps: [...draft.steps, { markerId: ranges[0].id, repeats: 1 }] })}><I.Plus size={12} />添加段落</button>
      <button className="btn small primary" disabled={locked || !valid || !dirty || conflict} onClick={() => void save()}>保存方案</button>
      {saved && <button className="btn small" disabled={locked || !valid} onClick={() => void save(true)}>另存方案</button>}
      {saved && <button className="btn small flat" disabled={locked} onClick={async () => {
        if (await act("chain.remove", { chainId: saved.id })) select("");
      }}>删除方案</button>}
      {conflict && <button className="btn small" onClick={() => select(saved?.id ?? "")}>重新读取方案</button>}
    </div>
    <div className="order-preview">
      <div className="order-summary">
        <strong>{current ? `正在试听 · ${plan?.occurrences[current.occurrence]?.name ?? current.name}` : "试听与导出"}</strong>
        <span>{current ? formatTime(current.positionSeconds) + " / " : ""}{plan ? formatTime(plan.seconds) : ""}
          {plan ? ` · ${plan.occurrences.length} 段` : ""}</span>
      </div>
      {conflict ? <p className="order-hint">这个方案已在别处改动，可以重新读取或另存当前草稿。</p>
        : dirty ? <p className="order-hint">保存方案后可试听或导出。</p>
        : planned?.error ? <p className="order-hint" role="status">{planned.error}</p> : null}
      {plan && <div className="order-cues" aria-label="试听起点">
        {plan.occurrences.map((entry, i) => <button key={i} className={"btn small" + (current?.occurrence === i ? " on" : "")}
          title={`从 ${formatTime(entry.startSeconds)} 播放`} aria-label={`从第 ${i + 1} 段 ${entry.name} 试听`}
          disabled={!ready || session.playing} onClick={() => play(i)}>{i + 1} · {entry.name}</button>)}
      </div>}
      {current && <progress className="order-progress" aria-label="试听进度" max={current.seconds} value={current.positionSeconds} />}
      <div className="order-buttons">
        <button className="btn small primary" disabled={!ready || session.playing} onClick={() => play()}><I.Play size={12} />从头试听</button>
        <button className="btn small" disabled={!audition || busy} onClick={() => void act("chain.stop")}><I.Stop size={12} />停止试听</button>
        <button className="btn small" disabled={!ready || exporting} onClick={async () => {
            useStore.getState().set({ songMapView: null });
            openMixExport({ chainId: savedId });
        }}><I.Export size={12} />导出混音</button>
        <button className="btn small" disabled={!ready || exporting} onClick={() => {
          useStore.getState().set({ songMapView: null });
          openStemExport(undefined, savedId);
        }}>导出分轨…</button>
        <button className="btn small" disabled={!ready} onClick={() => void saveProject()}>另存工程…</button>
      </div>
      {copyPath && <div className="order-copy"><span title={copyPath}>{copyPath}</span>
        <button className="btn small" disabled={locked} onClick={() => void act("project.open", { path: copyPath })}>打开副本</button></div>}
    </div>
  </div>;
}
