import type { Plugin, Send, Session, Track } from "../bridge/types";
import { cmd, useStore } from "../store";
import { addTrack, toggleLane } from "./Arranger";
import { Knob } from "./Controls";
import * as I from "./Icons";
import { Select } from "./Select";

type RoutingTarget = Pick<Track, "id" | "name" | "kind">;
const emptyTargets: RoutingTarget[] = [];
const targetCache = new WeakMap<Track[], RoutingTarget[]>();
let previousTargets = emptyTargets;
// Routing menus depend on names/kinds, not clip arrays or fader values. Compute
// once per immutable tracks array, and keep the result identical on clip edits.
function routingTargets(state: { session: Session | null }): RoutingTarget[] {
  const tracks = state.session?.tracks;
  if (!tracks) return emptyTargets;
  const cached = targetCache.get(tracks);
  if (cached) return cached;
  const previous = new Map(previousTargets.map((t) => [t.id, t]));
  let next = tracks.map(({ id, name, kind }) => {
    const old = previous.get(id);
    return old?.name === name && old.kind === kind ? old : { id, name, kind };
  });
  if (next.length === previousTargets.length && next.every((t, i) => t === previousTargets[i])) next = previousTargets;
  targetCache.set(tracks, next); previousTargets = next;
  return next;
}

export function OutputPicker({ track }: { track: Track }) {
  const tracks = useStore(routingTargets);
  const groups = tracks?.filter((t) => t.kind === "group" && t.id !== track.id) ?? [];
  const destination = tracks?.find((t) => t.id === track.outputId);
  return (
    <Select className="input route-output" aria-label={`${track.name} 输出`}
      title={`输出到 ${destination?.name ?? "主输出"}`} value={track.outputId ?? "master"} disabled={track.kind === "return"}
      onChange={(e) => cmd("routing.output_set", { trackIds: [track.id], outputId: e.target.value })}>
      <option value="master">主输出</option>
      {destination && destination.kind !== "group" && <option value={destination.id}>{destination.name}</option>}
      {groups.map((t) => <option key={t.id} value={t.id}>{t.name}</option>)}
    </Select>
  );
}

type SidechainSource = { trackId: string; gainDb: number; preFader: boolean };
const sendSources = (plugin: Plugin, sources: SidechainSource[]) =>
  cmd("routing.sidechain_set", { instanceId: plugin.id, sources });

export function SidechainPicker({ plugin, trackId, compact = false }: { plugin: Plugin; trackId: string; compact?: boolean }) {
  const tracks = useStore(routingTargets);
  const recording = useStore((s) => s.session?.recording);
  const sourceId = plugin.sidechainSourceId ?? "";
  const sources: SidechainSource[] = plugin.sidechainSources ?? (sourceId ? [{ trackId: sourceId, gainDb: 0, preFader: false }] : []);
  if (!plugin.sidechainChannels && !sourceId) return null;
  const candidates = tracks?.filter((track) => track.id !== trackId && (plugin.sidechainChannels || track.id === sourceId)) ?? [];
  const nameOf = (id: string) => candidates.find((track) => track.id === id)?.name ?? "来源不可用";
  if (compact || sources.length <= 1 && !(sources[0]?.gainDb || sources[0]?.preFader)) {
    const source = candidates.find((track) => track.id === sourceId);
    return (
      <div className={compact ? "slot-sidechain" + (sourceId ? " on" : "") : "device-sidechain"}
        title={`侧链来源：${source?.name ?? "无"}。默认取来源轨推子后的信号；在设备面板里可以加多个来源、调增益或改为推子前。`}>
        <span aria-hidden="true">{compact ? "SC" : "侧链来源"}</span>
        <Select className="input" aria-label={`${plugin.name} 的侧链来源`} value={sourceId} disabled={recording}
          onChange={(e) => cmd("routing.sidechain_set", { instanceId: plugin.id, sourceTrackId: e.target.value || null })}>
          <option value="">无外部侧链</option>
          {sourceId && !source && <option value={sourceId}>来源不可用</option>}
          {candidates.map((track) => <option key={track.id} value={track.id}>{track.name}</option>)}
        </Select>
        {!compact && sourceId && <button type="button" className="btn flat small" disabled={recording || candidates.length < 2}
          title="再加一个触发来源" onClick={() => {
            const next = candidates.find((track) => track.id !== sourceId);
            if (next) void sendSources(plugin, [...sources, { trackId: next.id, gainDb: 0, preFader: false }]);
          }}>+ 来源</button>}
      </div>
    );
  }
  // Several sources: one row each with its track, gain and tap point.
  const update = (index: number, change: Partial<SidechainSource>) =>
    void sendSources(plugin, sources.map((source, i) => i === index ? { ...source, ...change } : source));
  return (
    <div className="device-sidechain multi" role="group" aria-label={`${plugin.name} 的侧链来源`}>
      <span className="label">侧链来源（{sources.length}）</span>
      {sources.map((source, index) => (
        <div className="sidechain-source" key={source.trackId + (source.preFader ? ":pre" : ":post")}>
          <Select className="input" aria-label={`第 ${index + 1} 个侧链来源`} value={source.trackId} disabled={recording}
            onChange={(e) => update(index, { trackId: e.target.value })}>
            {!candidates.some((track) => track.id === source.trackId) && <option value={source.trackId}>{nameOf(source.trackId)}</option>}
            {candidates.map((track) => <option key={track.id} value={track.id}>{track.name}</option>)}
          </Select>
          <input type="number" className="input sidechain-gain" min={-48} max={12} step={0.5} value={source.gainDb} disabled={recording}
            aria-label={`${nameOf(source.trackId)} 的侧链增益（dB）`} title="侧链增益（dB），只影响触发，不改变混音"
            onChange={(e) => { const db = Number(e.target.value); if (Number.isFinite(db)) update(index, { gainDb: Math.max(-48, Math.min(12, db)) }); }} />
          <button type="button" className={"btn flat small" + (source.preFader ? " on" : "")} aria-pressed={source.preFader} disabled={recording}
            title={source.preFader ? "推子前：来源轨推子不影响触发" : "推子后：跟随来源轨推子"}
            onClick={() => update(index, { preFader: !source.preFader })}>{source.preFader ? "推子前" : "推子后"}</button>
          <button type="button" className="btn flat icon small" aria-label={`移除侧链来源 ${nameOf(source.trackId)}`} disabled={recording}
            onClick={() => void sendSources(plugin, sources.filter((_, i) => i !== index))}><I.X size={12} /></button>
        </div>
      ))}
      <button type="button" className="btn flat small" disabled={recording || sources.length >= 8 || !candidates.length}
        onClick={() => {
          const next = candidates.find((track) => !sources.some((source) => source.trackId === track.id)) ?? candidates[0];
          if (next) void sendSources(plugin, [...sources, { trackId: next.id, gainDb: 0, preFader: false }]);
        }}>+ 来源</button>
    </div>
  );
}

