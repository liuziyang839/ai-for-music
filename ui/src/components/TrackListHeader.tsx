// The area above the track headers. Its height follows the ruler (markers,
// signature, tempo and harmony bands make it taller), so it holds the things a
// track list needs on a big project: find a track, see what is soloed/muted and
// clear it in one click, row height, and a label beside every ruler band.
import { useState } from "react";
import type { Session } from "../bridge/types";
import { cmd, useStore } from "../store";
import * as I from "./Icons";

export type Band = { label: string; top: number; height: number; open?: () => void };

export function TrackListHeader({ session, height, bands, reveal, trackHeight, setTrackHeight }: {
  session: Session | null; height: number; bands: Band[]; reveal: (trackId: string) => void;
  trackHeight: number; setTrackHeight: (height: number) => void;
}) {
  const [query, setQuery] = useState("");
  const selected = useStore((s) => s.selectedTrackIds.length);
  const tracks = session?.tracks ?? [];
  const soloed = tracks.filter((t) => t.solo), muted = tracks.filter((t) => t.muted), armed = tracks.filter((t) => t.armed);
  const matches = query.trim() ? tracks.filter((t) => t.name.toLowerCase().includes(query.trim().toLowerCase())) : [];
  const [hit, setHit] = useState(0);
  const go = (index: number) => {
    if (!matches.length) return;
    const next = (index + matches.length) % matches.length;
    setHit(next);
    useStore.getState().selectTrack(matches[next].id);
    reveal(matches[next].id);
  };
  const clear = (list: typeof tracks, method: string) => { for (const t of list) void cmd(method, { trackId: t.id, enabled: false }); };
  // Ruler bands (markers, signature, tempo, harmony) are rows across the whole header with their
  // name at the right; the search box always sits in the row under them, level with the bar numbers.
  const bandsBottom = bands.length ? Math.max(...bands.map((b) => b.top + b.height)) : 0;
  const searchTop = Math.max(bandsBottom, height - 28);
  const roomy = bands.length > 0 && bands[0].height >= 18;
  const sizes: [string, number][] = [["小", 40], ["中", 58], ["大", 96]];
  return <div className={"tl-head" + (roomy ? " roomy" : "")} style={{ height }}>
    {bands.map((band) => <div key={band.label} className="tl-band-row" style={{ top: band.top, height: band.height }}>
      <button type="button" className="tl-band" title={band.open ? `编辑${band.label}` : band.label} onClick={band.open} disabled={!band.open}>{band.label}</button>
    </div>)}
    <div className="tl-main" style={{ top: searchTop }}>
      <div className="tl-search" title="按名称查找轨道 · Enter 下一个 · Shift+Enter 上一个">
        <I.Search size={12} />
        <input className="input" value={query} placeholder={`在 ${tracks.length} 条轨道中查找`} aria-label="查找轨道"
          onChange={(e) => { setQuery(e.target.value); setHit(0); }}
          onKeyDown={(e) => {
            e.stopPropagation();
            if (e.key === "Enter") go(hit + (e.shiftKey ? -1 : matches.length && matches[hit]?.id === useStore.getState().selectedTrackId ? 1 : 0));
            if (e.key === "Escape") { setQuery(""); e.currentTarget.blur(); }
          }} />
        {query && <span className="tl-count">{matches.length ? `${hit + 1}/${matches.length}` : "无"}</span>}
      </div>
    </div>
    {roomy && <div className="tl-status" style={{ top: bands[0].top, height: bands[0].height }}>
        <span className="tl-stat" title="轨道总数 · 已选数量（Ctrl 点击多选，Shift 点击连选，空白处拖框选择）">
          {tracks.length} 轨{selected > 1 ? ` · 已选 ${selected}` : ""}</span>
        {soloed.length > 0 && <button type="button" className="tl-chip solo" title="取消所有独奏" onClick={() => clear(soloed, "track.solo")}>S {soloed.length} ✕</button>}
        {muted.length > 0 && <button type="button" className="tl-chip mute" title="取消所有静音" onClick={() => clear(muted, "track.mute")}>M {muted.length} ✕</button>}
        {armed.length > 0 && <button type="button" className="tl-chip arm" title="取消所有录音准备" onClick={() => clear(armed, "track.arm")}>R {armed.length} ✕</button>}
        <span className="tl-fill" />
        <div className="tl-sizes" role="group" aria-label="轨道高度">
          {sizes.map(([label, value]) => <button type="button" key={label} title={`轨道高度：${label}`}
            aria-pressed={Math.abs(trackHeight - value) < 6} onClick={() => setTrackHeight(value)}>{label}</button>)}
        </div>
      </div>}
  </div>;
}
