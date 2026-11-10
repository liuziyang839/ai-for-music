import { useEffect, useState } from "react";
import { backend, cmd } from "../store";
type State = {pending: boolean; enabled: boolean; intervalSeconds: number; error: string};
export function Recovery({settings = false}: {settings?: boolean}) {
  const [state, setState] = useState<State | null>(null);
  const [error, setError] = useState("");
  const [busy, setBusy] = useState(false);
  useEffect(() => {
    let active = true;
    const load = async () => { const r = await backend.request<State>("recovery.status"); if (active && r.ok && r.result) setState(r.result); };
    void load(); const timer = setInterval(load, 1000);
    return () => { active = false; clearInterval(timer); };
  }, []);
  if (!state) return null;
  const update = async (params: Record<string, unknown>) => {
    const r = await backend.request<State>("autosave.set", params);
    if (r.ok && r.result) { setState(r.result); setError(""); } else setError(r.error ?? "无法保存设置");
  };
  if (settings) return <div><div className="label">自动保存与恢复</div>
    <label className="addtrack-check"><input type="checkbox" checked={state.enabled} onChange={e => void update({enabled: e.target.checked})}/>启用自动保存</label>
    <label>间隔（秒） <input type="number" min={1} max={3600} value={state.intervalSeconds} onChange={e => { const v = Number(e.target.value); if (v >= 1 && v <= 3600) void update({intervalSeconds: v}); }}/></label>
    <p>默认每 120 秒将未保存的修改写入工程的 .autosave 目录。</p>{(error || state.error) && <p role="alert">{error || state.error}</p>}</div>;
  if (!state.pending) return null;
  const choose = async (version: string) => { setBusy(true); if (await cmd("recovery.choose", {version})) setState({...state, pending: false}); setBusy(false); };
  return <div className="modal-back"><div className="modal" role="dialog" aria-modal="true" aria-label="恢复未保存的工程" style={{padding: 24, width: 520}}>
    <h3>发现较新的自动保存</h3><p>上次工程未正常关闭。请选择要打开的版本；两份数据会保留到你保存工程或正常关闭。</p>
    <button className="btn" disabled={busy} onClick={() => void choose("autosave")}>恢复自动保存</button>
    <button className="btn" disabled={busy} onClick={() => void choose("saved")}>打开上次保存的版本</button></div></div>;
}
