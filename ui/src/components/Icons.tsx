// Small hand-tuned 16px stroke icon set.
import type { SVGProps } from "react";

type P = SVGProps<SVGSVGElement> & { size?: number };
const base = (size = 16): SVGProps<SVGSVGElement> => ({
  width: size, height: size, viewBox: "0 0 16 16", fill: "none", stroke: "currentColor",
  strokeWidth: 1.5, strokeLinecap: "round", strokeLinejoin: "round",
});

export const Play = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M5 3.5v9l7-4.5z" fill="currentColor" stroke="none" /></svg>;
export const Stop = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="4" y="4" width="8" height="8" rx="1" fill="currentColor" stroke="none" /></svg>;
export const Record = ({ size, ...p }: P) => <svg {...base(size)} {...p}><circle cx="8" cy="8" r="4.2" fill="currentColor" stroke="none" /></svg>;
export const ToStart = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M4 3.5v9" /><path d="M12.5 3.5v9L6 8z" fill="currentColor" stroke="none" /></svg>;
export const Loop = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M3 7V6a2 2 0 0 1 2-2h7.5" /><path d="M10.5 2l2 2-2 2" /><path d="M13 9v1a2 2 0 0 1-2 2H3.5" /><path d="M5.5 14l-2-2 2-2" /></svg>;
export const Metronome = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M6 2.5h4l2.5 11h-9z" /><path d="M8 10l4-6" /></svg>;
export const Undo = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M5 6.5h5a3 3 0 0 1 0 6H7" /><path d="M7.5 4l-2.5 2.5L7.5 9" /></svg>;
export const Redo = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M11 6.5H6a3 3 0 0 0 0 6h3" /><path d="M8.5 4l2.5 2.5L8.5 9" /></svg>;
export const Lock = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="4" y="7.5" width="8" height="6" rx="1.2" /><path d="M5.8 7.5V5.6a2.2 2.2 0 0 1 4.4 0v1.9" /></svg>;
export const Unlock = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="4" y="7.5" width="8" height="6" rx="1.2" /><path d="M5.8 7.5V5.6a2.2 2.2 0 0 1 4.3-.6" /></svg>;
export const Plus = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M8 3.5v9M3.5 8h9" /></svg>;
export const Search = ({ size, ...p }: P) => <svg {...base(size)} {...p}><circle cx="7" cy="7" r="4" /><path d="M10 10l3 3" /></svg>;
export const Folder = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M2.5 4.5a1 1 0 0 1 1-1h3l1.5 1.5h4.5a1 1 0 0 1 1 1v6a1 1 0 0 1-1 1h-9a1 1 0 0 1-1-1z" /></svg>;
export const Layers = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="m2.5 5.5 5.5-3 5.5 3-5.5 3zM2.5 8.5l5.5 3 5.5-3M2.5 11.5l5.5 3 5.5-3" /></svg>;
export const Save = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M3 3.5a.5.5 0 0 1 .5-.5h7.3l2.2 2.2v7.3a.5.5 0 0 1-.5.5h-9a.5.5 0 0 1-.5-.5z" /><path d="M5.5 3v3h4V3M5 13v-3.5h6V13" /></svg>;
export const FileNew = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M4 2.5h5l3 3v8H4z" /><path d="M9 2.5v3h3" /></svg>;
export const Export = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M8 2.5v7.5M5 5.5l3-3 3 3" /><path d="M3 9.5v3h10v-3" /></svg>;
export const Power = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M8 2.5v5" /><path d="M4.8 4.6a4.5 4.5 0 1 0 6.4 0" /></svg>;
export const X = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M4.5 4.5l7 7M11.5 4.5l-7 7" /></svg>;
export const Pedal = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M5.5 2.5h5l-1 7h-3z" /><path d="M4 13.5h8" /><path d="M8 9.5v4" /></svg>;
export const Maximize = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M9.5 2.5h4v4M6.5 13.5h-4v-4M13.5 2.5 9 7M2.5 13.5 7 9" /></svg>;
export const Restore = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M13.5 6.5h-4v-4M2.5 9.5h4v4M9.5 6.5 14 2M6.5 9.5 2 14" /></svg>;
export const Window = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="2.5" y="3.5" width="11" height="9" rx="1.5" /><path d="M2.5 6h11" /></svg>;
export const Piano = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="2.5" y="3" width="11" height="10" rx="1" /><path d="M5.5 3v6M8 3v6M10.5 3v6M5.5 9v4M8 9v4M10.5 9v4" /></svg>;
export const Sliders = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M4 2.5v11M8 2.5v11M12 2.5v11" /><rect x="2.5" y="8.5" width="3" height="2" rx=".5" fill="currentColor" /><rect x="6.5" y="4.5" width="3" height="2" rx=".5" fill="currentColor" /><rect x="10.5" y="9.5" width="3" height="2" rx=".5" fill="currentColor" /></svg>;
export const Sidebar = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="2.5" y="3" width="11" height="10" rx="1.5" /><path d="M6 3v10" /></svg>;
export const SidebarRight = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="2.5" y="3" width="11" height="10" rx="1.5" /><path d="M10 3v10" /></svg>;
export const Panel = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="2.5" y="3" width="11" height="10" rx="1.5" /><path d="M2.5 9.5h11" /></svg>;
export const Sparkle = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M8 2l1.3 3.7L13 7l-3.7 1.3L8 12l-1.3-3.7L3 7l3.7-1.3z" fill="currentColor" stroke="none" /><path d="M12.5 11.5l.5 1.5 1.5.5-1.5.5-.5 1.5-.5-1.5-1.5-.5 1.5-.5z" fill="currentColor" stroke="none" /></svg>;
export const Wave = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M2 8h1.5M4.5 5v6M7 3v10M9.5 6v4M12 4.5v7M14 8h0" /></svg>;
export const Freeze = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M8 2v12M2.8 5l10.4 6M2.8 11l10.4-6M6.5 3.5 8 5l1.5-1.5M6.5 12.5 8 11l1.5 1.5" /></svg>;
export const Midi = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="3" y="4" width="4" height="2" rx=".6" fill="currentColor" stroke="none" /><rect x="7" y="7" width="5" height="2" rx=".6" fill="currentColor" stroke="none" /><rect x="5" y="10" width="4" height="2" rx=".6" fill="currentColor" stroke="none" /></svg>;
export const Magnet = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M4 3v5a4 4 0 0 0 8 0V3" /><path d="M4 5.5h2.5M9.5 5.5H12M6.5 3v5a1.5 1.5 0 0 0 3 0V3" /></svg>;
export const Follow = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M3 8h8" /><path d="M8.5 5l3 3-3 3" /><path d="M13.5 3v10" /></svg>;
export const Chevron = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M6 4l4 4-4 4" /></svg>;
export const Grip = ({ size, ...p }: P) => <svg {...base(size)} {...p}><circle cx="6" cy="5" r=".6" fill="currentColor" /><circle cx="10" cy="5" r=".6" fill="currentColor" /><circle cx="6" cy="8" r=".6" fill="currentColor" /><circle cx="10" cy="8" r=".6" fill="currentColor" /><circle cx="6" cy="11" r=".6" fill="currentColor" /><circle cx="10" cy="11" r=".6" fill="currentColor" /></svg>;
export const Scan = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M2.5 5.5v-2a1 1 0 0 1 1-1h2M10.5 2.5h2a1 1 0 0 1 1 1v2M13.5 10.5v2a1 1 0 0 1-1 1h-2M5.5 13.5h-2a1 1 0 0 1-1-1v-2M4.5 8h7" /></svg>;
export const Trash = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M3 4.5h10M6.5 4.5V3h3v1.5M4.5 4.5l.6 8.5h5.8l.6-8.5" /></svg>;
export const Cpu = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="4" y="4" width="8" height="8" rx="1" /><path d="M6.5 2v2M9.5 2v2M6.5 12v2M9.5 12v2M2 6.5h2M2 9.5h2M12 6.5h2M12 9.5h2" /></svg>;
export const Pointer = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M4 2.5l8 5.2-3.6.8 2 3.9-1.6.8-2-3.9L4 11.8z" fill="currentColor" stroke="none" /></svg>;
export const Pencil = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M3 13l.6-2.9 7.3-7.3 2.3 2.3-7.3 7.3z" /><path d="M9.5 4.2l2.3 2.3" /></svg>;
export const Scissors = ({ size, ...p }: P) => <svg {...base(size)} {...p}><circle cx="4.5" cy="11.5" r="1.8" /><circle cx="11.5" cy="11.5" r="1.8" /><path d="M5.8 10.2L11 2.5M10.2 10.2L5 2.5" /></svg>;
export const Eraser = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M6 13h7" /><path d="M2.8 9.7l6-6a1 1 0 0 1 1.4 0l2.1 2.1a1 1 0 0 1 0 1.4L7 13H5l-2.2-2.2a.8.8 0 0 1 0-1.1z" /><path d="M5.5 7l3.5 3.5" /></svg>;
export const MuteTool = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M3 6.2h2.2L8.5 3.5v9L5.2 9.8H3z" /><path d="M11 6l3 4M14 6l-3 4" /></svg>;
export const Help = ({ size, ...p }: P) => <svg {...base(size)} {...p}><circle cx="8" cy="8" r="5.5" /><path d="M6.4 6.3a1.7 1.7 0 0 1 3.2.6c0 1.1-1.6 1.4-1.6 2.4" /><circle cx="8" cy="11.2" r=".5" fill="currentColor" /></svg>;
export const Note = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M6.5 11.5V3.5l6-1.2v8" /><circle cx="5" cy="11.6" r="1.6" fill="currentColor" /><circle cx="11" cy="10.4" r="1.6" fill="currentColor" /></svg>;
export const Plug = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M5.5 2.5v3M10.5 2.5v3" /><path d="M3.5 5.5h9v2a4.5 4.5 0 0 1-9 0z" /><path d="M8 12v1.5" /></svg>;
export const ZoomH = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M2.5 8h11M5 5.5L2.5 8 5 10.5M11 5.5l2.5 2.5-2.5 2.5" /></svg>;
export const ZoomV = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M8 2.5v11M5.5 5L8 2.5 10.5 5M5.5 11L8 13.5l2.5-2.5" /></svg>;
export const Gear = ({ size, ...p }: P) => <svg {...base(size)} {...p}><circle cx="8" cy="8" r="2.2" /><path d="M8 1.8v1.7M8 12.5v1.7M14.2 8h-1.7M3.5 8H1.8M12.4 3.6l-1.2 1.2M4.8 11.2l-1.2 1.2M12.4 12.4l-1.2-1.2M4.8 4.8L3.6 3.6" /></svg>;
export const Palette = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M8 2.5a5.5 5.5 0 1 0 0 11c.9 0 1.3-.6 1.1-1.3-.3-.9.2-1.7 1.2-1.7h1.2a2 2 0 0 0 2-2A5.8 5.8 0 0 0 8 2.5z" /><circle cx="5.2" cy="7" r=".8" fill="currentColor" /><circle cx="7.4" cy="4.9" r=".8" fill="currentColor" /><circle cx="10.4" cy="5.6" r=".8" fill="currentColor" /></svg>;
export const Chain = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="1.8" y="4.5" width="4.5" height="7" rx="1" /><rect x="9.7" y="4.5" width="4.5" height="7" rx="1" /><path d="M6.3 8h3.4" /></svg>;
export const Flag = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M4 13.5V2.5m0 .8h8.5l-2 2.8 2 2.7H4" /></svg>;
export const Grid = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="2.5" y="3" width="11" height="10" rx="1.3" /><path d="M2.5 8h11M8 3v10" /></svg>;
export const Headphones = ({ size, ...p }: P) => <svg {...base(size)} {...p}><path d="M2.5 11V8.5a5.5 5.5 0 0 1 11 0V11" /><rect x="2" y="9.5" width="3" height="4" rx="1" /><rect x="11" y="9.5" width="3" height="4" rx="1" /></svg>;
export const Keyboard = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="1.5" y="4" width="13" height="8" rx="1.3" /><path d="M4 6.5h.01M6.5 6.5h.01M9 6.5h.01M11.5 6.5h.01M4.5 9.5h7" /></svg>;
export const Pads = ({ size, ...p }: P) => <svg {...base(size)} {...p}><rect x="2" y="3" width="5" height="4.5" rx="1" /><rect x="9" y="3" width="5" height="4.5" rx="1" /><rect x="2" y="9.5" width="5" height="4.5" rx="1" /><rect x="9" y="9.5" width="5" height="4.5" rx="1" /></svg>;
