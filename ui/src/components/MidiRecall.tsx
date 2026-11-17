import { useEffect, useState } from "react";
import type { Session, Track } from "../bridge/types";
import { formatBBT } from "../lib/music";
import { cmd, useStore } from "../store";
import * as I from "./Icons";
import { Select } from "./Select";

type Mode = "cursor" | "timeline" | "cycle";
type Phrase = { id: string; mode: Mode; noteCount: number; ageSeconds: number };
type Pass = { lap: number; noteCount: number; controllerCount: number;
  notes: { pitch: number; beat: number; length: number; velocity: number }[] };
type Lane = { channel: number; startBeat: number; endBeat: number; passes: Pass[]; overlapClipIds: string[] };
type Preview = { revision: number; performances: Phrase[]; droppedEvents: boolean;
  previewId?: string; selectedId?: string; mode?: Mode; closedNotes?: boolean; clips?: Lane[] };

const modeLabel: Record<Mode, string> = { cursor: "停止时演奏", timeline: "跟随时间线", cycle: "循环演奏" };
const close = () => useStore.getState().set({ midiRecallTrackId: null });

export function openMidiRecall(trackId?: string) {
  const state = useStore.getState();
  const track = state.session?.tracks.find((t) => t.id === (trackId ?? state.selectedTrackId));
  if (track?.kind !== "instrument") return state.toast("选择一条乐器轨，再回溯刚才的演奏");
  state.selectTrack(track.id);
  state.set({ midiRecallTrackId: track.id });
}

function NotePreview({ lane, pass }: { lane: Lane; pass: Pass }) {
  const pitches = pass.notes.map((n) => n.pitch);
  const high = Math.max(...pitches) + 1, low = Math.min(...pitches) - 1;
  const scale = 400 / (lane.endBeat - lane.startBeat);
  return <svg className="recall-notes" viewBox="0 0 400 34" preserveAspectRatio="none" role="img" aria-label="音符落点">
    {pass.notes.map((n, i) => <rect key={i} x={(n.beat - lane.startBeat) * scale}
      y={2 + 27 * (high - n.pitch) / (high - low)} width={Math.max(1, n.length * scale)}
      height="3" rx="1" fill="currentColor" opacity={0.45 + n.velocity / 232} />)}
  </svg>;
}

function RecallPreview({ session, track }: { session: Session; track: Track }) {
  const [preview, setPreview] = useState<Preview>();
  const [busy, setBusy] = useState(true);
  const [failed, setFailed] = useState(false);
  async function refresh(performanceId?: string) {
    setBusy(true);
    setFailed(false);
    const data = await cmd<Preview>("midi.recall_preview", { trackId: track.id, ...(performanceId ? { performanceId } : {}) });
    setPreview(data);
    setFailed(!data);
    setBusy(false);
  }
  useEffect(() => { void refresh(); }, [track.id]);
  const stale = preview && preview.revision !== session.revision;
  const lanes = preview?.clips ?? [];
  const overlapping = new Set(lanes.flatMap((lane) => lane.overlapClipIds)).size;
  async function apply() {
    if (!preview?.previewId || stale) return;
    setBusy(true);
    const result = await cmd<{ clipIds: string[]; mode: Mode }>("midi.recall_apply", { previewId: preview.previewId }, preview.revision);
    setBusy(false);
    if (!result) return;
    const state = useStore.getState();
    if (state.midiRecallTrackId === track.id) close();
    state.selectClips(result.clipIds);
    state.set({ editClipId: result.clipIds[0], dock: result.mode === "cycle" && lanes.some((l) => l.passes.length > 1) ? "takes" : "editor", dockOpen: true });
    state.toast(`已恢复 ${result.clipIds.length} 个 MIDI 片段`);
  }
  return <>
    <div className="recall-body">
      <p className="recall-track">{track.name}<span>保留最近约 3 分钟的 MIDI 输入</span></p>
      {preview?.performances.length ? <>
        <label className="recall-picker">演奏
          <Select value={preview.selectedId} disabled={busy} onChange={(e) => void refresh(e.target.value)}>
            {preview.performances.map((phrase) => <option key={phrase.id} value={phrase.id}>
              {modeLabel[phrase.mode]} · {phrase.noteCount} 个音符 · {Math.floor(phrase.ageSeconds)} 秒前
            </option>)}
          </Select>
        </label>
        <div className="recall-lanes">
          {lanes.map((lane) => <div className="recall-lane" key={lane.channel}>
            <div className="recall-range">
              <strong>通道 {lane.channel}</strong>
              <span>{formatBBT(lane.startBeat, session)} → {formatBBT(lane.endBeat, session)}</span>
            </div>
            {lane.passes.map((pass, i) => <div className="recall-pass" key={pass.lap}>
              <span>{preview.mode === "cycle" ? `第 ${pass.lap} 圈` : "音符"}{lane.passes.length > 1 && i === lane.passes.length - 1 ? " · 默认播放" : ""}</span>
              <NotePreview lane={lane} pass={pass} />
              <span>{pass.noteCount} 音符{pass.controllerCount ? ` · ${pass.controllerCount} 控制` : ""}</span>
            </div>)}
          </div>)}
        </div>
        <p className="recall-hint">{preview.mode === "cursor" ? "从当前播放头放入，沿用工程速度。" :
          preview.mode === "cycle" ? "放回循环区间，可在录次面板选择每一圈。" : "放回弹奏时的拍点。"}</p>
        {overlapping > 0 && <p className="recall-hint">会和 {overlapping} 个已有片段重叠，两者都会保留。</p>}
        {preview.closedNotes && <p className="recall-hint">还没松开的音符会在片段内收尾。</p>}
      </> : <p className="recall-empty">{busy ? "正在查看演奏…" : failed ? "读取失败，可以刷新重试。" :
        "还没有可回溯的演奏。为这条轨选择 MIDI 输入，点亮轨道的 R，弹几下后再刷新。"}</p>}
      {preview?.droppedEvents && <p className="recall-hint">输入过密，近期可能有少量事件缺失。</p>}
      {stale && <p className="recall-hint">工程有变化，请先刷新预览。</p>}
      {session.recording && <p className="recall-hint">停止录音后可以写入时间线。</p>}
      {track.frozen && <p className="recall-hint">解冻这条轨后可以写入时间线。</p>}
    </div>
    <div className="recall-actions">
      <button className="btn" disabled={busy} onClick={() => void refresh()}>刷新演奏</button>
      <button className="btn primary" disabled={busy || !preview?.previewId || stale || session.recording || !!track.frozen}
        onClick={() => void apply()}>写入时间线</button>
    </div>
  </>;
}

export function MidiRecallDialog() {
  const session = useStore((s) => s.session);
  const trackId = useStore((s) => s.midiRecallTrackId);
  const track = session?.tracks.find((t) => t.id === trackId);
  if (!session || !track) return null;
  return <div className="modal-back" onPointerDown={close}>
    <section className="modal recall-modal" role="dialog" aria-modal="true" aria-label="MIDI 回溯录音" onPointerDown={(e) => e.stopPropagation()}>
      <div className="phead"><I.Note size={14} /><span className="title">MIDI 回溯录音</span>
        <button className="btn icon flat" autoFocus onClick={close} title="关闭"><I.X size={14} /></button>
      </div>
      <RecallPreview key={track.id} session={session} track={track} />
    </section>
  </div>;
}
