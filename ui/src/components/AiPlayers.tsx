import { useEffect, useRef, useState } from "react";
import type { Clip, PlayerKind, PlayerSettings } from "../bridge/types";
import { createPlayerGesture, DRUM_PIECES, PLAYER_KINDS, PLAYER_NAMES, PLAYER_STYLES, playerPosition } from "../lib/aiPlayers";
import { barAt } from "../lib/music";
import { backend, cmd, transportRef, useStore } from "../store";
import { Group, ValueKnob } from "./device/kit";
import "./ai-players.css";
import { Select } from "./Select";

export function openPlayer(clipId?: string, trackId?: string) {
  const state = useStore.getState();
  state.set({ dock: "players", dockOpen: true, editClipId: clipId ?? null,
    selectedClipIds: clipId ? [clipId] : [], ...(trackId ? { selectedTrackId: trackId } : {}) });
}

const reportError = (error: unknown) => useStore.getState().toast(error instanceof Error ? error.message : String(error), "error");

function PlayerXY({ clipId, player }: { clipId: string; player: PlayerSettings }) {
  const [local, setLocal] = useState<number[] | null>(null);
  const live = useRef<ReturnType<typeof createPlayerGesture>>();
  const latest = useRef([player.complexity, player.energy]);
  latest.current = local ?? [player.complexity, player.energy];
  useEffect(() => () => { const active = live.current; live.current = undefined; if (active) void active.finish(latest.current, true).catch(reportError); }, [clipId]);
  const finish = async (cancel = false) => {
    const active = live.current;
    live.current = undefined;
    try { await active?.finish(latest.current, cancel); } catch (error) { reportError(error); } finally { setLocal(null); }
  };
  const move = (event: React.PointerEvent<HTMLDivElement>) => {
    if (!live.current) return;
    const bounds = event.currentTarget.getBoundingClientRect();
    const next = playerPosition(event.clientX - bounds.left, event.clientY - bounds.top, bounds.width, bounds.height);
    latest.current = next; setLocal(next); live.current.update(next);
  };
  const [complexity, energy] = local ?? [player.complexity, player.energy];
  return <div className="player-xy" role="group" aria-label="复杂度与力度能量" tabIndex={0}
    title="水平调节复杂度，垂直调节能量；方向键微调，双击恢复默认，Esc 取消"
    onPointerDown={(event) => {
      if (event.button !== 0 || live.current) return;
      event.preventDefault(); event.currentTarget.focus(); event.currentTarget.setPointerCapture(event.pointerId);
      live.current = createPlayerGesture(clipId); move(event);
    }} onPointerMove={move} onPointerUp={() => void finish()} onPointerCancel={() => void finish(true)}
    onDoubleClick={() => void cmd("players.set", { clipId, complexity: .5, energy: .5 })}
    onKeyDown={(event) => {
      if (event.key === "Escape") { event.preventDefault(); void finish(true); return; }
      const amount = event.shiftKey ? .001 : .01;
      const delta = { ArrowLeft: [-amount, 0], ArrowRight: [amount, 0], ArrowUp: [0, amount], ArrowDown: [0, -amount] }[event.key];
      if (!delta) return;
      event.preventDefault();
      void cmd("players.set", { clipId, complexity: Math.max(0, Math.min(1, complexity + delta[0])),
        energy: Math.max(0, Math.min(1, energy + delta[1])) });
    }}>
    <span className="player-axis left">简单</span><span className="player-axis right">复杂</span>
    <span className="player-axis top">响</span><span className="player-axis bottom">轻</span>
    <span className="player-cross" style={{ left: `${complexity * 100}%` }} /><span className="player-cross h" style={{ top: `${(1 - energy) * 100}%` }} />
    <span className="player-point" style={{ left: `${complexity * 100}%`, top: `${(1 - energy) * 100}%` }} />
    <output className="player-xy-value">复杂度 {Math.round(complexity * 100)}% · 能量 {Math.round(energy * 100)}%</output>
  </div>;
}

