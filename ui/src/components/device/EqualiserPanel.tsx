// Built-in 8-band equaliser, laid out like a modern "big display" EQ (FabFilter Pro-Q style workflow) in the host's
// own plastic-and-paper look: the response figure fills the device, bands live on the figure as numbered nodes, the
// selected band's controls sit in a small plastic panel (under the figure in the dock, floating under its node in the
// window), a keyboard strip along the bottom names
// the note of any frequency, and the right rail carries the output meter and gain.
// The response curve is computed here from the current parameter values (lib/eqResponse mirrors the host DSP), so
// curve, nodes and readouts follow the hand on every frame; the host's telemetry takes over once it has caught up.
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import type { BuiltinTelemetry, Plugin } from "../../bridge/types";
import { dragPointer, useCanvas } from "../../lib/canvas";
import { bandResponse, eqResponse, isSoloing, logFrequencies, type EqBand } from "../../lib/eqResponse";
import { LiveParameterGesture } from "../../lib/liveParameter";
import { backend, cmd, refreshSession, useStore } from "../../store";
import type { Param } from "../Devices";
import { openMenu, type MenuItem } from "../Menu";
import { Select } from "../Select";
import { DeviceKnob, MeterBar, type DeviceContext } from "./kit";
import { bandColor, bandVar, drawFrequencyGrid, FONT_AXIS, token, tracePath } from "./theme";

const frequencyToPosition = (frequency: number, maximum: number) => Math.log(Math.max(20, frequency) / 20) / Math.log(maximum / 20);
const positionToFrequency = (position: number, maximum: number) => 20 * (maximum / 20) ** Math.max(0, Math.min(1, position));
const toNormalized = (p: Param, value: number) => Math.max(0, Math.min(1, (value - (p.minimum ?? 0)) / (((p.maximum ?? 1) - (p.minimum ?? 0)) || 1)));
const reportError = (error: unknown) => useStore.getState().toast(error instanceof Error ? error.message : String(error));
const formatHz = (f: number) => f >= 1000 ? `${(f / 1000).toFixed(f >= 10000 ? 1 : 2)} kHz` : `${Math.round(f)} Hz`;
const formatGain = (g: number) => `${g > 0.05 ? "+" : ""}${g.toFixed(1)} dB`;
const NOTE_NAMES = ["C", "C♯", "D", "D♯", "E", "F", "F♯", "G", "G♯", "A", "A♯", "B"];
/** Nearest note and the offset in cents, e.g. "A4 +12¢". */
export function noteOf(frequency: number) {
  const midi = 69 + 12 * Math.log2(Math.max(1, frequency) / 440), nearest = Math.round(midi), cents = Math.round((midi - nearest) * 100);
  return `${NOTE_NAMES[((nearest % 12) + 12) % 12]}${Math.floor(nearest / 12) - 1}${cents ? ` ${cents > 0 ? "+" : ""}${cents}¢` : ""}`;
}

/** Glyph per filter type, drawn in a 14×10 box. */
const TYPES: { label: string; path: string }[] = [
  { label: "钟形", path: "M1 8.5C4 8.5 5 2 7 2s3 6.5 6 6.5" },
  { label: "低架", path: "M1 2.5h3c2 0 3 6 5 6h4" },
  { label: "高架", path: "M1 8.5h3c2 0 3-6 5-6h4" },
  { label: "低切", path: "M1.5 9.5C3 9.5 4 3 6.5 3H13" },
  { label: "高切", path: "M1 3h6.5C10 3 11 9.5 12.5 9.5" },
  { label: "带阻", path: "M1 3h4.2c.8 0 1.2 6.5 1.8 6.5s1-6.5 1.8-6.5H13" },
  { label: "带通", path: "M1 9.5C4 9.5 5 2.5 7 2.5s3 7 6 7" },
  { label: "倾斜", path: "M1 8.5h2.5l7-6H13" },
];
const CHANNELS = ["立体声", "Mid", "Side", "左", "右"];
const SLOPES = [6, 12, 18, 24, 36, 48, 72, 96];
const VIEWS = [["leftDb", "左"], ["rightDb", "右"], ["midDb", "M"], ["sideDb", "S"]] as const;
type View = typeof VIEWS[number][0];
const RANGES = [3, 6, 12, 24] as const;
/** Fraction of the plot height the ±range occupies; the rest leaves room for labels and the keyboard strip. */
const SPAN = .8;
const KEYS = 13;   // keyboard strip height (px) along the bottom of the figure
const gainFraction = (gain: number, range: number) => .47 - Math.max(-range * 1.06, Math.min(range * 1.06, gain)) / range * SPAN / 2;
/** Types whose gain parameter has no effect: the node sits on the 0 dB line. */
const gainless = (type: number) => type >= 3 && type <= 6;
const isCut = (type: number) => type === 3 || type === 4;
/** Where a band's node sits vertically: its gain, or for cuts the level the band reaches at its corner. */
const nodeGain = (band: EqBand, rate: number) => isCut(band.type) ? bandResponse(band, rate, [band.frequency])[0] : gainless(band.type) ? 0 : band.gain;

