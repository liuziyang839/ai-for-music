// Keyboard shortcut editor (Logic's Key Commands / Cubase's Key Commands, simplified):
// search, click a key to record a new one, conflicts are shown and can be swapped, reset, import/export.
import { useEffect, useMemo, useRef, useState } from "react";
import { create } from "zustand";
import { chordOf, COMMANDS, conflicts, effectiveKey, exportBindings, loadBindings, parseBindings, saveBindings, type Bindings, type Command } from "../lib/keymap";
import { useStore } from "../store";
import * as I from "./Icons";
import "./shortcuts.css";

const useShortcutsDialog = create<{ open: boolean }>(() => ({ open: false }));
export const openShortcuts = () => { useStore.getState().set({ showHelp: false, showSettings: false }); useShortcutsDialog.setState({ open: true }); };

export function ShortcutsDialog() {
  const open = useShortcutsDialog((s) => s.open);
  if (!open) return null;
  return <Editor />;
}

function Editor() {
  const [bindings, setBindings] = useState<Bindings>(() => ({ ...loadBindings() }));
  const [query, setQuery] = useState("");
  const [recording, setRecording] = useState<string | null>(null);
  const [pending, setPending] = useState<{ id: string; chord: string; clash: Command[] } | null>(null);
  const file = useRef<HTMLInputElement>(null);
  const close = () => useShortcutsDialog.setState({ open: false });
  const commit = (next: Bindings) => { setBindings(next); saveBindings(next); };

  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      e.stopImmediatePropagation();
      if (!recording) {
        if (e.key === "Escape" && !pending) { e.preventDefault(); close(); }
        return;
      }
      e.preventDefault();
      if (e.key === "Escape") { setRecording(null); return; }
      if (e.key === "Backspace" && !e.ctrlKey && !e.shiftKey && !e.altKey) { commit({ ...bindings, [recording]: "" }); setRecording(null); return; }
      const chord = chordOf(e);
      if (!chord) return;
      const clash = conflicts(recording, chord, bindings);
      setRecording(null);
      if (clash.length) setPending({ id: recording, chord, clash });
      else commit({ ...bindings, [recording]: chord });
    };
    window.addEventListener("keydown", onKey, true);
    return () => window.removeEventListener("keydown", onKey, true);
  });

  const groups = useMemo(() => {
    const q = query.trim().toLowerCase();
    const m = new Map<string, Command[]>();
    for (const c of COMMANDS) {
      if (q && !(c.label.toLowerCase().includes(q) || effectiveKey(c, bindings).toLowerCase().includes(q) || c.group.includes(q))) continue;
      m.set(c.group, [...(m.get(c.group) ?? []), c]);
    }
    return [...m.entries()];
  }, [query, bindings]);
  const changed = Object.keys(bindings).length;
  const download = () => {
    const blob = new Blob([exportBindings(bindings)], { type: "application/json" });
    const url = URL.createObjectURL(blob);
    const a = document.createElement("a"); a.href = url; a.download = "AI-for-Music-快捷键.json"; a.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  };
  const upload = async (f: File) => {
    try { const next = parseBindings(await f.text()); commit(next); useStore.getState().toast(`已导入 ${Object.keys(next).length} 个自定义快捷键`); }
    catch (err) { useStore.getState().toast(err instanceof Error ? err.message : "无法读取快捷键文件", "error"); }
  };

  return <div className="modal-back" onPointerDown={(e) => { if (e.target === e.currentTarget && !recording) close(); }}>
    <div className="modal keys-modal" role="dialog" aria-modal="true" aria-label="自定义快捷键">
      <header className="keys-head">
        <span className="keys-icon"><I.Keyboard size={16} /></span>
        <div><h3>快捷键</h3><small>点按键列，再按下新的组合键；Backspace 清除，Esc 取消</small></div>
        <span style={{ flex: 1 }} />
        <button type="button" className="hub-close" title="关闭 (Esc)" onClick={close}><I.X size={12} /></button>
      </header>
      <div className="keys-tools">
        <div className="keys-search"><I.Search size={13} /><input placeholder="搜索命令或按键" value={query} onChange={(e) => setQuery(e.target.value)} /></div>
        <span className="keys-count">{changed ? `已改 ${changed} 个` : "全部为默认"}</span>
      </div>
      <div className="keys-body">
        {groups.map(([group, list]) => <section key={group}>
          <div className="keys-group">{group}</div>
          <div className="keys-list">
            {list.map((c) => {
              const k = effectiveKey(c, bindings);
              const custom = bindings[c.id] !== undefined;
              return <div key={c.id} className={"keys-row" + (custom ? " custom" : "")}>
                <span className="keys-label">{c.label}{custom && <em title={`默认：${c.key}`}>已修改</em>}</span>
                <button type="button" className={"keys-chord" + (recording === c.id ? " rec" : "") + (k ? "" : " none")} onClick={() => setRecording(recording === c.id ? null : c.id)}>
                  {recording === c.id ? "按下新的快捷键…" : k ? k.split("+").map((p, i) => <kbd key={i}>{p}</kbd>) : "无"}
                </button>
                <button type="button" className="keys-reset" title={`恢复默认（${c.key}）`} disabled={!custom}
                  onClick={() => { const { [c.id]: _x, ...rest } = bindings; commit(rest); }}><I.Undo size={12} /></button>
              </div>;
            })}
          </div>
        </section>)}
        {!groups.length && <div className="keys-empty">没有找到“{query}”</div>}
      </div>
      <footer className="keys-foot">
        <button type="button" className="hub-pill ghost" onClick={download}><I.Export size={12} />导出…</button>
        <button type="button" className="hub-pill ghost" onClick={() => file.current?.click()}>导入…</button>
        <input ref={file} type="file" accept=".json,application/json" hidden onChange={(e) => { const f = e.target.files?.[0]; if (f) void upload(f); e.target.value = ""; }} />
        <span style={{ flex: 1 }} />
        <button type="button" className="hub-pill" disabled={!changed} onClick={() => commit({})}>全部恢复默认</button>
        <button type="button" className="hub-pill primary wide" onClick={close}>完成</button>
      </footer>
      {pending && <div className="keys-clash" role="alertdialog" aria-label="快捷键冲突">
        <div className="keys-clash-box">
          <b>“{pending.chord}”已被「{pending.clash.map((c) => c.label).join("、")}」使用</b>
          <span>改成给「{COMMANDS.find((c) => c.id === pending.id)?.label}」用，原来的命令会变成没有快捷键。</span>
          <div>
            <button type="button" className="hub-pill" onClick={() => setPending(null)}>取消</button>
            <button type="button" className="hub-pill primary" onClick={() => {
              const next = { ...bindings, [pending.id]: pending.chord };
              for (const c of pending.clash) next[c.id] = "";
              commit(next); setPending(null);
            }}>改用这个</button>
          </div>
        </div>
      </div>}
    </div>
  </div>;
}
