import { useEffect, useRef, useState } from "react";
import type { DrumPad, Plugin, RackZone } from "../bridge/types";
import { useCanvas, dragPointer } from "../lib/canvas";
import { LiveParameterGesture } from "../lib/liveParameter";
import { noteName } from "../lib/music";
import { dropSamplerFile, loadSamplerSource, type SamplerMode } from "../lib/sampleImport";
import { backend, cmd, refreshSession, useStore } from "../store";
import { normalizedParameter } from "./BuiltinAnalysis";
import type { Param } from "./Devices";
import { Knob } from "./Knob";
import { DeviceKnob, Group, Segmented, Toggle, valueOf, type DeviceContext } from "./device/kit";
import { bandVar, token } from "./device/theme";
import { Select } from "./Select";

export const isSamplerType = (type?: string) => type === "afm_sampler" || type === "afm_drum_machine";
const reportError = (error: unknown) => useStore.getState().toast(error instanceof Error ? error.message : String(error), "error");

export function SamplerPanel({ plugin, trackId, params, slot, select, reload, setParameter, menu }: {
  plugin: Plugin; trackId: string; params: Param[]; slot: number; select: (slot: number) => void;
  reload: () => Promise<void>; setParameter: (parameter: Param, normalized: number) => Promise<unknown>;
  menu?: DeviceContext["menu"];
}) {
  const machine = plugin.builtinType === "afm_drum_machine";
  const [busy, setBusy] = useState(false);
  const [bank, setBank] = useState(0);
  const [returnId, setReturn] = useState("");
  const [preview, setPreview] = useState<Record<string, number>>({});
  const cancel = useRef<(() => void) | undefined>();
  useEffect(() => () => cancel.current?.(), [plugin.id, slot]);
  const session = useStore((state) => state.session);
  const playing = useStore((state) => state.transport.playing);
  const pads = plugin.sampler?.pads ?? [];
  const pad = pads.find((entry) => entry.slot === slot);
  const parameter = (name: string) => params.find((entry) => entry.id === `p${slot + 1}.${name}`);
  const physical = (name: string, fallback: number) => {
    const entry = parameter(name);
    return entry ? (entry.minimum ?? 0) + (preview[entry.id] ?? entry.normalized) * ((entry.maximum ?? 1) - (entry.minimum ?? 0)) : fallback;
  };
  const work = async (action: () => Promise<unknown>) => {
    setBusy(true);
    try { await action(); await refreshSession(); await reload(); }
    catch (error) { reportError(error); }
    finally { setBusy(false); }
  };
  const nextNote = () => {
    if (pad) return pad.note;
    let note = machine ? 36 + slot : 60 + slot;
    while (pads.some((entry) => entry.note === note)) note = (note + 1) % 128;
    return note;
  };
  const load = () => work(async () => {
    const path = await backend.dialog("import_audio", "载入采样");
    if (path) await loadSamplerSource({ instanceId: plugin.id, path, note: nextNote(), slot });
  });
  const drop = (event: React.DragEvent, destination = slot) => {
    event.preventDefault(); event.stopPropagation();
    const file = event.dataTransfer.files[0];
    if (!file || playing || busy) return;
    let note = pads.find((entry) => entry.slot === destination)?.note ?? (machine ? 36 + destination : 60 + destination);
    if (!pads.some((entry) => entry.slot === destination))
      while (pads.some((entry) => entry.note === note)) note = (note + 1) % 128;
    select(destination);
    void work(() => dropSamplerFile(file, { instanceId: plugin.id, note, slot: destination }));
  };
  const duration = Math.max(.001, pad?.seconds ?? 1);
  const canvas = useCanvas((ctx, width, height) => {
    ctx.strokeStyle = token("--dev-grid"); ctx.lineWidth = 1;
    ctx.beginPath(); ctx.moveTo(0, Math.round(height / 2) + .5); ctx.lineTo(width, Math.round(height / 2) + .5); ctx.stroke();
    const x = (value: number) => Math.min(1, value / duration) * width;
    const start = physical("start", 0), end = Math.min(duration, physical("end", duration));
    ctx.fillStyle = token("--dev-curve-fill"); ctx.fillRect(x(start), 0, x(end) - x(start), height);
    if (physical("loop", 0) >= .5) {
      const first = Math.max(start, physical("loopStart", 0)), last = Math.min(end, physical("loopEnd", duration));
      const loopColor = token("--band-5");
      ctx.fillStyle = loopColor; ctx.globalAlpha = .12; ctx.fillRect(x(first), 0, x(last) - x(first), height);
      const fade = Math.min((last - first) / 2, physical("crossfade", 5) / 1000);
      ctx.globalAlpha = .28; ctx.fillRect(x(last - fade), 0, x(last) - x(last - fade), height); ctx.globalAlpha = 1;
      ctx.strokeStyle = loopColor;
      for (const value of [first, last, last - fade]) {
        ctx.beginPath(); ctx.moveTo(x(value), 0); ctx.lineTo(x(value), height); ctx.stroke();
      }
    }
    const peaks = pad?.waveform ?? [];
    if (peaks.length) {
      const at = (index: number) => (index + .5) / peaks.length * width;
      ctx.beginPath(); ctx.moveTo(at(0), height / 2);
      peaks.forEach((value, index) => ctx.lineTo(at(index), height * (.5 - value * .45)));
      for (let index = peaks.length - 1; index >= 0; index--) ctx.lineTo(at(index), height * (.5 + peaks[index] * .45));
      ctx.closePath(); ctx.fillStyle = token("--dev-signal"); ctx.fill();
      ctx.strokeStyle = token("--dev-signal-peak"); ctx.lineWidth = 1; ctx.stroke();
    } ctx.strokeStyle = token("--dev-curve"); ctx.lineWidth = 2;
    for (const value of [start, end]) { ctx.beginPath(); ctx.moveTo(x(value), 0); ctx.lineTo(x(value), height); ctx.stroke(); }
    ctx.fillStyle = token("--dev-curve");
    for (const [value, flip] of [[start, 1], [end, -1]] as const) {
      ctx.beginPath(); ctx.moveTo(x(value), 0); ctx.lineTo(x(value) + 7 * flip, 0); ctx.lineTo(x(value), 7); ctx.closePath(); ctx.fill();
    }
  }, { signature: () => [pad, params, slot, preview] });
  const trim = (event: React.PointerEvent<HTMLCanvasElement>) => {
    if (event.button !== 0 || !pad) return;
    event.preventDefault(); cancel.current?.();
    const element = event.currentTarget;
    const rect = element.getBoundingClientRect();
    const at = Math.max(0, Math.min(duration, (event.clientX - rect.left) / rect.width * duration));
    const firstName = event.altKey ? "loopStart" : "start", lastName = event.altKey ? "loopEnd" : "end";
    const lower = event.altKey ? physical("start", 0) : 0;
    const upper = Math.min(duration, event.altKey ? physical("end", duration) : duration);
    const first = Math.max(lower, physical(firstName, 0)), last = Math.min(upper, physical(lastName, duration));
    const name = event.shiftKey ? "crossfade" : Math.abs(at - first) <= Math.abs(at - last) ? firstName : lastName;
    const entry = parameter(name);
    if (!entry || entry.macroId) return;
    const minimum = 32 / (pad.sampleRate ?? 48000);
    let final = entry.normalized;
    const gesture = new LiveParameterGesture({ method: "plugin.parameter_set", params: { instanceId: plugin.id, parameterId: entry.id } }, {
      send: async (payload) => { const response = await backend.request("parameter.live", payload); if (!response.ok) throw new Error(response.error); },
      refresh: async () => { await refreshSession(); await reload(); },
      frame: (callback) => requestAnimationFrame(callback), cancelFrame: (id) => cancelAnimationFrame(id),
    });
    const move = (dx: number) => {
      const position = at + dx / rect.width * duration;
      const loopStart = Math.max(physical("start", 0), physical("loopStart", 0));
      const loopEnd = Math.min(duration, physical("end", duration), physical("loopEnd", duration));
      const value = name === "crossfade"
        ? Math.max(0, Math.min(1000, (loopEnd - loopStart) * 500, (loopEnd - position) * 1000))
        : Math.max(name === firstName ? lower : first + minimum,
          Math.min(name === firstName ? last - minimum : upper, position));
      final = normalizedParameter(entry, value); setPreview({ [entry.id]: final }); gesture.update(final);
    };
    move(0);
    const finish = (cancelled: boolean) => {
      cancel.current = undefined;
      if (element.hasPointerCapture(event.pointerId)) element.releasePointerCapture(event.pointerId);
      void gesture.finish(final, cancelled).catch(reportError).finally(() => setPreview({}));
    };
    if (event.isTrusted) element.setPointerCapture(event.pointerId);
    cancel.current = dragPointer(event, move, (dx) => { move(dx); finish(false); }, () => finish(true));
  };
  const mode = Math.round(physical("mode", machine ? 1 : 0));
  const changeMode = (value: number) => {
    const entry = parameter("mode");
    if (!entry) return;
    if (value === 2 || mode === 2) {
      const path = mode === 2 ? plugin.sampler?.sourceFile || pad?.file : pad?.file;
      if (path) void work(async () => {
        await loadSamplerSource({ instanceId: plugin.id, path, mode: (["classic", "one_shot", "slice"] as SamplerMode[])[value], replaceAll: true });
        select(0);
      });
    } else void setParameter(entry, normalizedParameter(entry, value));
  };
  const returns = session?.tracks.filter((track) => track.kind === "return") ?? [];
  const destination = returnId || returns[0]?.id || "";
  const outputId = plugin.outputBuses?.find((bus) => bus.index === slot && bus.enabled)?.trackId;
  const output = session?.tracks.find((track) => track.id === outputId);
  const ctx: DeviceContext = { plugin, set: setParameter, reload, menu };
  const global = (name: string) => params.find((entry) => entry.id === name);
  const modeLocked = busy || !!parameter("mode")?.macroId;
  return <section className="sampler-panel" aria-label={machine ? "鼓机采样器" : "采样器"}
    onDragOver={(event) => { if (event.dataTransfer.types.includes("Files")) event.preventDefault(); }} onDrop={(event) => drop(event)}>
    <div className="sampler-top">
      <div className="sampler-source">
        <div className="sampler-toolbar">
          <button className="btn small" disabled={busy || playing} onClick={load}>载入采样</button>
          {machine && <><button className="btn small" disabled={busy || playing} onClick={() => void work(() => cmd("drum.kit_load", { trackId, kit: 808 }))}>808 风格</button>
            <button className="btn small" disabled={busy || playing} onClick={() => void work(() => cmd("drum.kit_load", { trackId, kit: 909 }))}>909 风格</button></>}
          {busy && <span role="status">正在载入…</span>}
        </div>
        {machine ? <>
          <div className="sampler-pads">{Array.from({ length: 16 }, (_, index) => bank * 16 + index).map((index) => {
            const loaded = pads.find((entry) => entry.slot === index);
            return <button key={index} data-sampler-slot={index} style={{ ["--band" as string]: bandVar(index % 8) }}
              className={"sampler-pad" + (index === slot ? " selected" : "") + (loaded ? " loaded" : "")}
              onDragOver={(event) => event.preventDefault()} onDrop={(event) => drop(event, index)}
              onClick={() => { select(index); if (loaded && !playing && !busy) void cmd("drum.pad_audition", { trackId, note: loaded.note }); }}>
              <span>{loaded?.name ?? "空"}</span><small>{loaded ? noteName(loaded.note) : index + 1}</small>
            </button>;
          })}</div>
          <div className="sampler-toolbar"><div className="dev-seg" role="group" aria-label="鼓垫组">
            <button type="button" aria-pressed={bank === 0} onClick={() => { setBank(0); select(0); }}>1–16</button>
            <button type="button" aria-pressed={bank === 1} onClick={() => { setBank(1); select(16); }}>17–32</button></div>
            <button className="btn small" onClick={() => useStore.setState({ selectedTrackId: trackId, dock: "drums", dockOpen: true, drumTab: "patterns" })}>步进音序</button>
            <button className="btn small" disabled={busy || playing} onClick={() => void work(() => cmd("drum.outputs_activate", { trackId }))}>展开鼓垫输出</button></div>
        </> : <div className="sampler-zones">
          <label>区域 <Select className="input" aria-label="采样区域" value={slot} onChange={(event) => select(Number(event.target.value))}>
            {pads.map((entry) => <option value={entry.slot} key={entry.slot}>{entry.name}</option>)}
            {!pad && <option value={slot}>{pads.length ? "新区域" : "空采样器"}</option>}
          </Select></label>
          <button className="btn small" disabled={busy || playing || pads.length >= 32} onClick={() => {
            let next = 0; while (pads.some((entry) => entry.slot === next)) ++next; select(next);
          }}>添加区域</button>
          {pad?.zone && <ZoneFields key={`${pad.note}:${session?.revision}`} pad={pad} disabled={busy || playing}
            save={(zone) => work(() => cmd("drum.pad_set", { trackId, note: pad.note, zone }))} />}
        </div>}
      </div>
      <div className="dev-display sampler-wave" onDoubleClick={() => { if (!playing && !busy) void load(); }}>
        <canvas ref={canvas} onPointerDown={trim} aria-label="采样波形与起止点" />
        {!pad && <span className="sampler-empty">拖入音频或双击载入采样</span>}
        {pad && <span className="dev-tag">{pad.name} · {duration.toFixed(2)} s · 根音 {noteName(Math.round(physical("root", 60)))}</span>}
        {pad && <span className="dev-hint">拖动起止点 · Alt 循环点 · Shift 交叉淡化</span>}
      </div>
    </div>
    {pad && <div className="dev-controls sampler-controls">
      <Group title="播放">
        <div className="dev-seg" role="group" aria-label="采样模式">
          {["经典", "单次", "切片"].map((label, value) => <button key={label} type="button" aria-pressed={mode === value}
            disabled={modeLocked || (value === 2 && playing) || (playing && mode === 2)} onClick={() => changeMode(value)}>{label}</button>)}
        </div>
        <div className="dev-row"><Toggle ctx={ctx} param={parameter("loop")} label="循环" />
          <Toggle ctx={ctx} param={parameter("keyTrack")} label="键盘跟踪" /></div>
        <button className="btn small" onClick={() => { const entry = parameter("root"); if (entry) void setParameter(entry, normalizedParameter(entry, pad.detectedRoot ?? 60)); }}>检测根音</button>
      </Group>
      <Group title="音高"><div className="dev-row"><DeviceKnob ctx={ctx} param={parameter("tune")} label="音高" bipolar size="s" />
        <DeviceKnob ctx={ctx} param={parameter("velocity")} label="力度" size="s" /></div></Group>
      <Group title="音量包络"><div className="dev-row">
        <Envelope a={valueOf(parameter("attack"))} d={valueOf(parameter("decay"))} s={valueOf(parameter("sustain"), 1)} r={valueOf(parameter("release"), 50)} />
        <DeviceKnob ctx={ctx} param={parameter("attack")} label="A" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("decay")} label="D" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("sustain")} label="S" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("release")} label="R" scale="log" size="s" /></div></Group>
      <Group title="滤波"><Segmented ctx={ctx} param={parameter("filter")} labels={["关", "低通", "高通", "带通"]} ariaLabel="滤波器" />
        <div className="dev-row"><DeviceKnob ctx={ctx} param={parameter("cutoff")} label="截止" scale="log" size="s" />
          <DeviceKnob ctx={ctx} param={parameter("resonance")} label="谐振" scale="log" size="s" />
          <DeviceKnob ctx={ctx} param={parameter("filterAmount")} label="包络" bipolar size="s" /></div></Group>
      <Group title="输出"><div className="dev-row"><DeviceKnob ctx={ctx} param={parameter("gain")} label="音量" bipolar size="s" />
        <DeviceKnob ctx={ctx} param={parameter("pan")} label="声像" bipolar size="s" />
        {machine && <DeviceKnob ctx={ctx} param={parameter("choke")} label="静音组" size="s" />}</div></Group>
      <Group title="复音"><div className="dev-row"><DeviceKnob ctx={ctx} param={global("polyphony")} label="复音" size="s" />
        <DeviceKnob ctx={ctx} param={global("glide")} label="滑音" scale="log" size="s" /></div>
        <Toggle ctx={ctx} param={global("mono")} label="单音" /></Group>
      {machine && returns.length > 0 && <Group title="发送"><div className="dev-row">
        <Select className="input" aria-label="鼓垫发送目标" value={destination} onChange={(event) => setReturn(event.target.value)}>{returns.map((track) => <option key={track.id} value={track.id}>{track.name}</option>)}</Select>
        <button className="btn small" disabled={playing || busy} onClick={() => void work(() => cmd("drum.pad_send_set", { trackId, note: pad.note, returnId: destination, db: -12 }))}>添加</button></div>
        <div className="dev-row">{output?.sends?.map((send) => <label key={send.id} className="sampler-send">{returns.find((track) => track.id === send.returnId)?.name}
          <Knob value={send.db} min={-100} max={6} size={26} automated={send.automated} live={{ method: "routing.send_set", params: { trackId: output.id, returnId: send.returnId } }}
            onCommit={(db) => cmd("routing.send_set", { trackId: output.id, returnId: send.returnId, db })} />
        </label>)}</div></Group>}
    </div>}
  </section>;
}

