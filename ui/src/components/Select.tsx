// Pop-up button in the macOS style: a rounded button with an up/down chevron; the list opens
// over the button with the current item aligned to it and a check mark in its own gutter.
// Drop-in for <select>: same children (<option>, <optgroup>), value/defaultValue/onChange,
// and onChange receives { target: { value }, currentTarget: { value } }.
// A visually hidden native <select> (first in the DOM, carrying the aria-label) mirrors the
// value so forms, screen readers and DOM-level tests that set .value + "change" keep working.
import { Children, Fragment, isValidElement, useEffect, useId, useLayoutEffect, useRef, useState,
  type CSSProperties, type ReactNode } from "react";
import { createPortal } from "react-dom";

type Item = { kind: "option"; value: string; label: string; disabled: boolean; title?: string } | { kind: "group"; label: string };
type ChangeEvent = { target: { value: string }; currentTarget: { value: string } };

export interface SelectProps {
  value?: string | number;
  defaultValue?: string | number;
  onChange?: (event: ChangeEvent) => void;
  disabled?: boolean;
  className?: string;
  style?: CSSProperties;
  title?: string;
  id?: string;
  autoFocus?: boolean;
  "aria-label"?: string;
  children?: ReactNode;
  [data: `data-${string}`]: unknown;
}

function text(node: ReactNode): string {
  if (node == null || typeof node === "boolean") return "";
  if (typeof node === "string" || typeof node === "number") return String(node);
  if (Array.isArray(node)) return node.map(text).join("");
  if (isValidElement<{ children?: ReactNode }>(node)) return text(node.props.children);
  return "";
}

function collect(children: ReactNode, out: Item[] = []): Item[] {
  Children.forEach(children, (child) => {
    if (!isValidElement<any>(child)) return;
    if (child.type === Fragment) { collect(child.props.children, out); return; }
    if (child.type === "optgroup") {
      out.push({ kind: "group", label: String(child.props.label ?? "") });
      collect(child.props.children, out);
      return;
    }
    if (child.type === "option") {
      const label = text(child.props.children);
      out.push({ kind: "option", value: String(child.props.value ?? label), label, disabled: !!child.props.disabled || !!child.props.hidden, title: child.props.title });
    }
  });
  return out;
}

const ROW = 24;   // menu row height, keep in sync with .sel-menu .sel-item

export function Select({ value, defaultValue, onChange, disabled, className, style, title, id, autoFocus, children, ...rest }: SelectProps) {
  const label = rest["aria-label"];
  const data = Object.fromEntries(Object.entries(rest).filter(([k]) => k.startsWith("data-")));
  const items = collect(children);
  const [inner, setInner] = useState(defaultValue === undefined ? undefined : String(defaultValue));
  const current = value !== undefined ? String(value) : inner ?? items.find((i) => i.kind === "option")?.value ?? "";
  const selected = items.find((i) => i.kind === "option" && i.value === current) as Extract<Item, { kind: "option" }> | undefined;
  const [open, setOpen] = useState(false);
  const [active, setActive] = useState(-1);
  const button = useRef<HTMLButtonElement>(null);
  const native = useRef<HTMLSelectElement>(null);
  const listId = useId();

  const choose = (v: string) => {
    setOpen(false);
    button.current?.focus({ preventScroll: true });
    if (v === current) return;
    if (value === undefined) setInner(v);
    onChange?.({ target: { value: v }, currentTarget: { value: v } });
  };
  const optionIndexes = items.map((it, i) => (it.kind === "option" && !it.disabled ? i : -1)).filter((i) => i >= 0);
  const openMenu = () => {
    if (disabled || !optionIndexes.length) return;
    const at = items.findIndex((it) => it.kind === "option" && it.value === current);
    setActive(at >= 0 ? at : optionIndexes[0]);
    setOpen(true);
  };
  const move = (delta: number) => {
    const pos = optionIndexes.indexOf(active);
    const next = optionIndexes[Math.max(0, Math.min(optionIndexes.length - 1, (pos < 0 ? 0 : pos + delta)))];
    if (next !== undefined) setActive(next);
  };
  const typeahead = useRef({ text: "", at: 0 });
  const onKeyDown = (e: React.KeyboardEvent) => {
    e.stopPropagation();
    if (!open) {
      if (["ArrowDown", "ArrowUp", "Enter", " "].includes(e.key)) { e.preventDefault(); openMenu(); }
      return;
    }
    if (e.key === "Escape" || e.key === "Tab") { if (e.key === "Escape") e.preventDefault(); setOpen(false); return; }
    if (e.key === "ArrowDown") { e.preventDefault(); move(1); return; }
    if (e.key === "ArrowUp") { e.preventDefault(); move(-1); return; }
    if (e.key === "Home") { e.preventDefault(); setActive(optionIndexes[0]); return; }
    if (e.key === "End") { e.preventDefault(); setActive(optionIndexes[optionIndexes.length - 1]); return; }
    if (e.key === "Enter" || e.key === " ") {
      e.preventDefault();
      const it = items[active];
      if (it?.kind === "option" && !it.disabled) choose(it.value);
      return;
    }
    if (e.key.length === 1 && !e.ctrlKey && !e.metaKey && !e.altKey) {
      const now = performance.now();
      typeahead.current = { text: (now - typeahead.current.at < 700 ? typeahead.current.text : "") + e.key.toLowerCase(), at: now };
      const hit = optionIndexes.find((i) => (items[i] as { label: string }).label.toLowerCase().startsWith(typeahead.current.text));
      if (hit !== undefined) setActive(hit);
    }
  };
  useEffect(() => { if (autoFocus) button.current?.focus(); }, [autoFocus]);
  useEffect(() => { if (disabled) setOpen(false); }, [disabled]);

  return <span className={"sel" + (className ? " " + className : "") + (open ? " open" : "") + (disabled ? " disabled" : "")} style={style} title={title}>
    <select ref={native} className="sel-native" aria-label={label} value={current} disabled={disabled} tabIndex={-1}
      onChange={(e) => choose(e.target.value)}>
      {items.map((it, i) => it.kind === "option" ? <option key={i} value={it.value} disabled={it.disabled}>{it.label}</option> : null)}
    </select>
    <button ref={button} type="button" id={id} className="sel-btn" disabled={disabled} aria-label={label}
      aria-haspopup="listbox" aria-expanded={open} aria-controls={open ? listId : undefined} {...data}
      onPointerDown={(e) => { if (e.button === 0) { e.preventDefault(); if (open) setOpen(false); else openMenu(); button.current?.focus({ preventScroll: true }); } }}
      onKeyDown={onKeyDown} onBlur={() => setOpen(false)}>
      <span className="sel-label">{selected?.label ?? ""}</span>
      <svg className="sel-chevron" width="7" height="10" viewBox="0 0 7 10" aria-hidden="true">
        <path d="M1 3.6 3.5 1.2 6 3.6M1 6.4 3.5 8.8 6 6.4" fill="none" stroke="currentColor" strokeWidth="1.3" strokeLinecap="round" strokeLinejoin="round" />
      </svg>
    </button>
    {open && button.current && <SelectMenu id={listId} anchor={button.current} items={items} current={current} active={active}
      setActive={setActive} choose={choose} close={() => setOpen(false)} />}
  </span>;
}

