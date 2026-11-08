import { useEffect, useState } from "react";
import type { Session, Track } from "../bridge/types";
import { formatBBT, isMixTrack } from "../lib/music";
import { cmd, useStore } from "../store";
import * as I from "./Icons";

type Target = { trackId: string; versionId: string };
type Member = Target & { name: string; active: boolean; editable: boolean; sourceVersionId?: string };
type Version = { id: string; name: string; midiClips: number; audioClips: number; related: Member[] };
type Placement = { clipId: string; name: string; kind: "midi" | "audio"; startBeat: number; endBeat: number; muted: boolean };
type Details = { revision: number; trackId: string; activeVersionId: string; selectedVersionId: string; versions: Version[]; clips: Placement[] };

const close = () => useStore.getState().set({ trackVersionsId: null });

export function openTrackVersions(trackId: string) {
  const state = useStore.getState();
  const track = state.session?.tracks.find((entry) => entry.id === trackId);
  if (!track || isMixTrack(track.kind)) return state.toast("选择一条音频轨或乐器轨");
  state.selectTrack(trackId);
  state.set({ trackVersionsId: trackId });
}

function ClipPreview({ data, session, track, checked, onCheck }: {
  data: Details; session: Session; track: Track; checked: string[]; onCheck: (id: string) => void;
}) {
  const dormant = data.activeVersionId !== data.selectedVersionId;
  const end = Math.max(4, session.lengthBeats, ...data.clips.map((c) => c.endBeat));
  if (!data.clips.length) return <p className="versions-muted versions-empty">这个版本是空的。</p>;
  return <>
    <div className="versions-timeline" role="img" aria-label="时间线片段预览">
      {data.clips.map((c) => <span key={c.clipId} title={c.name} className={c.kind + (c.muted ? " muted" : "")}
        style={{ left: `${c.startBeat * 100 / end}%`, width: `${(c.endBeat - c.startBeat) * 100 / end}%` }} />)}
    </div>
    <div className="versions-clips">
      {data.clips.map((c) => <label key={c.clipId} className="versions-clip">
        {dormant && <input type="checkbox" checked={checked.includes(c.clipId)} onChange={() => onCheck(c.clipId)} />}
        {c.kind === "audio" ? <I.Wave size={13} /> : <I.Note size={13} />}
        <span className="versions-clip-name" title={c.name}>{c.name}</span>
        <small>{formatBBT(c.startBeat, session)} → {formatBBT(c.endBeat, session)}</small>
      </label>)}
    </div>
    {dormant && checked.length > 0 && data.clips.some((c) => checked.includes(c.clipId) &&
      track.clips.some((live) => c.startBeat < live.startBeat + live.lengthBeats && c.endBeat > live.startBeat)) &&
      <p className="versions-muted">所选片段会和当前版本的片段重叠，两者都会保留。</p>}
  </>;
}

