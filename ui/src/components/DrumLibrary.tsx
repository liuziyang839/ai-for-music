// Drum kits from the sample library: build a whole kit from one pack, then step through or pick
// same-category samples per pad, auditioning each (Cubase Groove Agent / Logic Drum Machine Designer feel).
import { useEffect, useMemo, useRef, useState } from "react";
import type { LibraryItem, LibraryKit } from "../bridge/types";
import { backend, cmd, useStore } from "../store";
import * as I from "./Icons";
import { categoryLabel, previewSample, stopPreview, useCategories, usePreviewing } from "./SampleLibrary";
import { Select } from "./Select";
import { wheelStepper } from "../lib/sampleStep";

/** A button that turns mouse-wheel notches into ±1 steps (non-passive listener). */
export function WheelButton({ onStep, children, ...rest }: React.ButtonHTMLAttributes<HTMLButtonElement> & { onStep: (dir: 1 | -1) => void }) {
  const ref = useRef<HTMLButtonElement>(null);
  const latest = useRef(onStep);
  latest.current = onStep;
  useEffect(() => {
    const el = ref.current;
    if (!el) return;
    const fn = wheelStepper((dir) => latest.current(dir));
    el.addEventListener("wheel", fn, { passive: false });
    return () => el.removeEventListener("wheel", fn);
  }, []);
  return <button ref={ref} {...rest}>{children}</button>;
}

/** Swap a drum pad to the previous / next sample of its category (wheel over the pad). */
export async function stepPad(trackId: string, note: number, current: string | undefined, dir: 1 | -1) {
  const r = await backend.request<{ items: LibraryItem[] }>("drum.pad_candidates", { trackId, note, limit: 200 });
  const list = r.ok && r.result ? r.result.items : [];
  if (!list.length) { useStore.getState().toast("采样库里没有这个鼓垫的同类采样。先在浏览器的“采样”页添加音色包文件夹（F5）。"); return; }
  const at = list.findIndex((i) => i.path === current);
  const next = list[((at < 0 ? -1 : at) + dir + list.length) % list.length];
  if (await cmd("drum.pad_replace", { trackId, note, path: next.path })) void backend.request("drum.pad_audition", { trackId, note });
}

const DRUM_CATS = new Set(["kick", "snare", "clap", "hihat_closed", "hihat_open", "tom", "crash", "ride", "cymbal", "perc", "808"]);
type KitResult = { pack: string; seed: number; pads: { note: number; category: string; path: string | null; pack: string | null; fallback: boolean }[] };