/** Compact amplitude envelope preview; time segments are log-scaled so short and long values both read. */
function Envelope({ a, d, s, r }: { a: number; d: number; s: number; r: number }) {
  const canvas = useCanvas((ctx, width, height) => {
    const scale = (ms: number) => Math.log10(1 + ms) / Math.log10(1 + 10000);
    const total = Math.max(.001, scale(a) + scale(d) + .3 + scale(r));
    const x = (value: number) => value / total * (width - 4) + 2;
    const y = (level: number) => height - 3 - level * (height - 6);
    const ta = x(scale(a)), td = x(scale(a) + scale(d)), ts = x(scale(a) + scale(d) + .3), tr = x(total);
    ctx.fillStyle = token("--dev-curve-fill"); ctx.strokeStyle = token("--dev-curve"); ctx.lineWidth = 1.5;
    ctx.beginPath(); ctx.moveTo(2, y(0)); ctx.lineTo(ta, y(1)); ctx.lineTo(td, y(s)); ctx.lineTo(ts, y(s)); ctx.lineTo(tr, y(0));
    ctx.fill(); ctx.stroke();
  }, { signature: () => [a, d, s, r] });
  return <div className="dev-display sampler-envelope" aria-label="音量包络"><canvas ref={canvas} /></div>;
}

function ZoneFields({ pad, disabled, save }: { pad: DrumPad; disabled: boolean; save: (zone: RackZone) => Promise<unknown> }) {
  const [zone, setZone] = useState(pad.zone!);
  return <form className="sampler-zone-fields" onSubmit={(event) => { event.preventDefault(); void save(zone); }}>
    {(["keys", "velocity"] as const).map((kind) => <label key={kind}>{kind === "keys" ? "音高区" : "力度区"}
      {(["low", "high"] as const).map((edge) => <input key={edge} className="input" type="number" aria-label={`${kind} ${edge}`}
        min={kind === "velocity" ? 1 : 0} max={127} disabled={disabled} value={zone[kind][edge]}
        onChange={(event) => setZone({ ...zone, [kind]: { ...zone[kind], [edge]: Number(event.target.value) } })} />)}
    </label>)}<button className="btn small" disabled={disabled}>保存分区</button>
  </form>;
}
