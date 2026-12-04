import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
const built = await build({ entryPoints: [fileURLToPath(new URL("../src/lib/snap.ts", import.meta.url))], bundle: true,
  write: false, platform: "node", format: "cjs" });
const module = { exports: {} };
// lib/music pulls in the theme, which touches the DOM and storage when it loads.
globalThis.document ??= { documentElement: { style: { setProperty() {} }, dataset: {} } };
globalThis.localStorage ??= { getItem: () => null, setItem() {}, removeItem() {} };
new Function("require", "module", "exports", built.outputFiles[0].text)(require, module, module.exports);
const s = module.exports;
const near = (a, b, message) => assert.ok(Math.abs(a - b) < 1e-9, `${message}: ${a} vs ${b}`);

// Auto grid: the finest grid at least 12 px wide.
assert.equal(s.effectiveGrid(0.25, false, 5), 0.25, "fixed grid ignores the zoom");
assert.equal(s.effectiveGrid(1, true, 100), 0.125, "100 px/beat: 1/32 is 12.5 px");
assert.equal(s.effectiveGrid(1, true, 30), 0.5, "30 px/beat: 1/8 is 15 px, 1/16 only 7.5");
assert.equal(s.effectiveGrid(1, true, 1), 4, "very zoomed out: bars");

// Session: 4/4 then 3/4 from beat 8; clips, a marker and the loop are events.
const session = {
  timeSignatureMap: [{ beat: 0, numerator: 4, denominator: 4 }, { beat: 8, numerator: 3, denominator: 4 }],
  markers: [{ id: "m", name: "Chorus", color: "#fff", startBeat: 10.5, endBeat: null }],
  loop: { enabled: true, startBeat: 2, endBeat: 6 },
  tracks: [{ id: "t", clips: [{ id: "a", startBeat: 0, lengthBeats: 3 }, { id: "b", startBeat: 5.25, lengthBeats: 1.5 }] }],
};
const events = s.eventBeats(session, ["b"], 7.75);
assert.deepEqual(events, [0, 2, 3, 6, 7.75, 10.5], "clip edges (minus the dragged one), loop, playhead and marker");

// Points: an event within 8 px wins over the grid; farther away the grid applies.
const ctx = { grid: 1, session, pixelsPerBeat: 40, events };
near(s.snapPoint(10.4, ctx), 10.5, "4 px from the marker");
near(s.snapPoint(10.1, ctx), 10, "16 px away: grid");
near(s.snapPoint(10.1, { ...ctx, events: undefined }), 10, "events off");

// Moves: either edge may meet an event, the closer one wins.
near(s.snapMove(4.6, 1, 1.5, ctx), 4.5, "end edge reaches the loop end at 6");
near(s.snapMove(2.1, 1, 1.5, ctx), 2, "start edge meets the loop start");
near(s.snapMove(4.3, 1, 1, { ...ctx, events: [] }), 4, "no events: plain grid");

// Relative grid: a clip at 1.25 moved by about 2 beats lands at 3.25, keeping its offset.
near(s.snapMove(3.4, 1.25, 1, { grid: 1, session, pixelsPerBeat: 40, relative: true }), 3.25, "relative keeps the offset");
near(s.snapMove(3.4, 1.25, 1, { grid: 1, session, pixelsPerBeat: 40 }), 3, "absolute snaps the start");
// Relative bars use the bar length where the clip starts: 3/4 from beat 8.
near(s.snapMove(11.6, 8.5, 1, { grid: 4, session, pixelsPerBeat: 40, relative: true }), 11.5, "one 3/4 bar later");
// Triplet grid: 1/8T = 1/3 beat.
near(s.snapMove(0.7, 0, 1, { grid: 1 / 3, session, pixelsPerBeat: 40 }), 2 / 3, "1/8T grid");
near(s.snapMove(0.4, 0, 1, { grid: 0, session, pixelsPerBeat: 40 }), 0.4, "grid off, no events: free");
console.log("Snapping: auto grid, events, edge magnetism, relative grid (incl. 3/4 bars) and triplets passed");
