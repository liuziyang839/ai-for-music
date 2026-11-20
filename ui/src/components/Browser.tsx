import { useEffect, useMemo, useState, type ReactNode } from "react";
import type { AvailablePlugin } from "../bridge/types";
import { backend, cmd, useStore } from "../store";
import { addPlugin, type PluginChoice } from "../plugins";
import { groupPlugins, pluginCatalog } from "../lib/pluginGroups";
import { usePreferences } from "../lib/preferences";
import { importAudio } from "./Arranger";
import * as I from "./Icons";
import { PluginGrouping } from "./PluginGrouping";
import { openPresetBrowser, PresetPanel } from "./Presets";
import { SideResize, useSideWidth } from "./SideResize";

let pluginCache: AvailablePlugin[] = [];
export const cachedPlugins = () => pluginCache;
export function usePluginList() {
  const [list, setList] = useState<AvailablePlugin[]>(pluginCache);
  const finished = useStore((s) => s.session?.jobs.filter((j) => !j.running).length ?? 0);
  const settingsChanged = useStore((s) => s.activity.find((a) => a.method === "plugins.settings_set" && a.ok)?.at ?? 0);
  useEffect(() => {
    backend.request<AvailablePlugin[]>("plugins.list").then((r) => {
      if (r.ok && r.result) { pluginCache = r.result; setList(r.result); }
    });
  }, [finished, settingsChanged]);
  return list;
}

export async function scanFolder() {
  const r = await cmd<{ jobId: string }>("plugins.scan_folder", {});
  if (r) useStore.getState().toast("正在后台扫描 VST2 / VST3 目录（每个插件在独立进程中检测）");
}
export async function scanFile() {
  const path = await backend.dialog("choose_plugin", "选择 VST2 / VST3 插件");
  if (!path) return;
  const r = await cmd<{ jobId: string }>("plugins.scan", { path });
  if (r) useStore.getState().toast("正在扫描插件…");
}

function Item({ name, sub, instrument, payload }: { name: string; sub: string; instrument: boolean; payload: PluginChoice }) {
  const add = () => addPlugin(payload, useStore.getState().selectedTrackId);
  return (
    <div className="bitem" draggable
      onDragStart={(e) => { e.dataTransfer.setData("application/x-afm-plugin", JSON.stringify(payload)); e.dataTransfer.effectAllowed = "copy"; }}
      onDoubleClick={add}
      title={`${name} · 双击添加，或拖到编曲区`}>
      <span className={"ico " + (instrument ? "inst" : "fx")}>{instrument ? <I.Note size={13} /> : <I.Plug size={13} />}</span>
      <span className="n">{name}</span>
      <span className="m">{sub}</span>
      <button className="btn flat icon small" draggable={false} aria-label={`添加 ${name}`} title={`添加 ${name}`}
        onClick={(e) => { if (e.detail < 2) void add(); }}
        onDoubleClick={(e) => e.stopPropagation()}><I.Plus size={12} /></button>
    </div>
  );
}

function Folder({ name, count, children, open: initial }: { name: string; count: number; children: ReactNode; open: boolean }) {
  const [open, setOpen] = useState(initial);
  return (
    <>
      <button type="button" className={"folder" + (open ? " open" : "")} aria-expanded={open} onClick={() => setOpen(!open)}>
        <span className="chev"><I.Chevron size={11} /></span>
        <I.Folder size={13} style={{ color: "#c9a25c" }} />
        {name}<span className="count">{count}</span>
      </button>
      {open && children}
    </>
  );
}

import { SampleBrowser, useBrowserPage } from "./SampleLibrary";

export function Browser() {
  const list = usePluginList();
  const [q, setQ] = useState("");
  const [tab, setTab] = useState<"all" | "inst" | "fx">("all");
  const grouping = usePreferences((s) => s.pluginGrouping);
  const presets = useStore((s) => s.presetsOpen);
  const page = useBrowserPage((s) => s.page);
  const samples = page === "samples" && !presets;
  const scanning = useStore((s) => s.session?.jobs.some((j) => j.kind === "scan" && j.running) ?? false);

  const catalog = useMemo(() => pluginCatalog(list), [list]);
  const groups = useMemo(() => groupPlugins(
    catalog.filter((p) => tab === "all" || p.instrument === (tab === "inst")), grouping, q,
  ), [catalog, tab, grouping, q]);
  const searching = !!q.trim();
  const sideWidth = useSideWidth("browser");

  return (
    <div className="side left browser" style={{ width: sideWidth }}>
      <SideResize side="browser" />
      <div className="phead">
        <span className="title">浏览器</span>
        <button className="btn flat icon small" title="导入音频文件到当前轨道 (Ctrl+I)" onClick={() => importAudio(useStore.getState().selectedTrackId ?? undefined)}><I.Wave size={14} /></button>
        <button className={"btn flat icon small" + (scanning ? " on" : "")} title="扫描 VST2 / VST3 插件目录" onClick={scanFolder}><I.Scan size={14} /></button>
      </div>
      <div className="tabs">
        {([["all", "全部"], ["inst", "音源"], ["fx", "效果器"]] as const).map(([k, l]) => (
          <button key={k} className={"tab" + (!presets && !samples && tab === k ? " on" : "")} onClick={() => {
            setTab(k);
            useBrowserPage.setState({ page: "plugins" });
            useStore.getState().set({ presetsOpen: false, presetTargetId: null });
          }}>{l}</button>
        ))}
        <button className={"tab" + (presets ? " on" : "")} onClick={() => openPresetBrowser()}>预设</button>
        <button className={"tab" + (samples ? " on" : "")} title="采样库：音色包里的鼓、Loop、MIDI (F5)" onClick={() => {
          useBrowserPage.setState({ page: "samples" });
          useStore.getState().set({ presetsOpen: false, presetTargetId: null });
        }}>采样</button>
      </div>
      {presets ? <PresetPanel /> : samples ? <SampleBrowser /> : <>
      <div className="search">
        <I.Search size={13} />
        <input className="input" placeholder="搜索插件、厂家或功能" value={q} onChange={(e) => setQ(e.target.value)} onKeyDown={(e) => e.stopPropagation()} />
      </div>
      <PluginGrouping />
      <div className="scroll">
        {groups.map(({ label, plugins }) => (
          <Folder key={grouping + label + searching} name={label} count={plugins.length} open={searching}>
            {plugins.map((plugin) => <Item key={plugin.key} name={plugin.name}
              sub={[plugin.format, plugin.otherFormats?.some((p) => p.format === "VST2") ? "也有 VST2 版" : null, grouping === "manufacturer" ? plugin.category : plugin.manufacturer].filter(Boolean).join(" / ")} instrument={plugin.instrument} payload={plugin} />)}
          </Folder>
        ))}
        {groups.length === 0 && <div className="empty">没有匹配的插件</div>}
        {list.length === 0 && !q && <div className="empty">还没有扫描第三方插件。<br />点下方按钮扫描 VST2 / VST3 目录。</div>}
      </div>
      <div className="browser-foot">
        <button className="btn small" onClick={scanFolder} title="扫描设置中的插件文件夹"><I.Scan size={13} />扫描插件</button>
        <button className="btn small" onClick={scanFile} title="选择单个 .vst3 或 .dll 插件">添加单个…</button>
      </div>
      </>}
    </div>
  );
}
