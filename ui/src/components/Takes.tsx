import { useEffect, useRef, useState } from "react";
import type { AudioTake, Clip, MidiTake, MidiTakeStack, Note, Session, TakeSection } from "../bridge/types";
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
  if (!session || !clip || !(clip.takeStack || clip.midiTakeStack))
    return <div className="empty takes-empty">双击带有录次的片段。循环录音和区间补录都可以保留原演奏。</div>;
  return <TakeEditor key={clip.id} clip={clip} session={session} color={track!.color} />;
}

function TakeEditor({ clip, session, color }: { clip: Clip; session: Session; color: string }) {
  const audio = clip.takeStack;
  const midi = clip.midiTakeStack;
  const stack = (midi ?? audio)!;
  const namespace = midi ? "midi_takes" : "takes";
  const [midiSources, setMidiSources] = useState<MidiTake[]>([]);
  const [selection, setSelection] = useState<TakeSection | null>(null);
  const snap = useStore((s) => s.snap);
  const endBeat = clip.startBeat + clip.lengthBeats;
  const asPercent = (beat: number) => 100 * (beat - clip.startBeat) / clip.lengthBeats;
  const disabled = !!session.recording || !backend.native;
  const canChoose = !disabled && (midi?.editable ?? true);
  const preview = midi ? session.midiTakePreview : session.takePreview;
  const isMidi = !!midi;
  useEffect(() => {
    if (!isMidi) return;
    let live = true;
    backend.request<MidiTakeStack>("midi_takes.get", { clipId: clip.id }).then((result) => {
      if (live && result.ok && result.result) setMidiSources(result.result.takes);
    }).catch(() => {});
    return () => { live = false; };
  }, [isMidi, clip.id, session.revision]);
  let low = 127, high = 0;
  for (const notes of [clip.notes ?? [], ...midiSources.map((take) => take.notes ?? [])]) {
    for (const note of notes) { low = Math.min(low, note.pitch); high = Math.max(high, note.pitch); }
  }
  const showNotes = (notes?: Note[]) => <TakeNotes notes={notes ?? []} length={clip.lengthBeats} low={low - 2} high={high + 2} />;
  const ticks = Array.from({ length: 5 }, (_, i) => clip.startBeat + clip.lengthBeats * i / 4);
  const apply = (takeId: number, range?: { startBeat: number; endBeat: number }) =>
    cmd(`${namespace}.choose`, { clipId: clip.id, takeId, ...range });

  function swipe(e: React.PointerEvent<HTMLDivElement>, take: AudioTake | MidiTake) {
    if (e.button !== 0 || !canChoose || ("missing" in take && take.missing) || take.endBeat <= take.startBeat) return;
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
    : midi && !midi.editable ? "关闭片段循环后可挑选原始录次" : "拖动录次选段，按 Shift 可精细定位";
  return <section className="take-editor" style={{ "--take-color": color } as React.CSSProperties}>
    <div className="take-toolbar">
      <span className="take-title">{midi ? <I.Piano size={14} /> : <I.Wave size={14} />}{clip.name} · {stack.takes.length} 遍</span>
      <span className="take-hint">{label}</span>
      {audio && <label className="take-fade">交叉淡化
        <input className="input" type="number" min="0" max="100" step="1" title="拼接处交叉淡化毫秒数"
          aria-label="录次交叉淡化毫秒数" key={audio.crossfadeMs} defaultValue={audio.crossfadeMs} disabled={disabled}
          onKeyDown={(e) => { if (e.key === "Enter") e.currentTarget.blur(); }}
          onBlur={(e) => {
            const n = e.currentTarget.valueAsNumber;
            if (!Number.isFinite(n) || n < 0 || n > 100) e.currentTarget.value = String(audio.crossfadeMs);
            else if (n !== audio.crossfadeMs) void cmd("takes.crossfade_set", { clipId: clip.id, milliseconds: n });
          }} /><span>ms</span>
      </label>}
      {audio && <button className="btn small" disabled={disabled} onClick={() => importTake(clip.id)}><I.Plus size={12} />添加录次</button>}
      {midi && <button className="btn small" onClick={() => useStore.getState().set({ dock: "editor", editClipId: clip.id })}>
        <I.Piano size={12} />编辑合成音符
      </button>}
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
          {midi ? showNotes(clip.notes) : <TakeWave clip={clip} sectionKey={JSON.stringify(stack.sections)} />}
        </div>
      </div>
      {stack.takes.map((take) => {
        const active = stack.sections.filter((s) => s.takeId === take.takeId);
        const missing = "missing" in take && take.missing;
        const unavailable = missing || take.endBeat <= take.startBeat;
        const audition = preview?.clipId === clip.id && preview.takeId === take.takeId;
        return <div className="take-row" key={take.takeId}>
          <div className="take-name">
            <span className="take-number" title={"lap" in take && take.lap > 0 && !take.complete ? "录音在这一圈中途停止" : undefined}>
              {"lap" in take && take.lap > 0 ? take.lap : take.takeId}
            </span>
            <EditableText value={take.name} onCommit={(name) => cmd(`${namespace}.rename`, { clipId: clip.id, takeId: take.takeId, name })} />
            <button className={"btn small flat" + (audition ? " on" : "")} title="试听原录次" aria-label={audition ? "停止试听" : `试听 ${take.name}`}
              disabled={!canChoose || unavailable || (session.playing && !(midi && preview))}
              onClick={() => audition ? cmd(`${namespace}.audition_stop`) : cmd(`${namespace}.audition`, { clipId: clip.id, takeId: take.takeId })}>
              {audition ? <I.Stop size={13} /> : <I.Play size={13} />}
            </button>
            <button className="btn small flat" title="采用这遍覆盖的整段" disabled={!canChoose || unavailable}
              onClick={() => apply(take.takeId)}>选整遍</button>
          </div>
          <div className={"take-wave take-select" + (unavailable ? " unavailable" : "")} onPointerDown={(e) => swipe(e, take)}
            aria-label={`${take.name}，拖动选段`}>
            {highlights(active)}
            {!unavailable && (midi ? showNotes(midiSources.find((s) => s.takeId === take.takeId)?.notes) : <TakeWave clip={clip} takeId={take.takeId} />)}
            {take.startBeat > clip.startBeat && <span className="take-gap before" style={{ width: asPercent(take.startBeat) + "%" }} />}
            {take.endBeat < endBeat && <span className="take-gap" style={{ left: asPercent(take.endBeat) + "%" }} />}
            {missing && <span className="take-missing">音频文件缺失</span>}
            {selection?.takeId === take.takeId && highlights([selection], true)}
          </div>
        </div>;
      })}
    </div>
  </section>;
}

function TakeNotes({ notes, length, low, high }: { notes: Note[]; length: number; low: number; high: number }) {
  return <svg className="take-peaks take-midi-notes" viewBox="0 0 1000 40" preserveAspectRatio="none" aria-hidden="true">
    {notes.map((n, i) => <rect key={i} x={1000 * n.startBeat / length} width={Math.max(1, 1000 * n.lengthBeats / length)}
      y={37 - 34 * (n.pitch - low) / (high - low)} height={2.5} opacity={0.48 + 0.52 * n.velocity / 127} />)}
  </svg>;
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
