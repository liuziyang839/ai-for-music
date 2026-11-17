import { useEffect, useRef, useState } from "react";
import { backend, cmd, translateError, useStore } from "../store";
import { Select } from "./Select";

type AraPlugin = { id: string; name: string; version: string };
type AraState = { enabled: boolean; ready: boolean; pluginId: string; name: string; version: string;
  error?: string; hasEditor?: boolean; diagnostics?: { sourceReadFrames: number; analysisProgress: number;
    analysisReportedComplete: boolean } };

export function openAra(clipId: string, trackId?: string) {
  useStore.getState().set({ dock: "ara", dockOpen: true, editClipId: clipId,
    selectedClipIds: [clipId], ...(trackId ? { selectedTrackId: trackId } : {}) });
}

export function AraEditor() {
  const session = useStore((s) => s.session);
  const id = useStore((s) => s.selectedClipIds[0] ?? s.editClipId);
  const clip = session?.tracks.flatMap((track) => track.clips).find((clip) => clip.id === id);
  if (!clip || clip.type !== "audio") return <div className="empty">选中音频片段以启用 ARA 插件。</div>;
  return <AraPanel key={`${session?.projectPath}:${clip.id}`} clipId={clip.id} />;
}

function AraPanel({ clipId }: { clipId: string }) {
  const revision = useStore((s) => s.session?.revision);
  const scans = useStore((s) => s.session?.jobs.filter((job) => job.kind === "scan")
    .map((job) => `${job.jobId}:${job.running}`).join("|"));
  const [data, setData] = useState<AraState>();
  const [plugins, setPlugins] = useState<AraPlugin[]>([]);
  const [pluginId, setPluginId] = useState("");
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState("");
  const alive = useRef(true);
  useEffect(() => { alive.current = true; return () => { alive.current = false; }; }, []);
  useEffect(() => {
    let active = true;
    void Promise.all([
      backend.request<AraState>("ara.get", { clipId }),
      backend.request<{ plugins: AraPlugin[] }>("ara.plugins", {}),
    ]).then(([state, catalog]) => {
      if (!active) return;
      if (state.ok && state.result) setData(state.result);
      else setError(translateError(state.error || "无法读取 ARA 状态"));
      if (catalog.ok && catalog.result) {
        const entries = catalog.result.plugins;
        setPlugins(entries);
        setPluginId((previous) => entries.some((plugin) => plugin.id === previous) ? previous
          : state.result?.pluginId || entries[0]?.id || "");
      } else setError(translateError(catalog.error || "无法读取 ARA 插件列表"));
    });
    return () => { active = false; };
  }, [clipId, revision, scans]);
  useEffect(() => {
    if (!data?.enabled) return;
    let active = true;
    const timer = setInterval(async () => {
      const response = await backend.request<AraState>("ara.get", { clipId });
      if (active && response.ok && response.result) setData(response.result);
    }, 250);
    return () => { active = false; clearInterval(timer); };
  }, [clipId, data?.enabled, revision]);
  async function submit(method: string, params: Record<string, unknown> = {}) {
    if (busy) return;
    setBusy(true); setError("");
    const result = await cmd<AraState>(method, { clipId, ...params });
    if (!alive.current) return;
    setBusy(false);
    if (result?.enabled !== undefined) setData(result);
  }
  const available = plugins.some((plugin) => plugin.id === pluginId);
  const diagnostics = data?.diagnostics;
  return <div className="ara-panel" data-testid="ara-editor">
    <p role="note">ARA 插件在主进程中运行</p>
    <div className="ara-controls">
      <label>ARA 插件 <Select aria-label="ARA 插件" value={pluginId} disabled={busy || data?.enabled}
        onChange={(event) => setPluginId(event.target.value)}>
        {!plugins.length && <option value="">尚未扫描到 ARA 插件</option>}
        {data?.pluginId && !plugins.some((plugin) => plugin.id === data.pluginId)
          && <option value={data.pluginId}>{data.name}（未扫描）</option>}
        {plugins.map((plugin) => <option key={plugin.id} value={plugin.id}>{plugin.name} {plugin.version}</option>)}
      </Select></label>
      {!data?.enabled && <button className="btn" disabled={busy || !available}
        onClick={() => void submit("ara.enable", { pluginId })}>启用 ARA</button>}
      {data?.enabled && <>
        <button className="btn" disabled={busy} onClick={() => void submit("ara.disable")}>停用 ARA</button>
        <button className="btn" disabled={busy || !data.ready || !data.hasEditor}
          onClick={() => void submit("ara.editor", { visible: true })}>打开插件界面</button>
        <button className="btn" disabled={busy || !data.ready || !data.hasEditor}
          onClick={() => void submit("ara.editor", { visible: false })}>关闭插件界面</button>
      </>}
    </div>
    {!plugins.length && <p>在插件设置中扫描支持 ARA 2 的 VST3 插件，然后回到此片段。</p>}
    {busy && <p role="status">正在更新 ARA…</p>}
    {(error || data?.error) && <p role="alert">{error || data?.error}</p>}
    {data?.enabled && data.ready && <div role="status">
      <p>{diagnostics && diagnostics.sourceReadFrames > 0 ? "插件已读取音频源" : "等待插件读取音频源"}</p>
      <p>{diagnostics?.analysisReportedComplete ? "插件已报告分析完成" : "插件尚未报告分析完成"}</p>
      {diagnostics && diagnostics.analysisProgress > 0 && !diagnostics.analysisReportedComplete
        && <progress aria-label="ARA 分析进度" value={Math.min(1, diagnostics.analysisProgress)} max={1} />}
    </div>}
  </div>;
}
