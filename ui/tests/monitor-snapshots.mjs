import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
const load = async (path) => {
  const built = await build({ entryPoints: [fileURLToPath(new URL(path, import.meta.url))], bundle: true, write: false, platform: "node", format: "cjs" });
  const module = { exports: {} };
  new Function("require", "module", "exports", built.outputFiles[0].text)(require, module, module.exports);
  return module.exports;
};
const m = await load("../src/lib/monitor.ts");
const { mockMonitorHandlers } = await load("../src/bridge/mockMonitor.ts");

// Monitor flag: anything but plain stereo at unity.
const plain = { mode: "stereo", levelDb: 0, dim: false, dimDb: -20, cut: false, referenceOn: false, referenceMatch: true,
  referenceOffsetSeconds: 0, reference: null, mixLufs: null, referenceGainDb: 0 };
assert.equal(m.monitorAltered(plain), false);
assert.equal(m.monitorAltered({ ...plain, mode: "mono" }), true);
assert.equal(m.monitorAltered({ ...plain, dim: true }), true);
assert.equal(m.monitorAltered({ ...plain, levelDb: -6 }), true);
assert.equal(m.monitorAltered({ ...plain, levelDb: .01 }), false, "rounding noise is not a change");
assert.equal(m.monitorAltered(null), false);
assert.equal(m.lufsText(-9.04), "-9.0 LUFS");
assert.equal(m.lufsText(-90), "—");
assert.equal(m.lufsText(null), "—");

// Change rows read like the mixer.
const session = { tracks: [{ id: "t1", name: "Vox", plugins: [{ id: "p1", name: "Comp" }] }, { id: "r1", name: "Verb", plugins: [] }],
  master: { plugins: [{ id: "pm", name: "Limiter" }] } };
assert.deepEqual(m.describeChange({ trackId: "t1", trackName: "Vox", field: "gainDb", current: -3, stored: 0 }, session),
  { channel: "Vox", what: "推子", from: "-3.0 dB", to: "0.0 dB" });
assert.deepEqual(m.describeChange({ trackId: "t1", trackName: "Vox", field: "pan", current: -.25, stored: 0 }, session),
  { channel: "Vox", what: "声像", from: "左 25", to: "居中" });
assert.deepEqual(m.describeChange({ trackId: "t1", trackName: "Vox", field: "send:r1", current: { db: -12 }, stored: { db: -18 } }, session),
  { channel: "Vox", what: "发送 → Verb", from: "-12.0 dB", to: "-18.0 dB" }, "host sends carry objects");
assert.deepEqual(m.describeChange({ trackId: "master", trackName: "Master", field: "plugin:pm:enabled", current: true, stored: false }, session),
  { channel: "主输出", what: "Limiter", from: "开", to: "旁通" });
assert.equal(m.describeChange({ trackId: "t1", trackName: "Vox", field: "plugin:p1:parameters", parameters: 3 }, session).to, "3 个参数");
assert.equal(m.nextSnapshotName([{ name: "快照 1" }, { name: "快照 3" }]), "快照 4");
assert.equal(m.nextSnapshotName([{ name: "快照 2" }]), "快照 3");
assert.equal(m.nextSnapshotName([{ name: "Verse" }, { name: "快照 2" }]), "快照 3");

// The browser mock follows the host's semantics: save, change, diff, partial recall.
const s = { tracks: [{ id: "t1", name: "Vox", kind: "audio", gainDb: 0, pan: 0, muted: false, solo: false, sends: [], plugins: [{ id: "p1", name: "Comp", enabled: true }] }],
  master: { gainDb: 0, pan: 0, plugins: [] }, playing: false };
const mock = mockMonitorHandlers(() => s);
const saved = mock.write["mixer.snapshot_save"]({ name: "A" });
s.tracks[0].gainDb = -6; s.tracks[0].pan = .5; s.tracks[0].plugins[0].enabled = false;
const diff = mock.read["mixer.snapshot_diff"]({ snapshotId: saved.snapshotId });
assert.deepEqual(diff.changes.map((c) => c.field).sort(), ["gainDb", "pan", "plugin:p1:enabled"]);
const partial = mock.write["mixer.snapshot_recall"]({ snapshotId: saved.snapshotId, include: ["levels"] });
assert.equal(partial.applied, 1);
assert.deepEqual([s.tracks[0].gainDb, s.tracks[0].pan], [0, .5], "only the faders came back");
mock.write["mixer.snapshot_recall"]({ snapshotId: saved.snapshotId });
assert.ok(mock.read["mixer.snapshot_diff"]({ snapshotId: saved.snapshotId }).matches);
assert.equal(mock.read["mixer.snapshots"]().activeId, saved.snapshotId);
assert.throws(() => mock.read["monitor.set"]({ referenceOn: true }), /reference/);
assert.equal(mock.read["monitor.set"]({ mode: "side" }).mode, "side");
console.log("Monitor and mixer snapshots: alerts, change rows, names and mock recall passed");
