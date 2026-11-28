import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const bundled = await build({ entryPoints: [fileURLToPath(new URL("../src/bridge/mock.ts", import.meta.url))],
  bundle: true, write: false, platform: "node", format: "cjs" });
const code = { exports: {} };
globalThis.document = { documentElement: { style: { setProperty() {} } } };
new Function("require", "module", "exports", bundled.outputFiles[0].text)(createRequire(import.meta.url), code, code.exports);

const originalInterval = globalThis.setInterval;
let tick;
globalThis.setInterval = callback => { tick = callback; return 0; };
let backend;
try { backend = code.exports.createMockBackend(); }
finally { globalThis.setInterval = originalInterval; }

const call = async (method, params = {}, edits = false) => {
  const revision = edits ? (await backend.request("session.get")).revision : undefined;
  const reply = await backend.request(method, params, revision);
  assert.ok(reply.ok, `${method}: ${reply.error}`);
  return reply.result;
};
const { trackId } = await call("track.add", { kind: "audio", name: "Guide" }, true);
const { instanceId } = await call("plugin.builtin", { type: "afm_pitch_tune", trackId }, true);
const parameters = await call("plugin.parameters", { instanceId });
assert.equal(parameters.length, 42);
assert.deepEqual(parameters[0].choices, ["fixed", "project", "chords", "midi"]);
assert.equal((await call("automation.params", { trackId })).filter(row => row.param.startsWith(instanceId)).length, 42);
assert.equal((await call("plugin.telemetry", { instanceId })).inputMidi, null);
assert.equal((await call("plugin.telemetry", { instanceId })).latencySamples, 480);
await call("plugin.pitch_tune_set_midi_source", { instanceId, trackId }, true);
assert.equal((await call("plugin.pitch_tune_get", { instanceId })).trackId, trackId);
await call("edit.undo", {}, true);
assert.equal((await call("plugin.pitch_tune_get", { instanceId })).trackId, null);
await call("edit.redo", {}, true);
await call("plugin.parameter_set", { instanceId, parameterId: "latencyMode", normalized: 1 }, true);
await call("transport.play", {}, true);
tick();
await new Promise(resolve => setTimeout(resolve, 35));
tick();
const first = await call("plugin.telemetry", { instanceId });
assert.equal(first.latencySamples, 1440);
assert.ok(first.nextSequence && first.history.length && first.inputMidi !== null);
await new Promise(resolve => setTimeout(resolve, 35));
tick();
const next = await call("plugin.telemetry", { instanceId, afterSequence: first.nextSequence });
assert.equal(next.history[0].sequence, first.nextSequence + 1);
assert.equal(next.history.at(-1).sequence, next.nextSequence);
assert.equal(next.truncated, false);
const stale = await call("plugin.telemetry", { instanceId, afterSequence: 999999 });
assert.equal(stale.truncated, true);
assert.equal(stale.history[0].sequence, 1);
console.log("Pitch Tune mock device, parameters, MIDI assignment undo, latency and incremental history passed");
