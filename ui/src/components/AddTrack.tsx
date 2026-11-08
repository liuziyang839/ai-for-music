// Cubase-style "Add Track" dialog: pick the track type, then its instrument,
// inputs/outputs, count, name and colour before anything is created.
import { useEffect, useMemo, useRef, useState } from "react";
import { createPortal } from "react-dom";
import type { TrackKind } from "../bridge/types";
import { trackColors } from "../lib/music";
import { addPlugin, type PluginChoice } from "../plugins";
import { cmd, useStore } from "../store";
import { BUILTINS, scanFolder, usePluginList } from "./Browser";
import * as I from "./Icons";

type DialogKind = "instrument" | "audio" | "group" | "return";

const KINDS: { kind: DialogKind; name: string; desc: string; icon: JSX.Element }[] = [
  { kind: "instrument", name: "乐器轨", desc: "MIDI 音符 + 音源插件（Serum、Kontakt、内置合成器…）", icon: <I.Note size={16} /> },
  { kind: "audio", name: "音频轨", desc: "录人声、乐器，或放入音频文件", icon: <I.Wave size={16} /> },
  { kind: "group", name: "分组轨", desc: "把多条轨道汇到一起统一调音量、加效果", icon: <I.Folder size={16} /> },
  { kind: "return", name: "返回轨", desc: "共享的混响 / 延迟，各轨用发送量送进来", icon: <I.Chain size={16} /> },
];

const DEFAULT_NAMES: Record<DialogKind, string> = { instrument: "乐器", audio: "音频", group: "分组", return: "返回" };
const NONE = "none";
const STORAGE = "afm.addTrack.v1";

interface Remembered { instrument: string; openEditor: boolean; arm: boolean }
function remembered(): Remembered {
  try { return { instrument: "builtin:4osc", openEditor: true, arm: false, ...JSON.parse(localStorage.getItem(STORAGE) ?? "{}") }; }
  catch { return { instrument: "builtin:4osc", openEditor: true, arm: false }; }
}

/** Open the dialog (from toolbar, menus and Ctrl+T). */
export function openAddTrack(kind: DialogKind = "instrument") {
  useStore.getState().set({ addTrackKind: kind });
}

function choiceFromKey(key: string, plugins: ReturnType<typeof usePluginList>): PluginChoice | null {
  if (key === NONE) return null;
  if (key.startsWith("builtin:")) {
    const b = BUILTINS.find((x) => x.type === key.slice(8));
    return b ? { builtin: b.type, instrument: true, name: b.name } : null;
  }
  const p = plugins.find((x) => x.id === key);
  return p ? { id: p.id, instrument: true, name: p.name } : null;
}

export function AddTrackDialog() {
  const kind = useStore((s) => s.addTrackKind);
  if (!kind) return null;
  return <Dialog initial={kind} />;
}

