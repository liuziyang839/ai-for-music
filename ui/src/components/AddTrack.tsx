// Cubase-style "Add Track" dialog: pick the track type, then its instrument,
// inputs/outputs, count, name and colour before anything is created.
import { useEffect, useMemo, useRef, useState } from "react";
import { createPortal } from "react-dom";
import type { TrackKind } from "../bridge/types";
import { inputLabel, trackColors } from "../lib/music";
import { groupPlugins, pluginCatalog } from "../lib/pluginGroups";
import { usePreferences } from "../lib/preferences";
import { addPlugin } from "../plugins";
import { chordSources, openArrange } from "./ArrangeFromChords";
import { cmd, useStore } from "../store";
import { scanFolder, usePluginList } from "./Browser";
import * as I from "./Icons";
import { PluginGrouping } from "./PluginGrouping";
import { choosePluginIsolation } from "./PluginIsolation";
import { Select } from "./Select";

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

export function AddTrackDialog() {
  const kind = useStore((s) => s.addTrackKind);
  if (!kind) return null;
  return <Dialog initial={kind} />;
}

function Dialog({ initial }: { initial: DialogKind }) {
  const session = useStore((s) => s.session);
  const selectedTrackId = useStore((s) => s.selectedTrackId);
  const plugins = usePluginList();
  const grouping = usePreferences((s) => s.pluginGrouping);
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
  // With chords in the project, a new instrument track offers a part that follows them ("按和弦配 MIDI").
  const hasChords = useMemo(() => { const s = useStore.getState().session; return !!s && chordSources(s).length > 0; }, []);
  const [arrangeAfter, setArrangeAfter] = useState(true);
  const [placeAfterSelection, setPlaceAfterSelection] = useState(true);
  const [busy, setBusy] = useState(false);
  const nameRef = useRef<HTMLInputElement>(null);
  const close = () => useStore.getState().set({ addTrackKind: null });

  const instruments = useMemo(() => pluginCatalog(plugins).filter((p) => p.instrument), [plugins]);
  const instrumentGroups = useMemo(() => groupPlugins(instruments, grouping, query), [instruments, grouping, query]);
  const choice = instruments.find((p) => p.key === instrument);
  const tracks = session?.tracks ?? [];
  const groups = tracks.filter((t) => t.kind === "group");
  const inputs = (session?.inputs ?? []).filter((i) => (kind === "instrument" ? i.type === "midi" : i.type === "audio"));
  // Audio tracks start on the first mono input (a mic or guitar sits on one channel; the stereo pair would record
  // it on the left only), as the host does when it arms a track without an input.
  const defaultInput = (kind === "audio" ? inputs.find((device) => device.channels?.length === 1) : undefined)?.id ?? inputs[0]?.id ?? "";
  const selectedInput = inputs.some((device) => device.id === input) ? input : "";
  const selectedIndex = tracks.findIndex((t) => t.id === selectedTrackId);
  const defaultName = `${DEFAULT_NAMES[kind]} ${tracks.filter((t) => t.kind === kind).length + 1}`;
  const autoName = (kind === "instrument" && choice?.name) || defaultName;
  const palette = trackColors();
  const autoColor = palette[tracks.length % palette.length];
  const recordable = kind === "instrument" || kind === "audio";

  useEffect(() => { setInput(defaultInput); }, [kind, defaultInput]);
  useEffect(() => { nameRef.current?.focus(); }, [kind]);

  const create = async (instrumentKey = instrument) => {
    if (busy) return;
    if (recordable && input && !selectedInput) {
      useStore.getState().toast("所选输入已断开，请重新选择", "error");
      return;
    }
    setBusy(true);
    try {
      try { localStorage.setItem(STORAGE, JSON.stringify({ instrument: instrumentKey, openEditor, arm })); } catch { /* ignore */ }
      const selectedInstrument = kind === "instrument" ? instruments.find((p) => p.key === instrumentKey) : undefined;
      const isolationMode = selectedInstrument && !selectedInstrument.builtin
        && (selectedInstrument.isolationSuggested || selectedInstrument.mainProcessReason)
        ? await choosePluginIsolation(selectedInstrument) : undefined;
      if (isolationMode === null) return;
      const base = name.trim() || selectedInstrument?.name || defaultName;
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
      if (selectedInstrument) {
        for (let i = 0; i < created.length; i++) {
          const { builtin, id } = selectedInstrument;
          if (i === 0 && openEditor) await addPlugin(selectedInstrument, created[0], undefined, isolationMode);
          else await cmd(builtin ? "plugin.builtin" : "plugin.load", { trackId: created[i],
            ...(builtin ? { type: builtin } : { pluginId: id }), ...(isolationMode ? { isolationMode } : {}) });
        }
      }
      if (output !== "master" && kind !== "return") await cmd("routing.output_set", { trackIds: created, outputId: output });
      if (recordable) for (const id of created) {
        if (selectedInput && !await cmd<boolean>("track.input", { trackId: id, inputId: selectedInput })) continue;
        if (arm) await cmd("track.arm", { trackId: id, enabled: true });
      }
      useStore.getState().selectTrack(created[0]);
      close();
      if (kind === "instrument" && hasChords && arrangeAfter && created.length === 1) openArrange(created[0]);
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
                  <PluginGrouping />
                  <div className="addtrack-search"><I.Search size={12} />
                    <input className="input" placeholder="搜索音源" value={query} onChange={(e) => setQuery(e.target.value)} /></div>
                </div>
                <div className="addtrack-list" role="listbox" aria-label="音源">
                  {instrumentGroups.map(({ label, plugins }) => (
                    <div key={label} role="group" aria-label={label}>
                      <div className="addtrack-group">{label}</div>
                      {plugins.map((p) => (
                        <button key={p.key} role="option" aria-selected={instrument === p.key}
                          className={"addtrack-item" + (instrument === p.key ? " on" : "")}
                          onClick={() => setInstrument(p.key)} onDoubleClick={() => void create(p.key)}>
                          <I.Note size={13} /><span className="n">{p.name}</span>
                          <span className="m">{grouping === "manufacturer" ? p.category : p.manufacturer}</span>
                        </button>
                      ))}
                    </div>
                  ))}
                  <div className="addtrack-group">其他</div>
                  <button role="option" aria-selected={instrument === NONE} className={"addtrack-item" + (instrument === NONE ? " on" : "")} onClick={() => setInstrument(NONE)}>
                    <I.X size={13} /><span className="n">不加音源</span><span className="m">稍后从浏览器拖入</span>
                  </button>
                  {!plugins.some((p) => p.instrument) && (
                    <div className="addtrack-empty">还没扫描到第三方音源。<button className="btn small" onClick={scanFolder}><I.Scan size={12} />扫描 VST2 / VST3 目录</button></div>
                  )}
                </div>
                <label className="addtrack-check">
                  <input type="checkbox" checked={openEditor} disabled={!choice || !!choice.builtin} onChange={(e) => setOpenEditor(e.target.checked)} />
                  添加后打开插件界面（在插件里选音色）
                </label>
                {hasChords && <label className="addtrack-check" title="工程里已有和弦（和弦轨或和弦 MIDI）：建好后一键生成贝斯、键盘、琶音、Pad 或 Pluck">
                  <input type="checkbox" checked={arrangeAfter} onChange={(e) => setArrangeAfter(e.target.checked)} />
                  建好后按和弦配 MIDI（贝斯根音、键盘、琶音、Pad…）
                </label>}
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
                  <Select className="input" value={selectedInput} onChange={(e) => setInput(e.target.value)}>
                    <option value="">{inputs.length ? "无" : kind === "instrument" ? "未检测到 MIDI 键盘" : "未检测到音频输入"}</option>
                    {inputs.map((i) => <option key={i.id} value={i.id} title={i.name}>{inputLabel(i)}</option>)}
                  </Select>
                </label>
              )}
              {kind !== "return" && (
                <label>输出
                  <Select className="input" value={output} onChange={(e) => setOutput(e.target.value)}>
                    <option value="master">主输出</option>
                    {groups.map((g) => <option key={g.id} value={g.id}>分组：{g.name}</option>)}
                  </Select>
                </label>
              )}
              <label>插入位置
                <Select className="input" value={placeAfterSelection ? "after" : "end"} onChange={(e) => setPlaceAfterSelection(e.target.value === "after")}>
                  {selectedIndex >= 0 && <option value="after">所选轨道「{tracks[selectedIndex].name}」下方</option>}
                  <option value="end">末尾</option>
                </Select>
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
