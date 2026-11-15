import { useEffect, useLayoutEffect, useRef, useState, type ReactNode } from "react";
import { create } from "zustand";

export type MenuItem =
  | { label: string; icon?: ReactNode; kbd?: string; danger?: boolean; disabled?: boolean; action: () => void;
      /** Shows a check mark (radio-style choice). */ checked?: boolean;
      /** Colour dot before the label. */ color?: string;
      /** Second, dimmer line explaining the item. */ note?: string }
  | { sep: true }
  | { header: string };

const useMenu = create<{ x: number; y: number; items: MenuItem[] | null }>(() => ({ x: 0, y: 0, items: null }));

let contextExtension: ((target: EventTarget | null) => MenuItem[]) | undefined;
export function setContextMenuExtension(extension?: typeof contextExtension) { contextExtension = extension; }

export function openMenu(e: { clientX: number; clientY: number; target?: EventTarget | null; preventDefault?: () => void }, items: MenuItem[]) {
  e.preventDefault?.();
  const extra = e.target && contextExtension ? contextExtension(e.target) : [];
  useMenu.setState({ x: e.clientX, y: e.clientY, items: extra.length ? [...items, { sep: true }, ...extra] : items });
}

export function replaceMenuItems(items: MenuItem[]) {
  useMenu.setState({ items });
}

export function MenuHost() {
  const { x, y, items } = useMenu();
  const ref = useRef<HTMLDivElement>(null);
  const [pos, setPos] = useState({ x, y });
  useLayoutEffect(() => {
    if (!ref.current) return;
    ref.current.scrollTop = 0;
    const r = ref.current.getBoundingClientRect();
    setPos({ x: Math.min(x, window.innerWidth - r.width - 8), y: Math.min(y, window.innerHeight - r.height - 8) });
  }, [x, y, items]);
  useEffect(() => {
    if (!items) return;
    const close = (e: Event) => {
      if (e instanceof KeyboardEvent && e.key !== "Escape") return;
      if (e.type === "pointerdown" && ref.current?.contains(e.target as Node)) return;
      useMenu.setState({ items: null });
    };
    window.addEventListener("pointerdown", close, true);
    window.addEventListener("keydown", close, true);
    window.addEventListener("blur", close);
    return () => {
      window.removeEventListener("pointerdown", close, true);
      window.removeEventListener("keydown", close, true);
      window.removeEventListener("blur", close);
    };
  }, [items]);
  if (!items) return null;
  return (
    <div className="menu" ref={ref} style={{ left: pos.x, top: pos.y }} onContextMenu={(e) => e.preventDefault()}>
      {items.map((it, i) =>
        "sep" in it ? <div key={i} className="sep" /> :
        "header" in it ? <div key={i} className="mh label">{it.header}</div> :
        <div key={i} className={"mi" + (it.danger ? " danger" : "") + (it.checked ? " checked" : "") + (it.note ? " has-note" : "")}
          style={it.disabled ? { opacity: .4, pointerEvents: "none" } : undefined} role="menuitem" aria-checked={it.checked}
          onClick={() => { useMenu.setState({ items: null }); it.action(); }}>
          {it.checked !== undefined && <span className="mi-check">{it.checked ? "✓" : ""}</span>}
          {it.color && <span className="mi-dot" style={{ background: it.color }} />}
          {it.icon}{it.note ? <span className="mi-text"><span>{it.label}</span><small>{it.note}</small></span> : it.label}
          {it.kbd && <span className="k">{it.kbd}</span>}
        </div>,
      )}
    </div>
  );
}