function VersionEditor({ session, track }: { session: Session; track: Track }) {
  const [data, setData] = useState<Details>();
  const [view, setView] = useState<string>();
  const [name, setName] = useState("");
  const [group, setGroup] = useState<string[]>([]);
  const [checked, setChecked] = useState<string[]>([]);
  const [renaming, setRenaming] = useState(false);
  const [deleting, setDeleting] = useState(false);
  const [busy, setBusy] = useState(false);
  const [failed, setFailed] = useState(false);
  const [refresh, setRefresh] = useState(0);
  useEffect(() => {
    let cancelled = false;
    void cmd<Details>("track_versions.get", { trackId: track.id, ...(view ? { versionId: view } : {}) }).then((result) => {
      if (cancelled) return;
      if (!result && view) setView(undefined);
      else {
        setData(result);
        setFailed(!result);
      }
    });
    return () => { cancelled = true; };
  }, [track.id, view, session.revision, refresh]);
  const row = data?.versions.find((item) => item.id === data.selectedVersionId);
  const active = row?.id === data?.activeVersionId;
  const ready = !!data && !busy && !session.recording && data.revision === session.revision
    && (!view || data.selectedVersionId === view);
  const editable = ready && !track.frozen;
  const target = row ? { trackId: track.id, versionId: row.id } : undefined;
  const related = row?.related ?? [];
  const others = session.tracks.filter((t) => t.id !== track.id && !isMixTrack(t.kind) && !t.frozen);
  const relatedEditable = editable && related.length > 1 && related.every((t) => t.editable);
  const nameReady = name.trim().length > 0 && name.trim().length <= 80;
  function choose(id?: string) {
    setView(id);
    setChecked([]);
    if (renaming) setName("");
    setRenaming(false);
    setDeleting(false);
  }
  async function change(action: string, params: Record<string, unknown>, follow = false) {
    if (!data || !ready) return;
    setBusy(true);
    const result = await cmd<{ active?: Target[]; clipIds?: string[] }>("track_versions." + action, params, data.revision);
    setBusy(false);
    if (!result) { setRefresh((n) => n + 1); return; }
    if (follow) choose(result.active?.find((t) => t.trackId === track.id)?.versionId);
    if (action === "create" || action === "rename") setName("");
    if (result.clipIds) {
      setChecked([]);
      useStore.getState().toast(`已复制 ${result.clipIds.length} 个片段`);
    }
    setRenaming(false);
    setDeleting(false);
  }
  if (!data || !row || !target) return <div className="versions-body">
    <p className="versions-muted">{failed ? "读取版本失败。" : "正在读取版本…"}</p>
    {failed && <button className="btn" onClick={() => setRefresh((n) => n + 1)}>重试</button>}
  </div>;

  const create = (source: "copy" | "empty") => void change("create", { name, source,
    trackIds: [track.id, ...others.filter((t) => group.includes(t.id)).map((t) => t.id)] }, true);
  const activate = (targets: Target[]) => void change("activate", { targets }, true);
  const scenePlaying = session.scenePlayback?.overrides.includes(track.id);
  return <div className="versions-body">
    <div className="versions-title">
      <div><strong>{track.name}</strong><p className="versions-muted">各版本共用音色、效果、路由和混音自动化。</p></div>
      <button className="btn" disabled={session.recording || busy} onClick={() => void cmd("transport.toggle")}>
        {session.playing ? <I.Stop size={13} /> : <I.Play size={13} />}{session.playing ? "停止" : "播放比较"}
      </button>
    </div>
    <div className="versions-split">
      <div className="versions-list" aria-label="轨道版本列表">
        {data.versions.map((item) => <button key={item.id} className={"versions-row" + (row.id === item.id ? " selected" : "")}
          aria-pressed={row.id === item.id} onClick={() => choose(item.id)}>
          <span className="versions-clip-name">{item.name}</span>
          <small>{item.id === data.activeVersionId ? "当前" : `${item.midiClips + item.audioClips} 段`}</small>
        </button>)}
      </div>
      <div className="versions-preview">
        <div className="versions-range">
          <strong>{row.name}</strong>
          <span>{row.midiClips} MIDI · {row.audioClips} 音频</span>
        </div>
        <ClipPreview data={data} session={session} track={track} checked={checked}
          onCheck={(id) => setChecked((items) => items.includes(id) ? items.filter((entry) => entry !== id) : [...items, id])} />
        {related.length > 1 && <p className="versions-muted">联动轨道 · {related.map((t) => t.name).join("、")}</p>}
        <div className="versions-actions">
          {!active && <button className="btn primary" disabled={!editable} onClick={() => activate([target])}>切换本轨</button>}
          {related.length > 1 && related.some((t) => !t.active) && <button className="btn primary" disabled={!relatedEditable}
            onClick={() => activate(related.map(({ trackId, versionId }) => ({ trackId, versionId })))}>切换整组</button>}
          {related.length > 1 && related.some((t) => t.active) && related.every((t) => t.sourceVersionId) &&
            <button className="btn" disabled={!relatedEditable} onClick={() => activate(related.map((t) => ({
              trackId: t.trackId, versionId: t.sourceVersionId!,
            })))}>回到原组合</button>}
          {!active && <button className="btn" disabled={!editable || !checked.length}
            onClick={() => void change("copy_clips", { ...target, clipIds: checked })}>复制所选到当前</button>}
          <button className="btn icon" title="重命名所选版本" disabled={!ready} onClick={() => { setRenaming(true); setName(row.name); }}><I.Pencil size={13} /></button>
          <button className="btn icon" title="删除所选版本" disabled={!ready || data.versions.length <= 1 || (active && !editable)}
            onClick={() => setDeleting(true)}><I.Trash size={13} /></button>
        </div>
        {deleting && <div className="versions-actions versions-confirm">
          <span>删除「{row.name}」？可撤销。</span>
          <button className="btn" onClick={() => setDeleting(false)}>取消</button>
          <button className="btn" disabled={!ready} onClick={() => void change("delete", { targets: [target] }, true)}>删除版本</button>
        </div>}
      </div>
    </div>
    <div className="versions-create">
      <label>版本名称<input value={name} maxLength={80} placeholder="例如 副歌 B" onChange={(e) => setName(e.target.value)} /></label>
      {renaming ? <>
        <button className="btn primary" disabled={!ready || !nameReady} onClick={() => void change("rename", { name, targets: [target] })}>保存名称</button>
        <button className="btn" onClick={() => { setRenaming(false); setName(""); }}>取消</button>
      </> : <>
        <button className="btn" disabled={!editable || !nameReady} onClick={() => create("copy")}>复制当前</button>
        <button className="btn" disabled={!editable || !nameReady} onClick={() => create("empty")}>新建空白</button>
      </>}
    </div>
    {!renaming && others.length > 0 && <details className="versions-group">
      <summary>同时为其他轨建版本 {group.length ? `· 已选 ${group.length} 轨` : ""}</summary>
      <div>{others.map((t) => <label key={t.id}>
        <input type="checkbox" checked={group.includes(t.id)}
          onChange={() => setGroup((ids) => ids.includes(t.id) ? ids.filter((id) => id !== t.id) : [...ids, t.id])} />{t.name}
      </label>)}</div>
    </details>}
    {track.frozen && <p className="versions-muted">解冻后可以切换编配。</p>}
    {session.recording && <p className="versions-muted">停止录音后可以编辑版本。</p>}
    {scenePlaying && <p className="versions-muted">这条轨正在播放场景，返回编曲后可听到所选版本。</p>}
  </div>;
}

export function TrackVersionsDialog() {
  const session = useStore((s) => s.session);
  const id = useStore((s) => s.trackVersionsId);
  const track = session?.tracks.find((item) => item.id === id);
  if (!track || !session) return null;
  return <div className="modal-back" onPointerDown={close}>
    <section className="modal versions-modal" role="dialog" aria-modal="true" aria-label="轨道版本" onPointerDown={(e) => e.stopPropagation()}>
      <div className="phead"><I.Layers size={14} /><span className="title">轨道版本</span>
        <button className="btn icon flat" onClick={close} title="关闭"><I.X size={14} /></button>
      </div>
      <VersionEditor key={track.id} session={session} track={track} />
    </section>
  </div>;
}
