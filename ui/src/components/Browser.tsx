import { useEffect, useMemo, useState, type ReactNode } from "react";
import type { AvailablePlugin } from "../bridge/types";
import { backend, cmd, useStore } from "../store";
import { importAudio } from "./Arranger";
import * as I from "./Icons";

export const BUILTINS: { type: string; name: string; desc: string; instrument: boolean }[] = [
  { type: "4osc", name: "4OSC 合成器", desc: "合成器", instrument: true },
  { type: "eq", name: "均衡器", desc: "EQ", instrument: false },
  { type: "compressor", name: "压缩器", desc: "动态", instrument: false },
  { type: "reverb", name: "混响", desc: "空间", instrument: false },
  { type: "delay", name: "延迟", desc: "空间", instrument: false },
  { type: "chorus", name: "合唱", desc: "调制", instrument: false },
];

let pluginCache: AvailablePlugin[] = [];
export const cachedPlugins = () => pluginCache;
export function usePluginList() {
  const [list, setList] = useState<AvailablePlugin[]>(pluginCache);
  const finished = useStore((s) => s.session?.jobs.filter((j) => !j.running).length ?? 0);
  useEffect(() => {
    backend.request<AvailablePlugin[]>("plugins.list").then((r) => {
      if (r.ok && r.result) { pluginCache = r.result; setList(r.result); }
    });
  }, [finished]);
  return list;
}

export async function scanFolder() {
  const r = await cmd<{ jobId: string }>("plugins.scan_folder", {});
  if (r) useStore.getState().toast("正在后台扫描 VST3 目录（每个插件在独立进程中检测）");
}
export async function scanFile() {
  const path = await backend.dialog("choose_plugin", "选择 VST3 插件");
  if (!path) return;
  const r = await cmd<{ jobId: string }>("plugins.scan", { path });
  if (r) useStore.getState().toast("正在扫描插件…");
}

type Payload = { id?: string; builtin?: string; instrument: boolean; name: string };

export async function addPluginToSelection(payload: Payload) {
  const st = useStore.getState();
  let trackId = st.selectedTrackId;
  const t = st.session?.tracks.find((x) => x.id === trackId);
  // An instrument gets its own new track unless the selected track has no instrument yet.
  if (!t || (payload.instrument && t.plugins.some((p) => p.type === "instrument"))) {
    const r = await cmd<{ trackId: string }>("track.add", { name: payload.name, kind: payload.instrument ? "instrument" : "audio", instrument: false });
    trackId = r?.trackId ?? null;
  }
  if (!trackId) return;
  if (payload.builtin) await cmd("plugin.builtin", { trackId, type: payload.builtin });
  else await cmd("plugin.load", { trackId, pluginId: payload.id });
  useStore.getState().selectTrack(trackId);
}

function Item({ name, sub, instrument, payload }: { name: string; sub: string; instrument: boolean; payload: Payload }) {
  return (
    <div className="bitem" draggable
      onDragStart={(e) => { e.dataTransfer.setData("application/x-afm-plugin", JSON.stringify(payload)); e.dataTransfer.effectAllowed = "copy"; }}
      onDoubleClick={() => addPluginToSelection(payload)}
      title={`${name} — 拖到轨道上，或双击加到当前轨道`}>
      <span className={"ico " + (instrument ? "inst" : "fx")}>{instrument ? <I.Note size={13} /> : <I.Plug size={13} />}</span>
      <span className="n">{name}</span>
      <span className="m">{sub}</span>
    </div>
  );
}

function Folder({ name, count, children, open: initial = true }: { name: string; count: number; children: ReactNode; open?: boolean }) {
  const [open, setOpen] = useState(initial);
  if (count === 0) return null;
  return (
    <>
      <div className={"folder" + (open ? " open" : "")} onClick={() => setOpen(!open)}>
        <span className="chev"><I.Chevron size={11} /></span>
        <I.Folder size={13} style={{ color: "#c9a25c" }} />
        {name}<span className="count">{count}</span>
      </div>
      {open && children}
    </>
  );
}

