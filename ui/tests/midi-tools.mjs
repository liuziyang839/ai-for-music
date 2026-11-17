import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";
import { selectShim } from "./select-shim.mjs";
const require = createRequire(import.meta.url);
const compile = async (relative, plugins = []) => {
  const result = await build({ entryPoints: [fileURLToPath(new URL(relative, import.meta.url))], bundle: true, write: false,
    format: "cjs", platform: "node", jsx: "automatic", external: ["react/jsx-runtime"], plugins: [selectShim, ...plugins] });
  const module = { exports: {} };
  new Function("require", "module", "exports", result.outputFiles[0].text)(require, module, module.exports);
  return module.exports;
};
const lib = await compile("../src/lib/midiTools.ts");
const scales = {
  off: [], major: [0,2,4,5,7,9,11], minor: [0,2,3,5,7,8,10], dorian: [0,2,3,5,7,9,10],
  phrygian: [0,1,3,5,7,8,10], lydian: [0,2,4,6,7,9,11], mixolydian: [0,2,4,5,7,9,10],
  locrian: [0,1,3,5,6,8,10], harmonic: [0,2,3,5,7,8,11], melodic: [0,2,3,5,7,9,11],
  pentaMajor: [0,2,4,7,9], pentaMinor: [0,3,5,7,10], blues: [0,3,5,6,7,10],
};
let combinations = 0;
for (let root = 0; root < 12; root++) for (const [mode, intervals] of Object.entries(scales)) {
  const scale = { root, mode, fold: true, snap: true };
  const pitches = Array.from({ length: 128 }, (_, n) => n).filter(n => !intervals.length || intervals.includes((n-root+120)%12));
  assert.deepEqual(lib.pitchRows(scale), [...pitches].reverse());
  for (let pitch = 0; pitch < 128; pitch++) {
    const expected = pitches.reduce((a, b) => Math.abs(b-pitch) < Math.abs(a-pitch) ? b : a);
    assert.equal(lib.snapPitch(pitch, scale), expected, `${root}/${mode}/${pitch}`);
    assert.equal(lib.inScale(pitch, scale), pitches.includes(pitch));
    assert.equal(lib.movePitch(pitch, 1, scale), pitches.find(p => p > pitch) ?? pitch);
    assert.equal(lib.movePitch(pitch, -1, scale), [...pitches].reverse().find(p => p < pitch) ?? pitch);
  }
  combinations++;
}
const note = (pitch, startBeat, lengthBeats=.25) => ({ pitch, startBeat, lengthBeats, velocity: 90 });
const clip = (id, startBeat, notes, extra={}) => ({ id, type: "midi", name: id, startBeat, lengthBeats: 4, offsetBeats: 0, muted: false, notes, ...extra });
const active = clip("active", 4, [note(60, 0)]);
const same = clip("same", 4, [note(67, .75)]);
const other = clip("other", 3.5, [note(64, .75), note(62, 0, 1)]);
const loop = clip("loop", 6, [], { looped: true, sourceNotes: [note(72, .25)], loopStartBeat: 0, loopLengthBeats: 1 });
const session = { revision: 10, midiEditor: { root: 0, mode: "major", fold: false, snap: true, referenceMode: "auto", referenceTrackIds: [] },
  tracks: [{ id: "t1", color: "#ee8844", name: "Lead", clips: [active, same] },
    { id: "t2", color: "#4488ee", name: "Guide", clips: [other, loop] }], loop: { enabled: false, startBeat: 0, endBeat: 4 } };
let refs = lib.referenceNotes(session, active, "t1", []);
assert.deepEqual(refs.map(n => [n.clipId, n.pitch, n.startBeat, n.lengthBeats]), [
  ["other", 64, .25, .25], ["other", 62, 0, .5], ["loop", 72, 2.25, .25], ["loop", 72, 3.25, .25],
]);
assert.ok(refs.every(n => n.editable === false && n.trackId === "t2"));
refs = lib.referenceNotes({ ...session, midiEditor: { ...session.midiEditor, referenceMode: "off" } }, active, "t1", ["active", "same"]);
assert.deepEqual(refs.map(n => n.clipId), ["same"]);
const overridden = { ...active, scale: { root: 9, mode: "minor", fold: true, snap: false, inherited: false } };
assert.equal(lib.effectiveScale(session, overridden).root, 9);
assert.equal(lib.effectiveScale(session, { ...overridden, scale: { ...overridden.scale, inherited: true } }).root, 0);

