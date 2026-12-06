import { useEffect, useState } from "react";
import type { Plugin, Session, SoundPreset, Track } from "../bridge/types";
import { backend, cmd, useStore, type PresetAction } from "../store";
import { leafPlugins } from "../plugins";
import * as I from "./Icons";
import { openMenu, type MenuItem } from "./Menu";

const labels = { device: "单个插件", effects: "效果链", track: "轨道音色" } as const;
type Destination = { instanceId: string } | { trackId: string; replaceEffects?: boolean } | { newTrack: true };

export function openPresetBrowser(instanceId?: string) {
  useStore.getState().set({ browserOpen: true, presetsOpen: true, presetTargetId: instanceId ?? null });
}

export function openPresetSave(action: PresetAction) {
  useStore.getState().set({ presetAction: action });
}

export function devicePresetItems(plugin: Plugin): MenuItem[] {
  if (!plugin.presetKey) return [];
  return [
    { label: "保存此插件预设…", icon: <I.Save />, disabled: !plugin.ready || !!plugin.error,
      action: () => openPresetSave({ kind: "device", instanceId: plugin.id, name: plugin.name }) },
    { label: "浏览此插件的预设", icon: <I.Folder />, action: () => openPresetBrowser(plugin.id) },
  ];
}

/** Channel-strip presets from the mixer: save the whole strip, or load one of the same track kind onto it. */
export async function openChannelStripMenu(e: React.MouseEvent, track: Track) {
  e.preventDefault();
  const at = { clientX: e.clientX, clientY: e.clientY };
  if (track.kind !== "audio" && track.kind !== "instrument") return;
  const list = await cmd<{ presets: SoundPreset[] }>("preset.list");
  const matching = (list?.presets ?? []).filter((p) => p.kind === "track" && p.trackKind === track.kind)
    .sort((a, b) => Number(b.favorite) - Number(a.favorite) || a.name.localeCompare(b.name));
  const busy = !!useStore.getState().session?.recording || !!track.frozen;
  const items: MenuItem[] = [{ header: `${track.name} · 通道条` },
    { label: "存为通道条预设…", icon: <I.Save />, disabled: busy, note: "音源、插入效果、推子、声像、极性、时间偏移和发送",
      action: () => openPresetSave({ kind: "track", trackId: track.id, name: track.name }) }];
  if (matching.length) {
    items.push({ header: "载入到这条轨（替换整条通道）" });
    for (const preset of matching.slice(0, 14))
      items.push({ label: `${preset.favorite ? "★ " : ""}${preset.name}`, disabled: busy || preset.missingDevices.length > 0,
        note: preset.missingDevices.length ? `缺少 ${preset.missingDevices.join("、")}` : undefined,
        action: () => void loadPreset(preset, { trackId: track.id }) });
  } else items.push({ label: `还没有${track.kind === "instrument" ? "乐器轨" : "音频轨"}的通道条预设`, disabled: true, action: () => {} });
  items.push({ sep: true }, { label: "浏览全部预设…", icon: <I.Folder />, action: () => openPresetBrowser() });
  openMenu(at, items);
}

function findDevice(session: Session | null, id: string | null) {
  if (!id || !session) return undefined;
  return leafPlugins(session.master.plugins).find((p) => p.id === id) ??
    session.tracks.flatMap((track) => leafPlugins(track.plugins)).find((p) => p.id === id);
}

async function loadPreset(preset: SoundPreset, destination: Destination) {
  const state = useStore.getState();
  const project = state.session?.projectPath;
  const result = await cmd<{ trackId: string; versionDifferences: SoundPreset["versionDifferences"] }>(
    "preset.apply", { presetId: preset.id, ...destination });
  const next = useStore.getState();
  if (!result || next.session?.projectPath !== project) return;
  if (result.trackId !== "master") next.selectTrack(result.trackId);
  next.set({ dock: result.trackId === "master" ? "mixer" : "devices", dockOpen: true });
  next.toast(result.versionDifferences.length
    ? `已载入 ${preset.name} · ${result.versionDifferences.map((v) => v.name).join("、")} 的版本有变`
    : `已载入 ${preset.name}`);
}

