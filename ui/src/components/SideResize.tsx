import { dragPointer } from "../lib/canvas";
import { clampSide, saveSizes, type PanelSizes } from "../lib/layout";
import { useStore } from "../store";

const DEFAULT_WIDTH = { browser: 232, inspector: 252 };

/** Width of a sidebar, from the remembered layout. */
export const useSideWidth = (side: "browser" | "inspector") => useStore((s) => s.panelSizes[side]);

function apply(side: "browser" | "inspector", width: number) {
  const current = useStore.getState().panelSizes;
  const next: PanelSizes = { ...current, [side]: clampSide(side, width) };
  useStore.setState({ panelSizes: next });
  saveSizes(next);
}

/** Drag handle on a sidebar's inner edge (browser: right edge, inspector: left edge). */
export function SideResize({ side }: { side: "browser" | "inspector" }) {
  const width = useSideWidth(side);
  const stop = () => document.body.classList.remove("resizing-cols");
  return <div className={"side-resize " + (side === "browser" ? "at-right" : "at-left")} title="拖动调整宽度 · 双击恢复默认"
    onPointerDown={(event) => {
      if (event.button !== 0) return;
      event.preventDefault();
      const start = event.currentTarget.parentElement?.getBoundingClientRect().width ?? width;
      document.body.classList.add("resizing-cols");
      dragPointer(event, (dx) => apply(side, side === "browser" ? start + dx : start - dx), stop, stop);
    }}
    onDoubleClick={() => apply(side, DEFAULT_WIDTH[side])} />;
}
