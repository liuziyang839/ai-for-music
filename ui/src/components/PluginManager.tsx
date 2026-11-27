// Plugin manager (Cubase Plug-in Manager / Logic Plug-in Manager / FL plugin manager):
// hide plugins from the browser, block ones that crash, re-scan blocked ones.
import { useEffect, useMemo, useState } from "react";
import { create } from "zustand";
import type { Job, ManagedPlugin, PluginManagerState } from "../bridge/types";
import { backend, cmd, useStore } from "../store";

const usePluginManager = create<{ open: boolean; filter?: Filter }>(() => ({ open: false }));
export const openPluginManager = (filter?: Filter) => usePluginManager.setState({ open: true, filter });

type Filter = "all" | "problems" | "hidden" | "blocked";
const FILTERS: [Filter, string][] = [["all", "全部"], ["problems", "有问题"], ["hidden", "已隐藏"], ["blocked", "黑名单"]];
const STATES: [PluginManagerState, string, string][] = [
  ["ok", "启用", "正常显示和载入"],
  ["hidden", "隐藏", "不在插件浏览器里显示；已经用在工程里的照常载入"],
  ["blocked", "拉黑", "禁止载入；工程里的这个插件显示为占位，设置数据保留"],
];

const problem = (p: ManagedPlugin) => p.state === "blocked" || p.suggestBlock || p.crashCount > 0 || !!p.scanError;
function reasonText(p: ManagedPlugin) {
  if (p.reason === "scan_failed") return "扫描失败" + (p.scanError ? `：${p.scanError}` : "");
  if (p.reason === "crashed" || p.crashCount > 0) {
    const when = p.lastCrashAt ? `，最近一次 ${new Date(p.lastCrashAt).toLocaleString("zh-CN", { hour12: false })}` : "";
    return `运行中崩溃 ${p.crashCount} 次${when}`;
  }
  if (p.reason === "user") return p.state === "hidden" ? "手动隐藏" : p.state === "blocked" ? "手动拉黑" : "";
  return "";
}

