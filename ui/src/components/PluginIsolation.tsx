import { useEffect, useState } from "react";
import { create } from "zustand";
import type { IsolationGroup, IsolationGrouping, Plugin } from "../bridge/types";
import type { PluginChoice } from "../plugins";
import { backend, cmd, useStore } from "../store";
import type { MenuItem } from "./Menu";

export function pluginFaultLabel(plugin: Plugin) {
  if (plugin.isolation?.mode !== "per_instance") return "";
  if (!plugin.ready && plugin.error) return "载入失败";
  return plugin.isolation?.status === "crashed" ? "已崩溃"
    : plugin.isolation?.status === "unresponsive" ? "无响应" : "";
}

/** The five ways a plugin can run, like Bitwig's sandbox modes. "in_process" is the host itself. */
export type RunMode = "in_process" | IsolationGrouping;
export const RUN_MODES: { id: RunMode; label: string; short: string; tip: string }[] = [
  { id: "in_process", label: "主进程", short: "主进程", tip: "和宿主在同一个进程：开销最小，但插件崩溃会带走整个程序" },
  { id: "manufacturer", label: "独立进程 · 同厂家共用", short: "同厂家", tip: "同一厂家的插件共用一个进程：内存和稳定性比较均衡，一个崩溃只影响同厂家的插件" },
  { id: "track", label: "独立进程 · 同轨共用", short: "同轨", tip: "一条轨上的插件共用一个进程，整条效果链一次往返处理完：长效果链延迟和开销最低" },
  { id: "instance", label: "独立进程 · 单独一个", short: "单独", tip: "每个插件一个进程：最安全，但内存占用最高，插件很多时可能碰到系统上限" },
  { id: "shared", label: "独立进程 · 全部共用", short: "全部共用", tip: "所有隔离的插件共用一个进程：只防止插件拖垮宿主，彼此之间不隔离" },
];
export const runModeOf = (plugin: Plugin): RunMode =>
  plugin.isolation?.mode === "per_instance" ? plugin.isolation.grouping ?? "instance" : "in_process";
const runModeParams = (mode: RunMode) => mode === "in_process" ? { mode: "in_process" } : { mode: "per_instance", grouping: mode };

export function isolationMenuItems(plugin: Plugin): MenuItem[] {
  if (plugin.builtin || plugin.branches) return [];
  const session = useStore.getState().session;
  const busy = !!session?.playing || !!session?.recording || plugin.isolation?.status === "loading";
  const current = runModeOf(plugin);
  const conversion: MenuItem[] = plugin.name.toLowerCase().includes("ildaeil") ? [{
    label: "转为原生 VST2",
    disabled: !!session?.playing || !!session?.recording,
    action: () => { void cmd("plugin.convert_to_vst2", { instanceId: plugin.id }); },
  }] : [];
  return [{ sep: true }, ...conversion, { header: busy && plugin.isolation?.status !== "loading" ? "运行方式（先停止播放再切换）" : "运行方式" },
    ...RUN_MODES.map((m): MenuItem => ({
      label: m.label, tip: m.tip, checked: current === m.id, disabled: busy || current === m.id,
      action: () => { void cmd("plugin.isolation.set", { instanceId: plugin.id, ...runModeParams(m.id) }); },
    })),
    { label: "查看插件进程…", action: () => openPluginProcesses() }];
}

// ---------------------------------------------------------------- process view

const useProcesses = create<{ open: boolean }>(() => ({ open: false }));
export const openPluginProcesses = () => useProcesses.setState({ open: true });

const GROUPING_LABEL: Record<IsolationGrouping, string> = { instance: "单独", manufacturer: "同厂家", track: "同轨", shared: "全部共用" };
const mb = (bytes?: number | null) => bytes == null ? "—" : bytes >= 1 << 30 ? `${(bytes / (1 << 30)).toFixed(2)} GB` : `${Math.round(bytes / (1 << 20))} MB`;
const us = (v?: number) => v == null ? "—" : v >= 1000 ? `${(v / 1000).toFixed(2)} ms` : `${Math.round(v)} µs`;