type MatchResult = { learning: boolean; learnedSeconds: number; monitorReference: string | null; reference?: string;
  amount?: number; levelOffsetDb?: number; bands?: { band: number; gainDb: number }[] };

/** Bottom bar: phase mode, what the analyser shows, and the match EQ (learn this track, fit the bands to a reference;
 *  the fit is one undo step and the bands stay editable). */
function EqBar({ plugin, params, set, data, menu }: { plugin: Plugin; params: Param[]; set: (p: Param, n: number) => Promise<unknown>;
  data?: BuiltinTelemetry; menu?: DeviceContext["menu"] }) {
  const phase = params.find((p) => p.id === "phase"), source = params.find((p) => p.id === "source"), freeze = params.find((p) => p.id === "freeze");
  const linear = (phase?.normalized ?? 0) >= .5;
  const [status, setStatus] = useState<MatchResult | null>(null);
  const [amount, setAmount] = useState(75);
  const [busy, setBusy] = useState(false);
  const learning = data?.matchEq?.learning ?? status?.learning ?? false;
  const seconds = data?.matchEq?.learnedSeconds ?? status?.learnedSeconds ?? 0;
  useEffect(() => { void cmd<MatchResult>("eq.match_status", { instanceId: plugin.id }).then((s) => s && setStatus(s)); }, [plugin.id]);
  const learn = async (enabled: boolean) => {
    const s = await cmd<MatchResult>("eq.match_learn", { instanceId: plugin.id, enabled });
    if (s) setStatus(s);
  };
  const apply = async (referencePath?: string) => {
    setBusy(true);
    try {
      const s = await cmd<MatchResult>("eq.match_apply", { instanceId: plugin.id, amount, ...(referencePath ? { referencePath } : {}) });
      if (s) {
        setStatus(s);
        const used = s.bands?.filter((b) => Math.abs(b.gainDb) >= .1).length ?? 0;
        useStore.getState().toast(`已按「${s.reference}」生成 ${used} 段曲线（整体电平差 ${(s.levelOffsetDb ?? 0) > 0 ? "+" : ""}${(s.levelOffsetDb ?? 0).toFixed(1)} dB 不计入）`, "info");
      }
    } finally { setBusy(false); }
  };
  const pickFile = async () => {
    const path = await backend.dialog("import_audio", "选择参考曲");
    if (path) await apply(path);
  };
  const reference = status?.monitorReference;
  const sourceIndex = Math.round((source?.normalized ?? 1) * 2);
  return <div className="eq-modes eq-bar">
    {phase && <div className="dev-seg" role="group" aria-label="相位模式" onContextMenu={(e) => menu?.(e, phase)}>
      <button type="button" aria-pressed={!linear} disabled={!!phase.macroId} title="最小相位：没有延迟，和模拟 EQ 一样会有相位变化"
        onClick={() => void set(phase, 0).catch(reportError)}>最小相位</button>
      <button type="button" aria-pressed={linear} disabled={!!phase.macroId}
        title="线性相位：只改频率平衡，不改相位，适合总线和母带；会增加约 50 ms 延迟（由延迟补偿自动对齐）"
        onClick={() => void set(phase, 1).catch(reportError)}>线性相位</button>
    </div>}
    {linear && data?.latencySamples ? <span className="eq-mode-note">延迟 {(data.latencySamples / (data.sampleRate ?? 48000) * 1000).toFixed(0)} ms，已补偿</span> : null}
    {linear && data?.ignoredBands ? <span className="eq-mode-note warn">线性相位下 Mid/Side 段和只左/只右段不能同时用，{data.ignoredBands} 个只左/只右段暂不生效</span> : null}
    {source && <div className="dev-seg" role="group" aria-label="频谱显示" title="频谱：处理前、处理后或两者（处理前为细线）"
      onContextMenu={(e) => menu?.(e, source)}>
      {["处理前", "处理后", "两者"].map((label, index) => <button key={label} type="button" aria-pressed={sourceIndex === index}
        disabled={!!source.macroId} onClick={() => void set(source, index / 2).catch(reportError)}>{label}</button>)}
    </div>}
    {freeze && <button type="button" className="dev-toggle" aria-pressed={freeze.normalized >= .5} title="冻结频谱：保持当前频谱以便对比"
      onClick={() => void set(freeze, freeze.normalized >= .5 ? 0 : 1).catch(reportError)}>冻结</button>}
    <span className="mixer-fill" />
    <div className="eq-match" aria-label="匹配 EQ">
      <span className="label">匹配</span>
      <button type="button" className={"dev-toggle" + (learning ? " warn" : "")} aria-pressed={learning}
        title={learning ? "正在学习这条轨的平均频谱：播放有代表性的段落，够了再点一下停止" : "开始学习这条轨的平均频谱（之后播放这首歌）"}
        onClick={() => void learn(!learning)}>{learning ? "● 学习中" : "学习"}</button>
      <span className="eq-mode-note" title="已学习的有声时长（静音不计）">{seconds.toFixed(0)} s</span>
      <label className="eq-match-amount" title="匹配强度：100% 完全照搬参考曲的音色差异">
        <input type="range" min={10} max={100} step={5} value={amount} onChange={(e) => setAmount(Number(e.target.value))} />{amount}%</label>
      <button type="button" className="btn small" disabled={busy || seconds < 3 || !reference}
        title={!reference ? "先在混音台的监听区载入参考曲，或点“选文件”" : seconds < 3 ? "先学习至少 3 秒" : `按监听区的参考曲「${reference}」生成 EQ 曲线`}
        onClick={() => void apply()}>按参考曲生成</button>
      <button type="button" className="btn small flat" disabled={busy || seconds < 3} title="选一个参考音频文件来匹配" onClick={() => void pickFile()}>选文件…</button>
    </div>
  </div>;
}