export function PluginManager() {
  const { open, filter: initial } = usePluginManager();
  const [list, setList] = useState<ManagedPlugin[] | null>(null);
  const [filter, setFilter] = useState<Filter>("all");
  const [q, setQ] = useState("");
  const [busy, setBusy] = useState<string | null>(null);
  const load = async () => {
    const r = await backend.request<ManagedPlugin[]>("plugins.manager_list", {});
    // Sorted once per load so a row never jumps away from the pointer after a click.
    if (r.ok && Array.isArray(r.result)) setList([...r.result].sort((a, b) => Number(problem(b)) - Number(problem(a)) || a.name.localeCompare(b.name)));
    else setList([]);
  };
  useEffect(() => {
    if (!open) return;
    setFilter(initial ?? "all");
    setQ("");
    void load();
    const esc = (e: KeyboardEvent) => { if (e.key === "Escape") { e.stopImmediatePropagation(); usePluginManager.setState({ open: false }); } };
    window.addEventListener("keydown", esc, true);
    return () => window.removeEventListener("keydown", esc, true);
  }, [open]);
  const counts = useMemo(() => {
    const l = list ?? [];
    return { all: l.length, problems: l.filter(problem).length, hidden: l.filter((p) => p.state === "hidden").length, blocked: l.filter((p) => p.state === "blocked").length };
  }, [list]);
  const shown = useMemo(() => {
    const needle = q.trim().toLowerCase();
    return (list ?? []).filter((p) => filter === "all" ? true : filter === "problems" ? problem(p) : p.state === filter)
      .filter((p) => !needle || `${p.name} ${p.manufacturer} ${p.format}`.toLowerCase().includes(needle));
  }, [list, filter, q]);
  if (!open) return null;
  const close = () => usePluginManager.setState({ open: false });
  const setState = async (p: ManagedPlugin, state: PluginManagerState) => {
    if (p.state === state || busy) return;
    setBusy(p.key);
    const next = await cmd<ManagedPlugin>("plugins.set_state", { key: p.key, state });
    setBusy(null);
    if (next) setList((l) => l?.map((x) => x.key === p.key ? next : x) ?? l);
  };
  const rescan = async (p: ManagedPlugin) => {
    if (busy) return;
    setBusy(p.key);
    const started = await cmd<{ jobId: string }>("plugins.rescan", { key: p.key });
    if (started?.jobId) {
      for (let i = 0; i < 600; i++) {
        await new Promise((r) => setTimeout(r, 500));
        const j = await backend.request<Job & { result?: { ok?: boolean } }>("jobs.get", { jobId: started.jobId });
        if (!j.ok || !j.result || !j.result.running) {
          const ok = !!j.result?.result?.ok;
          useStore.getState().toast(ok ? `「${p.name}」重新扫描成功，已恢复启用` : `「${p.name}」重新扫描仍然失败，保持在黑名单里`);
          break;
        }
      }
    }
    setBusy(null);
    await load();
  };
  return <div className="modal-back" onPointerDown={close}>
    <div className="modal plugin-mgr" role="dialog" aria-modal="true" aria-label="插件管理" onPointerDown={(e) => e.stopPropagation()}>
      <div className="phead"><span className="title">插件管理</span>
        <span className="plugin-mgr-sum">{counts.all} 个插件{counts.blocked ? ` · ${counts.blocked} 个在黑名单` : ""}</span>
        <button className="btn flat icon small" aria-label="关闭" onClick={close}>×</button></div>
      <div className="plugin-mgr-bar">
        <div className="hub-seg plugin-mgr-seg" role="tablist" aria-label="筛选">
          {FILTERS.map(([id, label]) => <button key={id} type="button" role="tab" aria-selected={filter === id} className={filter === id ? "on" : ""}
            onClick={() => setFilter(id)}>{label}{counts[id] ? <span className="n">{counts[id]}</span> : null}</button>)}
        </div>
        <input className="input plugin-mgr-search" type="search" placeholder="搜索插件或厂商" value={q} onChange={(e) => setQ(e.target.value)} aria-label="搜索插件" />
      </div>
      <div className="plugin-mgr-list" role="list">
        {!list ? <p className="plugin-mgr-empty">正在读取…</p>
          : !shown.length ? <p className="plugin-mgr-empty">{filter === "problems" ? "没有出过问题的插件" : filter === "blocked" ? "黑名单是空的" : filter === "hidden" ? "没有隐藏的插件" : "没有找到插件"}</p>
          : shown.map((p) => <div key={p.key} role="listitem" className={"plugin-mgr-row " + p.state + (p.suggestBlock && p.state !== "blocked" ? " suggest" : "")}>
            <div className="plugin-mgr-name" title={p.path}>
              <b>{p.name}</b>
              <small>{[p.manufacturer, p.format].filter(Boolean).join(" · ")}</small>
              {reasonText(p) && <span className="plugin-mgr-reason">{reasonText(p)}</span>}
              {p.suggestBlock && p.state !== "blocked" && <span className="plugin-mgr-suggest">崩溃次数较多，建议拉黑</span>}
            </div>
            <div className="plugin-mgr-actions">
              {(p.state === "blocked" || p.reason === "scan_failed") && <button type="button" className="btn small" disabled={!!busy}
                title="重新扫描这个插件，成功后自动恢复启用" onClick={() => void rescan(p)}>{busy === p.key ? "扫描中…" : "重新扫描"}</button>}
              <div className="plugin-mgr-state" role="radiogroup" aria-label={`${p.name} 的状态`}>
                {STATES.map(([id, label, tip]) => <button key={id} type="button" role="radio" aria-checked={p.state === id} title={tip}
                  disabled={!!busy} className={(p.state === id ? "on " : "") + id} onClick={() => void setState(p, id)}>{label}</button>)}
              </div>
            </div>
          </div>)}
      </div>
      <div className="plugin-mgr-foot">隐藏和拉黑对所有工程生效。扫描时崩溃或超时的插件会自动进黑名单；运行中反复崩溃的只提示，由你决定。</div>
    </div>
  </div>;
}
