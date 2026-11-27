import { useEffect, useState } from "react";
import { backend, cmd } from "../store";
import { openPluginProcesses, RUN_MODES } from "./PluginIsolation";
import { openPluginManager } from "./PluginManager";
import { Select } from "./Select";

type DefaultGrouping = "format_default" | "in_process" | "instance" | "manufacturer" | "track" | "shared";

export function PluginScanSettings() {
  const [showAllFormats, setShowAllFormats] = useState(false);
  const [paths, setPaths] = useState<string[]>([]);
  const [grouping, setGrouping] = useState<DefaultGrouping | null>(null);
  useEffect(() => { void backend.request<{ paths: string[]; showAllFormats: boolean; defaultIsolationGrouping?: DefaultGrouping }>("plugins.settings").then((r) => {
    if (r.ok && r.result) { setPaths(r.result.paths); setShowAllFormats(r.result.showAllFormats); setGrouping(r.result.defaultIsolationGrouping ?? null); }
  }); }, []);
  const save = async (next: string[]) => {
    const saved = await cmd<{ paths: string[] }>("plugins.settings_set", { paths: next });
    if (saved) setPaths(saved.paths);
  };
  return <div>
    <label><input type="checkbox" checked={showAllFormats} onChange={async (e) => {
      const value = e.target.checked;
      const saved = await cmd<{ showAllFormats: boolean }>("plugins.settings_set", { showAllFormats: value });
      if (saved) setShowAllFormats(saved.showAllFormats);
    }} />显示全部格式</label>
    <div className="label">插件扫描路径</div>
    {paths.map((path, i) => <div className="row" key={path}>
      <span style={{ flex: 1, overflowWrap: "anywhere" }}>{path}</span>
      <button className="btn small" onClick={() => void save(paths.filter((_, n) => n !== i))}>移除</button>
    </div>)}
    <button className="btn small" onClick={async () => {
      const path = await backend.dialog("choose_plugin_folder", "添加插件扫描路径");
      if (path && !paths.includes(path)) await save([...paths, path]);
    }}>添加文件夹…</button>
    <div className="settings-hint">支持 64 位 VST2 和 VST3。32 位插件不受支持。</div>
    <div className="row"><button className="btn small" onClick={() => openPluginManager()}>插件管理（隐藏 / 黑名单）…</button></div>
    {grouping !== null && <div className="plugin-default-mode">
      <div className="label">新插件默认运行方式</div>
      <div className="row">
        <Select className="input" aria-label="新插件默认运行方式" value={grouping} onChange={async (e) => {
          const value = e.target.value as DefaultGrouping;
          const saved = await cmd<{ defaultIsolationGrouping: DefaultGrouping }>("plugins.settings_set", { defaultIsolationGrouping: value });
          if (saved) setGrouping(saved.defaultIsolationGrouping);
        }}>
          <option value="format_default">按格式（VST3 主进程，VST2 独立进程）</option>
          {RUN_MODES.map((m) => <option key={m.id} value={m.id} title={m.tip}>{m.label}</option>)}
        </Select>
        <button className="btn small" onClick={openPluginProcesses}>查看插件进程…</button>
      </div>
      <div className="settings-hint">{RUN_MODES.find((m) => m.id === grouping)?.tip ?? "沿用以往的行为。"} 只影响之后新载入的插件，已有插件在各自的菜单里切换。</div>
    </div>}
  </div>;
}
