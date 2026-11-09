import { create } from "zustand";

export const PLUGIN_GROUPINGS = [["function", "按功能"], ["manufacturer", "按厂家"]] as const;
export type PluginGrouping = typeof PLUGIN_GROUPINGS[number][0];

interface Preferences {
  pluginGrouping: PluginGrouping;
  returnToPlayStart: boolean;
}

const KEY = "afm.ui.preferences.v1";
function loadPreferences(): Preferences {
  const defaults: Preferences = { pluginGrouping: "function", returnToPlayStart: true };
  try {
    const saved = JSON.parse(localStorage.getItem(KEY) ?? "{}");
    if (saved?.pluginGrouping === "manufacturer") defaults.pluginGrouping = "manufacturer";
    if (typeof saved?.returnToPlayStart === "boolean") defaults.returnToPlayStart = saved.returnToPlayStart;
  } catch { /* Storage can be unavailable or contain an old value. */ }
  return defaults;
}

export const usePreferences = create<Preferences>(loadPreferences);

export function updatePreferences(change: Partial<Preferences>) {
  usePreferences.setState(change);
  try { localStorage.setItem(KEY, JSON.stringify(usePreferences.getState())); }
  catch { /* Keep the preference for the current session. */ }
}