const calls = [], states = [], listeners = new Map(), canvases = [];
let cursor = 0;
const state = { session, selectedClipIds: ["active", "same", "other"], editClipId: "active", snap: .25, tool: "pointer", harmonyGuide: false,
  toast: () => {}, set: patch => Object.assign(state, patch), selectClips: (ids, editId) => Object.assign(state, { selectedClipIds: ids, editClipId: editId }) };
globalThis.midiFixture = { state, calls, canvases,
  hook: initial => { const i = cursor++; if (!(i in states)) states[i] = typeof initial === "function" ? initial() : initial;
    return [states[i], patch => { states[i] = typeof patch === "function" ? patch(states[i]) : patch; }]; },
  ref: initial => { const i = cursor++; if (!(i in states)) states[i] = { current: initial }; return states[i]; },
};
globalThis.window = { addEventListener: (kind, fn) => listeners.set(kind, fn), removeEventListener: () => {} };
globalThis.document = { documentElement: { style: { setProperty: () => {} } } };
const fixture = { name: "midi-editor-fixture", setup(b) {
  b.onResolve({ filter: /^react$/ }, () => ({ path: "react", namespace: "fixture" }));
  b.onResolve({ filter: /^react-dom$/ }, () => ({ path: "portal", namespace: "fixture" }));
  b.onResolve({ filter: /\/store$/ }, () => ({ path: "store", namespace: "fixture" }));
  b.onResolve({ filter: /\/lib\/canvas$/ }, () => ({ path: "canvas", namespace: "fixture" }));
  b.onResolve({ filter: /^\.\/Menu$/ }, () => ({ path: "menu", namespace: "fixture" }));
  b.onResolve({ filter: /^\.\/(Groove|Harmony|Articulations|LogicalEditor)$/ }, () => ({ path: "aux", namespace: "fixture" }));
  b.onLoad({ filter: /.*/, namespace: "fixture" }, ({ path }) => ({ contents: {
    react: `const f=globalThis.midiFixture; export const useState=f.hook, useRef=f.ref; export const useMemo=fn=>fn(); export const memo=fn=>fn; export const useEffect=fn=>{fn()}; export default {};`,
    portal: `export const createPortal=children=>children;`,
    store: `const f=globalThis.midiFixture; export const useStore=Object.assign(fn=>fn(f.state),{getState:()=>f.state,setState:p=>Object.assign(f.state,p)});
      export const cmd=async(m,p)=>{f.calls.push([m,p]);return f.response??true}; export const backend={request:async(m,p)=>{f.calls.push([m,p]);return {ok:true,result:true}}};
      export const transportRef={current:{positionBeats:4,playing:false}}; export const findSceneCell=()=>undefined; export const openDrums=()=>{}; export const openPattern=()=>{};`,
    canvas: `const f=globalThis.midiFixture; export const useCanvas=fn=>{f.canvases.push(fn);return {current:null}};
      export const roundRect=(ctx,...args)=>ctx.rect(...args); export const dragPointer=(_e,move,end)=>{
        if(f.pointerMove)move(f.pointerMove.dx,f.pointerMove.dy,{shiftKey:false,altKey:false}); end?.(f.pointerMove?.dx??0,f.pointerMove?.dy??0)};`,
    menu: `export const openMenu=(_e,items)=>globalThis.midiFixture.calls.push(['menu',items]);`,
    aux: `export const openGroove=()=>{}, openHarmony=()=>{}, ArticulationLane=()=>null, openLogicalEditor=()=>{};`,
  }[path] }));
} };
const roll = await compile("../src/components/PianoRoll.tsx", [fixture]);
const find = (node, predicate) => node == null || typeof node !== "object" ? [] : Array.isArray(node) ? node.flatMap(n => find(n, predicate))
  : [...(predicate(node) ? [node] : []), ...find(node.props?.children, predicate)];
