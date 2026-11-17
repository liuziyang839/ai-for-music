import { useCallback, useState, type CSSProperties, type MouseEvent } from "react";
import type { CellFollowAction, Clip, Scene, SceneCell, SceneFollowAction, SceneQuantize, Track } from "../bridge/types";
import { followBadge, followSummary } from "../lib/follow";
import { barAt, isMixTrack, trackColors } from "../lib/music";
import { backend, cmd, openDrums, transportRef, useStore } from "../store";
import { EditableText } from "./Controls";
import { FollowEditor, type FollowTarget } from "./FollowActions";
import * as I from "./Icons";
import { openMenu, type MenuItem } from "./Menu";
import { Select } from "./Select";

type OpenFollow = (sceneId: string, trackId: string | undefined, anchor: Element) => void;

/** Shows what happens next (e.g. "↓ 下一个", "↓↻ 70%"); a faint "+" on hover when nothing is set. */
function FollowBadge({ follow, scope, clipBeats, names, disabled, onOpen }: {
  follow?: CellFollowAction | SceneFollowAction; scope: "cell" | "scene"; clipBeats?: number; names: string[];
  disabled: boolean; onOpen: (anchor: Element) => void;
}) {
  const badge = followBadge(follow, names);
  const summary = followSummary(follow, scope, clipBeats, names);
  return <button type="button" className={"fa-badge" + (badge ? "" : " off")} disabled={disabled}
    aria-label={(scope === "cell" ? "片段" : "场景") + "后续动作：" + summary}
    title={(badge ? summary : scope === "cell" ? "设置后续动作：播放完后自动切到其他片段" : "设置场景后续动作：N 小节后自动切换场景") + " · 点击编辑"}
    onClick={(e) => { e.stopPropagation(); onOpen(e.currentTarget); }}>
    {badge ? <><b>{badge.glyph}</b>{badge.text}</> : "⤳"}
  </button>;
}

function options(e: MouseEvent, items: MenuItem[]) {
  const r = e.currentTarget.getBoundingClientRect();
  openMenu({ clientX: e.clientX || r.left, clientY: e.clientY || r.bottom,
    preventDefault: () => e.preventDefault() }, items);
}

function openCell(trackId: string, clip: Clip, dock: "editor" | "steps" | "scenes") {
  if (clip.drumPatternId) return openDrums(trackId, clip, true);
  useStore.setState({ selectedTrackId: trackId, selectedClipIds: [], editClipId: clip.id, dock, dockOpen: true,
    ...(clip.type === "audio" ? { inspectorOpen: true } : {}) });
}

