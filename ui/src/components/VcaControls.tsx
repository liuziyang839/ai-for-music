import { midiProps } from "../lib/midiMapping";
import { useEffect, useRef } from "react";
import type { Track } from "../bridge/types";
import { formatDb } from "../lib/music";
import { cmd, transportRef, useStore } from "../store";
import { AutomationMode } from "./AutomationMode";
import { Fader } from "./Controls";
import { openMenu, type MenuItem } from "./Menu";

export async function createVca() {
  const state = useStore.getState();
  const tracks = state.session?.tracks ?? [];
  const selected = tracks.filter((track) => track.id === state.selectedTrackId
    || track.clips.some((clip) => state.selectedClipIds.includes(clip.id)));
  const result = await cmd<{ vcaId: string }>("vca.create", {
    name: `VCA ${tracks.filter((track) => track.kind === "vca").length + 1}`,
    trackIds: selected.map((track) => track.id),
  });
  if (result) state.selectTrack(result.vcaId);
}

export function vcaMembershipItems(track: Track): MenuItem[] {
  const tracks = useStore.getState().session?.tracks ?? [];
  if (track.kind === "vca") return tracks.filter((member) => member.id !== track.id).map((member) => {
    const assigned = track.vcaMembers?.includes(member.id);
    return { label: `${assigned ? "✓ " : ""}${member.name}`, action: () => cmd(assigned ? "vca.unassign" : "vca.assign",
      { vcaId: track.id, trackIds: [member.id] }) };
  });
  return tracks.filter((controller) => controller.kind === "vca").map((controller) => {
    const assigned = controller.vcaMembers?.includes(track.id);
    return { label: `${assigned ? "✓ " : ""}${controller.name}`, action: () => cmd(assigned ? "vca.unassign" : "vca.assign",
      { vcaId: controller.id, trackIds: [track.id] }) };
  });
}

export function VcaMembership({ track }: { track: Track }) {
  const names = track.vcaControllers?.map((controller) => controller.name).join("、");
  return <button className={"btn flat small vca-membership" + (names || track.kind === "vca" ? " assigned" : "")} title={names ? `VCA 归属 ${names} · 点击修改` : "分配 VCA"}
    onClick={(event) => openMenu(event, vcaMembershipItems(track))}>
    {track.kind === "vca" ? `成员 ${track.vcaMembers?.length ?? 0}` : names ? names : "VCA"}
  </button>;
}

export function EffectiveLevel({ track }: { track: Track }) {
  const ref = useRef<HTMLDivElement>(null);
  useEffect(() => {
    const update = () => {
      if (ref.current) {
        const limited = transportRef.current.vcaGainLimited?.includes(track.id) ?? track.vcaGainLimited;
        ref.current.textContent = limited ? "已达 VCA 增益上限"
          : `有效 ${formatDb(transportRef.current.effectiveGains?.[track.id] ?? track.effectiveGainDb ?? track.gainDb)}`;
      }
    };
    update();
    const timer = setInterval(update, 50);
    return () => clearInterval(timer);
  }, [track.id, track.effectiveGainDb, track.gainDb, track.vcaGainLimited]);
  if (track.effectiveGainDb === undefined) return null;
  return <div ref={ref} className="vca-effective" title="成员自动化与 VCA 的 dB 和" />;
}

export function VcaStrip({ track, selected }: { track: Track; selected: boolean }) {
  const menu = (event: React.MouseEvent) => openMenu(event, [
    { header: track.name },
    { label: "合并到成员", action: () => cmd("vca.combine", { vcaId: track.id }) },
    { label: "删除 VCA", danger: true, action: () => cmd("vca.delete", { vcaId: track.id }) },
  ]);
  return <div className={`strip vca-strip${selected ? " selected" : ""}${track.automationWriting ? " automation-writing" : ""}`}
    onPointerDown={() => useStore.getState().selectTrack(track.id)} onContextMenu={menu}>
    <div className="strip-inserts vca-note"><span>VCA 控制成员推子</span></div>
    <div className="strip-controls">
      <div className="strip-meta"><AutomationMode track={track} /><VcaMembership track={track} /></div>
      <div className="btns">
        <button {...midiProps({ method: "track.mute", params: { trackId: track.id } })} className={`toggle m${track.muted ? " on" : ""}`} title="静音成员"
          onClick={() => cmd("track.mute", { trackId: track.id, enabled: !track.muted })}>M</button>
        <button {...midiProps({ method: "track.solo", params: { trackId: track.id } })} className={`toggle s${track.solo ? " on" : ""}`} title="独奏成员"
          onClick={() => cmd("track.solo", { trackId: track.id, enabled: !track.solo })}>S</button>
      </div>
    </div>
    <div className="strip-level">
      <div className="dbrow"><div className="db">{formatDb(track.gainDb)}</div></div>
      <EffectiveLevel track={track} />
      <div className="faderzone">
        <Fader maximumDb={12} live={{ method: "vca.gain", params: { vcaId: track.id } }} automated={track.gainAutomated}
          db={track.gainDb} onCommit={(db) => cmd("vca.gain", { vcaId: track.id, db })} />
      </div>
    </div>
    <div className="name"><div className="cb" style={{ background: track.color }} /><span className="n">{track.name}</span><span className="i">VCA</span></div>
  </div>;
}
