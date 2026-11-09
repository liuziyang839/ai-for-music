import { groupPlugins, type CatalogPlugin } from "../lib/pluginGroups";
import { PLUGIN_GROUPINGS, updatePreferences, usePreferences } from "../lib/preferences";
import * as I from "./Icons";
import { replaceMenuItems, type MenuItem } from "./Menu";

export function PluginGrouping() {
  const grouping = usePreferences((s) => s.pluginGrouping);
  return (
    <div className="plugin-grouping" role="group" aria-label="插件分类">
      {PLUGIN_GROUPINGS.map(([mode, label]) => (
        <button key={mode} type="button" className={"btn small" + (mode === grouping ? " on" : "")}
          aria-pressed={mode === grouping} onClick={() => updatePreferences({ pluginGrouping: mode })}>{label}</button>
      ))}
    </div>
  );
}

/** Browse categories inside the same anchored popup, including large plugin catalogs. */
export function pluginSelectionMenu(plugins: CatalogPlugin[], onChoose: (plugin: CatalogPlugin) => void, {
  above = [], below = [], instrumentCreatesTrack = false,
}: { above?: MenuItem[]; below?: MenuItem[]; instrumentCreatesTrack?: boolean } = {}): MenuItem[] {
  const grouping = usePreferences.getState().pluginGrouping;
  const home = () => replaceMenuItems(pluginSelectionMenu(plugins, onChoose, { above, below, instrumentCreatesTrack }));
  return [
    ...above,
    ...PLUGIN_GROUPINGS.map(([mode, label]) => ({
      label, disabled: mode === grouping, kbd: mode === grouping ? "✓" : undefined,
      action: () => { updatePreferences({ pluginGrouping: mode }); home(); },
    })),
    { sep: true },
    ...groupPlugins(plugins, grouping).map(({ label, plugins: entries }) => ({
      label, icon: <I.Folder size={13} />, kbd: String(entries.length),
      action: () => replaceMenuItems([
        { label: "返回分类", action: home },
        { header: label },
        ...entries.map((plugin) => ({
          label: plugin.instrument && instrumentCreatesTrack ? plugin.name + " · 新建轨道" : plugin.name,
          kbd: grouping === "manufacturer" ? plugin.category : plugin.manufacturer,
          action: () => onChoose(plugin),
        })),
      ]),
    })),
    ...below,
  ];
}