/** Toolbar control in the drum editor: build a kit from one pack, try another variation, pick the pack. */
export function KitFromLibrary({ trackId, disabled }: { trackId: string | undefined; disabled: boolean }) {
  const [open, setOpen] = useState(false);
  const [pack, setPack] = useState("");
  const [seed, setSeed] = useState(0);
  const [busy, setBusy] = useState(false);
  const [last, setLast] = useState<KitResult | null>(null);
  const [tab, setTab] = useState<"kits" | "auto">("kits");
  const [kits, setKits] = useState<LibraryKit[] | null>(null);
  useEffect(() => {
    if (!open) return;
    void backend.request<LibraryKit[] | { kits: LibraryKit[] }>("library.kits", {}).then((r) => {
      const v = r.ok ? r.result : [];
      setKits(Array.isArray(v) ? v : v?.kits ?? []);
    });
  }, [open]);
  const loadKit = async (kit: LibraryKit) => {
    if (!trackId || busy) return;
    setBusy(true);
    const r = await cmd<{ pads: KitResult["pads"]; pack: string }>("drum.kit_load_folder", { trackId, kitId: kit.id });
    setBusy(false);
    if (!r) return;
    setLast({ pack: r.pack, seed: 0, pads: r.pads });
    useStore.getState().toast(`已装好整套「${kit.name}」：${r.pads.filter((p) => p.path).length} 个鼓垫 · Ctrl+Z 撤销`);
  };
  const categories = useCategories(open ? 1 : 0);
  const packs = useMemo(() => [...new Set(categories.filter((c) => DRUM_CATS.has(c.category)).flatMap((c) => c.packs))].sort((a, b) => a.localeCompare(b)), [categories]);
  const button = useRef<HTMLButtonElement>(null);
  const build = async (nextSeed: number) => {
    if (!trackId || busy) return;
    setBusy(true);
    const r = await cmd<KitResult>("drum.kit_from_library", { trackId, seed: nextSeed, ...(pack ? { pack } : {}) });
    setBusy(false);
    if (!r) return;
    setSeed(nextSeed);
    setLast(r);
    const filled = r.pads.filter((p) => p.path).length;
    useStore.getState().toast(`已装好 ${filled} 个鼓垫 · 主音色包：${r.pack || "混合"} · Ctrl+Z 撤销`);
  };
  useEffect(() => {
    if (!open) return;
    const close = (e: PointerEvent) => {
      const t = e.target as HTMLElement;
      if (!t.closest(".kit-pop, .sel-menu") && !button.current?.contains(t)) setOpen(false);
    };
    window.addEventListener("pointerdown", close, true);
    return () => window.removeEventListener("pointerdown", close, true);
  }, [open]);
  const r = button.current?.getBoundingClientRect();
  return <span className="kit-lib">
    <button ref={button} type="button" className={"btn small" + (open ? " on" : "")} disabled={disabled || !trackId} title="从采样库挑一套鼓，自动装进鼓垫"
      onClick={() => setOpen(!open)}><I.Pads size={12} />从采样库组鼓</button>
    {open && r && <div className="kit-pop" role="dialog" aria-label="从采样库组鼓"
      style={{ top: r.bottom + 6, left: Math.max(8, Math.min(window.innerWidth - 348, r.right - 340)) }}>
      <div className="hub-seg kit-tabs" role="tablist">
        <button type="button" role="tab" aria-selected={tab === "kits"} className={tab === "kits" ? "on" : ""} onClick={() => setTab("kits")}>成套鼓{kits?.length ? ` ${kits.length}` : ""}</button>
        <button type="button" role="tab" aria-selected={tab === "auto"} className={tab === "auto" ? "on" : ""} onClick={() => setTab("auto")}>按类别自动组</button>
      </div>
      {tab === "kits" && <div className="kit-list">
        {!kits ? <p className="kit-pop-note">正在读取…</p> : !kits.length ? <p className="kit-pop-note">采样库里没有识别出成套的鼓。可以改用“按类别自动组”，或先在“采样”页点“更新”重新扫描。</p>
          : kits.map((k) => <button key={k.id} type="button" className="kit-item" disabled={busy} title={k.folder} onClick={() => void loadKit(k)}>
            <b>{k.name}</b><small>{k.pack} · {Object.keys(k.pads).length} 个鼓件</small>
            <span className="kit-item-pads">{Object.keys(k.pads).slice(0, 6).map((p) => <i key={p}>{categoryLabel(p.replace(/_(low|mid|high|aux)$/, ""))}</i>)}</span>
          </button>)}
      </div>}
      {tab === "auto" && <>
      <div className="kit-pop-row"><span>音色包</span>
        <Select className="input" aria-label="音色包" value={pack} onChange={(e) => setPack(e.target.value)}>
          <option value="">自动挑选（覆盖最全的包）</option>
          {packs.map((p) => <option key={p} value={p}>{p}</option>)}
        </Select></div>
      {!packs.length && <p className="kit-pop-note">采样库里还没有鼓的单发采样。先在浏览器的“采样”页添加音色包文件夹（F5）。</p>}
      </>}
      {tab === "auto" && <div className="kit-pop-actions">
        <button type="button" className="btn primary small" disabled={busy || !packs.length} onClick={() => void build(seed)}>{busy ? "正在装载…" : last ? "重新组这一套" : "组一套鼓"}</button>
        <button type="button" className="btn small" disabled={busy || !last} title="同一个包里换一组音色" onClick={() => void build(seed + 1)}>换一套</button>
      </div>}
      {last && <div className="kit-pop-list">
        {last.pads.map((p) => <div key={p.note} className={"kit-pop-pad" + (p.path ? "" : " empty")}>
          <b>{categoryLabel(p.category)}</b>
          <span title={p.path ?? ""}>{p.path ? p.path.split(/[\\/]/).pop() : "没有找到"}</span>
          {p.fallback && <em title={`来自 ${p.pack ?? ""}`}>其他包</em>}
        </div>)}
      </div>}
      <p className="kit-pop-note">每个鼓垫都可以用右侧的“‹ 换一个 ›”逐个试听替换，音量、音高等设置会保留。</p>
    </div>}
  </span>;
}