function RegisterInput({ label, value, commit }: { label: string; value: number; commit: (value: number) => Promise<unknown> }) {
  const [draft, setDraft] = useState(String(value));
  useEffect(() => setDraft(String(value)), [value]);
  return <label>{label}<input className="input" type="number" min={0} max={127} aria-label={label} value={draft}
    onChange={(event) => setDraft(event.target.value)} onKeyDown={(event) => { if (event.key === "Enter") event.currentTarget.blur(); }}
    onBlur={() => {
      const next = Number(draft);
      if (draft.trim() && Number.isInteger(next) && next >= 0 && next <= 127) void commit(next).then((result) => setDraft(String(result ? next : value)));
      else setDraft(String(value));
    }} /></label>;
}

export function AiPlayers() {
  const session = useStore((s) => s.session);
  const selected = useStore((s) => s.selectedClipIds);
  const editId = useStore((s) => s.editClipId);
  const trackId = useStore((s) => s.selectedTrackId);
  const wanted = selected[0] ?? editId;
  const owner = session?.tracks.find((track) => track.clips.some((clip) => clip.id === wanted));
  const clip = owner?.clips.find((clip) => clip.id === wanted);
  if (!session) return null;
  if (!clip?.player) return <CreatePlayer clip={clip} />;
  return <PlayerEditor key={session.projectPath + clip.id} clip={clip} player={clip.player} trackId={owner?.id ?? trackId ?? ""} />;
}

function CreatePlayer({ clip }: { clip?: Clip }) {
  const session = useStore((s) => s.session)!;
  const [kind, setKind] = useState<PlayerKind>("drummer");
  const [style, setStyle] = useState("pop");
  const [busy, setBusy] = useState(false);
  const create = async (once = false) => {
    setBusy(true);
    try {
      const rawBeat = transportRef.current.positionBeats ?? useStore.getState().transport?.positionBeats ?? session.positionBeats ?? 0;
      const start = barAt(Number.isFinite(rawBeat) ? rawBeat : 0, session).start;
      let end = start;
      for (let bar = 0; bar < 8; ++bar) end = barAt(end + 1e-6, session).end;
      const preset = PLAYER_STYLES.find((entry) => entry.id === style)!;
      const result = await cmd<{ clipId: string; trackId: string }>(once ? "players.generate" : "players.create", {
        kind, style, swing: preset.swing, ...(once ? { clipId: clip!.id } : { startBeat: start, lengthBeats: end - start }),
      });
      if (result) {
        openPlayer(result.clipId, result.trackId);
        if (once) useStore.getState().set({ dock: "editor" });
      }
    } finally { setBusy(false); }
  };
  const preset = PLAYER_STYLES.find((entry) => entry.id === style)!;
  return <div className="ai-player player-create">
    <div className="player-create-card">
      <div className="player-create-head">
        <strong>AI 演奏员</strong>
        <span>跟随和弦轨与段落自动演奏；改参数会重新生成，随时可以转为普通 MIDI。</span>
      </div>
      <Group title="演奏员"><div className="dev-seg player-kinds" role="group" aria-label="演奏员类型">
        {PLAYER_KINDS.map((entry) => <button key={entry} aria-pressed={kind === entry} onClick={() => setKind(entry)}>{PLAYER_NAMES[entry]}</button>)}
      </div><span className="player-kind-note">{PLAYER_NOTES[kind]}</span></Group>
      <Group title="风格"><StylePicker value={style} change={setStyle} /></Group>
      <div className="player-create-actions">
        <button className="btn primary" disabled={busy || session.recording} onClick={() => void create()}>新建 8 小节{PLAYER_NAMES[kind]}</button>
        {clip?.type === "midi" && <button className="btn" disabled={busy || session.recording || !!clip.harmonyPart || !!clip.drumPatternId}
          onClick={() => void create(true)}>生成到所选片段</button>}
        <span className="player-create-hint">从播放头所在小节开始 · {preset.name}</span>
      </div>
    </div>
  </div>;
}

