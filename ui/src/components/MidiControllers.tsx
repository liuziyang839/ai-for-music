import { useEffect, useState } from "react";
import { backend, cmd, useStore } from "../store";
import { Select } from "./Select";

export interface Controller {
  id: string; name: string; input: string; output: string; enabled: boolean; extender: boolean;
  inputConnected?: boolean; outputConnected?: boolean; error?: string;
}
interface Port { id: string; name: string; enabled?: boolean }
interface Data { controllers: Controller[]; inputs: Port[]; outputs: Port[]; bank: number; templates: { id: string; name: string }[] }

export function MidiControllerSettings() {
  const [data, setData] = useState<Data>({ controllers: [], inputs: [], outputs: [], bank: 0, templates: [] });
  const [controllers, setControllers] = useState<Controller[]>([]);
  const [input, setInput] = useState("");
  const [busy, setBusy] = useState(false);
  const refresh = async () => {
    if (!backend.native) return;
    const response = await backend.request("midi_controller.list");
    if (!response.ok) { useStore.getState().toast(response.error ?? "无法读取控制器", "error"); return; }
    const next = response.result as Data;
    setData(next); setControllers(next.controllers);
    setInput((current) => current || next.inputs.find((p) => p.enabled)?.id || "");
  };
  useEffect(() => { void refresh(); }, []);
  const change = (index: number, patch: Partial<Controller>) => setControllers((rows) => rows.map((row, i) => i === index ? { ...row, ...patch } : row));
  const save = async () => {
    setBusy(true);
    try { if (await cmd("midi_controller.configure", { controllers })) { await refresh(); useStore.getState().toast("控制器设置已保存"); } }
    finally { setBusy(false); }
  };
  const ports = (list: Port[], current: string) => <>
    <option value="">选择端口…</option>
    {current && !list.some((p) => p.id === current) && <option value={current}>{current}（未连接）</option>}
    {list.map((p) => <option key={p.id} value={p.id}>{p.name}{p.enabled === false ? "（未启用）" : ""}</option>)}
  </>;
  return <section className="midi-controller-settings" aria-label="控制器设置">
    <h4>内置模板</h4>
    <p className="settings-hint">选择已启用的 MIDI 输入，应用后可在 MIDI 映射列表中编辑全局映射。8 推子对应当前组的轨道音量。</p>
    <label>模板输入<Select className="input" aria-label="模板输入" value={input} onChange={(e) => setInput(e.target.value)}>{ports(data.inputs.filter((p) => p.enabled), input)}</Select></label>
    <div className="controller-actions">{data.templates.map((t) => <button key={t.id} className="btn small" disabled={!input || busy}
      onClick={() => { void cmd("midi_controller.apply_template", { templateId: t.id, input }).then((ok) => ok && useStore.getState().toast("全局模板已应用，可在映射列表修改")); }}>{t.name}</button>)}</div>
    <h4>Mackie Control（MCU）</h4>
    <p className="settings-hint">设备设为 MCU 模式。每台使用独立输入、输出，按列表顺序排列 8 通道；扩展器共享换组。当前起始通道：{data.bank + 1}。</p>
    {controllers.map((row, index) => <div className="controller-card" key={row.id}>
      <label>名称<input className="input" aria-label={`控制器 ${index+1} 名称`} value={row.name} onChange={(e) => change(index, { name: e.target.value })} /></label>
      <label>输入端口<Select className="input" aria-label={`控制器 ${index+1} 输入`} value={row.input} onChange={(e) => change(index, { input: e.target.value })}>{ports(data.inputs, row.input)}</Select></label>
      <label>输出端口<Select className="input" aria-label={`控制器 ${index+1} 输出`} value={row.output} onChange={(e) => change(index, { output: e.target.value })}>{ports(data.outputs, row.output)}</Select></label>
      <div className="controller-actions">
        <label><input type="checkbox" checked={row.enabled} onChange={(e) => change(index, { enabled: e.target.checked })} />启用</label>
        <label><input type="checkbox" checked={row.extender} onChange={(e) => change(index, { extender: e.target.checked })} />扩展器</label>
        <button className="btn small" onClick={() => setControllers((rows) => rows.filter((r) => r.id !== row.id))}>移除</button>
      </div>
      <small className="settings-hint">{row.enabled ? `${row.inputConnected ? "输入已连接" : "输入未连接或未启用"} · ${row.outputConnected ? "输出已连接" : "输出未连接"}` : "已停用"}{row.error ? ` · ${row.error}` : ""}</small>
    </div>)}
    {!controllers.length && <p className="settings-hint">尚未配置 MCU</p>}
    <div className="controller-actions"><button className="btn" disabled={controllers.length >= 8 || busy} onClick={() => setControllers((rows) => [...rows, {
      id: crypto.randomUUID(), name: `MCU ${rows.length+1}`, input: "", output: "", enabled: true, extender: rows.length > 0,
    }])}>添加 MCU / 扩展器</button><button className="btn" disabled={busy || controllers.some((row) => !row.input || !row.output)} onClick={() => void save()}>保存控制器</button><button className="btn flat" disabled={busy} onClick={() => void refresh()}>刷新端口</button></div>
  </section>;
}
