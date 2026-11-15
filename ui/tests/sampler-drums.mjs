import assert from "node:assert/strict";
import { File } from "node:buffer";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { readFileSync } from "node:fs";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
globalThis.samplerState = { session: { projectPath: "private-project" } };
globalThis.samplerCalls = [];
globalThis.samplerNative = async () => ({ ok: true, result: {} });
const compiled = await build({
  entryPoints: [fileURLToPath(new URL("../src/lib/sampleImport.ts", import.meta.url))],
  bundle: true, write: false, platform: "node", format: "cjs",
  plugins: [{ name: "sampler-host", setup(builder) {
    builder.onResolve({ filter: /\/store$/ }, () => ({ path: "store", namespace: "sampler" }));
    builder.onLoad({ filter: /.*/, namespace: "sampler" }, () => ({ contents: `
      export const useStore = {getState:()=>globalThis.samplerState, setState:(patch)=>Object.assign(globalThis.samplerState,patch)};
      export const backend = {request:async(method,params)=>{
        globalThis.samplerCalls.push({method,params}); return globalThis.samplerNative(method,params);
      }};
      export const cmd = async(method,params)=>{globalThis.samplerCalls.push({method,params}); return {trackId:"track",instanceId:"sampler"};};`
    }));
  } }],
});
const module = { exports: {} };
new Function("require", "module", "exports", compiled.outputFiles[0].text)(require, module, module.exports);
const { withUploadedSample, loadSamplerSource, dropSamplerFile, isAudioSampleFile } = module.exports;
assert.ok(isAudioSampleFile({ name: "SOURCE.WAV" }));
assert.ok(isAudioSampleFile({ name: "source.aiff" }));
assert.equal(isAudioSampleFile({ name: "source.mid" }), false);
const bytes = Uint8Array.from({ length: 3 * 1024 * 1024 + 83 }, (_, i) => (i * 31) & 255);
const file = new File([bytes], "Generated.wav");
let received, offset, cancelCount;
function reset() {
  received = []; offset = 0; cancelCount = 0;
  globalThis.samplerCalls = [];
  globalThis.samplerState.session.projectPath = "private-project";
  globalThis.samplerNative = async (method, params) => {
    assert.equal(method, "sampler.upload");
    if (params.phase === "begin") {
      assert.equal(params.bytes, file.size);
      return { ok: true, result: { uploadId: "upload", received: 0 } };
    }
    if (params.phase === "chunk") {
      assert.equal(params.offset, offset);
      const data = Buffer.from(params.dataBase64, "base64");
      assert.ok(data.length <= 256 * 1024);
      assert.ok(JSON.stringify(params).length < 2 * 1024 * 1024);
      received.push(data); offset += data.length;
    }
    if (params.phase === "end") {
      assert.equal(offset, file.size);
      return { ok: true, result: { path: "private-upload.wav" } };
    }
    if (params.phase === "cancel") ++cancelCount;
    return { ok: true, result: { uploadId: "upload", received: offset } };
  };
}
reset();
const result = await withUploadedSample(file, async (source) => {
  assert.deepEqual(source, { uploadId: "upload", path: "private-upload.wav" });
  return "loaded";
});
assert.equal(result, "loaded");
assert.deepEqual(Buffer.concat(received), Buffer.from(bytes));
assert.equal(cancelCount, 1);
reset();
await assert.rejects(withUploadedSample(file, async () => { throw new Error("load failed"); }), /load failed/);
assert.equal(cancelCount, 1);
reset();
const native = globalThis.samplerNative;
globalThis.samplerNative = async (method, params) => params.phase === "chunk"
  ? { ok: false, error: "disk failed" } : native(method, params);
await assert.rejects(withUploadedSample(file, async () => {}), /disk failed/);
assert.equal(cancelCount, 1);
reset();
const switchNative = globalThis.samplerNative;
globalThis.samplerNative = async (method, params) => {
  const response = await switchNative(method, params);
  if (params.phase === "end") globalThis.samplerState.session.projectPath = "another-project";
  return response;
};
let applied = false;
await assert.rejects(withUploadedSample(file, async () => { applied = true; }), /工程已切换/);
assert.equal(applied, false);
assert.equal(cancelCount, 1);
reset();
await dropSamplerFile(file, { trackId: "target" });
assert.equal(globalThis.samplerState.selectedTrackId, "track");
assert.equal(globalThis.samplerState.dock, "devices");
assert.deepEqual(globalThis.samplerCalls.find((call) => call.method === "sampler.load").params,
  { trackId: "target", uploadId: "upload" });
let previews = 0;
globalThis.samplerNative = async (method) => {
  assert.equal(method, "sampler.slice_preview");
  return { ok: true, result: { status: ++previews === 2 ? "ready" : "analyzing" } };
};
await loadSamplerSource({ mode: "slice", path: "private.wav" });
assert.equal(previews, 2);
const groups = readFileSync(new URL("../src/lib/pluginGroups.ts", import.meta.url), "utf8");
for (const kind of ["afm_sampler", "afm_drum_machine", "drum_rack"]) assert.ok(groups.includes(kind));
const drums = readFileSync(new URL("../src/components/Drums.tsx", import.meta.url), "utf8")
  + readFileSync(new URL("../src/components/DrumSteps.tsx", import.meta.url), "utf8");
assert.ok(drums.includes("probability") && drums.includes("seed"));
console.log("Sampler chunking, exact file bytes, cleanup, project switching, slice preparation and drum discovery passed");