function SendRow({ track, send, name }: { track: Track; send: Send; name: string }) {
  const ids = { trackId: track.id, returnId: send.returnId };
  const displayed = send.db <= -99.9 ? -100 : Number(send.db.toFixed(1));
  return (
    <div className="send-row">
      <div className="send-title">
        <button className={"btn flat icon small" + (send.enabled ? " on" : "")} aria-pressed={send.enabled}
          title={send.enabled ? "旁通发送" : "启用发送"}
          onClick={() => cmd("routing.send_set", { ...ids, enabled: !send.enabled })}><I.Power size={12} /></button>
        <span title={name}>{name}</span>
        <button className="btn flat icon small" title="显示发送量自动化" aria-label={`自动化 ${name} 的发送量`}
          onClick={() => toggleLane(track, `send:${send.id}`)}>A</button>
        <button className="btn flat icon small" title="移除发送" aria-label={`移除发送到 ${name}`}
          onClick={() => cmd("routing.send_remove", ids)}><I.X size={12} /></button>
      </div>
      <div className="send-settings">
        <Knob value={send.db} min={-100} max={6} size={24} title={`发送到 ${name} 的音量`} automated={send.automated}
          live={{ method: "routing.send_set", params: ids }} onCommit={(db) => cmd("routing.send_set", { ...ids, db })} />
        <label className="send-level">
          <input key={displayed} type="number" className="input" aria-label={`发送到 ${name} 的音量`}
            defaultValue={displayed} min={-100} max={6} step={0.1}
            onKeyDown={(e) => {
              if (e.key === "Escape") e.currentTarget.value = String(displayed);
              if (e.key === "Enter" || e.key === "Escape") e.currentTarget.blur();
            }}
            onBlur={async (e) => {
              const input = e.currentTarget;
              const value = input.valueAsNumber;
              if (value === displayed) return;
              if (!Number.isFinite(value) || value < -100 || value > 6 ||
                !await cmd("routing.send_set", { ...ids, db: value })) input.value = String(displayed);
            }} />
          <span className="label">dB</span>
        </label>
        <Select className="input" aria-label={`发送到 ${name} 的取样位置`}
          title="推子前独立于轨道音量和声像。推子后随轨道音量和声像变化。"
          value={send.preFader ? "pre" : "post"}
          onChange={(e) => cmd("routing.send_set", { ...ids, preFader: e.target.value === "pre" })}>
          <option value="post">推子后</option>
          <option value="pre">推子前</option>
        </Select>
      </div>
    </div>
  );
}

export function RoutingPanel({ track }: { track: Track }) {
  const tracks = useStore(routingTargets);
  const sends = track.sends ?? [];
  const source = tracks?.find((t) => t.id === track.instrumentOutput?.trackId);
  const available = tracks?.filter((t) => t.kind === "return" && t.id !== track.id &&
    !sends.some((send) => send.returnId === t.id)) ?? [];
  return (
    <div className="sec-body">
      {track.kind === "instrument_output" && <div className="kv route-pick">
        <span className="label">来源</span>
        {source ? <button className="btn flat small" onClick={() => useStore.getState().selectTrack(source.id)}>
          {source.name} · 输出 {(track.instrumentOutput?.busIndex ?? 0) + 1}{track.instrumentOutput?.enabled ? "" : "（已关闭）"}
        </button> : <span className="label">音源已断开</span>}
      </div>}
      <div className="kv route-pick"><span className="label">输出</span><OutputPicker track={track} /></div>
      {sends.map((send) => <SendRow key={send.id} track={track} send={send}
        name={tracks?.find((t) => t.id === send.returnId)?.name ?? "返回轨"} />)}
      {available.length > 0 ? (
        <Select className="input" aria-label="添加发送" value=""
          onChange={(e) => cmd("routing.send_set", { trackId: track.id, returnId: e.target.value })}>
          <option value="" disabled>＋ 添加发送</option>
          {available.map((t) => <option key={t.id} value={t.id}>{t.name}</option>)}
        </Select>
      ) : !sends.length && <button className="btn small" onClick={() => addTrack("return")}><I.Plus size={12} />新建返回轨</button>}
    </div>
  );
}
