import { useEffect, useState } from "react";
import type { AudioWarp, Clip, Session, WarpAnchor } from "../bridge/types";
import { barAt, barsBetween, formatBBT, formatTime, snapBeat } from "../lib/music";
import { backend, cmd, translateError, useStore } from "../store";
import { TransientEditor } from "./TransientEditor";
import * as I from "./Icons";

export function openWarp(clipId: string, trackId?: string, page: "anchors" | "transients" = "anchors") {
  const store = useStore.getState();
  if (trackId) store.selectTrack(trackId);
  store.set({ dock: "warp", dockOpen: true, editClipId: clipId, selectedClipIds: [clipId], warpPage: page });
}

export function Warp() {
  const session = useStore((s) => s.session);
  const id = useStore((s) => s.selectedClipIds[0] ?? s.editClipId);
  const track = session?.tracks.find((t) => t.clips.some((c) => c.id === id));
  const clip = track?.clips.find((c) => c.id === id);
  if (!session || !clip || clip.type !== "audio")
    return <div className="empty takes-empty">双击音频片段打开 Warp，或选中片段后切换到此页。</div>;
  return <WarpEditor key={`${session.projectPath}:${id}`} clip={clip} session={session} color={track!.color} />;
}

function WarpWave({ clip, source = false, range }: { clip: Clip; source?: boolean; range?: [number, number] }) {
  const [path, setPath] = useState("");
  const fileKey = source ? clip.file : `${clip.file}:${clip.startBeat}:${clip.lengthBeats}:${clip.offsetBeats}:${clip.warp?.version}`;
  const [startSeconds, endSeconds] = range ?? [];
  useEffect(() => {
    let live = true;
    backend.request<{ peaks: number[] }>("audio.peaks", { clipId: clip.id, points: 1536,
      ...(source ? { view: "source", startSeconds, endSeconds } : {}) })
      .then((r) => {
        if (!live) return;
        const peaks = r.result?.peaks ?? [];
        const parts: string[] = [];
        for (let i = 0; i + 1 < peaks.length; i += 2) {
          const low = 24 - Math.max(-1, Math.min(1, peaks[i])) * 23;
          const high = 24 - Math.max(-1, Math.min(1, peaks[i + 1])) * 23;
          parts.push(`M${i / 2} ${low.toFixed(2)}V${Math.min(low - 0.25, high).toFixed(2)}`);
        }
        setPath(parts.join(""));
      });
    return () => { live = false; };
  }, [clip.id, fileKey, source, startSeconds, endSeconds]);
  return <svg className="take-peaks" viewBox="0 0 1536 48" preserveAspectRatio="none" aria-hidden="true">
    <path d="M0 24H1536" className="take-midline" /><path d={path} className="take-ink" />
  </svg>;
}

function warpTicks(start: number, length: number, session: Session) {
  const positions = new Set([start]);
  if (length <= 32) {
    for (const bar of barsBetween(start, start + length, session))
      for (let beat = bar.start; beat < bar.end && beat <= start + length; beat += bar.meterBeat)
        if (beat >= start) positions.add(beat);
  } else {
    for (let i = 1; i <= 8; ++i) {
      const beat = barAt(start + length * i / 8, session).start;
      if (beat >= start) positions.add(beat);
    }
  }
  return [...positions].map((beat) => {
    const bar = barAt(beat, session);
    const major = Math.abs(beat - bar.start) < 1e-7;
    const label = major || (beat === start) || (length <= 12 && bar.meterBeat >= 0.5) ? formatBBT(beat, session) : "";
    return { beat, major, label };
  });
}

