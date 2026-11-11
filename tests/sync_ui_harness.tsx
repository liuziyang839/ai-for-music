// Bundled by test_sync_ui.py, served only on its isolated local test origin.
import React from "../ui/node_modules/react";
import { createRoot } from "../ui/node_modules/react-dom/client";
import { App } from "../ui/src/App";
import { Strip } from "../ui/src/components/Mixer";
import { arrangerApi, backend, cmd, refreshSession, transportRef, useStore } from "../ui/src/store";
import type { Session } from "../ui/src/bridge/types";
import type { StatePatch } from "../ui/src/bridge/sync";
import { dbToFaderPos, faderPosToDb } from "../ui/src/lib/music";

// Instrument the memoized production component only in this test bundle. Count
// actual function renders, including renders which leave the DOM unchanged.
const stripRenders = new Map<string, number>();
const productionStrip = (Strip as any).type;
(Strip as any).type = (props: { t: Session["tracks"][number] }) => {
  stripRenders.set(props.t.id, (stripRenders.get(props.t.id) ?? 0) + 1);
  return productionStrip(props);
};

const checks: string[] = [];
let fullPushes = 0, patchPushes = 0;
backend.on("afm_state", () => { ++fullPushes; });
backend.on("afm_state_patch", () => { ++patchPushes; });
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));
const assert = (v: unknown, label: string) => { if (!v) throw new Error(label); };
async function waitFor(check: () => boolean, label: string) {
  const deadline = performance.now() + 10000;
  while (!check()) { assert(performance.now() < deadline, label); await sleep(10); }
}
const clean = (v: any): any => Array.isArray(v) ? v.map(clean) : v && typeof v === "object"
  ? Object.fromEntries(Object.entries(v).filter(([k]) => !["version", "syncRevision", "positionSeconds", "positionBeats", "meter", "currentBpm", "chainPlayback", "scenePlayback"].includes(k)).map(([k, x]) => [k, clean(x)])) : v;
const canonical = (v: unknown) => JSON.stringify(v, (_, x) => x && typeof x === "object" && !Array.isArray(x)
  ? Object.fromEntries(Object.entries(x).sort(([a], [b]) => a.localeCompare(b))) : x);
