// Panel sizes the user drags (dock height per panel, sidebar widths). Kept per
// viewer in localStorage; every access is guarded so the UI works without it.
const KEY = "afm.layout.v1";

export type PanelSizes = { dock: Record<string, number>; browser: number; inspector: number };
const DEFAULTS: PanelSizes = { dock: { mixer: 480 }, browser: 232, inspector: 252 };
export const DOCK_DEFAULT = 300;
export const SIDE_LIMITS = { browser: [180, 420], inspector: [200, 460] } as const;
export const DOCK_MIN = 150;
/** Panels that stop working below a height: the mixer keeps its pan, switches, readouts, a usable fader and the
 *  name plates (inserts and routing fold away first). Dragging stops there; a smaller window scrolls the panel. */
const DOCK_MINS: Record<string, number> = { mixer: 380 };
export const dockMin = (panel: string) => DOCK_MINS[panel] ?? DOCK_MIN;
/** Arranger keeps at least this much height so the dock never pushes it away. */
export const ARRANGER_MIN = 150;

export function loadSizes(): PanelSizes {
  try {
    const stored = JSON.parse(localStorage.getItem(KEY) ?? "{}");
    return { ...DEFAULTS, ...stored, dock: { ...DEFAULTS.dock, ...(stored.dock ?? {}) } };
  } catch { return { ...DEFAULTS, dock: { ...DEFAULTS.dock } }; }
}

let pending: ReturnType<typeof setTimeout> | undefined;
export function saveSizes(sizes: PanelSizes) {
  clearTimeout(pending);
  pending = setTimeout(() => { try { localStorage.setItem(KEY, JSON.stringify(sizes)); } catch { /* convenience only */ } }, 200);
}

/** Largest dock height that still leaves the arranger usable in this window. */
export function dockMax(viewportHeight: number, panel?: string) {
  return Math.max(panel ? dockMin(panel) : DOCK_MIN, viewportHeight - 44 - 24 - ARRANGER_MIN);
}
export const clampSide = (side: keyof typeof SIDE_LIMITS, width: number) =>
  Math.round(Math.max(SIDE_LIMITS[side][0], Math.min(SIDE_LIMITS[side][1], width)));