const render = () => {
  cursor = 0; canvases.length = 0;
  const editor = roll.PianoRoll({ toolbar: {} });
  const tree = editor.type(editor.props);
  const grid = find(tree, n => n.props?.className === "roll-grid")[0];
  grid.ref.current = { getBoundingClientRect: () => ({ left: 0, top: 0 }), clientHeight: 300 };
  return { tree, grid };
};
let { tree, grid } = render();
const switcher = find(tree, n => n.props?.["aria-label"] === "当前可编辑片段")[0];
assert.ok(switcher);
switcher.props.onChange({ target: { value: "other" } });
assert.equal(state.editClipId, "other"); assert.equal(state.selectedTrackId, "t2");
assert.deepEqual(state.selectedClipIds, ["active", "same", "other"]);
state.editClipId = "active";
({ tree, grid } = render());
const drawing = [];
const ctx = new Proxy({ createLinearGradient: () => ({ addColorStop: () => {} }), fillText: (...args) => drawing.push(["text", ...args]),
  rect: (...args) => drawing.push(["rect", ...args]), fill: () => drawing.push(["fill", ctx.fillStyle]), measureText: () => ({ width: 10 }) },
  { get: (target, key) => key in target ? target[key] : () => {} });
canvases[0](ctx, 800, 300);
assert.ok(drawing.some(d => d[0] === "fill" && String(d[1]).includes("0.25")), "reference notes are translucent");
const event = { button: 2, clientX: .3 * 160, clientY: (60-64)*14+150, preventDefault: () => {} };
grid.props.onPointerDown(event);
assert.equal(calls.filter(c => c[0] === "midi.set_notes").length, 0, "a reference note cannot be deleted");
const keyEvent = key => ({ key, target: { closest: () => null }, ctrlKey: false, altKey: false, preventDefault: () => {}, stopImmediatePropagation: () => {} });
listeners.get("keydown")(keyEvent("q"));
assert.equal(calls.at(-1)[0], "midi.quantize", "Q uses the native timing-preserving path");
listeners.get("keydown")({ ...keyEvent("q"), ctrlKey: true, altKey: true });
assert.equal(state.midiToolsView.page, "quantize");
state.midiToolsView = null;
listeners.get("keydown")({ ...keyEvent("a"), ctrlKey: true });
render();
active.notes = [{ ...active.notes[0], startBeat: .25, noteId: "selected-native-note" }];
globalThis.midiFixture.response = { clipId: "active", noteIds: ["selected-native-note"] };
listeners.get("keydown")(keyEvent("q"));
await new Promise(resolve => setTimeout(resolve, 0));
render(); render();
globalThis.midiFixture.response = true;
listeners.get("keydown")({ ...keyEvent("r"), ctrlKey: true, altKey: true });
assert.deepEqual(calls.at(-1), ["midi.restore_timing", { clipId: "active", noteIndices: [0] }], "native tools retain the selected note after timing changes");
active.notes = [...active.notes, note(61, 2)];
render();
canvases[0](ctx, 800, 300);
assert.ok(drawing.some(d => d[0] === "text" && d[1] === "!"), "out-of-scale notes have a visible marker");
active.notes = [note(61, 1)];
session.midiEditor = { ...session.midiEditor, fold: true, snap: false };
render(); ({ grid } = render());
drawing.length = 0; canvases[0](ctx, 800, 300);
const rectangle = drawing.filter(d => d[0] === "rect").at(-1);
globalThis.midiFixture.pointerMove = { dx: 80, dy: 0 };
grid.props.onPointerDown({ button: 0, clientX: rectangle[1] + rectangle[3]/2, clientY: rectangle[2] + 6, ctrlKey: false });
globalThis.midiFixture.pointerMove = null;
const foldedMove = calls.filter(c => c[0] === "midi.set_notes").at(-1)[1].notes[0];
assert.equal(foldedMove.pitch, 61, "horizontal dragging in fold mode preserves an out-of-scale pitch when snap is off");
assert.equal(foldedMove.startBeat, 1.5);
const tools = await compile("../src/components/MidiTools.tsx", [fixture]);
const menu = tools.midiToolItems(active, ["active", "same"]);
for (const label of ["量化设置…", "恢复原始时值", "音阶量化", "人性化…", "连奏与固定长度…", "力度工具…", "扫弦…", "琶音器…", "合并所选 MIDI 片段", "按范围切分…"])
  assert.ok(menu.some(item => item.label === label), label);
console.log(JSON.stringify({ passed: true, scaleCombinations: combinations, pitchCases: combinations*128,
  references: "translucent, time-clipped, loop-expanded, readonly", clipSwitching: true, nativeQuantize: true, selectionRetained: true, scaleMarkers: true, foldedDrag: true, menuEntries: true }));
