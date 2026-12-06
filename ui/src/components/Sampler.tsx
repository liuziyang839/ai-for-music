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
import { DeviceKnob, Group, Segmented, Toggle, type DeviceContext } from "./device/kit";
import { bandVar, token } from "./device/theme";
import { Select } from "./Select";
import { neighbourSample, wheelStepper } from "../lib/sampleStep";
import type { LibraryItem } from "../bridge/types";

/** Non-passive wheel listener (React's onWheel cannot preventDefault). */
function useWheel<T extends HTMLElement>(handler: (e: WheelEvent) => void) {
  const ref = useRef<T>(null);
  const latest = useRef(handler);
  latest.current = handler;
  useEffect(() => {
    const el = ref.current;
    if (!el) return;
    const fn = (e: WheelEvent) => latest.current(e);
    el.addEventListener("wheel", fn, { passive: false });
    return () => el.removeEventListener("wheel", fn);
  }, []);
  return ref;
}

export const isSamplerType = (type?: string) => type === "afm_sampler" || type === "afm_drum_machine";
const reportError = (error: unknown) => useStore.getState().toast(error instanceof Error ? error.message : String(error), "error");

export function SamplerPanel({ plugin, trackId, params, slot, select, reload, setParameter, menu, playheads }: {
  plugin: Plugin; trackId: string; params: Param[]; slot: number; select: (slot: number) => void;
  reload: () => Promise<void>; setParameter: (parameter: Param, normalized: number) => Promise<unknown>;
  menu?: DeviceContext["menu"];
  /** The sounding voices' read heads [slot, position 0..1] (the window passes its telemetry). */
  playheads?: [number, number][];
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
  /** Swap a pad / zone to the previous or next sample in its folder (mouse wheel or ‹ ›). */
  const step = async (target: DrumPad | undefined, targetSlot: number, dir: 1 | -1) => {
    if (!target || playing || busy) return;
    const key = `${plugin.id}:${target.note}`;
    let next: LibraryItem | null = null;
    if (machine) {
      const r = await backend.request<{ items: LibraryItem[] }>("drum.pad_candidates", { trackId, note: target.note, limit: 200 });
      const list = r.ok && r.result ? r.result.items : [];
      if (list.length) {
        const at = list.findIndex((i) => i.path === target.libraryPath);
        next = list[((at < 0 ? -1 : at) + dir + list.length) % list.length];
      }
    }
    next ??= await neighbourSample(key, target.file, dir, target.libraryPath);
    if (!next) { useStore.getState().toast("采样库里找不到同类的采样。先在浏览器的“采样”页添加你的音色包文件夹（F5）。"); return; }
    const chosen = next;
    await work(async () => {
      if (machine) await cmd("drum.pad_replace", { trackId, note: target.note, path: chosen.path });
      else await loadSamplerSource({ instanceId: plugin.id, path: chosen.path, note: target.note, slot: targetSlot });
    });
    if (machine) void cmd("drum.pad_audition", { trackId, note: target.note });
  };
  const nameWheel = useWheel<HTMLDivElement>(wheelStepper((dir) => step(pad, slot, dir)));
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
    ctx.strokeStyle = token("--accent"); ctx.lineWidth = 1.2;
    for (const [headSlot, position] of playheads ?? []) {   // where each sounding voice is reading
      if (headSlot !== slot) continue;
      const px = Math.round(position * width) + .5;
      ctx.beginPath(); ctx.moveTo(px, 0); ctx.lineTo(px, height); ctx.stroke();
    }
  }, { signature: () => [pad, params, slot, preview, (playheads ?? []).join(";")] });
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
            return <PadButton key={index} onStep={(dir) => step(loaded, index, dir)} data-sampler-slot={index} style={{ ["--band" as string]: bandVar(index % 8) }}
              className={"sampler-pad" + (index === slot ? " selected" : "") + (loaded ? " loaded" : "")}
              onDragOver={(event) => event.preventDefault()} onDrop={(event) => drop(event, index)}
              onClick={() => { select(index); if (loaded && !playing && !busy) void cmd("drum.pad_audition", { trackId, note: loaded.note }); }}>
              <span>{loaded?.name ?? "空"}</span><small>{loaded ? noteName(loaded.note) : index + 1}</small>
            </PadButton>;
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
      <div className="sampler-wave-col">
      {pad && <div className="sampler-namebar" ref={nameWheel} title="滚动鼠标滚轮，或点 ‹ ›，换成同一文件夹里的上一个 / 下一个采样">
        <button type="button" className="sampler-step" disabled={busy || playing} onClick={() => void step(pad, slot, -1)} aria-label="上一个采样">‹</button>
        <span className="sampler-name">{pad.name}</span>
        <small>{duration.toFixed(2)} s · 根音 {noteName(Math.round(physical("root", 60)))}</small>
        <button type="button" className="sampler-step" disabled={busy || playing} onClick={() => void step(pad, slot, 1)} aria-label="下一个采样">›</button>
      </div>}
      <div className="dev-display sampler-wave" onDoubleClick={() => { if (!playing && !busy) void load(); }}>
        <canvas ref={canvas} onPointerDown={trim} aria-label="采样波形与起止点" />
        {!pad && <span className="sampler-empty">拖入音频或双击载入采样</span>}
        {pad && <span className="dev-hint">拖动起止点 · Alt 循环点 · Shift 交叉淡化 · 滚轮换采样</span>}
      </div>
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
        <Envelope params={{ attack: parameter("attack"), decay: parameter("decay"), sustain: parameter("sustain"), release: parameter("release") }} set={setParameter} />
        <DeviceKnob ctx={ctx} param={parameter("attack")} label="A" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("decay")} label="D" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("sustain")} label="S" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("release")} label="R" scale="log" size="s" /></div></Group>
      <Group title="采样区间"><div className="dev-row">
        <DeviceKnob ctx={ctx} param={parameter("start")} label="起点" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("end")} label="终点" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("loopStart")} label="循环起" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("loopEnd")} label="循环止" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("crossfade")} label="淡化" scale="log" size="s" />
        {parameter("reverse") && <Toggle ctx={ctx} param={parameter("reverse")} label="反向" />}</div></Group>
      <Group title="滤波"><Segmented ctx={ctx} param={parameter("filter")} labels={["关", "低通", "高通", "带通"]} ariaLabel="滤波器" />
        <div className="dev-row"><DeviceKnob ctx={ctx} param={parameter("cutoff")} label="截止" scale="log" size="s" />
          <DeviceKnob ctx={ctx} param={parameter("resonance")} label="谐振" scale="log" size="s" />
          {parameter("filterVelocity") && <DeviceKnob ctx={ctx} param={parameter("filterVelocity")} label="力度→截止" size="s" />}
          <DeviceKnob ctx={ctx} param={parameter("filterAmount")} label="包络" bipolar size="s" /></div></Group>
      <Group title="滤波包络"><div className="dev-row">
        <Envelope params={{ attack: parameter("filterAttack"), decay: parameter("filterDecay"), sustain: parameter("filterSustain"), release: parameter("filterRelease") }} set={setParameter} />
        <DeviceKnob ctx={ctx} param={parameter("filterAttack")} label="A" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("filterDecay")} label="D" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("filterSustain")} label="S" size="s" />
        <DeviceKnob ctx={ctx} param={parameter("filterRelease")} label="R" scale="log" size="s" /></div></Group>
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

