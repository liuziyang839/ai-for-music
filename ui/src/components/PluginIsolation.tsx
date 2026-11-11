import { useEffect, useState } from "react";
import { create } from "zustand";
import type { Plugin } from "../bridge/types";
import type { PluginChoice } from "../plugins";
import { cmd, useStore } from "../store";
import type { MenuItem } from "./Menu";

export function pluginFaultLabel(plugin: Plugin) {
  if (plugin.isolation?.mode !== "per_instance") return "";
  if (!plugin.ready && plugin.error) return "载入失败";
  return plugin.isolation?.status === "crashed" ? "已崩溃"
    : plugin.isolation?.status === "unresponsive" ? "无响应" : "";
}

export function isolationMenuItems(plugin: Plugin): MenuItem[] {
  if (plugin.builtin || plugin.branches) return [];
  const session = useStore.getState().session;
  const isolated = plugin.isolation?.mode === "per_instance";
  const conversion: MenuItem[] = plugin.name.toLowerCase().includes("ildaeil") ? [{
    label: "转为原生 VST2",
    disabled: !!session?.playing || !!session?.recording,
    action: () => { void cmd("plugin.convert_to_vst2", { instanceId: plugin.id }); },
  }] : [];
  return [{ sep: true }, ...conversion, {
    label: `${isolated ? "✓ " : ""}在独立进程运行`,
    disabled: !!session?.playing || !!session?.recording || plugin.isolation?.status === "loading",
    action: () => { void cmd("plugin.isolation.set", { instanceId: plugin.id, mode: isolated ? "in_process" : "per_instance" }); },
  }];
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
