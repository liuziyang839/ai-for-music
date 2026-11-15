// Track list: modifier selection, selection-wide buttons and drag-to-reorder planning.
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const calls = [];
const tracks = ["A", "B", "C", "D", "E", "F"].map((name, index) => ({ id: name.toLowerCase(), name, kind: "instrument", folderId: null }));
tracks.splice(3, 0, { id: "fold", name: "Folder", kind: "folder", folderId: null });
globalThis.trackListState = { session: { tracks }, selectedTrackId: null, selectedTrackIds: [] };
const stub = `
const listeners = new Set();
export const useStore = Object.assign((sel) => sel(globalThis.trackListState), {
  getState: () => ({ ...globalThis.trackListState,
    selectTrack: (id) => Object.assign(globalThis.trackListState, { selectedTrackId: id, selectedTrackIds: id ? [id] : [] }),
    selectTracks: (ids, primary) => {
      const unique = [...new Set(ids)];
      const focus = primary !== undefined ? primary : unique.at(-1) ?? null;
      Object.assign(globalThis.trackListState, { selectedTrackIds: focus && !unique.includes(focus) ? [...unique, focus] : unique, selectedTrackId: focus });
    } }),
});
export async function cmd(method, params) {
  globalThis.trackListCalls.push([method, params]);
  const list = globalThis.trackListState.session.tracks;
  if (method === "track.move") { const from = list.findIndex((t) => t.id === params.trackId); const [t] = list.splice(from, 1); list.splice(params.index, 0, t); }
  if (method === "folder.add_tracks") for (const id of params.trackIds) list.find((t) => t.id === id).folderId = params.folderId;
  if (method === "folder.remove_tracks") for (const id of params.trackIds) list.find((t) => t.id === id).folderId = null;
  return true;
}
export function selectionFor(id) { const ids = globalThis.trackListState.selectedTrackIds; return ids.length > 1 && ids.includes(id) ? ids : [id]; }
`;
globalThis.trackListCalls = calls;
const out = await build({ entryPoints: [fileURLToPath(new URL("../src/lib/trackDrag.ts", import.meta.url))], bundle: true, write: false,
  platform: "node", format: "esm", plugins: [{ name: "store", setup(b) {
    b.onResolve({ filter: /^\.\.\/store$/ }, () => ({ path: "store", namespace: "stub" }));
    b.onLoad({ filter: /.*/, namespace: "stub" }, () => ({ contents: stub, loader: "js" }));
  } }] });
const { pointerSelect, moveTracks } = await import("data:text/javascript," + encodeURIComponent(out.outputFiles[0].text));
const state = globalThis.trackListState;
const order = () => state.session.tracks.map((t) => t.id);
const none = { ctrlKey: false, metaKey: false, shiftKey: false };

pointerSelect(tracks.find((t) => t.id === "b"), none, order());
assert.deepEqual(state.selectedTrackIds, ["b"]);
pointerSelect(state.session.tracks.find((t) => t.id === "e"), { ...none, shiftKey: true }, order());
assert.deepEqual(state.selectedTrackIds, ["b", "c", "fold", "d", "e"], "Shift selects the range");
pointerSelect(state.session.tracks.find((t) => t.id === "c"), { ...none, ctrlKey: true }, order());
assert.ok(!state.selectedTrackIds.includes("c"), "Ctrl toggles a track out");
pointerSelect(state.session.tracks.find((t) => t.id === "a"), { ...none, ctrlKey: true }, order());
assert.ok(state.selectedTrackIds.includes("a") && state.selectedTrackId === "a", "Ctrl toggles a track in and focuses it");
pointerSelect(state.session.tracks.find((t) => t.id === "d"), none, order());
assert.ok(state.selectedTrackIds.length > 1, "Pressing a selected track keeps the group for dragging");

// Drag track B to the end (after F).
await moveTracks(["b"], { before: null, folderId: null });
assert.deepEqual(order(), ["a", "c", "fold", "d", "e", "f", "b"]);
// Drag A and C together before E: they stay in project order.
await moveTracks(["a", "c"], { before: "e", folderId: null });
assert.deepEqual(order(), ["fold", "d", "a", "c", "e", "f", "b"]);
// Drop D into the folder.
await moveTracks(["d"], { into: "fold" });
assert.equal(state.session.tracks.find((t) => t.id === "d").folderId, "fold");
// Moving a folder member elsewhere takes it out of the folder.
await moveTracks(["d"], { before: "b", folderId: null });
assert.equal(state.session.tracks.find((t) => t.id === "d").folderId, null);
assert.deepEqual(order().slice(-2), ["d", "b"]);
// Moving a track onto its own position does nothing.
const before = calls.length;
await moveTracks(["b"], { before: "b", folderId: null });
assert.equal(calls.length, before);
console.log("Track list selection (click, Ctrl, Shift), group drag, end drop and folder in/out passed");