function PresetRow({ preset, target }: { preset: SoundPreset; target?: Plugin }) {
  const state = useStore((s) => s.session);
  const selectedTrackId = useStore((s) => s.selectedTrackId);
  const track = state?.tracks.find((t) => t.id === selectedTrackId);
  const matching = preset.kind === "device"
    ? target ?? (track && leafPlugins(track.plugins).find((p) => p.presetKey === preset.devices[0]?.key))
    : undefined;
  const instrument = preset.devices.some((p) => p.instrument);
  const canUseTrack = track && !track.frozen && (!instrument || (track.kind === "instrument" && !track.plugins.some((p) => p.type === "instrument")));
  const quick: Destination = matching ? { instanceId: matching.id }
    : preset.kind !== "track" && canUseTrack ? { trackId: track.id } : { newTrack: true };
  const unavailable = !!state?.recording || (!!preset.rackLayout && !!state?.playing)
    || (preset.missingDevices.length > 0 && !matching) || (matching && !matching.ready);
  const quickLabel = "instanceId" in quick ? `载入 ${matching?.name}` : "trackId" in quick ? `添加到 ${track?.name}` : "载入到新轨";
  const chain = preset.rackLayout?.map((slot) => "deviceIndex" in slot ? preset.devices[slot.deviceIndex]?.name
    : `${slot.name}（${slot.branches.length} 条支路）`) ?? preset.devices.map((p) => p.name);
  const subtitle = `${labels[preset.kind]} · ${chain.join(" → ") || "通道设置"}`;
  const dependency = preset.missingDevices.length ? `缺少 ${preset.missingDevices.join("、")}` : "";
  const starred = () => cmd("preset.update", { presetId: preset.id, favorite: !preset.favorite });
  const menu = (e: React.MouseEvent) => {
    const items: MenuItem[] = [
      { header: preset.name },
      { label: quickLabel, disabled: unavailable, action: () => loadPreset(preset, quick) },
    ];
    if (!("newTrack" in quick)) items.push({ label: "载入到新轨", disabled: !!state?.recording || !!preset.missingDevices.length,
      action: () => loadPreset(preset, { newTrack: true }) });
    if (track && !track.frozen && !state?.recording && !preset.missingDevices.length) {
      if (preset.kind === "effects") items.push({ label: "替换当前轨效果链", action: () => loadPreset(preset, { trackId: track.id, replaceEffects: true }) });
      if (preset.kind === "track" && preset.trackKind === track.kind) items.push({ label: "应用轨道音色到当前轨", action: () => loadPreset(preset, { trackId: track.id }) });
    }
    items.push({ sep: true }, { label: preset.favorite ? "取消收藏" : "收藏", action: starred },
      { label: "重命名…", action: () => openPresetSave({ kind: "rename", presetId: preset.id, name: preset.name }) });
    openMenu(e, items);
  };
  return <div className="preset-row" onContextMenu={menu}>
    <button className="btn flat icon small preset-star" aria-pressed={preset.favorite} aria-label={`收藏 ${preset.name}`}
      title={preset.favorite ? "取消收藏" : "收藏"} onClick={starred}>{preset.favorite ? "★" : "☆"}</button>
    <button className="preset-label" title={dependency || subtitle} disabled={unavailable}
      aria-label={`${quickLabel} · ${preset.name}`} onClick={() => loadPreset(preset, quick)}>
      <strong>{preset.name}</strong>
      <span className={dependency ? "missing" : ""}>{dependency || subtitle}</span>
    </button>
    <button className="btn flat icon small" aria-label={`${preset.name} 的更多操作`} title="更多操作" onClick={menu}>
      <I.Chevron size={12} />
    </button>
  </div>;
}