/** Every isolated process: which plugins share it, memory, round-trip time and timeouts (polled while open). */
export function PluginProcesses() {
  const open = useProcesses((s) => s.open);
  const tracks = useStore((s) => s.session?.tracks);
  const [groups, setGroups] = useState<IsolationGroup[] | null>(null);
  const [error, setError] = useState("");
  useEffect(() => {
    if (!open) return;
    let live = true;
    const poll = async () => {
      const r = await backend.request<{ groups?: IsolationGroup[] }>("plugin.isolation.status", {});
      if (!live) return;
      if (r.ok) { setGroups(r.result?.groups ?? []); setError(""); } else setError(r.error ?? "无法读取插件进程");
    };
    void poll();
    const timer = window.setInterval(poll, 1000);
    const esc = (e: KeyboardEvent) => { if (e.key === "Escape") { e.stopImmediatePropagation(); useProcesses.setState({ open: false }); } };
    window.addEventListener("keydown", esc, true);
    return () => { live = false; clearInterval(timer); window.removeEventListener("keydown", esc, true); };
  }, [open]);
  if (!open) return null;
  const close = () => useProcesses.setState({ open: false });
  const trackName = (key: string) => tracks?.find((t) => t.id === key)?.name;
  const title = (g: IsolationGroup) => g.grouping === "manufacturer" ? g.key || "未知厂家"
    : g.grouping === "track" ? trackName(g.key) ?? "轨道" : g.grouping === "shared" ? "共用进程" : g.instances[0]?.name ?? "插件";
  const total = (groups ?? []).reduce((sum, g) => sum + (g.commitBytes ?? 0), 0);
  return <div className="modal-back" onPointerDown={close}>
    <div className="modal plugin-procs" role="dialog" aria-modal="true" aria-label="插件进程" onPointerDown={(e) => e.stopPropagation()}>
      <div className="phead"><span className="title">插件进程</span>
        {groups && groups.length > 0 && <span className="plugin-procs-sum">{groups.length} 个进程 · 共 {mb(total)}</span>}
        <button className="btn flat icon small" aria-label="关闭" onClick={close}>×</button></div>
      <div className="plugin-procs-body">
        {error ? <p className="plugin-procs-empty">{error}</p>
          : groups === null ? <p className="plugin-procs-empty">正在读取…</p>
          : !groups.length ? <p className="plugin-procs-empty">现在没有插件在独立进程运行。在插件菜单的"运行方式"里可以把插件放到独立进程。</p>
          : groups.map((g) => {
            const faulty = g.instances.some((i) => i.status === "crashed" || i.status === "unresponsive");
            return <section key={g.id} className={"plugin-proc" + (faulty ? " faulty" : "")}>
              <header>
                <span className="plugin-proc-kind">{GROUPING_LABEL[g.grouping]}</span>
                <strong>{title(g)}</strong>
                <span className="plugin-proc-pid">{g.pid ? `PID ${g.pid}` : "未运行"}</span>
              </header>
              <dl>
                <div><dt>内存</dt><dd>{mb(g.commitBytes ?? g.workingSetBytes)}</dd></div>
                <div><dt>往返</dt><dd>{us(g.averageRoundTripUs)}<em> · 最长 {us(g.maxRoundTripUs)}</em></dd></div>
                <div><dt>超时</dt><dd className={g.timeouts ? "warn" : ""}>{g.timeouts ?? 0} 次</dd></div>
              </dl>
              <ul>{g.instances.map((i) => <li key={i.instanceId} className={i.status}>
                <i />{i.name}{i.status !== "running" && <span>{i.status === "crashed" ? "已崩溃" : i.status === "unresponsive" ? "无响应" : "载入中"}</span>}
              </li>)}</ul>
            </section>;
          })}
      </div>
      <p className="settings-hint plugin-procs-foot">同一个进程里的插件，崩溃时会一起停下，重新载入后一起恢复；其他进程和主进程不受影响。</p>
    </div>
  </div>;
}