function Cell({ row, track, cell, quantize, source, editable, canPlay, names, openFollow }: {
  row: Scene; track: Track; cell?: SceneCell; quantize: SceneQuantize; source?: Clip;
  editable: boolean; canPlay: boolean; names: string[]; openFollow: OpenFollow;
}) {
  const clip = cell?.clip;
  const loop = cell?.loop ?? false;
  const live = useStore((s) => clip ? s.transport.scenePlayback?.cells[clip.id]?.playing : false);
  const queued = useStore((s) => clip ? s.transport.scenePlayback?.cells[clip.id]?.queued : null);
  const selected = useStore((s) => !!clip && s.editClipId === clip.id);
  const fields = { sceneId: row.id, trackId: track.id };
  const update = (p: Record<string, unknown>) => cmd("scene.cell_set", { ...fields, ...p });
  const canEdit = editable && !track.frozen;
  const edit = () => { if (clip) openCell(track.id, clip, clip.type === "midi" ? "editor" : "scenes"); };
  const open = (e: MouseEvent) => options(e, [
    ...(clip ? [
      { header: clip.name },
      { label: clip.type === "midi" ? "在钢琴卷帘中打开" : "查看增益与淡变", action: edit },
      ...(clip.type === "midi" ? [{ label: "在步进格中打开", action: () => openCell(track.id, clip, "steps") }] : []),
      { label: loop ? "切换为单次播放" : "切换为循环播放", disabled: !canEdit, action: () => update({ loop: !loop }) },
      { label: "后续动作…", note: followSummary(cell?.follow, "cell", clip.lengthBeats, names), disabled: !canPlay,
        action: () => { const el = document.querySelector(`[data-cell="${row.id}:${track.id}"]`); if (el) openFollow(row.id, track.id, el); } },
      { label: "停止这条轨道的场景片段", disabled: !canPlay, action: () => cmd("scene.stop", { trackId: track.id, quantize }) },
      { sep: true } as const,
    ] : []),
    { label: source ? "复制所选片段 · " + source.name : "在编曲中选一个片段再复制", disabled: !canEdit || !source,
      action: () => { if (source) void update({ clipId: source.id }); } },
    ...(track.kind === "instrument" ? [{ label: "新建一小节 MIDI", disabled: !canEdit, action: async () => {
      const bar = barAt(transportRef.current.positionBeats, useStore.getState().session);
      const result = await update({ lengthBeats: bar.end - bar.start });
      if (result) useStore.setState({ selectedTrackId: track.id, selectedClipIds: [], editClipId: result.clipId, dock: "editor" });
    } }] : []),
    ...(clip ? [{ sep: true } as const, { label: "移除单元", danger: true, disabled: !canEdit, action: () => update({ clipId: null }) }] : []),
  ]);
  if (!clip) return <td><button className="scene-empty-cell" onClick={open} onContextMenu={open} disabled={!canEdit}
    aria-label={"添加片段 · " + row.name + " · " + track.name} title="添加编曲片段或新建 MIDI"><I.Plus size={13} /></button></td>;
  return <td onContextMenu={open}>
    <div className={"scene-clip" + (selected ? " selected" : "") + (live ? " live" : "") + (queued ? " queued" : "")}
      data-cell={row.id + ":" + track.id} style={{ "--cell-color": clip.color } as CSSProperties}>
      <button className="btn flat icon small scene-cell-launch" aria-label={"启动 " + clip.name} disabled={!canPlay || !!track.frozen}
        title={queued === "stop" ? "等待停止" : queued ? "已排队" : live ? "正在播放 · 再按重新启动" : "按所选对齐方式启动"}
        onClick={() => cmd("scene.launch", { ...fields, quantize })}><I.Play size={14} /></button>
      <button className="scene-clip-title" onClick={edit} title={clip.name}>
        <strong>{clip.name}</strong><span>{clip.type === "midi" ? "MIDI" : "音频"} · {queued === "stop" ? "待停止" : queued ? "排队" : loop ? "循环" : "单次"}</span>
      </button>
      <FollowBadge follow={cell.follow} scope="cell" clipBeats={clip.lengthBeats} names={names} disabled={!canPlay || !!track.frozen}
        onOpen={(el) => openFollow(row.id, track.id, el.closest(".scene-clip") ?? el)} />
      <button className="btn flat icon small" onClick={open} aria-label={clip.name + " 的单元选项"} title="单元选项">⋯</button>
    </div>
  </td>;
}

function TrackHeader({ track, quantize, canPlay }: { track: Track; quantize: SceneQuantize; canPlay: boolean }) {
  const live = useStore((s) => s.transport.scenePlayback?.overrides.includes(track.id));
  return <th scope="col">
    <div className="scene-track">
      <button className="btn flat scene-track-name" title={track.name} onClick={() => useStore.getState().selectTrack(track.id)}>
        <i style={{ background: track.color }} />{track.name}
      </button>
      <button className={"btn flat icon small" + (live ? " on" : "")} title={live ? "场景正在接管此轨 · 点击返回编曲" : "此轨沿用编曲"}
        aria-label={"返回编曲 · " + track.name} onClick={() => cmd("scene.return", { trackId: track.id })}><I.Follow size={13} /></button>
      <button className="btn flat icon small" title="按所选对齐方式停止该轨的场景片段" aria-label={"停止场景 · " + track.name}
        disabled={!canPlay} onClick={() => cmd("scene.stop", { trackId: track.id, quantize })}><I.Stop size={13} /></button>
    </div>
  </th>;
}