function Dialog({ initial }: { initial: DialogKind }) {
  const session = useStore((s) => s.session);
  const selectedTrackId = useStore((s) => s.selectedTrackId);
  const plugins = usePluginList();
  const memo = useMemo(remembered, []);
  const [kind, setKind] = useState<DialogKind>(initial);
  const [instrument, setInstrument] = useState(memo.instrument);
  const [query, setQuery] = useState("");
  const [count, setCount] = useState(1);
  const [name, setName] = useState("");
  const [color, setColor] = useState<string | null>(null);
  const [input, setInput] = useState("");
  const [output, setOutput] = useState("master");
  const [arm, setArm] = useState(memo.arm);
  const [openEditor, setOpenEditor] = useState(memo.openEditor);
  const [placeAfterSelection, setPlaceAfterSelection] = useState(true);
  const [busy, setBusy] = useState(false);
  const nameRef = useRef<HTMLInputElement>(null);
  const close = () => useStore.getState().set({ addTrackKind: null });

  const instruments = plugins.filter((p) => p.instrument);
  const builtinInstruments = BUILTINS.filter((b) => b.instrument);
  const choice = choiceFromKey(instrument, plugins);
  const tracks = session?.tracks ?? [];
  const groups = tracks.filter((t) => t.kind === "group");
  const inputs = (session?.inputs ?? []).filter((i) => (kind === "instrument" ? i.type === "midi" : i.type === "audio"));
  const selectedIndex = tracks.findIndex((t) => t.id === selectedTrackId);
  const autoName = kind === "instrument" && choice ? choice.name : `${DEFAULT_NAMES[kind]} ${tracks.filter((t) => t.kind === kind).length + 1}`;
  const palette = trackColors();
  const autoColor = palette[tracks.length % palette.length];
  const recordable = kind === "instrument" || kind === "audio";

  // Default the input to the first device of the right type whenever the type changes.
  useEffect(() => { setInput(inputs[0]?.id ?? ""); /* eslint-disable-next-line react-hooks/exhaustive-deps */ }, [kind, session?.inputs?.length]);
  useEffect(() => { nameRef.current?.focus(); }, [kind]);

  const filtered = (list: { key: string; name: string; sub: string }[]) =>
    query ? list.filter((x) => (x.name + x.sub).toLowerCase().includes(query.toLowerCase())) : list;
  const vstItems = filtered(instruments.map((p) => ({ key: p.id, name: p.name, sub: p.manufacturer })));
  const builtinItems = filtered(builtinInstruments.map((b) => ({ key: `builtin:${b.type}`, name: b.name, sub: "内置 · " + b.desc })));

  const create = async () => {
    if (busy) return;
    setBusy(true);
    try {
      try { localStorage.setItem(STORAGE, JSON.stringify({ instrument, openEditor, arm })); } catch { /* ignore */ }
      const base = name.trim() || autoName;
      const created: string[] = [];
      let index = placeAfterSelection && selectedIndex >= 0 ? selectedIndex + 1 : tracks.length;
      for (let i = 0; i < count; i++) {
        const r = await cmd<{ trackId: string }>("track.add", {
          name: count > 1 ? `${base} ${i + 1}` : base,
          kind: kind as TrackKind,
          color: color ?? palette[(tracks.length + i) % palette.length],
          instrument: false,
          index,
        });
        if (!r) break;
        created.push(r.trackId);
        index++;
      }
      if (!created.length) return;
      if (kind === "instrument" && choice) {
        for (let i = 0; i < created.length; i++) {
          if (i === 0 && openEditor) await addPlugin(choice, created[0]); // opens the plugin window when it is ready
          else await cmd(choice.builtin ? "plugin.builtin" : "plugin.load", { trackId: created[i], ...(choice.builtin ? { type: choice.builtin } : { pluginId: choice.id }) });
        }
      }
      if (output !== "master" && kind !== "return") await cmd("routing.output_set", { trackIds: created, outputId: output });
      if (recordable && input) for (const id of created) await cmd("track.input", { trackId: id, inputId: input });
      if (recordable && arm) for (const id of created) await cmd("track.arm", { trackId: id, enabled: true });
      useStore.getState().selectTrack(created[0]);
      close();
    } finally {
      setBusy(false);
    }
  };

  return createPortal(
    <div className="modal-back" onPointerDown={close}>
      <section className="modal addtrack" role="dialog" aria-modal="true" aria-label="添加轨道"
        onPointerDown={(e) => e.stopPropagation()}
        onKeyDown={(e) => {
          e.stopPropagation();
          if (e.key === "Escape") close();
          if (e.key === "Enter" && (e.target as HTMLElement).tagName !== "BUTTON") void create();
        }}>
        <div className="phead"><span className="title">添加轨道</span>
          <button className="btn flat icon small" title="关闭 (Esc)" onClick={close}><I.X size={13} /></button></div>
        <div className="addtrack-body">
          <nav className="addtrack-kinds">
            {KINDS.map((k) => (
              <button key={k.kind} className={"addtrack-kind" + (kind === k.kind ? " on" : "")} onClick={() => setKind(k.kind)}>
                <span className="ico">{k.icon}</span>
                <span><b>{k.name}</b><small>{k.desc}</small></span>
              </button>
            ))}
          </nav>

          <div className="addtrack-form">
            {kind === "instrument" && (
              <div className="addtrack-section">
                <div className="addtrack-row-head">
                  <span className="label">音源</span>
                  <div className="addtrack-search"><I.Search size={12} />
                    <input className="input" placeholder="搜索音源" value={query} onChange={(e) => setQuery(e.target.value)} /></div>
                </div>
                <div className="addtrack-list" role="listbox" aria-label="音源">
                  {vstItems.length > 0 && <div className="addtrack-group">VST3 音源</div>}
                  {vstItems.map((x) => (
                    <button key={x.key} role="option" aria-selected={instrument === x.key} className={"addtrack-item" + (instrument === x.key ? " on" : "")}
                      onClick={() => setInstrument(x.key)} onDoubleClick={() => { setInstrument(x.key); void create(); }}>
                      <I.Note size={13} /><span className="n">{x.name}</span><span className="m">{x.sub}</span>
                    </button>
                  ))}
                  {builtinItems.length > 0 && <div className="addtrack-group">内置</div>}
                  {builtinItems.map((x) => (
                    <button key={x.key} role="option" aria-selected={instrument === x.key} className={"addtrack-item" + (instrument === x.key ? " on" : "")}
                      onClick={() => setInstrument(x.key)} onDoubleClick={() => { setInstrument(x.key); void create(); }}>
                      <I.Note size={13} /><span className="n">{x.name}</span><span className="m">{x.sub}</span>
                    </button>
                  ))}
                  <div className="addtrack-group">其他</div>
                  <button role="option" aria-selected={instrument === NONE} className={"addtrack-item" + (instrument === NONE ? " on" : "")} onClick={() => setInstrument(NONE)}>
                    <I.X size={13} /><span className="n">不加音源</span><span className="m">稍后从浏览器拖入</span>
                  </button>
                  {!instruments.length && (
                    <div className="addtrack-empty">还没扫描到第三方音源。<button className="btn small" onClick={scanFolder}><I.Scan size={12} />扫描 VST3 目录</button></div>
                  )}
                </div>
                <label className="addtrack-check">
                  <input type="checkbox" checked={openEditor} disabled={!choice || !!choice.builtin} onChange={(e) => setOpenEditor(e.target.checked)} />
                  添加后打开插件界面（在插件里选音色）
                </label>
              </div>
            )}

            <div className="addtrack-grid">
              <label>名称<input ref={nameRef} className="input" placeholder={autoName} value={name} maxLength={120} onChange={(e) => setName(e.target.value)} /></label>
              <label>数量
                <div className="addtrack-count">
                  <button className="btn icon small" disabled={count <= 1} onClick={() => setCount(count - 1)}>−</button>
                  <input className="input" type="number" min={1} max={16} value={count}
                    onChange={(e) => setCount(Math.max(1, Math.min(16, Math.round(e.target.valueAsNumber || 1))))} />
                  <button className="btn icon small" disabled={count >= 16} onClick={() => setCount(count + 1)}>+</button>
                </div>
              </label>
              {recordable && (
                <label>{kind === "instrument" ? "MIDI 输入" : "音频输入"}
                  <select className="input" value={input} onChange={(e) => setInput(e.target.value)}>
                    <option value="">{inputs.length ? "无" : kind === "instrument" ? "未检测到 MIDI 键盘" : "未检测到音频输入"}</option>
                    {inputs.map((i) => <option key={i.id} value={i.id}>{i.name}</option>)}
                  </select>
                </label>
              )}
              {kind !== "return" && (
                <label>输出
                  <select className="input" value={output} onChange={(e) => setOutput(e.target.value)}>
                    <option value="master">主输出</option>
                    {groups.map((g) => <option key={g.id} value={g.id}>分组：{g.name}</option>)}
                  </select>
                </label>
              )}
              <label>插入位置
                <select className="input" value={placeAfterSelection ? "after" : "end"} onChange={(e) => setPlaceAfterSelection(e.target.value === "after")}>
                  {selectedIndex >= 0 && <option value="after">所选轨道「{tracks[selectedIndex].name}」下方</option>}
                  <option value="end">末尾</option>
                </select>
              </label>
              <div className="addtrack-colors">颜色
                <div className="swatches">
                  <button className={"swatch auto" + (color === null ? " on" : "")} title="自动" style={{ background: autoColor }} onClick={() => setColor(null)}>A</button>
                  {palette.map((c) => <button key={c} className={"swatch" + (color === c ? " on" : "")} style={{ background: c }} onClick={() => setColor(c)} title={c} />)}
                </div>
              </div>
            </div>

            {recordable && (
              <label className="addtrack-check">
                <input type="checkbox" checked={arm} onChange={(e) => setArm(e.target.checked)} />
                创建后进入录音准备（R），{kind === "instrument" ? "弹 MIDI 键盘就能听到音源" : "可以直接录音"}
              </label>
            )}
          </div>
        </div>
        <div className="addtrack-foot">
          <span className="label">{kind === "instrument" ? (choice ? `将加载 ${choice.name}` : "不加载音源") : KINDS.find((k) => k.kind === kind)!.desc}</span>
          <button className="btn" onClick={close}>取消</button>
          <button className="btn primary" disabled={busy} onClick={() => void create()}>
            {busy ? "正在添加…" : count > 1 ? `添加 ${count} 条轨道` : "添加轨道"}
          </button>
        </div>
      </section>
    </div>,
    document.body,
  );
}