const PLAYER_NOTES = {
  drummer: "鼓组律动与过门，输出到鼓机；可以单独开关各鼓件。",
  bass: "跟随和弦根音与经过音，可以贴合鼓手的底鼓。",
  keyboard: "钢琴或电钢的和弦伴奏：柱式、分解或切分织体。",
};

function StylePicker({ value, change }: { value: string; change: (value: string) => void }) {
  return <div className="dev-seg player-styles" role="group" aria-label="演奏风格">
    {PLAYER_STYLES.map((style) => <button type="button" key={style.id} aria-pressed={value === style.id}
      onClick={() => change(style.id)}>{style.name}</button>)}
  </div>;
}

function PlayerEditor({ clip, player, trackId }: { clip: Clip; player: PlayerSettings; trackId: string }) {
  const session = useStore((s) => s.session)!;
  const [stats, setStats] = useState<{ harmonySource?: string; generationMs?: number; warning?: string }>();
  const [seed, setSeed] = useState(String(player.seed));
  useEffect(() => { setSeed(String(player.seed)); }, [player.seed]);
  useEffect(() => {
    let alive = true;
    void backend.request<{ players: ({ clipId: string; harmonySource?: string; generationMs?: number; warning?: string })[] }>("players.list", {})
      .then((response) => { if (alive && response.ok) setStats(response.result?.players.find((entry) => entry.clipId === clip.id)); }).catch(reportError);
    return () => { alive = false; };
  }, [clip.id, session.revision]);
  const set = (values: Partial<PlayerSettings>) => cmd("players.set", { clipId: clip.id, ...values });
  const references = session.tracks.filter((track) => track.id !== trackId && !track.frozen && (track.kind === "audio" || track.kind === "instrument"));
  const harmony = stats?.harmonySource?.includes("chord_track") ? "跟随和弦轨" : stats?.harmonySource?.includes("detected") ? "跟随检测和弦" : "跟随工程调式";
  return <section className="ai-player" aria-label={`${PLAYER_NAMES[player.kind]}演奏员编辑器`}>
    <header className="player-head">
      <span className={`player-badge kind-${player.kind}`}>{PLAYER_NAMES[player.kind]}</span>
      <span className="player-clip" title={clip.name}>{clip.name}</span>
      <span className="player-chip">{harmony}</span>
      <span className="player-chip">{clip.notes?.length ?? 0} 个音符</span>
      {stats?.generationMs !== undefined && <span className="player-chip">生成 {stats.generationMs.toFixed(1)} ms</span>}
      {stats?.warning && <span className="player-warning" role="status">{stats.warning}</span>}
      <span className="player-fill" />
      <button className="btn small" title="换一个随机种子重新生成" onClick={() => cmd("players.regenerate", { clipId: clip.id })}>重新生成</button>
      <button className="btn small" title="变成普通 MIDI 片段，可以自由编辑" onClick={async () => {
        if (await cmd("players.convert", { clipId: clip.id })) useStore.getState().set({ dock: "editor" });
      }}>转为 MIDI</button>
      <button className="btn flat small" title="新建另一个演奏员" onClick={() => openPlayer()}>新建</button>
    </header>
    <div className="player-body">
      <div className="player-pad-column">
        <PlayerXY clipId={clip.id} player={player} />
      </div>
      <div className="player-column player-main">
        <Group title="风格"><StylePicker value={player.style} change={(style) => {
          const preset = PLAYER_STYLES.find((item) => item.id === style)!;
          void set({ style, swing: preset.swing });
        }} /></Group>
        <Group title="演奏手感"><div className="dev-row player-knobs">
          <ValueKnob label="填充频率" value={player.fill} defaultValue={.5} onCommit={(fill) => set({ fill })} />
          <ValueKnob label="摇摆" value={player.swing} min={.5} max={.75} defaultValue={.5} format={(v) => `${Math.round((v - .5) * 400)}%`} onCommit={(swing) => set({ swing })} />
          <ValueKnob label="人性化" value={player.humanize} defaultValue={.12} onCommit={(humanize) => set({ humanize })} />
          <ValueKnob label="律动强度" value={player.grooveAmount} defaultValue={1} onCommit={(grooveAmount) => set({ grooveAmount })} />
        </div></Group>
      </div>
      <div className="player-column">
        {player.kind === "drummer" && <Group title="鼓件"><div className="player-pieces">
          {Object.entries(DRUM_PIECES).map(([key, name]) => <button type="button" key={key} className="dev-toggle"
            aria-pressed={player.pieces[key as keyof typeof DRUM_PIECES]}
            onClick={() => void set({ pieces: { ...player.pieces, [key]: !player.pieces[key as keyof typeof DRUM_PIECES] } })}>{name}</button>)}
        </div></Group>}
        {player.kind !== "drummer" && <Group title="音区"><div className="player-register">
          <RegisterInput label="最低音" value={player.low} commit={(low) => set({ low })} />
          <span className="player-register-dash">–</span>
          <RegisterInput label="最高音" value={player.high} commit={(high) => set({ high })} />
        </div></Group>}
        {player.kind === "keyboard" && <Group title="织体"><div className="dev-seg" role="group" aria-label="键盘织体">
          {(["block", "arpeggio", "syncopated"] as const).map((texture, index) => <button key={texture}
            aria-pressed={player.texture === texture} onClick={() => void set({ texture })}>{["柱式", "分解", "切分"][index]}</button>)}
        </div></Group>}
        {player.kind === "bass" && <Group title="底鼓跟随"><div className="player-follow">
          <button className="dev-toggle" aria-pressed={player.followKick} onClick={() => void set({ followKick: !player.followKick })}>跟随底鼓</button>
          <Select className="input" aria-label="底鼓参考轨" value={player.kickTrackId} onChange={(event) => void set({ kickTrackId: event.target.value })}>
            <option value="">自动选择鼓手</option>{references.filter((track) => track.kind === "instrument").map((track) => <option key={track.id} value={track.id}>{track.name}</option>)}
          </Select>
        </div></Group>}
      </div>
      <div className="player-column">
        <Group title="律动参考"><div className="dev-col">
          <Select className="input" aria-label="律动参考轨" title="从另一条轨道提取律动，让演奏贴合它" value={player.grooveTrackId}
            onChange={(event) => void set({ grooveTrackId: event.target.value, grooveId: "" })}>
            <option value="">无参考轨</option>{references.map((track) => <option key={track.id} value={track.id}>{track.name}</option>)}
          </Select>
          <Select className="input" aria-label="律动模板" value={player.grooveId} onChange={(event) => void set({ grooveId: event.target.value, grooveTrackId: "" })}>
            <option value="">无模板</option>{(session.grooves ?? []).map((groove) => <option key={groove.id} value={groove.id}>{groove.name}</option>)}
          </Select>
        </div></Group>
        <Group title="随机种子"><div className="player-seed-row">
          <input className="input player-seed" aria-label="随机种子" type="number" min={0} max={4294967295} step={1}
            value={seed} onChange={(event) => setSeed(event.target.value)} onKeyDown={(event) => { if (event.key === "Enter") event.currentTarget.blur(); }} onBlur={() => {
              const next = Number(seed);
              if (Number.isInteger(next) && next >= 0 && next <= 4294967295) { if (next !== player.seed) void set({ seed: next }); } else setSeed(String(player.seed));
            }} />
          <span className="player-seed-hint">相同种子结果相同</span>
        </div></Group>
      </div>
    </div>
  </section>;
}