type EnvParams = { attack?: Param; decay?: Param; sustain?: Param; release?: Param };
/**
 * Amplitude envelope you can drag (Logic / Simpler style): the attack peak and the decay / release corners
 * move in time (log-scaled lanes), the sustain level moves up and down. Commits on release.
 */
function Envelope({ params, set }: { params: EnvParams; set: (p: Param, normalized: number) => Promise<unknown> }) {
  const [draft, setDraft] = useState<Partial<Record<keyof EnvParams, number>>>({});
  const val = (k: keyof EnvParams, fallback: number) => {
    const p = params[k];
    if (!p) return fallback;
    const n = draft[k] ?? p.normalized;
    return (p.minimum ?? 0) + n * ((p.maximum ?? 1) - (p.minimum ?? 0));
  };
  const a = val("attack", 0), d = val("decay", 0), s = val("sustain", 1), r = val("release", 50);
  const lane = (ms: number, p?: Param) => {
    const max = Math.max(1, p?.maximum ?? 10000);
    return Math.log10(1 + ms) / Math.log10(1 + max);
  };
  const LANES = { attack: [0.02, 0.3], decay: [0.3, 0.6], release: [0.72, 0.98] } as const;
  const xs = (w: number) => ({
    ta: w * (LANES.attack[0] + lane(a, params.attack) * (LANES.attack[1] - LANES.attack[0])),
    td: w * (LANES.decay[0] + lane(d, params.decay) * (LANES.decay[1] - LANES.decay[0])),
    ts: w * 0.72,
    tr: w * (LANES.release[0] + lane(r, params.release) * (LANES.release[1] - LANES.release[0])),
  });
  const canvas = useCanvas((ctx, width, height) => {
    const y = (level: number) => height - 4 - level * (height - 10);
    const { ta, td, ts, tr } = xs(width);
    const start = width * 0.02;
    ctx.fillStyle = token("--dev-curve-fill"); ctx.strokeStyle = token("--dev-curve"); ctx.lineWidth = 1.5;
    ctx.beginPath(); ctx.moveTo(start, y(0)); ctx.lineTo(ta, y(1)); ctx.lineTo(td, y(s)); ctx.lineTo(ts, y(s)); ctx.lineTo(tr, y(0)); ctx.lineTo(start, y(0));
    ctx.fill(); ctx.stroke();
    ctx.fillStyle = token("--dev-curve");
    for (const [hx, hy] of [[ta, y(1)], [td, y(s)], [tr, y(0)]] as const) { ctx.beginPath(); ctx.arc(hx, hy, 4, 0, Math.PI * 2); ctx.fill(); }
  }, { signature: () => [a, d, s, r] });
  const fromLane = (pos: number, k: "attack" | "decay" | "release") => {
    const p = params[k]!;
    const [l0, l1] = LANES[k];
    const t = Math.max(0, Math.min(1, (pos - l0) / (l1 - l0)));
    const max = Math.max(1, p.maximum ?? 10000), min = p.minimum ?? 0;
    const ms = Math.pow(10, t * Math.log10(1 + max)) - 1;
    return Math.max(0, Math.min(1, (Math.max(min, ms) - min) / (max - min || 1)));
  };
  const down = (e: React.PointerEvent<HTMLCanvasElement>) => {
    const el = e.currentTarget, rect = el.getBoundingClientRect();
    const px = (e.clientX - rect.left) / rect.width;
    const { ta, td, tr } = xs(rect.width);
    const near = [["attack", ta], ["decay", td], ["release", tr]] as const;
    const pick = near.reduce((best, cur) => Math.abs(cur[1] / rect.width - px) < Math.abs(best[1] / rect.width - px) ? cur : best)[0];
    if (!params[pick]) return;
    e.preventDefault();
    const moves: Partial<Record<keyof EnvParams, number>> = {};
    dragPointer(e, (dx, dy) => {
      moves[pick] = fromLane(px + dx / rect.width, pick);
      if (pick === "decay" && params.sustain) {
        const s0 = params.sustain.normalized;
        moves.sustain = Math.max(0, Math.min(1, s0 - dy / (rect.height - 10)));
      }
      setDraft({ ...moves });
    }, async () => {
      for (const [k, n] of Object.entries(moves) as [keyof EnvParams, number][]) if (params[k]) await set(params[k]!, n);
      setDraft({});
    }, () => setDraft({}));
  };
  return <div className="dev-display sampler-envelope" aria-label="音量包络" title="拖动圆点调整起音、衰减（上下调延音电平）和释放">
    <canvas ref={canvas} onPointerDown={down} /></div>;
}

/** A pad that swaps its sample with the mouse wheel. */
function PadButton({ onStep, children, ...rest }: React.ButtonHTMLAttributes<HTMLButtonElement> & { onStep: (dir: 1 | -1) => void; [k: `data-${string}`]: unknown }) {
  const ref = useWheel<HTMLButtonElement>(wheelStepper(onStep));
  return <button ref={ref} {...rest} title="点击试听 · 滚轮换同类采样 · 拖入音频替换">{children}</button>;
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