// Used beside editor buttons; never nests an interactive control inside a button.
export function PluginFault({ plugin, compact = false }: { plugin: Plugin; compact?: boolean }) {
  const [busy, setBusy] = useState(false);
  const fault = pluginFaultLabel(plugin);
  if (!fault) return null;
  const name = plugin.isolation?.name || plugin.name;
  const identity = `${name}${plugin.isolation?.version ? ` · ${plugin.isolation.version}` : ""}`;
  const reasons: Record<string, string> = {
    process_exited: "插件进程已退出",
    deadline_exceeded: "插件处理超过截止时间",
    native_state_rejected: "插件拒绝恢复已保存的状态",
    recovery_failed: "插件恢复失败",
  };
  const reason = plugin.error || reasons[plugin.isolation?.reason || ""] || plugin.isolation?.reason || "";
  const advice = "建议保持在主进程运行，可在插件菜单切换。";
  return <div className={"plugin-fault" + (compact ? " compact" : "")} role="status" title={`${identity} · ${fault}${reason ? ` · ${reason}` : ""} · ${advice}`}
    onPointerDown={(event) => event.stopPropagation()} onClick={(event) => event.stopPropagation()}>
    <div className="plugin-fault-copy"><span className="plugin-fault-name">{identity}</span><strong>{fault}</strong>
      {!compact && reason && <span>{reason}</span>}
      <span>{compact ? "建议主进程" : advice}</span>
    </div>
    <button className="btn small plugin-reload" disabled={busy} aria-label={`重新载入 ${identity}`}
      onClick={async () => { setBusy(true); try { await cmd("plugin.isolation.reload", { instanceId: plugin.id }); } finally { setBusy(false); } }}>
      {busy ? "载入中…" : "重新载入"}
    </button>
  </div>;
}

type Choice = "in_process" | "per_instance" | null;
const useSuggestion = create<{ plugin: PluginChoice | null; resolve?: (mode: Choice) => void }>(() => ({ plugin: null }));

export function choosePluginIsolation(plugin: PluginChoice): Promise<Choice> {
  useSuggestion.getState().resolve?.(null);
  return new Promise((resolve) => useSuggestion.setState({ plugin, resolve }));
}

export function PluginIsolationSuggestion() {
  const { plugin, resolve } = useSuggestion();
  const [isolated, setIsolated] = useState(false);
  useEffect(() => { setIsolated(plugin?.defaultIsolationMode === "per_instance" && !plugin.mainProcessReason); }, [plugin]);
  if (!plugin) return null;
  const finish = (mode: Choice) => { useSuggestion.setState({ plugin: null, resolve: undefined }); resolve?.(mode); };
  return <div className="modal-back" onKeyDown={(event) => { event.stopPropagation(); if (event.key === "Escape") finish(null); }}>
    <div className="modal isolation-suggestion" role="dialog" aria-modal="true" aria-label="插件载入建议">
      <h3>插件载入建议</h3>
      <p>{plugin.name}{plugin.version ? ` · ${plugin.version}` : ""}
        {plugin.mainProcessReason ? " 建议保持在主进程运行。" : " 之前发生过崩溃。可以尝试在独立进程运行。"}</p>
      {plugin.mainProcessReason && <p>{plugin.mainProcessReason}</p>}
      <label className="addtrack-check"><input type="checkbox" checked={isolated} onChange={(event) => setIsolated(event.target.checked)} />在独立进程运行</label>
      <div className="row"><button className="btn" onClick={() => finish(null)}>取消</button>
        <button className="btn" autoFocus onClick={() => finish(isolated ? "per_instance" : "in_process")}>载入插件</button></div>
    </div>
  </div>;
}