function WarpEditor({ clip, session, color }: { clip: Clip; session: Session; color: string }) {
  const snap = useStore((s) => s.snap);
  const [loaded, setLoaded] = useState<{ revision: number; data: AudioWarp } | null>(null);
  const [error, setError] = useState("");
  const [pending, setPending] = useState(false);
  const [bpm, setBpm] = useState("");
  const [selected, setSelected] = useState(1);
  const transients = useStore((s) => s.warpPage === "transients");
  const setTransients = (show: boolean) => useStore.getState().set({ warpPage: show ? "transients" : "anchors" });
  const [drag, setDrag] = useState<{ index: number; x: number; width: number; beat: number; revision: number } | null>(null);
  useEffect(() => {
    if (!backend.native) return;
    let live = true;
    backend.request<AudioWarp>("warp.get", { clipId: clip.id }).then((r) => {
      if (!live) return;
      if (r.ok && r.result) {
        setLoaded({ revision: r.revision, data: r.result });
        setError("");
      } else setError(translateError(r.error ?? "读取 Warp 失败"));
    });
    return () => { live = false; };
  }, [clip.id, session.revision]);

  if (!backend.native) return <div className="empty takes-empty">请在桌面版中编辑音频 Warp。</div>;
  if (error || !loaded) return <div className="empty takes-empty">{error || "正在读取音频…"}</div>;
  const { data, revision } = loaded;
  const { anchors, sourceDuration, sourceStart, sourceEnd, startBeat, lengthBeats, offsetBeats } = data;
  const origin = startBeat - offsetBeats;
  const axisLength = lengthBeats * 1.14;
  const current = Math.min(selected, anchors.length - 1);
  const anchor = anchors[current];
  const shownSource = anchor ? String(Number(anchor.sourceSeconds.toFixed(6))) : "";
  const shownBeat = anchor ? String(Number((origin + anchor.targetBeat).toFixed(6))) : "";
  const editable = data.available && !session.recording && !pending && revision === session.revision;
  const percent = (value: number, extent: number) => 100 * value / extent;
  const clamp = (x: number, a: number, b: number) => Math.min(b, Math.max(a, x));

  async function change(method: string, values: Record<string, unknown> = {}, seenRevision = revision) {
    setPending(true);
    try {
      return await cmd<AudioWarp>(method, { clipId: clip.id, ...values }, seenRevision);
    } finally {
      setPending(false);
    }
  }
  const apply = (next: WarpAnchor[], seenRevision = revision) => change("warp.set", { anchors: next }, seenRevision);
  const setAnchor = (i: number, updated: WarpAnchor, seenRevision = revision) =>
    apply(anchors.map((a, index) => index === i ? updated : a), seenRevision);

  function insert(e: React.MouseEvent<HTMLDivElement>) {
    if (!editable || !data.enabled || e.target !== e.currentTarget) return;
    const bounds = e.currentTarget.getBoundingClientRect();
    const sourceSeconds = clamp((e.clientX - bounds.left) / bounds.width, 0, 1) * sourceDuration;
    const i = anchors.findIndex((a) => a.sourceSeconds > sourceSeconds);
    if (i < 1 || sourceSeconds - anchors[i - 1].sourceSeconds < 0.0001 || anchors[i].sourceSeconds - sourceSeconds < 0.0001) return;
    const a = anchors[i - 1], b = anchors[i];
    const targetBeat = a.targetBeat + (b.targetBeat - a.targetBeat) * (sourceSeconds - a.sourceSeconds) / (b.sourceSeconds - a.sourceSeconds);
    void apply([...anchors.slice(0, i), { sourceSeconds, targetBeat }, ...anchors.slice(i)])
      .then((result) => { if (result) setSelected(i); });
  }

  function dragBeat(index: number, dx: number, width: number, free: boolean) {
    const a = anchors[index], left = anchors[index - 1], right = anchors[index + 1];
    const before = a.sourceSeconds - left.sourceSeconds;
    const after = right ? right.sourceSeconds - a.sourceSeconds : 0;
    const lower = Math.max(left.targetBeat + Math.max(0.001, before / 6), right ? right.targetBeat - after * 10 : 0);
    const upper = Math.min(left.targetBeat + before * 10, right ? right.targetBeat - Math.max(0.001, after / 6) : 1e6);
    const beat = origin + a.targetBeat + dx * axisLength / width;
    return clamp(snapBeat(beat, free ? 0 : snap, session) - origin, lower, upper);
  }

  return <section className="warp-editor" style={{ "--take-color": color } as React.CSSProperties}>
    <div className="warp-toolbar">
      <span className="take-title"><I.Wave size={14} />{clip.name}</span>
      {!transients && <button className={"btn small" + (data.enabled ? " on" : "")} disabled={!editable}
        onClick={() => void change(data.enabled ? "warp.disable" : "warp.enable",
          !data.enabled && bpm !== "" ? { sourceBpm: Number(bpm) } : {})}>
        {data.enabled ? "关闭 Warp" : "启用 Warp"}
      </button>}
      {!transients && !data.enabled && <label className="warp-field">原速 BPM
        <input className="input" type="number" min="10" max="600" step="0.01" placeholder="按当前长度"
          aria-label="原速 BPM" value={bpm} disabled={!editable} onChange={(e) => setBpm(e.target.value)} />
      </label>}
      <button className="btn small" onClick={() => void cmd("transport.seek", { beat: startBeat })}>定位到片段</button>
      <button className={"btn small" + (transients ? " on" : "")} disabled={!data.available}
        onClick={() => setTransients(!transients)}>{transients ? "返回锚点" : "检测起音"}</button>
      <span className="warp-hint">{transients ? "起音预览 · 对齐或切片" : data.enabled ? "跟随工程速度 · 保持音高" : data.available ? "适用于节拍、人声与录音片段" : ""}</span>
    </div>
    {!data.available && <div className="warp-message">{translateError(data.reason)}</div>}
    {transients && data.available && <TransientEditor clip={clip} session={session} warp={data} warpRevision={revision}
      renderWave={(range) => <WarpWave clip={clip} source range={range} />} onApplied={() => setTransients(false)} />}
    {!transients && sourceDuration > 0 && !clip.takeStack && <div className="warp-lanes">
      <div className="warp-label"><strong>原始音频</strong><span>{formatTime(sourceDuration)}</span></div>
      <div className={"warp-wave" + (data.enabled && editable ? " add-anchor" : "")} onDoubleClick={insert}
        aria-label="原始波形，双击添加锚点">
        <WarpWave clip={clip} source />
        <div className="warp-window" style={{ left: percent(sourceStart, sourceDuration) + "%",
          width: percent(Math.min(sourceDuration, sourceEnd) - sourceStart, sourceDuration) + "%" }} />
        {anchors.map((a, i) => <button key={i} className={"warp-anchor source" + (current === i ? " selected" : "")}
          style={{ left: `clamp(8px, ${percent(a.sourceSeconds, sourceDuration)}%, calc(100% - 8px))` }}
          aria-label={`原始锚点 ${i + 1}`} title={`锚点 ${i + 1} · ${formatTime(a.sourceSeconds)}`}
          onClick={() => setSelected(i)}>{i + 1}</button>)}
      </div>
      {data.enabled && <>
        <div className="warp-label"><strong>工程拍点</strong><span>{formatBBT(startBeat, session)} 起</span></div>
        <div className="warp-wave warp-target" aria-label="对齐后的波形，拖动目标锚点">
          <div className="warp-target-wave" style={{ width: percent(lengthBeats, axisLength) + "%" }}><WarpWave clip={clip} /></div>
          {warpTicks(startBeat, axisLength, session).map(({ beat, major, label }) => <span key={beat}
            className={"warp-tick" + (major ? " major" : "")} style={{ left: percent(beat - startBeat, axisLength) + "%" }}>{label}</span>)}
          {anchors.map((a, i) => {
            const local = a.targetBeat - offsetBeats;
            if (local < -1e-7 || local > lengthBeats + 1e-7) return null;
            const at = drag?.index === i ? drag.beat - offsetBeats : local;
            return <button key={i} className={"warp-anchor target" + (current === i ? " selected" : "")}
              style={{ left: `clamp(8px, ${percent(at, axisLength)}%, calc(100% - 8px))` }}
              aria-label={`目标锚点 ${i + 1}`} title={`锚点 ${i + 1} · ${formatBBT(origin + a.targetBeat, session)}`}
              onClick={() => setSelected(i)}
              onPointerDown={(e) => {
                setSelected(i);
                if (!editable || i === 0 || e.button !== 0) return;
                e.currentTarget.setPointerCapture(e.pointerId);
                setDrag({ index: i, x: e.clientX, width: e.currentTarget.parentElement!.clientWidth, beat: a.targetBeat, revision });
              }}
              onPointerMove={(e) => {
                if (drag?.index !== i) return;
                setDrag({ ...drag, beat: dragBeat(i, e.clientX - drag.x, drag.width, e.shiftKey) });
              }}
              onPointerUp={(e) => {
                if (drag?.index !== i) return;
                setDrag(null);
                if (drag.revision === revision && Math.abs(e.clientX - drag.x) > 2)
                  void setAnchor(i, { ...a, targetBeat: dragBeat(i, e.clientX - drag.x, drag.width, e.shiftKey) }, drag.revision);
              }}
              onPointerCancel={() => setDrag(null)}>{i + 1}</button>;
          })}
        </div>
      </>}
    </div>}
    {!transients && data.enabled && anchor && <form className="warp-controls" key={`${revision}:${current}`} onSubmit={(e) => {
      e.preventDefault();
      const fields = new FormData(e.currentTarget);
      const source = fields.get("source"), beat = fields.get("beat");
      const sourceSeconds = source === null || source === shownSource ? anchor.sourceSeconds : Number(source);
      const targetBeat = beat === shownBeat ? anchor.targetBeat : Number(beat) - origin;
      if (current > 0) void setAnchor(current, { sourceSeconds, targetBeat });
    }}>
      <strong>锚点 {current + 1}</strong>
      <label className="warp-field">原始秒
        <input name="source" className="input" type="number" step="any" min="0" max={sourceDuration} required
          defaultValue={shownSource} disabled={!editable || current === 0 || current === anchors.length - 1} />
      </label>
      <label className="warp-field">工程拍（从 0 起）
        <input name="beat" className="input" type="number" step="any" required
          defaultValue={shownBeat} disabled={!editable || current === 0} />
      </label>
      <button type="submit" className="btn small" disabled={!editable || current === 0}>应用锚点</button>
      <button type="button" className="btn small" disabled={!editable || current === 0 || current === anchors.length - 1}
        onClick={() => void apply(anchors.filter((_, i) => i !== current))}>删除锚点</button>
      <span className="warp-hint">双击原始波形添加锚点 · 拖动目标锚点，Shift 取消吸附</span>
    </form>}
  </section>;
}