function Glyph({ path }: { path: string }) {
  return <svg viewBox="0 0 14 11" width="14" height="11" aria-hidden="true"><path d={path} fill="none" stroke="currentColor" strokeWidth="1.4" strokeLinecap="round" strokeLinejoin="round" /></svg>;
}

const readStored = () => { try { const v = Number(localStorage.getItem("afm.eq.range")); return (RANGES as readonly number[]).includes(v) ? v : 12; } catch { return 12; } };

type Held = Record<string, { value: number; until: number }>;
/** How long a value we sent wins over telemetry that may still describe the old setting. */
const SETTLE_MS = 1200;

export function EqualiserPanel({ plugin, params, setParameter, reload, selectBand, menu, data }: {
  plugin: Plugin; params: Param[]; setParameter: (parameter: Param, normalized: number) => Promise<unknown>;
  reload: () => Promise<void>; selectBand: (band: number) => void; menu?: DeviceContext["menu"]; data?: BuiltinTelemetry;
}) {
  const [selected, setSelected] = useState(0);
  const [panelOpen, setPanelOpen] = useState(true);
  const [view, setView] = useState<View>("leftDb");
  const [range, setRangeState] = useState<number>(readStored);
  const [hover, setHover] = useState<number | null>(null);
  const [ghost, setGhost] = useState<{ x: number; y: number } | null>(null);
  const [dragging, setDragging] = useState<number | null>(null);
  const [held, setHeld] = useState<Held>({});
  const wrapper = useRef<HTMLDivElement>(null);
  const plotRef = useRef<HTMLDivElement>(null);
  const panelRef = useRef<HTMLDivElement>(null);
  const cancelGesture = useRef<(() => void) | undefined>();
  const lastAdd = useRef(0);
  const rate = data?.sampleRate ?? 48000;
  const maximum = Math.min(24000, rate * .49);

  const setRange = (value: number) => { setRangeState(value); try { localStorage.setItem("afm.eq.range", String(value)); } catch { /* preference only */ } };
  const hold = (id: string, value: number, live = false) =>
    setHeld((h) => ({ ...h, [id]: { value, until: live ? Infinity : performance.now() + SETTLE_MS } }));
  const settle = (id: string) => setHeld((h) => h[id] ? { ...h, [id]: { ...h[id], until: performance.now() + SETTLE_MS } } : h);
  // Drop settled values once telemetry has had time to catch up.
  useEffect(() => {
    const ends = Object.values(held).map((h) => h.until).filter(Number.isFinite);
    if (!ends.length) return;
    const timer = setTimeout(() => setHeld((h) => {
      const now = performance.now();
      return Object.fromEntries(Object.entries(h).filter(([, v]) => v.until > now));
    }), Math.max(0, Math.min(...ends) - performance.now()) + 20);
    return () => clearTimeout(timer);
  }, [held]);

  const parameter = (band: number, name: string) => params.find((entry) => entry.id === `b${band + 1}.${name}`);
  const physical = (band: number, name: string, fallback: number) => {
    const entry = parameter(band, name);
    if (!entry) return fallback;
    const min = entry.minimum ?? 0, max = entry.maximum ?? 1;
    if (held[entry.id]) return min + held[entry.id].value * (max - min);
    const live = data?.response?.bands?.[band]?.[name];
    if (live !== undefined) return live;
    return min + entry.normalized * (max - min);
  };
  const viewParam = (p?: Param) => p && held[p.id] ? { ...p, normalized: held[p.id].value } : p;
  const bands: EqBand[] = Array.from({ length: 8 }, (_, b) => ({
    enabled: physical(b, "enabled", 0) >= .5, type: Math.round(physical(b, "type", 0)), frequency: physical(b, "frequency", 1000),
    gain: physical(b, "gain", 0), q: physical(b, "q", Math.SQRT1_2), slope: physical(b, "slope", 12),
    channel: Math.round(physical(b, "channel", 0)), solo: physical(b, "solo", 0) >= .5,
  }));
  const bandsKey = bands.map((b) => `${+b.enabled}${b.type}${b.frequency.toFixed(2)}${b.gain.toFixed(2)}${b.q.toFixed(3)}${b.slope}${b.channel}${+b.solo}`).join("|");

  const set = (p: Param, normalized: number) => { hold(p.id, normalized); return setParameter(p, normalized); };
  const choose = (band: number) => {
    setSelected(band); selectBand(band); setPanelOpen(true);
    const target = bands[band].channel;
    setView(target === 1 ? "midDb" : target === 2 ? "sideDb" : target === 4 ? "rightDb" : "leftDb");
  };
  const latest = useRef({ parameter, physical, choose, set });
  latest.current = { parameter, physical, choose, set };

  // Wheel over a node adjusts its Q (non-passive so the panel does not scroll); Escape folds the band panel away.
  useEffect(() => {
    const element = wrapper.current;
    if (!element) return;
    const wheel = (event: WheelEvent) => {
      const node = (event.target as HTMLElement).closest<HTMLElement>("[data-eq-band]");
      if (!node) return;
      const band = Number(node.dataset.eqBand), current = latest.current;
      const q = current.parameter(band, "q");
      if (!q || q.macroId) return;
      event.preventDefault(); event.stopPropagation(); current.choose(band);
      void current.set(q, toNormalized(q, current.physical(band, "q", .707) * Math.exp(-event.deltaY * (event.shiftKey ? .0005 : .002)))).catch(reportError);
    };
    element.addEventListener("wheel", wheel, { passive: false });
    return () => { element.removeEventListener("wheel", wheel); cancelGesture.current?.(); };
  }, [plugin.id]);

  useEffect(() => {
    if (!panelOpen || typeof window === "undefined") return;
    const key = (event: KeyboardEvent) => { if (event.key === "Escape" && wrapper.current?.matches?.(":hover")) setPanelOpen(false); };
    window.addEventListener("keydown", key);
    return () => window.removeEventListener("keydown", key);
  }, [panelOpen]);

  // Ghost point: where a click would add a band (on the summed curve under the pointer).
  const ghostFrequency = ghost ? positionToFrequency(ghost.x, maximum) : null;
  const selectedBand = bands[selected];
  const canvas = useCanvas((ctx, width, fullHeight) => {
    const height = fullHeight - KEYS;
    const x = (frequency: number) => frequencyToPosition(frequency, maximum) * width;
    const y = (db: number) => fullHeight * gainFraction(db, range);
    const step = range / 4, rows = [];
    for (let db = range; db >= -range - 1e-9; db -= step)
      rows.push({ y: y(db), label: Math.abs(db % (range / 2)) < 1e-9 ? `${db > 0 ? "+" : ""}${db}` : undefined, strong: Math.abs(db) < 1e-9 });
    const labels = drawFrequencyGrid(ctx, width, height, x, maximum, rows);

    // Analyser underneath: post-EQ as a soft fill, pre-EQ as a thin line.
    const spectra = data?.spectrum?.channels ?? [];
    const floor = height - 2;
    for (const [index, spectrum] of spectra.entries()) {
      const list: [number, number][] = [];
      for (let bin = 0; bin < spectrum.averageDb.length; bin++) {
        const frequency = data!.spectrum!.frequenciesHz?.[bin] ?? bin * data!.spectrum!.binWidthHz;
        if (frequency < 20 || frequency > maximum) continue;
        list.push([x(frequency), floor * (1 - Math.max(0, Math.min(1, (spectrum.averageDb[bin] + 96) / 96)))]);
      }
      if (!list.length) continue;
      const pre = spectra.length > 1 && index === 0;
      if (pre) {
        ctx.strokeStyle = token("--dev-signal-peak"); ctx.globalAlpha = .55; ctx.lineWidth = 1;
        if (tracePath(ctx, list)) ctx.stroke();
      } else {
        const gradient = ctx.createLinearGradient(0, 0, 0, height);
        gradient.addColorStop(0, token("--dev-signal-peak")); gradient.addColorStop(1, "transparent");
        ctx.fillStyle = gradient; ctx.globalAlpha = .55;
        if (tracePath(ctx, [[list[0][0], floor], ...list, [list[list.length - 1][0], floor]])) ctx.fill();
      }
      ctx.globalAlpha = 1;
    }

    // One coloured contour per band, the selected band stronger.
    const frequencies = logFrequencies(240, maximum), zero = y(0), soloing = isSoloing(bands);
    const order = [...bands.keys()].filter((b) => bands[b].enabled).sort((a, b) => +(a === selected) - +(b === selected));
    for (const b of order) {
      const response = bandResponse(bands[b], rate, frequencies, soloing);
      const points = frequencies.map((f, i): [number, number] => [x(f), y(response[i])]);
      const active = b === selected || b === dragging || b === hover;
      ctx.fillStyle = bandColor(b); ctx.globalAlpha = active ? .16 : .06;
      if (tracePath(ctx, [[points[0][0], zero], ...points, [points[points.length - 1][0], zero]])) ctx.fill();
      // Stroke only where the band actually does something, so flat tails do not pile up on 0 dB.
      ctx.strokeStyle = bandColor(b); ctx.globalAlpha = active ? .9 : .35; ctx.lineWidth = active ? 1.4 : 1;
      ctx.beginPath();
      let drawing = false;
      points.forEach(([px, py], i) => {
        const audible = Math.abs(response[i]) > .15 || Math.abs(response[i - 1] ?? 0) > .15 || Math.abs(response[i + 1] ?? 0) > .15;
        if (!audible) { drawing = false; return; }
        if (drawing) ctx.lineTo(px, py); else { ctx.moveTo(px, py); drawing = true; }
      });
      ctx.stroke();
      ctx.globalAlpha = 1;
    }
    // Sum of all bands for the chosen output view: the figure's main ink line.
    const total = eqResponse(bands, rate, frequencies)[view];
    const curve = frequencies.map((f, i): [number, number] => [x(f), y(total[i])]);
    ctx.strokeStyle = token("--dev-curve"); ctx.lineWidth = 2.2; ctx.lineJoin = "round";
    if (tracePath(ctx, curve)) ctx.stroke();
    // Ghost: an open ring on the curve where a click would add a band.
    if (ghostFrequency !== null && dragging === null && hover === null) {
      const at = eqResponse(bands, rate, [ghostFrequency])[view][0];
      ctx.strokeStyle = token("--dev-curve"); ctx.lineWidth = 1.2; ctx.globalAlpha = .7; ctx.setLineDash([2, 2]);
      ctx.beginPath(); ctx.moveTo(x(ghostFrequency), 0); ctx.lineTo(x(ghostFrequency), height); ctx.stroke(); ctx.setLineDash([]);
      ctx.fillStyle = token("--dev-display");
      ctx.beginPath(); ctx.arc(x(ghostFrequency), y(at), 5, 0, Math.PI * 2); ctx.fill(); ctx.stroke(); ctx.globalAlpha = 1;
    }

    labels();

    // Keyboard strip: one cell per semitone on the same log axis; C keys carry the octave number, and the keys under
    // the selected band and the pointer light up.
    const top = height, lowMidi = Math.ceil(69 + 12 * Math.log2(20 / 440)), highMidi = Math.floor(69 + 12 * Math.log2(maximum / 440));
    const fx = (midi: number) => x(440 * 2 ** ((midi - 69) / 12));
    const mark = new Map<number, string>();
    if (selectedBand?.enabled) mark.set(Math.round(69 + 12 * Math.log2(selectedBand.frequency / 440)), bandColor(selected));
    if (ghostFrequency !== null) mark.set(Math.round(69 + 12 * Math.log2(ghostFrequency / 440)), token("--dev-curve"));
    ctx.fillStyle = token("--dev-display"); ctx.fillRect(0, top, width, KEYS);
    ctx.strokeStyle = token("--dev-grid-strong"); ctx.lineWidth = 1;
    ctx.beginPath(); ctx.moveTo(0, top + .5); ctx.lineTo(width, top + .5); ctx.stroke();
    for (let midi = lowMidi; midi <= highMidi; midi++) {
      const left = fx(midi - .5), right = fx(midi + .5), black = [1, 3, 6, 8, 10].includes(((midi % 12) + 12) % 12);
      const lit = mark.get(midi);
      if (lit) { ctx.fillStyle = lit; ctx.globalAlpha = .75; ctx.fillRect(left, top + 1, right - left, KEYS - 1); ctx.globalAlpha = 1; }
      else if (black) { ctx.fillStyle = token("--dev-curve"); ctx.globalAlpha = .55; ctx.fillRect(left, top + 1, right - left, KEYS * .58); ctx.globalAlpha = 1; }
      if (midi % 12 === 0) {
        ctx.strokeStyle = token("--dev-grid-strong"); ctx.beginPath(); ctx.moveTo(Math.round(left) + .5, top); ctx.lineTo(Math.round(left) + .5, top + KEYS); ctx.stroke();
        if (right - left > 2.2) { ctx.font = FONT_AXIS; ctx.fillStyle = token("--dev-axis"); ctx.fillText(`C${midi / 12 - 1}`, left + 2, top + KEYS - 2); }
      }
    }
  }, { followZoom: true, signature: () => [data?.spectrum, maximum, view, range, selected, hover, dragging, bandsKey, ghostFrequency] });

  const target = (parameter: Param) => ({ method: "plugin.parameter_set", params: { instanceId: plugin.id, parameterId: parameter.id } });
  const gesture = (entries: Param[]) => new LiveParameterGesture(entries.length === 1 ? target(entries[0]) : entries.map(target), {
    send: async (payload) => {
      const result = await backend.request("parameter.live", payload);
      if (!result.ok) throw new Error(result.error ?? "均衡器调节失败");
    }, refresh: async () => { await refreshSession(); await reload(); },
    frame: (callback) => requestAnimationFrame(callback), cancelFrame: (id) => cancelAnimationFrame(id),
  });

  const beginNode = (event: React.PointerEvent<HTMLButtonElement>, band: number) => {
    if (event.button !== 0) return;
    event.stopPropagation(); event.preventDefault(); choose(band); cancelGesture.current?.();
    const frequency = parameter(band, "frequency"), gain = parameter(band, "gain"), q = parameter(band, "q"), solo = parameter(band, "solo");
    if (!frequency || !gain || !q || !solo) return;
    if (event.altKey) {
      // Alt-hold auditions the band through a band pass, like the solo button, and restores on release.
      if (solo.macroId) return;
      const others = bands.map((_, index) => index).filter((index) => index !== band && bands[index].enabled && bands[index].solo)
        .map((index) => parameter(index, "solo")!).filter(Boolean);
      if (others.some((entry) => entry.macroId)) { reportError("其他段的独奏由宏控制"); return; }
      const audition = [solo, ...others].map((entry) => gesture([entry]));
      audition.forEach((control, index) => control.update(index === 0 ? 1 : 0));
      const finish = () => {
        cancelGesture.current = undefined;
        void Promise.allSettled(audition.map((control) => control.finish(0, true))).then((results) => {
          for (const result of results) if (result.status === "rejected") reportError(result.reason);
        });
      };
      cancelGesture.current = dragPointer(event, () => {}, finish, finish);
      return;
    }
    // Vertical drag moves gain; on cuts it shapes the resonance (Q); notch and band pass only move in frequency.
    const type = bands[band].type;
    const second = isCut(type) ? q : gainless(type) ? undefined : gain;
    const targets = second ? [frequency, second] : [frequency];
    if (targets.some((entry) => entry.macroId)) { reportError("这个参数由宏控制"); return; }
    const rect = plotRef.current!.getBoundingClientRect();
    const startFrequency = bands[band].frequency, startGain = bands[band].gain, startQ = bands[band].q;
    const control = gesture(targets);
    let values = targets.map((entry) => held[entry.id]?.value ?? entry.normalized);
    setDragging(band); setGhost(null);
    const move = (dx: number, dy: number, ev?: PointerEvent) => {
      const fine = ev?.shiftKey ? .2 : 1;
      const next = [toNormalized(frequency, positionToFrequency(frequencyToPosition(startFrequency, maximum) + dx * fine / rect.width, maximum))];
      if (second === gain) next.push(toNormalized(gain, startGain - dy * fine / rect.height * 2 * range / SPAN));
      if (second === q) next.push(toNormalized(q, startQ * Math.exp(-dy * fine * .012)));
      values = next;
      setHeld((h) => ({ ...h, ...Object.fromEntries(targets.map((entry, i) => [entry.id, { value: next[i], until: Infinity }])) }));
      control.update(next.length === 1 ? next[0] : next);
    };
    const finish = (cancel: boolean) => {
      cancelGesture.current = undefined; setDragging(null);
      if (cancel) setHeld((h) => Object.fromEntries(Object.entries(h).filter(([id]) => !targets.some((t) => t.id === id))));
      else targets.forEach((entry) => settle(entry.id));
      // Without the native host (browser preview) there is no live channel: commit as plain parameter writes.
      const done = backend.native === false ? (cancel ? Promise.resolve() : Promise.all(targets.map((entry, i) => setParameter(entry, values[i]))))
        : control.finish(values.length === 1 ? values[0] : values, cancel);
      void Promise.resolve(done).catch(reportError);
    };
    cancelGesture.current = dragPointer(event, move, () => finish(false), () => finish(true));
  };

  const write = (band: number, name: string, value: number) => {
    const p = parameter(band, name);
    if (!p || p.macroId) return;
    void set(p, toNormalized(p, value)).catch(reportError);
  };
  const removeBand = (band: number) => {
    const enabled = parameter(band, "enabled");
    if (!enabled || enabled.macroId) return;
    void set(enabled, 0).catch(reportError);
    if (band === selected) setPanelOpen(false);
  };
  const add = async (event: React.MouseEvent<HTMLElement>) => {
    if ((event.target as HTMLElement).closest("[data-eq-band], .eq-toolbar, .eq-band-panel")) return;
    const band = bands.findIndex((b) => !b.enabled);
    if (band < 0) { useStore.getState().toast("8 个频段都在用，先移除一个", "info"); return; }
    const frequency = parameter(band, "frequency"), gain = parameter(band, "gain"), enabled = parameter(band, "enabled"), type = parameter(band, "type");
    if (!frequency || !gain || !enabled || [frequency, gain, enabled, type].some((p) => p?.macroId)) return;
    const rect = plotRef.current!.getBoundingClientRect();
    const hz = positionToFrequency((event.clientX - rect.left) / rect.width, maximum);
    const db = (.47 - (event.clientY - rect.top) / rect.height) * 2 * range / SPAN;
    // Lowest and highest ends become cuts, everything else a bell, as in most channel EQs.
    const kind = hz < 40 ? 3 : hz > 16000 ? 4 : 0;
    lastAdd.current = performance.now();
    try {
      if (type) await set(type, toNormalized(type, kind));
      await set(frequency, toNormalized(frequency, hz));
      await set(gain, toNormalized(gain, gainless(kind) ? 0 : db));
      await set(enabled, 1); choose(band);
    } catch (error) { reportError(error); }
  };
  const nodeMenu = (event: React.MouseEvent, band: number) => {
    event.preventDefault(); choose(band);
    const b = bands[band];
    const items: MenuItem[] = [{ header: `第 ${band + 1} 段 · ${formatHz(b.frequency)}` },
      ...TYPES.map((t, index) => ({ label: t.label, checked: b.type === index, action: () => write(band, "type", index) })),
      { sep: true },
      ...(isCut(b.type) ? [...SLOPES.map((s) => ({ label: `${s} dB/oct`, checked: Math.round(b.slope) === s, action: () => write(band, "slope", s) })), { sep: true } as MenuItem] : []),
      ...CHANNELS.map((label, index) => ({ label: `声道：${label}`, checked: b.channel === index, action: () => write(band, "channel", index) })),
      { sep: true },
      { label: b.solo ? "取消独奏" : "独奏此段", action: () => write(band, "solo", b.solo ? 0 : 1) },
      { label: "移除此段", danger: true, action: () => removeBand(band) },
    ];
    openMenu(event, items);
  };
  const enabledBands = bands.map((b, index) => b.enabled ? index : -1).filter((index) => index >= 0);
  const step = (direction: number) => {
    if (!enabledBands.length) return;
    const at = enabledBands.indexOf(selected);
    choose(enabledBands[((at < 0 ? 0 : at + direction) + enabledBands.length) % enabledBands.length]);
  };

  const ctx: DeviceContext = { plugin, set, reload, menu };
  const shownBand = dragging ?? hover;
  const b = selectedBand;
  const knob = (name: string, label: string, extra: Partial<React.ComponentProps<typeof DeviceKnob>> = {}) => {
    const p = parameter(selected, name);
    return <DeviceKnob ctx={ctx} param={viewParam(p)} label={label} size="s" color={bandVar(selected)} {...extra}
      onPreview={(value) => { if (!p) return; if (value === null) settle(p.id); else hold(p.id, value, true); }} />;
  };
  const anyEnabled = enabledBands.length > 0;
  const output = params.find((p) => p.id === "output");
  const outputDb = data?.outputPeakDb ?? -120;
  const panelLeft = Math.max(0, Math.min(1, frequencyToPosition(b?.frequency ?? 1000, maximum)));
  const typeParam = parameter(selected, "type");
  // In the window the band panel floats over the figure, centred under its node and kept inside the figure.
  useLayoutEffect(() => {
    const panel = panelRef.current, plot = plotRef.current;
    if (!panel || !plot || typeof getComputedStyle !== "function" || getComputedStyle(panel).position !== "absolute") return;
    const width = panel.offsetWidth, centre = plot.offsetLeft + panelLeft * plot.offsetWidth;
    panel.style.left = `${Math.max(plot.offsetLeft + 8, Math.min(plot.offsetLeft + plot.offsetWidth - width - 8, centre - width / 2))}px`;
  });

  return <div className="analysis-panel eq-panel eq-proq" ref={wrapper}>
    <div className="eq-stage">
      <div className="analysis-plot eq-plot" ref={plotRef}
        onClick={(event) => { if (!(event.target as HTMLElement).closest?.("[data-eq-band], .eq-toolbar, .eq-band-panel")) void add(event); }}
        onDoubleClick={(event) => { if (!lastAdd.current || performance.now() - lastAdd.current > 450) void add(event); }}
        onPointerMove={(event) => {
          if ((event.target as HTMLElement).closest?.("[data-eq-band], .eq-toolbar, .eq-band-panel")) { setGhost(null); return; }
          const rect = event.currentTarget.getBoundingClientRect();
          setGhost({ x: (event.clientX - rect.left) / rect.width, y: (event.clientY - rect.top) / rect.height });
        }}
        onPointerLeave={() => setGhost(null)}>
        <canvas ref={canvas} aria-label="均衡器响应、实时频谱和音名键盘" />
        {bands.map((band, index) => {
          if (!band.enabled) return null;
          const left = 100 * Math.max(0, Math.min(1, frequencyToPosition(band.frequency, maximum)));
          const top = 100 * gainFraction(nodeGain(band, rate), range);
          return <button key={index} data-eq-band={index} type="button"
            className={"eq-node" + (index === selected ? " selected" : "") + (index === dragging ? " dragging" : "") + (band.solo ? " solo" : "")}
            style={{ left: `${left}%`, top: `${top}%`, ["--handle" as string]: bandVar(index) }}
            aria-label={`第 ${index + 1} 段 ${TYPES[band.type]?.label ?? ""}，${formatHz(band.frequency)}，${formatGain(band.gain)}，Q ${band.q.toFixed(2)}`}
            onPointerEnter={() => setHover(index)} onPointerLeave={() => setHover((h) => h === index ? null : h)}
            onPointerDown={(event) => beginNode(event, index)}
            onDoubleClick={(event) => { event.stopPropagation(); removeBand(index); }}
            onContextMenu={(event) => nodeMenu(event, index)}>{index + 1}</button>;
        })}
        {shownBand !== null && bands[shownBand]?.enabled && (() => {
          const band = bands[shownBand];
          const left = Math.max(0, Math.min(1, frequencyToPosition(band.frequency, maximum)));
          const top = gainFraction(nodeGain(band, rate), range);
          return <div className={"eq-readout" + (top < .3 ? " below" : "") + (left > .82 ? " left" : left < .12 ? " right" : "")}
            style={{ left: `${left * 100}%`, top: `${top * 100}%`, ["--handle" as string]: bandVar(shownBand) }}>
            <b>{formatHz(band.frequency)}</b>
            <span>{noteOf(band.frequency)}</span>
            {!gainless(band.type) && <span>{formatGain(band.gain)}</span>}
            <span>Q {band.q.toFixed(2)}</span>
          </div>;
        })()}
        {ghostFrequency !== null && shownBand === null && <span className="eq-ghost-tip">{formatHz(ghostFrequency)} · {noteOf(ghostFrequency)} · 单击添加</span>}
        {!anyEnabled && <div className="eq-empty">在曲线上单击添加频段</div>}
        <div className="eq-toolbar">
          <div className="dev-seg" role="group" aria-label="显示范围">
            {RANGES.map((value) => <button key={value} type="button" aria-pressed={range === value} onClick={() => setRange(value)}>±{value}</button>)}
          </div>
          <div className="dev-seg" role="group" aria-label="查看声道">
            {VIEWS.map(([value, label]) => <button key={value} type="button" aria-pressed={view === value} onClick={() => setView(value)}>{label}</button>)}
          </div>
        </div>
      </div>
      <div className="eq-rail" aria-label="输出">
        <span className="dev-group-title">输出</span>
        <MeterBar value={Math.max(-60, outputDb)} range={60} label={outputDb <= -119 ? "−∞" : outputDb.toFixed(1)} ariaLabel="输出电平" />
        {output && <DeviceKnob ctx={ctx} param={viewParam(output)} label="增益" size="s" bipolar
          onPreview={(value) => { if (value === null) settle(output.id); else hold(output.id, value, true); }} />}
      </div>
    </div>
    {panelOpen && b?.enabled && <div className="eq-band-panel" ref={panelRef} role="group" aria-label={`第 ${selected + 1} 段`}
      style={{ ["--x" as string]: String(panelLeft), ["--band" as string]: bandVar(selected) }}
      onPointerDown={(event) => event.stopPropagation()}>
      <div className="eq-band-nav">
        <button type="button" className="eq-step" aria-label="上一段" title="上一段" onClick={() => step(-1)}>‹</button>
        <span className="eq-band-chip" title={`第 ${selected + 1} 段`}>{selected + 1}</span>
        <button type="button" className="eq-step" aria-label="下一段" title="下一段" onClick={() => step(1)}>›</button>
      </div>
      <div className="eq-band-shape">
        <div className="eq-types" role="group" aria-label={`第 ${selected + 1} 段类型`}>
          {TYPES.map((t, index) => <button key={t.label} type="button" title={t.label} aria-label={t.label} aria-pressed={b.type === index}
            disabled={!typeParam || !!typeParam.macroId} onClick={() => write(selected, "type", index)}
            onContextMenu={(event) => { if (typeParam) menu?.(event, typeParam); }}><Glyph path={t.path} /></button>)}
        </div>
        <div className="eq-band-selects">
          {isCut(b.type) && <Select className="input" aria-label="斜率" value={SLOPES.includes(Math.round(b.slope)) ? Math.round(b.slope) : 12}
            onChange={(event) => write(selected, "slope", Number(event.target.value))}>
            {SLOPES.map((s) => <option key={s} value={s}>{s} dB/oct</option>)}</Select>}
          <Select className="input" aria-label="声道" value={b.channel} onChange={(event) => write(selected, "channel", Number(event.target.value))}>
            {CHANNELS.map((label, index) => <option key={label} value={index}>{label}</option>)}</Select>
        </div>
      </div>
      <div className="eq-band-knobs">
        {knob("frequency", "频率", { scale: "log" })}
        {!gainless(b.type) && knob("gain", "增益", { bipolar: true })}
        {knob("q", isCut(b.type) ? "共振" : "Q", { scale: "log" })}
      </div>
      <div className="eq-band-actions">
        <button type="button" className="dev-chip solo" aria-pressed={b.solo} title="独奏此段（Alt+按住节点临时试听）"
          onClick={() => write(selected, "solo", b.solo ? 0 : 1)}>S</button>
        <button type="button" className="dev-chip" title="移除此段" aria-label="移除此段" onClick={() => removeBand(selected)}>✕</button>
        <button type="button" className="dev-chip" title="收起（Esc）" aria-label="收起频段面板" onClick={() => setPanelOpen(false)}>–</button>
      </div>
    </div>}
    <EqBar plugin={plugin} params={params} set={set} data={data} menu={menu} />
  </div>;
}