async function verify(label: string) {
  await refreshSession();
  const r = await backend.request<Session>("session.get");
  assert(r.ok && r.result, "Full snapshot failed");
  const ui = useStore.getState().session;
  assert(canonical(clean(ui)) === canonical(clean(r.result)), "UI differs from session.get: " + label);
  checks.push(label);
}
async function main() {
  createRoot(document.getElementById("root")!).render(<App />);
  const deadline = performance.now() + 90000;
  while (!useStore.getState().session) { assert(performance.now() < deadline, "React session initialization timeout"); await sleep(30); }
  await sleep(1000);
  // Measure normal editing before diagnostics deliberately request/compare many
  // complete 200k-note snapshots (which create substantial serialization/GC work).
  const initial = useStore.getState().session!;
  const initialTrack = initial.tracks.find((t) => !t.frozen && t.clips.some((c) => c.type === "midi" && !c.harmonyPart && !c.drumPatternId && c.notes?.length))!;
  const initialClip = initialTrack.clips.find((c) => c.type === "midi" && !c.harmonyPart && !c.drumPatternId && c.notes?.length)!;
  useStore.setState({ selectedTrackId: initialTrack.id, selectedClipIds: [initialClip.id], editClipId: initialClip.id, dock: "editor" });
  await sleep(300);
  const fullBeforeEditing = fullPushes, patchBeforeEditing = patchPushes;
  const normalEditSamples: number[] = [];
  for (let i = 0; i < 5; ++i) {
    const note = initialClip.notes![0], started = performance.now();
    await cmd("midi.step_set", { clipId: initialClip.id, pitch: note.pitch, startBeat: note.startBeat,
      lengthBeats: Math.min(note.lengthBeats, 16), velocity: 70 + i, enabled: true });
    await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
    normalEditSamples.push(performance.now() - started);
  }
  assert(fullPushes === fullBeforeEditing && patchPushes >= patchBeforeEditing + 5,
    "Production App lost patch subscription during initial page load");
  checks.push("Early React handshake survives page completion; five edits emit patches without full pushes");
  const normalFrames: number[] = [];
  let frameBefore: number | undefined;
  for (let i = 0; i < 25; ++i) {
    document.querySelector(".lanes")!.dispatchEvent(new WheelEvent("wheel", { deltaY: i % 2 ? -48 : 48, ctrlKey: i % 3 === 0, bubbles: true }));
    await new Promise((resolve) => requestAnimationFrame((at) => {
      if (frameBefore !== undefined) normalFrames.push(at - frameBefore);
      frameBefore = at; resolve(at);
    }));
  }
  await verify("Opened test project in production React App");
  const state = useStore.getState().session!;
  const track = state.tracks.find((t) => !t.frozen && t.clips.some((c) => c.type === "midi" && c.lengthBeats >= 1 && !c.harmonyPart && !c.drumPatternId && c.notes?.length))!;
  assert(track, "No editable MIDI clip in copied project");
  const clip = track.clips.find((c) => c.type === "midi" && c.lengthBeats >= 1 && !c.harmonyPart && !c.drumPatternId && c.notes?.length)!;
  const unaffected = state.tracks.find((t) => t !== track)!;
  const sibling = track.clips.find((c) => c !== clip);
  useStore.setState({ selectedTrackId: track.id, selectedClipIds: [clip.id], editClipId: clip.id, dock: "editor" });
  await sleep(200);
  await cmd("transport.seek", { beat: clip.startBeat });
  await cmd("transport.play"); await sleep(500);
  assert(transportRef.current.playing, "Live transport did not play");
  await verify("Playback UI matches complete native snapshot");
  await cmd("transport.stop"); await verify("Stop UI matches complete native snapshot");
  // Exercise the actual arranger pointer handler inside this private test WebView.
  // This dispatches DOM events; it never clicks or controls the user's desktop.
  await cmd("transport.seek", { beat: clip.startBeat });
  useStore.setState({ pxPerBeat: 48, trackHeight: 72 });
  await sleep(100);
  arrangerApi.revealBeat?.(clip.startBeat);
  const lanes = document.querySelector(".lanes")!;
  lanes.dispatchEvent(new WheelEvent("wheel", { deltaY: -1000000, bubbles: true }));
  lanes.dispatchEvent(new WheelEvent("wheel", { deltaY: state.tracks.indexOf(track) * useStore.getState().trackHeight, bubbles: true }));
  await sleep(100);
  const header = document.querySelectorAll(".track-head")[state.tracks.indexOf(track)].getBoundingClientRect();
  const x = document.querySelector(".arr-playhead")!.getBoundingClientRect().left + Math.min(30, clip.lengthBeats * useStore.getState().pxPerBeat / 2);
  const y = header.top + useStore.getState().trackHeight / 2;
  const viewport = lanes.getBoundingClientRect();
  assert(x > viewport.left && x < viewport.right && y > viewport.top && y < viewport.bottom, "Test drag target outside viewport");
  const delta = useStore.getState().pxPerBeat / 4;
  lanes.dispatchEvent(new PointerEvent("pointerdown", { clientX: x, clientY: y, button: 0, buttons: 1, pointerId: 77, bubbles: true, shiftKey: true }));
  window.dispatchEvent(new PointerEvent("pointermove", { clientX: x + delta, clientY: y, button: 0, buttons: 1, pointerId: 77, shiftKey: true }));
  window.dispatchEvent(new PointerEvent("pointerup", { clientX: x + delta, clientY: y, button: 0, pointerId: 77, shiftKey: true }));
  const dragDeadline = performance.now() + 10000;
  while (useStore.getState().session!.tracks.find((t) => t.id === track.id)!.clips.find((c) => c.id === clip.id)!.startBeat === clip.startBeat) {
    assert(performance.now() < dragDeadline, "Arranger pointer drag did not move selected clip"); await sleep(10);
  }
  await verify("Actual arranger pointer drag matches complete native snapshot");
  let current = useStore.getState().session!;
  assert(current.tracks.find((t) => t.id === unaffected.id) === unaffected, "Unchanged track identity lost");
  if (sibling) assert(current.tracks.find((t) => t.id === track.id)!.clips.find((c) => c.id === sibling.id) === sibling, "Unchanged sibling identity lost");
  checks.push("Unchanged track and sibling clip retain object identities");
  const notes = current.tracks.find((t) => t.id === track.id)!.clips.find((c) => c.id === clip.id)!.notes!;
  await cmd("midi.set_notes", { clipId: clip.id, notes: notes.map((n, i) => i ? n : { ...n, velocity: n.velocity === 90 ? 91 : 90 }) });
  await verify("Piano-roll note edit updates production store");
  useStore.setState({ dock: "steps" }); await sleep(100);
  await cmd("edit.undo"); await verify("Undo note edit");
  await cmd("edit.redo"); await verify("Redo note edit");
  useStore.setState({ dock: "mixer" }); await sleep(100);
  await cmd("track.gain", { trackId: track.id, db: -9 }); await verify("Mixer fader");
  await cmd("edit.undo"); await verify("Undo fader");
  await cmd("edit.redo"); await verify("Redo fader");
  await cmd("transport.play"); await sleep(200);
  const beforeLive = useStore.getState().session!;
  const liveBeforeDb = beforeLive.tracks.find((t) => t.id === track.id)!.gainDb;
  const strip = document.querySelectorAll<HTMLElement>(".mixer .strip")[beforeLive.tracks.findIndex((t) => t.id === track.id)];
  const fader = strip.querySelector<HTMLElement>(".fader")!;
  const cap = fader.querySelector<HTMLElement>(".cap")!;
  assert(fader && cap, "Production mixer fader is mounted");
  const otherRendersBefore = stripRenders.get(unaffected.id) ?? 0;
  assert(otherRendersBefore > 0, "Unchanged mixer strip render counter is active");
  const untouchedIdentity = useStore.getState().session!.tracks.find((t) => t.id === unaffected.id);
  const origin = fader.getBoundingClientRect();
  const faderTravelHeight = Math.max(1, fader.clientHeight - 14);
  const initialBottom = cap.style.bottom;
  const pointer = { clientX: origin.left + origin.width / 2, clientY: origin.top + origin.height / 2,
    button: 0, buttons: 1, pointerId: 88, bubbles: true };
  const liveStartAt = performance.now();
  const liveRequests: { params: Record<string, unknown> | undefined; response: { ok: boolean } }[] = [];
  const liveBrowserErrors: string[] = [];
  const captureLiveError = (event: ErrorEvent) => { liveBrowserErrors.push(event.message); };
  window.addEventListener("error", captureLiveError);
  const requestBeforeLive = backend.request;
  backend.request = async (...args) => {
    const response = await requestBeforeLive(...args);
    if (args[0] === "parameter.live") liveRequests.push({ params: args[1], response });
    return response;
  };
  fader.dispatchEvent(new PointerEvent("pointerdown", pointer));
  const travel = faderTravelHeight * 0.12;
  window.dispatchEvent(new PointerEvent("pointermove", { ...pointer, clientY: pointer.clientY + travel }));
  await sleep(80);
  const touchedBottom = cap.style.bottom;
  assert(touchedBottom !== "" && touchedBottom !== initialBottom, "Fader has a changed local drag position");
  let staleTrackPatch: StatePatch | undefined;
  const unlisten = backend.on("afm_state_patch", (patch: StatePatch) => {
    if (patch.tracks.some((row) => row.id === track.id)) staleTrackPatch = patch;
  });
  try {
    // Renaming the touched track produces a genuine native track patch whose
    // persisted gain still predates the in-progress live gesture.
    const rename = await backend.request("track.rename", { trackId: track.id, name: track.name + " [live]" });
    assert(rename.ok, "Edit during live drag succeeded");
    await waitFor(() => !!staleTrackPatch, "No native stale-value track patch during drag");
    const staleRow = staleTrackPatch!.tracks.find((row) => row.id === track.id)!;
    assert(Math.abs(staleRow.gainDb - liveBeforeDb) < 0.01, "Native patch retains pre-gesture persisted gain");
    await sleep(50);
    assert(cap.style.bottom === touchedBottom, "Native old-value patch pulled the touched fader back");
  } finally { unlisten(); }
  for (let i = 1; i <= 12; ++i) {
    window.dispatchEvent(new PointerEvent("pointermove", { ...pointer, clientY: pointer.clientY + travel * (1 + i / 12) }));
    await sleep(17);
  }
  const finalTravel = travel * 2;
  const expectedLiveDb = Math.round(faderPosToDb(Math.max(0, Math.min(1,
    dbToFaderPos(liveBeforeDb) - finalTravel / faderTravelHeight))) * 10) / 10;
  window.dispatchEvent(new PointerEvent("pointerup", { ...pointer, buttons: 0, clientY: pointer.clientY + finalTravel }));
  try {
    await waitFor(() => Math.abs(useStore.getState().session!.tracks.find((t) => t.id === track.id)!.gainDb - expectedLiveDb) < 0.01,
      "Live fader end did not synchronize its final value");
  } catch (error) {
    const native = await backend.request<Session>("session.get");
    throw new Error(String(error) + JSON.stringify({ liveBeforeDb, expectedLiveDb, travel, finalTravel,
      height: fader.clientHeight, cap: cap.style.bottom, liveRequests, liveBrowserErrors,
      current: useStore.getState().session!.tracks.find((t) => t.id === track.id)?.gainDb,
      native: native.result?.tracks.find((t) => t.id === track.id)?.gainDb, toasts: useStore.getState().toasts }));
  } finally {
    backend.request = requestBeforeLive;
    window.removeEventListener("error", captureLiveError);
  }
  assert(liveBrowserErrors.length === 0, "Live fader browser errors: " + liveBrowserErrors.join(", "));
  const liveUpdateRequests = liveRequests.filter((request) => request.params?.phase === "update").length;
  const liveEndRequests = liveRequests.filter((request) => request.params?.phase === "end").length;
  assert(liveUpdateRequests > 0 && liveEndRequests === 1 && liveRequests.every((request) => request.response.ok),
    "Production fader must deliver successful live updates and one end request");
  await sleep(80);
  const otherRendersAfter = stripRenders.get(unaffected.id) ?? 0;
  assert(otherRendersAfter === otherRendersBefore, "Dragging one fader rerendered another mixer strip");
  assert(useStore.getState().session!.tracks.find((t) => t.id === unaffected.id) === untouchedIdentity,
    "Live fader invalidated an unrelated track object");
  const liveFader = { elapsedMs: performance.now() - liveStartAt, startDb: liveBeforeDb, endDb: expectedLiveDb,
    staleTrackPatchReceived: !!staleTrackPatch, unrelatedStripRenders: otherRendersAfter - otherRendersBefore,
    updateRequests: liveUpdateRequests, endRequests: liveEndRequests };
  await verify("Production fader pointer drag survives a native old-value patch and synchronizes on release");
  await cmd("edit.undo");
  assert(Math.abs(useStore.getState().session!.tracks.find((t) => t.id === track.id)!.gainDb - liveBeforeDb) < 0.01,
    "One undo did not restore the complete fader gesture");
  await cmd("edit.redo");
  assert(Math.abs(useStore.getState().session!.tracks.find((t) => t.id === track.id)!.gainDb - expectedLiveDb) < 0.01,
    "One redo did not restore the complete fader gesture");
  await cmd("transport.stop"); await verify("Live fader undo and redo");
  checks.push("Unrelated production mixer strip rendered zero times during a live fader gesture");
  const interactionSamples: number[] = [];
  for (let i = 0; i < 5; ++i) {
    const note = useStore.getState().session!.tracks.find((t) => t.id === track.id)!.clips.find((c) => c.id === clip.id)!.notes![0];
    const started = performance.now();
    await cmd("midi.step_set", { clipId: clip.id, pitch: note.pitch, startBeat: note.startBeat,
      lengthBeats: Math.min(note.lengthBeats, 16), velocity: 80 + i, enabled: true });
    // Include React's next frame opportunity, distinct from native bridge receipt.
    await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
    interactionSamples.push(performance.now() - started);
  }
  await verify("Repeated note edits and React animation-frame opportunities");
  current = useStore.getState().session!;
  const oldSync = current.syncRevision!;
  // Deliberately corrupt the local cursor. A real next patch must trigger full recovery.
  useStore.setState({ session: { ...current, syncRevision: oldSync - 10 } });
  const r = await backend.request("track.rename", { trackId: track.id, name: track.name + " [sync]" });
  assert(r.ok, "Gap trigger edit failed");
  await sleep(500); await verify("Actual push gap recovers through serialized full request");
  assert(useStore.getState().session!.syncRevision! > oldSync, "Gap did not recover");
  const frameIntervals: number[] = [];
  let previousFrame: number | undefined;
  for (let i = 0; i < 25; ++i) {
    lanes.dispatchEvent(new WheelEvent("wheel", { deltaY: i % 2 ? -48 : 48, ctrlKey: i % 3 === 0, bubbles: true }));
    await new Promise((resolve) => requestAnimationFrame((at) => {
      if (previousFrame !== undefined) frameIntervals.push(at - previousFrame);
      previousFrame = at; resolve(at);
    }));
  }
  await sleep(100); await verify("Zoom and track layout preserve native state");
  assert(!useStore.getState().toasts.some((t) => t.kind === "error"), "UI reported command error");
  return { ok: true, checks, tracks: state.tracks.length, clips: state.tracks.reduce((n, t) => n + t.clips.length, 0),
    normalEditorInteractionSamplesMs: normalEditSamples, normalScrollZoomFrameIntervalsMs: normalFrames,
    afterFullSnapshotDiagnosticsInteractionSamplesMs: interactionSamples, afterFullSnapshotDiagnosticsFrameIntervalsMs: frameIntervals,
    fullPushes, patchPushes, liveFader };
}
main().then((result) => fetch("/result", { method: "POST", body: JSON.stringify(result) }))
  .catch((e) => fetch("/result", { method: "POST", body: JSON.stringify({ ok: false, error: String(e.stack || e), checks }) }));
