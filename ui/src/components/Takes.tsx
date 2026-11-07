import { useEffect, useRef, useState } from "react";
import type { AudioTake, Clip, Session, TakeSection } from "../bridge/types";
import { dragPointer } from "../lib/canvas";
import { formatBBT, snapBeat } from "../lib/music";
import { backend, cmd, useStore } from "../store";
import { EditableText } from "./Controls";
import * as I from "./Icons";

export function openTakes(clipId: string, trackId?: string) {
  const state = useStore.getState();
  if (trackId) state.selectTrack(trackId);
  state.set({ dock: "takes", dockOpen: true, editClipId: clipId, selectedClipIds: [clipId] });
}

export async function importTake(clipId: string) {
  const path = await backend.dialog("import_audio", "选择要加为录次的音频");
  if (!path) return;
  const result = await cmd<{ clipId: string }>("takes.import", { clipId, path });
  if (result) openTakes(result.clipId);
}

export function Takes() {
  const session = useStore((s) => s.session);
  const id = useStore((s) => s.editClipId ?? s.selectedClipIds[0]);
  const track = session?.tracks.find((t) => t.clips.some((c) => c.id === id));
  const clip = track?.clips.find((c) => c.id === id);
  if (!session || !clip || !clip.takeStack)
    return <div className="empty takes-empty">双击带有录次的音频片段，或在检查器给选中的音频添加录次。</div>;
  return <TakeEditor key={clip.id} clip={clip} session={session} color={track!.color} />;
}

function TakeEditor({ clip, session, color }: { clip: Clip; session: Session; color: string }) {
  const stack = clip.takeStack!;
  const [selection, setSelection] = useState<TakeSection | null>(null);
  const snap = useStore((s) => s.snap);
  const endBeat = clip.startBeat + clip.lengthBeats;
  const asPercent = (beat: number) => 100 * (beat - clip.startBeat) / clip.lengthBeats;
  const disabled = !!session.recording || !backend.native;
  const ticks = Array.from({ length: 5 }, (_, i) => clip.startBeat + clip.lengthBeats * i / 4);
  const apply = (takeId: number, range?: { startBeat: number; endBeat: number }) =>
    cmd("takes.choose", { clipId: clip.id, takeId, ...range });

  function swipe(e: React.PointerEvent<HTMLDivElement>, take: AudioTake) {
    if (e.button !== 0 || disabled || take.missing || take.endBeat <= take.startBeat) return;
    e.preventDefault();
    const rect = e.currentTarget.getBoundingClientRect();
    if (rect.width < 1) return;
    const locate = (x: number, free: boolean) => {
      const beat = clip.startBeat + (x - rect.left) * clip.lengthBeats / rect.width;
      return Math.max(take.startBeat, Math.min(take.endBeat, snapBeat(beat, free ? 0 : snap, session)));
    };
    const initial = e.clientX;
    const anchor = locate(initial, e.shiftKey);
    const rangeFor = (dx: number, free: boolean) => {
      const beat = locate(initial + dx, free);
      return { takeId: take.takeId, startBeat: Math.min(anchor, beat), endBeat: Math.max(anchor, beat) };
    };
    dragPointer(e, (dx, _, event) => setSelection(rangeFor(dx, event.shiftKey)), (dx, _, event) => {
      const range = rangeFor(dx, event.shiftKey);
      setSelection(null);
      if (Math.abs(dx) >= 4 && range.endBeat > range.startBeat + 1e-6)
        void apply(take.takeId, { startBeat: range.startBeat, endBeat: range.endBeat });
    });
  }

  function highlights(ranges: TakeSection[], draft = false) {
    return ranges.map((range) => <span key={`${range.takeId}:${range.startBeat}:${range.endBeat}`}
      className={"take-range" + (draft ? " draft" : "")}
      style={{ left: asPercent(range.startBeat) + "%", width: asPercent(range.endBeat) - asPercent(range.startBeat) + "%" }}
      title={`${formatBBT(range.startBeat, session)}–${formatBBT(range.endBeat, session)}`} />);
  }

  const label = selection
    ? `${formatBBT(selection.startBeat, session)} 至 ${formatBBT(selection.endBeat, session)}`
    : "在录次波形上拖动选段，按 Shift 可精细定位";
  return <section className="take-editor" style={{ "--take-color": color } as React.CSSProperties}>
    <div className="take-toolbar">
      <span className="take-title"><I.Wave size={14} />{clip.name} · {stack.takes.length} 遍</span>
      <span className="take-hint">{label}</span>
      <label className="take-fade">交叉淡化
        <input className="input" type="number" min="0" max="100" step="1" title="拼接处交叉淡化毫秒数"
          aria-label="录次交叉淡化毫秒数" key={stack.crossfadeMs} defaultValue={stack.crossfadeMs} disabled={disabled}
          onKeyDown={(e) => { if (e.key === "Enter") e.currentTarget.blur(); }}
          onBlur={(e) => {
            const n = e.currentTarget.valueAsNumber;
            if (!Number.isFinite(n) || n < 0 || n > 100) e.currentTarget.value = String(stack.crossfadeMs);
            else if (n !== stack.crossfadeMs) void cmd("takes.crossfade_set", { clipId: clip.id, milliseconds: n });
          }} /><span>ms</span>
      </label>
      <button className="btn small" disabled={disabled} onClick={() => importTake(clip.id)}><I.Plus size={12} />添加录次</button>
    </div>
    <div className="take-lanes">
      <div className="take-row take-time">
        <span className="take-name">时间</span>
        <div className="take-ruler">{ticks.map((beat, i) => <span key={i}>{formatBBT(beat, session)}</span>)}</div>
      </div>
      <div className="take-row take-main">
        <span className="take-name">当前合成</span>
        <div className="take-wave">
          {highlights(stack.sections)}
          <TakeWave clip={clip} sectionKey={stack.sections.map((r) => `${r.takeId}:${r.startBeat}:${r.endBeat}`).join("|")} />
        </div>
      </div>
      {stack.takes.map((take) => {
        const active = stack.sections.filter((s) => s.takeId === take.takeId);
        const unavailable = take.missing || take.endBeat <= take.startBeat;
        const audition = session.takePreview?.clipId === clip.id && session.takePreview.takeId === take.takeId;
        return <div className="take-row" key={take.takeId}>
          <div className="take-name">
            <span className="take-number">{take.takeId}</span>
            <EditableText value={take.name} onCommit={(name) => cmd("takes.rename", { clipId: clip.id, takeId: take.takeId, name })} />
            <button className={"btn small flat" + (audition ? " on" : "")} title="试听原录音" aria-label={audition ? "停止试听" : `试听 ${take.name}`}
              disabled={disabled || unavailable || session.playing}
              onClick={() => audition ? cmd("takes.audition_stop") : cmd("takes.audition", { clipId: clip.id, takeId: take.takeId })}>
              {audition ? <I.Stop size={13} /> : <I.Play size={13} />}
            </button>
            <button className="btn small flat" title="采用这遍覆盖的整段" disabled={disabled || unavailable}
              onClick={() => apply(take.takeId)}>选整遍</button>
          </div>
          <div className={"take-wave take-select" + (unavailable ? " unavailable" : "")} onPointerDown={(e) => swipe(e, take)}
            aria-label={`${take.name}波形，拖动选择录音`}>
            {highlights(active)}
            {!unavailable && <TakeWave clip={clip} takeId={take.takeId} />}
            {take.startBeat > clip.startBeat && <span className="take-gap before" style={{ width: asPercent(take.startBeat) + "%" }} />}
            {take.endBeat < endBeat && <span className="take-gap" style={{ left: asPercent(take.endBeat) + "%" }} />}
            {take.missing && <span className="take-missing">音频文件缺失</span>}
            {selection?.takeId === take.takeId && highlights([selection], true)}
          </div>
        </div>;
      })}
    </div>
  </section>;
}