export function PresetPanel() {
  const revision = useStore((s) => s.session?.presetLibraryRevision ?? 0);
  const scan = useStore((s) => s.session?.jobs.find((job) => job.kind === "scan" && !job.running)?.jobId);
  const targetId = useStore((s) => s.presetTargetId);
  const target = useStore((s) => findDevice(s.session, targetId));
  const [q, setQ] = useState("");
  const [favoriteOnly, setFavoriteOnly] = useState(false);
  const [library, setLibrary] = useState<{ presets: SoundPreset[]; unreadable: number } | null>(null);
  useEffect(() => {
    if (!backend.native) return;
    let active = true;
    backend.request<{ presets: SoundPreset[]; unreadable: number }>("preset.list", { includeFactory: true }).then((result) => {
      if (active && result.ok && result.result) setLibrary(result.result);
    });
    return () => { active = false; };
  }, [revision, scan]);
  const needle = q.trim().toLocaleLowerCase();
  const presets = (library?.presets ?? []).filter((preset) => (!favoriteOnly || preset.favorite)
    && (!target || (preset.kind === "device" && preset.devices[0]?.key === target.presetKey))
    && [preset.name, labels[preset.kind], ...preset.devices.flatMap((p) => [p.name, p.manufacturer])]
      .some((value) => value.toLocaleLowerCase().includes(needle)))
    .sort((a, b) => Number(b.favorite) - Number(a.favorite) || a.name.localeCompare(b.name, "zh-CN"));
  return <>
    <div className="search"><I.Search size={13} />
      <input className="input" aria-label="搜索预设" placeholder="搜索预设或插件" value={q} onChange={(e) => setQ(e.target.value)} />
    </div>
    <div className="preset-filter">
      <button className={"btn small" + (favoriteOnly ? " on" : "")} aria-pressed={favoriteOnly} onClick={() => setFavoriteOnly(!favoriteOnly)}>仅收藏</button>
      {target && <button className="btn small preset-target" title="显示所有预设" onClick={() => useStore.getState().set({ presetTargetId: null })}>
        <span>{target.name}</span><I.X size={11} />
      </button>}
    </div>
    <div className="scroll">
      {presets.map((preset) => <PresetRow key={preset.id} preset={preset} target={target} />)}
      {!presets.length && <div className="empty">{!backend.native ? "请在桌面程序使用音色库" : !library ? "正在读取预设…"
        : library.presets.length ? "没有符合条件的预设" : "在设备面板或检查器保存一个预设，就能在这里跨工程使用。"}</div>}
      {!!library?.unreadable && <div className="empty">{library.unreadable} 个预设文件无法读取</div>}
    </div>
  </>;
}

export function PresetDialog() {
  const action = useStore((s) => s.presetAction);
  return action && <NamePreset key={JSON.stringify(action)} action={action} />;
}

function NamePreset({ action }: { action: PresetAction }) {
  const [name, setName] = useState(action.name);
  const [busy, setBusy] = useState(false);
  const close = () => useStore.getState().set({ presetAction: null });
  const title = action.kind === "rename" ? "重命名预设" : `保存${labels[action.kind]}预设`;
  const detail = action.kind === "track" ? "保存整条通道：音源、插入效果、推子、声像、极性、时间偏移和发送（按返回轨名称对应），方便在别的轨道或工程使用。"
    : action.kind === "effects" ? "保存插入效果的顺序和当前设置，可添加到别的轨道。"
      : action.kind === "device" ? "保存这个插件当前的声音，可在同款插件上直接换回。" : "";
  async function submit(e: React.FormEvent) {
    e.preventDefault();
    if (!name.trim() || busy) return;
    setBusy(true);
    const params = action.kind === "rename" ? { presetId: action.presetId, name: name.trim() } : { ...action, name: name.trim() };
    const result = await cmd<SoundPreset>(action.kind === "rename" ? "preset.update" : "preset.save", params);
    setBusy(false);
    if (!result) return;
    close();
    if (action.kind !== "rename") openPresetBrowser();
    useStore.getState().toast(`已保存 ${result.name}`);
  }
  return <div className="modal-back" onPointerDown={close}>
    <form className="modal preset-dialog" role="dialog" aria-modal="true" aria-labelledby="preset-title"
      onPointerDown={(e) => e.stopPropagation()} onSubmit={submit}>
      <div className="phead"><span className="title" id="preset-title">{title}</span>
        <button className="btn flat icon small" type="button" title="关闭预设窗口" onClick={close}><I.X size={13} /></button>
      </div>
      <div className="stem-options">
        <label className="stem-field">预设名称
          <input className="input" autoFocus onFocus={(e) => e.currentTarget.select()} value={name} maxLength={100}
            onChange={(e) => setName(e.target.value)} />
        </label>
        {detail && <p className="stem-explainer">{detail}</p>}
      </div>
      <div className="stem-footer">
        <span>预设保存在本地音色库</span>
        <button className="btn primary" type="submit" disabled={!backend.native || busy || !name.trim()}>保存</button>
      </div>
    </form>
  </div>;
}
