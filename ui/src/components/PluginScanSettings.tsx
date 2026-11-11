import { useEffect, useState } from "react";
import { backend, cmd } from "../store";

export function PluginScanSettings() {
  const [showAllFormats, setShowAllFormats] = useState(false);
  const [paths, setPaths] = useState<string[]>([]);
  useEffect(() => { void backend.request<{ paths: string[]; showAllFormats: boolean }>("plugins.settings").then((r) => {
    if (r.ok && r.result) { setPaths(r.result.paths); setShowAllFormats(r.result.showAllFormats); }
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
    }} />??????</label>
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
  </div>;
}