function TakeWave({ clip, takeId, sectionKey }: { clip: Clip; takeId?: number; sectionKey?: string }) {
  const ref = useRef<SVGSVGElement>(null);
  const [path, setPath] = useState("");
  const { id, startBeat, offsetBeats, lengthBeats } = clip;
  const tempoKey = useStore((s) => JSON.stringify(s.session?.tempoMap ?? []));
  useEffect(() => {
    let live = true;
    const observer = new IntersectionObserver((entries) => {
      if (!entries.some((entry) => entry.isIntersecting)) return;
      observer.disconnect();
      backend.request<{ peaks: number[] }>("audio.peaks", { clipId: id, points: 512, ...(takeId ? { takeId } : {}) }).then((result) => {
        if (!live || !result.ok || !result.result) return;
        const peaks = result.result.peaks;
        let next = "";
        for (let i = 0; i + 1 < peaks.length; i += 2) {
          const low = 20 - Math.max(-1, Math.min(1, peaks[i])) * 19;
          const high = 20 - Math.max(-1, Math.min(1, peaks[i + 1])) * 19;
          next += `M${i / 2} ${low.toFixed(2)}V${Math.min(low - 0.3, high).toFixed(2)}`;
        }
        setPath(next);
      });
    });
    if (ref.current) observer.observe(ref.current);
    return () => { live = false; observer.disconnect(); };
  }, [id, takeId, startBeat, offsetBeats, lengthBeats, sectionKey, tempoKey]);
  return <svg ref={ref} className="take-peaks" viewBox="0 0 512 40" preserveAspectRatio="none" aria-hidden="true">
    <path d="M0 20H512" className="take-midline" />
    <path d={path} className="take-ink" />
  </svg>;
}
