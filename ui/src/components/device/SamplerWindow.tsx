// Floating window of the sampler (afm_sampler) in the instrument family's design: the sound nameplate (factory and
// saved sounds) with the live scope, the output meter, the sampler's editor (zones, waveform with start/end/loop,
// playback, range, amplitude and filter envelopes, output, voices) on the plastic, and a playable 61-key keyboard.
import type { Plugin } from "../../bridge/types";
import type { Param } from "../Devices";
import { SamplerPanel } from "../Sampler";
import { Keyboard } from "./EPianoPanel";
import { LiveScope } from "./instrumentLcd";
import { formatDb, type DeviceContext } from "./kit";
import { peakDbOf, StyleBar, useMultisampleTelemetry, usePreview } from "./MultisamplePanel";
import { noteName } from "./multisampleShapes";

export const SAMPLER_PRESETS: [string, string][] = [["采样器", "原音采样"], ["采样器", "柔和低通"], ["采样器", "单音滑奏"]];
const LOW = 36, HIGH = 96;

export function SamplerWindow(props: {
  plugin: Plugin; trackId: string; params: Param[]; slot: number; select: (slot: number) => void;
  reload: () => Promise<void>; setParameter: (parameter: Param, normalized: number) => Promise<unknown>; menu?: DeviceContext["menu"];
}) {
  const { plugin, trackId, reload, setParameter, menu } = props;
  const telemetry = useMultisampleTelemetry(plugin);
  const preview = usePreview(trackId);
  const ctx: DeviceContext = { plugin, set: setParameter, reload, menu };
  const peakDb = peakDbOf(telemetry);
  const zones = plugin.sampler?.pads.length ?? 0;
  return <div className="ms-window sp-window">
    <div className="ms-top">
      <div className="ms-brand" aria-hidden><b>AFM</b><span>SAMPLER</span><i className="ms-stripes"><em /><em /><em /></i></div>
      <StyleBar ctx={ctx} fallback={SAMPLER_PRESETS} caption="音色" initial="原音采样" hint="音色：出厂与已保存的采样器设置（不换采样文件）"
        scope={<LiveScope trace={telemetry?.scope} hz={telemetry?.scopeHz} />} />
      <div className="ms-out" aria-live="off">
        <div className="ms-out-meter" role="meter" aria-label="输出峰值" aria-valuemin={-60} aria-valuemax={6} aria-valuenow={Math.round(peakDb)}>
          <i style={{ height: `${Math.max(0, Math.min(1, (peakDb + 60) / 66)) * 100}%` }} className={peakDb >= 0 ? "over" : ""} />
        </div>
        <div><b>{formatDb(peakDb)}</b><small>dB</small><br /><b>{telemetry?.voices ?? 0}</b><small>发声</small></div>
      </div>
    </div>
    <div className="ms-window-main sp-main"><SamplerPanel {...props} playheads={telemetry?.playheads} /></div>
    <div className="ms-keyboard ep-keyboard" aria-label="试音键盘">
      <div className="ep-rail">
        <span className="ep-rail-plate">AFM</span>
        <small>{zones} {zones === 1 ? "ZONE" : "ZONES"} · {noteName(LOW)}–{noteName(HIGH)} · 61 KEYS</small>
      </div>
      <Keyboard telemetry={telemetry} low={LOW} high={HIGH} preview={preview} trackId={trackId} />
    </div>
  </div>;
}
