import { memo, useMemo, useState } from "react";
import type { Clip } from "../bridge/types";
import { barAt, formatBBT, noteName } from "../lib/music";
import { cmd, findSceneCell, transportRef, useStore } from "../store";
import { createClipAt, useSelectedTrack } from "./Arranger";
import { Drums } from "./Drums";
import { MidiScaleControls, MidiToolsButton } from "./MidiTools";
import { effectiveScale, snapPitch } from "../lib/midiTools";
import { Select } from "./Select";

const STEPS_PER_PAGE = 16;
const DEFAULT_PITCHES = [36, 38, 42, 46, 49, 51];
const GRID_OPTIONS = [[0.5, "1/8"], [0.25, "1/16"], [0.125, "1/32"]] as const;

export function Steps() {
  const session = useStore((s) => s.session);
  const selection = useStore((s) => s.selectedClipIds);
  const editClipId = useStore((s) => s.editClipId);
  const track = useSelectedTrack();
  const cell = selection.length === 0 ? findSceneCell(session, editClipId) : undefined;
  const clip = selection.length === 1
    ? session?.tracks.flatMap((t) => t.clips).find((c) => c.id === selection[0] && c.type === "midi")
    : cell?.clip.type === "midi" ? cell.clip : undefined;
  if (clip?.drumPatternId || (!clip && track?.drumRack)) return <Drums />;
  if (!clip) return (
    <div className="roll-empty">
      <div>选择一个 MIDI 片段，用步进格输入节奏或旋律。
        {track?.kind === "instrument" && <p><button className="btn" onClick={() => {
          const start = barAt(transportRef.current.positionBeats, session).start;
          void createClipAt(track, start, "steps");
        }}>在播放头所在小节新建 MIDI</button></p>}
      </div>
    </div>
  );
  if (clip.looped) return <div className="roll-empty">请选择一个未循环的 MIDI 片段。</div>;
  return <StepGrid key={clip.id} clip={clip} scene={!!cell} />;
}

const StepGrid = memo(function StepGrid({ clip, scene }: { clip: Clip; scene: boolean }) {
  const currentSession = useStore(s => s.session);
  const scale = effectiveScale(currentSession, clip);
  const signatures = useStore((s) => s.session?.timeSignatureMap);
  const session = useMemo(() => useStore.getState().session, [signatures]);
  const [grid, setGrid] = useState(0.25);
  const [page, setPage] = useState(0);
  const [velocity, setVelocity] = useState(96);
  const [pitches, setPitches] = useState(() => {
    const used = [...new Set((clip.notes ?? []).map((n) => n.pitch))].sort((a, b) => a - b);
    return used.length ? used.slice(0, 12) : DEFAULT_PITCHES;
  });
  const stepCount = Math.ceil(Math.max(0, clip.lengthBeats - 0.001) / grid);
  const pages = Math.max(1, Math.ceil(stepCount / STEPS_PER_PAGE));
  const shownPage = Math.min(page, pages - 1);
  const first = shownPage * STEPS_PER_PAGE;
  const steps = Array.from({ length: Math.min(STEPS_PER_PAGE, stepCount - first) }, (_, i) => first + i);
  const onsets = new Map<string, number>();
  for (const n of clip.notes ?? []) {
    const step = Math.round(n.startBeat / grid);
    if (!n.startsBeforeClip && Math.abs(n.startBeat - step * grid) < 1e-6)
      onsets.set(`${n.pitch}:${step}`, n.velocity);
  }
  return (
    <div className="steps">
      <div className="steps-toolbar">
        {scene && <button className="btn small" onClick={() => useStore.setState({ dock: "scenes" })}>返回场景</button>}
        <strong>{clip.name}</strong>
        <MidiScaleControls clip={clip} /><MidiToolsButton clip={clip} />
        <label>分辨率 <Select className="input" value={grid} onChange={(e) => { setGrid(Number(e.target.value)); setPage(0); }}>
          {GRID_OPTIONS.map(([value, label]) => <option key={value} value={value}>{label}</option>)}
        </Select></label>
        <label title="新建音符的力度">力度 <input className="input" type="number" min={1} max={127} value={velocity}
          onChange={(e) => setVelocity(Math.min(127, Math.max(1, Math.round(Number(e.target.value)))))} /></label>
        <button className="btn small" disabled={shownPage === 0} onClick={() => setPage(shownPage - 1)}>上一页</button>
        <span className="label">{shownPage + 1} / {pages}</span>
        <button className="btn small" disabled={shownPage >= pages - 1} onClick={() => setPage(shownPage + 1)}>下一页</button>
        <Select className="input" value="" aria-label="显示更多音高"
          onChange={(e) => setPitches((ps) => [...ps, Number(e.target.value)].sort((a, b) => a - b))}>
          <option value="" disabled>＋音高</option>
          {Array.from({ length: 128 }, (_, n) => n).filter((n) => !pitches.includes(n))
            .map((n) => <option key={n} value={n}>{noteName(n)} ({n})</option>)}
        </Select>
      </div>
      <div className="steps-grid" style={{ gridTemplateColumns: `70px repeat(${Math.max(1, steps.length)}, minmax(26px, 1fr))` }}>
        <span className="label">音高</span>
        {steps.map((step) => <span className="step-number" key={step} title={formatBBT(clip.startBeat + step * grid, session)}>{step + 1}</span>)}
        {pitches.map((pitch) => (
          <div className="step-row" key={pitch}>
            <button className="btn flat small" title="隐藏此音高行，保留音符"
              onClick={() => setPitches((ps) => ps.filter((n) => n !== pitch))}>{noteName(pitch)} <span className="label">{pitch}</span></button>
            {steps.map((step) => {
              const startBeat = step * grid;
              const lengthBeats = Math.min(grid * 0.8, clip.lengthBeats - startBeat);
              const value = onsets.get(`${pitch}:${step}`);
              const on = value !== undefined;
              const label = `${noteName(pitch)} · 第 ${step + 1} 步`;
              return <button key={step} className={"step-cell" + (on ? " on" : "") + (step * grid % 1 === 0 ? " beat" : "")}
                title={on ? `${label} · 力度 ${value}` : label} aria-label={label} aria-pressed={on}
                disabled={lengthBeats < 0.001 || !!clip.harmonyPart || !!clip.player}
                onClick={() => cmd("midi.step_set", { clipId: clip.id, pitch: !on && scale.snap ? snapPitch(pitch, scale) : pitch, startBeat, enabled: !on,
                  ...(!on ? { lengthBeats, velocity } : {}) })} />;
            })}
          </div>
        ))}
      </div>
      <div className="step-hint">{clip.player ? "在演奏员面板调节演奏，转为 MIDI 后可手动编辑音符。" : clip.harmonyPart ? "此声部跟随和弦轨。可在钢琴卷帘中解除联动后编辑。"
        : "点亮即写入 MIDI 音符。未落在网格上的音符可在钢琴卷帘中编辑。实际音色由当前音源决定。"}</div>
    </div>
  );
});