function SelectMenu({ id, anchor, items, current, active, setActive, choose, close }: {
  id: string; anchor: HTMLElement; items: Item[]; current: string; active: number;
  setActive: (i: number) => void; choose: (v: string) => void; close: () => void;
}) {
  const ref = useRef<HTMLDivElement>(null);
  const [pos, setPos] = useState<{ left: number; top: number; minWidth: number; maxHeight: number } | null>(null);
  // macOS: the list opens over the button with the selected row exactly on top of it.
  useLayoutEffect(() => {
    const r = anchor.getBoundingClientRect();
    const menu = ref.current;
    const pad = 5, margin = 8;
    const selectedIndex = Math.max(0, items.findIndex((it) => it.kind === "option" && it.value === current));
    const height = Math.min(items.length * ROW + pad * 2, window.innerHeight - margin * 2);
    let top = r.top + r.height / 2 - (pad + selectedIndex * ROW + ROW / 2);
    top = Math.max(margin, Math.min(window.innerHeight - margin - height, top));
    const width = Math.max(r.width + 16, menu?.offsetWidth ?? 0);
    const left = Math.max(margin, Math.min(window.innerWidth - margin - width, r.left - 14));
    setPos({ left, top, minWidth: r.width + 16, maxHeight: window.innerHeight - margin * 2 });
  }, [anchor, items.length, current]);
  useLayoutEffect(() => {
    const row = ref.current?.querySelector<HTMLElement>(`[data-index="${active}"]`);
    row?.scrollIntoView({ block: "nearest" });
  }, [active, pos]);
  useEffect(() => {
    const away = (e: Event) => { if (!ref.current?.contains(e.target as Node) && !anchor.contains(e.target as Node)) close(); };
    const resize = () => close();
    window.addEventListener("pointerdown", away, true);
    window.addEventListener("resize", resize);
    window.addEventListener("blur", resize);
    return () => { window.removeEventListener("pointerdown", away, true); window.removeEventListener("resize", resize); window.removeEventListener("blur", resize); };
  }, [anchor, close]);
  return createPortal(<div ref={ref} id={id} role="listbox" className="sel-menu"
    style={pos ? { left: pos.left, top: pos.top, minWidth: pos.minWidth, maxHeight: pos.maxHeight } : { visibility: "hidden" }}
    onPointerDown={(e) => e.preventDefault()}>
    {items.map((it, i) => it.kind === "group"
      ? <div key={i} className="sel-group" role="presentation">{it.label}</div>
      : <div key={i} data-index={i} role="option" aria-selected={it.value === current} aria-disabled={it.disabled || undefined}
          className={"sel-item" + (i === active ? " active" : "") + (it.disabled ? " disabled" : "")} title={it.title}
          onPointerEnter={() => { if (!it.disabled) setActive(i); }}
          onClick={() => { if (!it.disabled) choose(it.value); }}>
          <span className="sel-check">{it.value === current ? <svg width="10" height="8" viewBox="0 0 10 8" aria-hidden="true">
            <path d="M1 4.2 3.8 7 9 1" fill="none" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" strokeLinejoin="round" /></svg> : null}</span>
          <span className="sel-text">{it.label}</span>
        </div>)}
  </div>, document.body);
}
