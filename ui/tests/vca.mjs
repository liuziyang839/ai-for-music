import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";
const require = createRequire(import.meta.url);
globalThis.vcaCalls = [];
globalThis.vcaTransport = {};
globalThis.vcaTracks = [
  { id: "member", name: "成员", kind: "audio", clips: [], gainDb: -12, vcaControllers: [{ id: "child", name: "子 VCA" }], effectiveGainDb: -18 },
  { id: "child", name: "子 VCA", kind: "vca", clips: [], gainDb: -6, vcaMembers: ["member"] },
  { id: "parent", name: "父 VCA", kind: "vca", clips: [], gainDb: 0, vcaMembers: ["child"] },
];
globalThis.vcaState = { session: { tracks: globalThis.vcaTracks }, selectedTrackId: "member", selectedClipIds: [],
  selectTrack: (id) => { globalThis.vcaSelected = id; } };
const output = await build({
  entryPoints: [fileURLToPath(new URL("../src/components/VcaControls.tsx", import.meta.url))],
  bundle: true, write: false, format: "cjs", platform: "node", jsx: "automatic",
  external: ["react", "react/jsx-runtime"],
  plugins: [{ name: "fixtures", setup(b) {
    b.onResolve({ filter: /^(react|\.\.\/store|\.\.\/lib\/music|\.\/Controls|\.\/Menu|\.\/AutomationMode)$/ }, (args) => ({ path: args.path, namespace: "fixture" }));
    b.onLoad({ filter: /.*/, namespace: "fixture" }, ({ path }) => ({ contents:
      path === "react" ? "export const useRef=()=>globalThis.vcaRef=({current:{textContent:''}});export const useEffect=(effect)=>{effect()?.();};" :
      path.endsWith("store") ? "export const cmd=(...args)=>{globalThis.vcaCalls.push(args);return Promise.resolve({vcaId:'new'});};export const useStore={getState:()=>globalThis.vcaState};export const transportRef={current:globalThis.vcaTransport};" :
      path.endsWith("music") ? "export const formatDb=(value)=>String(value);" :
      path.endsWith("Menu") ? "export const openMenu=(_,items)=>{globalThis.vcaMenu=items;};" :
      path.endsWith("Controls") ? "export function Fader(){return null;}" : "export function AutomationMode(){return null;}"
    }));
  } }],
});
const m = { exports: {} };
new Function("require", "module", "exports", output.outputFiles[0].text)(require, m, m.exports);
const { createVca, vcaMembershipItems, VcaStrip, VcaMembership, EffectiveLevel } = m.exports;
const [member, child, parent] = globalThis.vcaTracks;
vcaMembershipItems(member)[0].action();
assert.deepEqual(globalThis.vcaCalls.pop(), ["vca.unassign", { vcaId: "child", trackIds: ["member"] }]);
vcaMembershipItems(parent)[0].action();
assert.deepEqual(globalThis.vcaCalls.pop(), ["vca.assign", { vcaId: "parent", trackIds: ["member"] }]);
assert.match(VcaMembership({ track: member }).props.title, /子 VCA/);
const strip = VcaStrip({ track: child, selected: true });
const findLive = (node) => {
  if (!node || typeof node !== "object") return undefined;
  if (Array.isArray(node)) { for (const item of node) { const hit = findLive(item); if (hit) return hit; } return undefined; }
  return node.props?.live ? node : findLive(node.props?.children);
};
const fader = findLive(strip.props.children);
assert.deepEqual(fader.props.live, { method: "vca.gain", params: { vcaId: "child" } });
assert.equal(fader.props.maximumDb, 12);
fader.props.onCommit(-9);
assert.deepEqual(globalThis.vcaCalls.pop(), ["vca.gain", { vcaId: "child", db: -9 }]);
strip.props.onContextMenu({});
globalThis.vcaMenu[1].action();
assert.deepEqual(globalThis.vcaCalls.pop(), ["vca.combine", { vcaId: "child" }]);
globalThis.vcaMenu[2].action();
assert.deepEqual(globalThis.vcaCalls.pop(), ["vca.delete", { vcaId: "child" }]);
await createVca();
assert.deepEqual(globalThis.vcaCalls.pop(), ["vca.create", { name: "VCA 3", trackIds: ["member"] }]);
assert.equal(globalThis.vcaSelected, "new");
EffectiveLevel({ track: member });
assert.equal(globalThis.vcaRef.current.textContent, "有效 -18");
EffectiveLevel({ track: { ...member, vcaGainLimited: true } });
assert.equal(globalThis.vcaRef.current.textContent, "已达 VCA 增益上限");
globalThis.vcaTransport.vcaGainLimited = [member.id];
EffectiveLevel({ track: member });
assert.equal(globalThis.vcaRef.current.textContent, "已达 VCA 增益上限");
globalThis.vcaTransport.vcaGainLimited = [];
globalThis.vcaTransport.effectiveGains = { [member.id]: 24 };
EffectiveLevel({ track: member });
assert.equal(globalThis.vcaRef.current.textContent, "有效 24");
console.log("VCA membership, nesting, live fader, combine, delete and create passed");