/** Pad detail: step through same-category samples or pick one from the list, auditioning each. */
export function PadCandidates({ trackId, note, current, disabled }: { trackId: string; note: number; current?: string; disabled: boolean }) {
  const [items, setItems] = useState<LibraryItem[] | null>(null);
  const [open, setOpen] = useState(false);
  const [busy, setBusy] = useState(false);
  useEffect(() => { setItems(null); setOpen(false); }, [note, trackId]);
  const load = async () => {
    if (items) return items;
    const r = await backend.request<{ items: LibraryItem[] }>("drum.pad_candidates", { trackId, note, limit: 80 });
    const list = r.ok && r.result ? r.result.items : [];
    setItems(list);
    return list;
  };
  const replace = async (item: LibraryItem) => {
    setBusy(true);
    await stopPreview();
    await cmd("drum.pad_replace", { trackId, note, path: item.path });
    setBusy(false);
  };
  const step = async (dir: 1 | -1) => {
    const list = await load();
    if (!list.length) { useStore.getState().toast("采样库里没有同类的采样"); return; }
    const at = list.findIndex((x) => x.path === current);
    await replace(list[(at + dir + list.length) % list.length]);
  };
  return <span className="pad-cand">
    <button type="button" className="btn small icon" disabled={disabled || busy} title="换成上一个同类采样" onClick={() => void step(-1)}><I.Chevron size={11} style={{ transform: "rotate(90deg)" }} /></button>
    <button type="button" className={"btn small" + (open ? " on" : "")} disabled={disabled} title="从采样库挑同类的采样" onClick={async () => { await load(); setOpen(!open); }}>换一个…</button>
    <button type="button" className="btn small icon" disabled={disabled || busy} title="换成下一个同类采样" onClick={() => void step(1)}><I.Chevron size={11} style={{ transform: "rotate(-90deg)" }} /></button>
    {open && items && <div className="pad-cand-list" role="listbox" aria-label="同类采样">
      {!items.length && <div className="empty">采样库里没有同类的采样</div>}
      {items.map((it) => <CandidateRow key={it.path} item={it} current={it.path === current} busy={busy} onUse={() => void replace(it)} />)}
    </div>}
  </span>;
}

function CandidateRow({ item, current, busy, onUse }: { item: LibraryItem; current: boolean; busy: boolean; onUse: () => void }) {
  const playing = usePreviewing(item.path);
  return <div className={"pad-cand-row" + (current ? " current" : "")} role="option" aria-selected={current}>
    <button type="button" className={"lib-play" + (playing ? " on" : "")} title="试听" onClick={() => void previewSample(item, false)}>{playing ? <I.Stop size={10} /> : <I.Play size={10} />}</button>
    <span className="lib-text"><b>{item.filename.replace(/\.[^.]+$/, "")}</b><small>{item.pack}</small></span>
    {current ? <span className="pad-cand-now">当前</span> : <button type="button" className="btn small" disabled={busy} onClick={onUse}>用这个</button>}
  </div>;
}