export function Scenes() {
  const s = useStore((st) => st.session);
  const selected = useStore((st) => st.selectedClipIds);
  const playing = useStore((st) => st.transport.playing);
  const recording = useStore((st) => st.transport.recording);
  const capture = useStore((st) => st.transport.scenePlayback?.capture);
  const quantize = useStore((st) => st.sceneQuantize);
  const activeScene = useStore((st) => st.transport.scenePlayback?.activeSceneId ?? null);
  const [follow, setFollow] = useState<FollowTarget | null>(null);
  const openFollow = useCallback<OpenFollow>((sceneId, trackId, anchor) =>
    setFollow((now) => now && now.sceneId === sceneId && now.trackId === trackId ? null
      : { sceneId, trackId, anchor: anchor.getBoundingClientRect() }), []);
  const closeFollow = useCallback(() => setFollow(null), []);
  if (!backend.native && !s?.scenes) return <div className="roll-empty">在桌面版打开场景网格。</div>;
  const rows = s?.scenes ?? [];
  const names = rows.map((row) => row.name);
  const tracks = s?.tracks.filter((t) => !isMixTrack(t.kind)) ?? [];
  const source = selected.length === 1 ? tracks.flatMap((t) => t.clips).find((c) => c.id === selected[0]) : undefined;
  const editable = !playing && !recording;
  const capturing = capture?.state === "recording";
  const canPlay = !recording;
  const write = async (atPlayhead: boolean) => {
    if (transportRef.current.playing && !await cmd("transport.stop")) return;
    const startBeat = useStore.getState().session?.positionBeats ?? transportRef.current.positionBeats;
    const result = await cmd<{ clipIds: string[] }>("scene.capture_write", atPlayhead ? { startBeat } : {});
    if (result) {
      useStore.getState().selectClips(result.clipIds, null);
      useStore.getState().toast("已写入 " + result.clipIds.length + " 个可编辑片段");
    }
  };
  return (
    <section className="scene-dock" aria-label="场景网格">
      <div className="scene-toolbar">
        <button className="btn primary" disabled={!editable || rows.length >= 64}
          onClick={() => cmd("scene.save", { name: "场景 " + (rows.length + 1), color: trackColors()[rows.length % trackColors().length] })}>
          <I.Plus size={13} />新建场景
        </button>
        <label title="播放中使用的启动和停止拍点">对齐 <Select className="input" aria-label="场景对齐" value={quantize}
          onChange={(e) => useStore.setState({ sceneQuantize: e.target.value as SceneQuantize })}>
          <option value="bar">下一小节</option><option value="beat">下一拍</option><option value="half">下一半拍</option><option value="immediate">即时</option>
        </Select></label>
        <button className="btn" disabled={!canPlay} onClick={() => cmd("scene.stop", { quantize })} title="停止场景片段，保持当前轨道来源"><I.Stop size={13} />停止片段</button>
        <button className="btn" onClick={() => cmd("scene.return")} title="所有轨道切回时间线"><I.Follow size={13} />返回编曲</button>
        <div className="scene-capture">
          {capturing ? <><button className="btn scene-recording" onClick={() => cmd("scene.capture_end")}><I.Stop size={13} />结束捕捉</button>
            <span role="status" className="label">捕捉中 · {capture.clipCount} 段</span></>
            : capture ? <>
              <span role="status" className="label" title={capture.error}>{capture.state === "ready" ? capture.clipCount + " 段待写入" : "捕捉失败"}</span>
              <button className="btn primary" disabled={capture.state !== "ready" || !capture.clipCount}
                onClick={(e) => options(e, [
                  { label: "追加到编曲后的下一小节", action: () => write(false) },
                  { label: "写入播放头（须无重叠）", action: () => write(true) },
                ])}>写入编曲</button>
              <button className="btn flat" onClick={() => cmd("scene.capture_discard")}>丢弃</button>
            </> : <button className="btn" disabled={!canPlay || !!s?.loop.enabled || !rows.some((row) => row.cells.length)}
              onClick={() => cmd("scene.capture_begin")} title={s?.loop.enabled ? "关闭编曲循环后可以捕捉" : "记录实际启动、切换与停止的场景片段"}>
              <I.Record size={13} />捕捉场景
            </button>}
        </div>
      </div>
      {!rows.length ? <div className="scene-onboarding"><I.Grid size={26} /><strong>把片段摆进场景，边听边试编排</strong>
        <span>新建场景后，在编曲里选一个片段，再点网格里的「＋」。每行可以一起启动。</span>
      </div> : <div className="scene-scroll">
        <table className="scene-table">
          <thead><tr><th scope="col" className="scene-row-header">场景</th>
            {tracks.map((track) => <TrackHeader key={track.id} track={track} quantize={quantize} canPlay={canPlay} />)}
          </tr></thead>
          <tbody>{rows.map((row, index) => {
            const cells = new Map(row.cells.map((cell) => [cell.trackId, cell]));
            const save = (p: Record<string, unknown>) => cmd("scene.save", { sceneId: row.id, name: row.name, ...p });
            const move = (index: number) => cmd("scene.move", { sceneId: row.id, index });
            return <tr key={row.id}>
              <th scope="row" className={"scene-row-header" + (activeScene === row.id ? " scene-row-active" : "")}
                style={{ "--cell-color": row.color } as CSSProperties}>
                <div className="scene-row-name" data-scene-row={row.id}>
                  <button className="btn icon small scene-row-launch" aria-label={"播放整行 · " + row.name} title="播放整行"
                    disabled={!canPlay || (!row.cells.length && !row.stopEmpty)} onClick={() => cmd("scene.launch", { sceneId: row.id, quantize })}>
                    <I.Play size={14} />
                  </button>
                  {editable ? <EditableText value={row.name} className="scene-name" onCommit={(name) => save({ name })} />
                    : <span className="scene-name" title={row.name}>{row.name}</span>}
                  {row.stopEmpty && <I.Stop size={11} aria-label="空单元会停止" />}
                  <FollowBadge follow={row.follow} scope="scene" names={names} disabled={!canPlay}
                    onOpen={(el) => openFollow(row.id, undefined, el.closest(".scene-row-header") ?? el)} />
                  <button className="btn flat icon small" aria-label={row.name + " 的场景选项"} title="场景选项" disabled={!editable}
                    onClick={(e) => options(e, [
                      { label: "场景后续动作…", note: followSummary(row.follow, "scene", 4, names), action: () => {
                        const el = document.querySelector(`[data-scene-row="${row.id}"]`); if (el) openFollow(row.id, undefined, el);
                      } },
                      { label: row.stopEmpty ? "空单元继续播放" : "空单元停止场景片段", action: () => save({ stopEmpty: !row.stopEmpty }) },
                      { label: "上移场景", disabled: index === 0, action: () => move(index - 1) },
                      { label: "下移场景", disabled: index === rows.length - 1, action: () => move(index + 1) },
                      { sep: true },
                      { label: "删除场景", danger: true, action: () => cmd("scene.remove", { sceneId: row.id }) },
                    ])}>⋯</button>
                </div>
              </th>
              {tracks.map((track) => <Cell key={track.id} row={row} track={track} cell={cells.get(track.id)}
                quantize={quantize} source={source} editable={editable} canPlay={canPlay} names={names} openFollow={openFollow} />)}
            </tr>;
          })}</tbody>
        </table>
      </div>}
      <div className="scene-footer">
        {source ? <>已选编曲片段 <strong>{source.name}</strong> · 点击「＋」复制</>
          : !tracks.length ? "先添加音频轨或乐器轨" : "点击三角启动 · 双击场景名重命名 · ⤳ 设置播放完后自动切到哪里"}
      </div>
      {follow && <FollowEditor target={follow} onClose={closeFollow} />}
    </section>
  );
}
