import type { Plugin, Session } from "./bridge/types";
import { trackColors } from "./lib/music";
import { backend, cmd, openDrums, useStore } from "./store";
import { choosePluginIsolation, pluginFaultLabel } from "./components/PluginIsolation";

export interface PluginChoice {
  isolationWarning?: string;
  defaultIsolationMode?: "in_process" | "per_instance";
  id?: string;
  builtin?: string;
  instrument: boolean;
  name: string;
  version?: string;
  isolationSuggested?: boolean;
  previousCrashCount?: number;
  mainProcessReason?: string;
}

export function leafPlugins(plugins: Plugin[]) {
  return plugins.flatMap((p) => p.branches ? p.branches.flatMap((b) => b.devices) : [p]);
}

export function showDeviceChain(trackId: string) {
  const state = useStore.getState();
  state.selectTrack(trackId);
  state.set({ dock: "devices", dockOpen: true });
}

export async function createParallelRack(trackId: string, kind: Plugin["type"], instanceId?: string) {
  if (await cmd("rack.create", { trackId, kind, ...(instanceId ? { instanceIds: [instanceId] } : {}) }))
    showDeviceChain(trackId);
}

export function editorLabel(p: Plugin) {
  const fault = pluginFaultLabel(p);
  if (fault) return `${p.isolation?.name || p.name} ${p.isolation?.version || ""} · ${fault}`;
  if (p.error) return `${p.name} · ${p.error}`;
  if (!p.ready) return `正在加载 ${p.name}…`;
  return p.type === "instrument" && !p.builtin ? `打开 ${p.name}，在插件内换音色` : `打开 ${p.name} 界面`;
}

export function openPluginEditor(p: Plugin) {
  if (!p.hasEditor || !p.ready || p.error || pluginFaultLabel(p)) return;
  // The synth opens its own draggable window, like a plugin editor.
  if (p.builtinType === "afm_synth") { floatBuiltinEditor(p.id); return; }
  if (p.builtinType === "afm_multisample") { floatBuiltinEditor(p.id); return; }
  if (p.builtinType === "afm_drumsynth") { floatBuiltinEditor(p.id); return; }
  if (p.builtinType === "afm_epiano") { floatBuiltinEditor(p.id); return; }
  if (p.builtinType === "afm_organ") { floatBuiltinEditor(p.id); return; }
  if (p.builtinType === "afm_physmod") { floatBuiltinEditor(p.id); return; }
  if (p.builtinType === "afm_granular") { floatBuiltinEditor(p.id); return; }
  if (p.builtinType) {
    const state = useStore.getState();
    const owner = state.session?.tracks.find((t) => leafPlugins(t.plugins).some((d) => d.id === p.id));
    state.selectTrack(owner?.id ?? "master");
    state.set({ dock: "devices", dockOpen: true });
    return;
  }
  if (!backend.native) {
    useStore.getState().toast("在桌面程序中可以打开插件窗口");
    return;
  }
  if (p.drumRack) {
    const track = useStore.getState().session?.tracks.find((t) => t.drumRack?.instanceId === p.id);
    if (track) openDrums(track.id);
    return;
  }
  return cmd("plugin.editor", { instanceId: p.id });
}

export function floatBuiltinEditor(instanceId: string) {
  const state = useStore.getState();
  state.set({ floatingBuiltinIds: [...state.floatingBuiltinIds.filter((id) => id !== instanceId), instanceId] });
}

let pendingOpen: (() => void) | undefined;
let latestInsert = 0;

export async function addPlugin(choice: PluginChoice, targetId: string | null, branch?: { rackId: string; branchId: string },
  isolationMode?: "in_process" | "per_instance") {
  const insert = ++latestInsert;
  const initial = useStore.getState().session;
  const isolation = isolationMode ?? (!choice.builtin && (choice.isolationSuggested || choice.mainProcessReason)
    ? await choosePluginIsolation(choice) : undefined);
  if (isolation === null || insert !== latestInsert || useStore.getState().session?.projectPath !== initial?.projectPath) return;
  const target = initial?.tracks.find((t) => t.id === targetId);
  // Give an additional instrument its own signal path. Effects use the selected chain.
  const fits = target && (!choice.instrument ||
    (target.kind === "instrument" && !target.plugins.some((p) => p.type === "instrument")));
  const colors = trackColors();
  const destination = branch ?? (targetId === "master" || fits
    ? { trackId: targetId }
    : { newTrack: true, name: choice.name, color: colors[(initial?.tracks.length ?? 0) % colors.length] });
  pendingOpen?.();
  const method = choice.builtin ? "plugin.builtin" : "plugin.load";
  const plugin = choice.builtin ? { type: choice.builtin } : { pluginId: choice.id };
  const result = await cmd<{ instanceId: string; trackId: string }>(method, { ...destination, ...plugin,
    ...(isolation ? { isolationMode: isolation } : {}) });
  const state = useStore.getState();
  if (!result || insert !== latestInsert || state.session?.projectPath !== initial?.projectPath) return;
  if (choice.isolationWarning && isolation !== "in_process") state.toast(choice.isolationWarning);
  if (result.trackId === "master") state.set({ dock: "mixer", dockOpen: true });
  else {
    state.selectTrack(result.trackId);
    state.set({ dock: choice.builtin === "drum_rack" ? "drums" : "devices", dockOpen: true });
  }
  if (choice.builtin || !backend.native) return;

  // Some VST3s initialise asynchronously. Follow the engine's ready state,
  // and leave focus alone after another insert or a switch to another project.
  const cancel = () => {
    unsubscribe();
    clearTimeout(timeout);
    if (pendingOpen === cancel) pendingOpen = undefined;
  };
  const check = (session: Session | null) => {
    const chain = result.trackId === "master"
      ? session?.master.plugins
      : session?.tracks.find((t) => t.id === result.trackId)?.plugins;
    const instance = chain && leafPlugins(chain).find((p) => p.id === result.instanceId);
    if (session?.projectPath !== initial?.projectPath || !instance) cancel();
    else if (instance.error) {
      cancel();
      useStore.getState().toast(editorLabel(instance), "error");
    } else if (instance.ready) {
      cancel();
      void openPluginEditor(instance);
    }
  };
  const unsubscribe = useStore.subscribe((current, previous) => {
    if (current.selectedTrackId !== previous.selectedTrackId || current.dock !== previous.dock || !current.dockOpen) cancel();
    else if (current.session !== previous.session) check(current.session);
  });
  const timeout = setTimeout(() => {
    cancel();
    useStore.getState().toast(`${choice.name} 正在加载。就绪后可点击插件名打开。`);
  }, 15000);
  pendingOpen = cancel;
  check(useStore.getState().session);
}