export function Browser() {
  const list = usePluginList();
  const [q, setQ] = useState("");
  const [tab, setTab] = useState<"all" | "inst" | "fx">("all");
  const scanning = useStore((s) => s.session?.jobs.some((j) => j.kind === "scan" && j.running) ?? false);

  const f = useMemo(() => {
    const needle = q.trim().toLowerCase();
    const ok = (name: string, sub: string, inst: boolean) =>
      (tab === "all" || (tab === "inst") === inst) && (!needle || name.toLowerCase().includes(needle) || sub.toLowerCase().includes(needle));
    const byMaker = (inst: boolean) => {
      const m = new Map<string, AvailablePlugin[]>();
      for (const p of list) if (p.instrument === inst && ok(p.name, p.manufacturer, inst)) {
        const k = p.manufacturer || "其他";
        m.set(k, [...(m.get(k) ?? []), p]);
      }
      return [...m.entries()].sort((a, b) => a[0].localeCompare(b[0]));
    };
    return {
      builtinInst: BUILTINS.filter((b) => b.instrument && ok(b.name, b.desc, true)),
      builtinFx: BUILTINS.filter((b) => !b.instrument && ok(b.name, b.desc, false)),
      inst: byMaker(true), fx: byMaker(false),
    };
  }, [list, q, tab]);
  const n = (groups: [string, AvailablePlugin[]][]) => groups.reduce((a, [, v]) => a + v.length, 0);

  return (
    <div className="side left browser">
      <div className="phead">
        <span className="title">浏览器</span>
        <button className="btn flat icon small" title="导入音频文件到当前轨道 (Ctrl+I)" onClick={() => importAudio(useStore.getState().selectedTrackId ?? undefined)}><I.Wave size={14} /></button>
        <button className={"btn flat icon small" + (scanning ? " on" : "")} title="扫描 VST3 插件目录" onClick={scanFolder}><I.Scan size={14} /></button>
      </div>
      <div className="tabs">
        {([["all", "全部"], ["inst", "音源"], ["fx", "效果器"]] as const).map(([k, l]) => (
          <button key={k} className={"tab" + (tab === k ? " on" : "")} onClick={() => setTab(k)}>{l}</button>
        ))}
      </div>
      <div className="search">
        <I.Search size={13} />
        <input className="input" placeholder="搜索插件或厂商" value={q} onChange={(e) => setQ(e.target.value)} onKeyDown={(e) => e.stopPropagation()} />
      </div>
      <div className="scroll">
        <Folder name="VST3 音源" count={n(f.inst)}>
          {f.inst.map(([maker, ps]) => ps.map((p) => <Item key={p.id} name={p.name} sub={maker} instrument payload={{ id: p.id, instrument: true, name: p.name }} />))}
        </Folder>
        <Folder name="VST3 效果器" count={n(f.fx)}>
          {f.fx.map(([maker, ps]) => ps.map((p) => <Item key={p.id} name={p.name} sub={maker} instrument={false} payload={{ id: p.id, instrument: false, name: p.name }} />))}
        </Folder>
        <Folder name="内置音源" count={f.builtinInst.length}>
          {f.builtinInst.map((b) => <Item key={b.type} name={b.name} sub={b.desc} instrument payload={{ builtin: b.type, instrument: true, name: b.name }} />)}
        </Folder>
        <Folder name="内置效果器" count={f.builtinFx.length}>
          {f.builtinFx.map((b) => <Item key={b.type} name={b.name} sub={b.desc} instrument={false} payload={{ builtin: b.type, instrument: false, name: b.name }} />)}
        </Folder>
        {list.length === 0 && !q && <div className="empty">还没有扫描第三方插件。<br />点下方按钮扫描 VST3 目录。</div>}
      </div>
      <div className="browser-foot">
        <button className="btn small" onClick={scanFolder} title="扫描 C:\Program Files\Common Files\VST3"><I.Scan size={13} />扫描插件</button>
        <button className="btn small" onClick={scanFile} title="选择单个 .vst3 文件">添加单个…</button>
      </div>
    </div>
  );
}
