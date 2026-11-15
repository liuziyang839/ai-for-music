// Follow action wording, badges and the mock bridge used to design the scene grid.
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const load = async (file) => {
  const out = await build({ entryPoints: [fileURLToPath(new URL(file, import.meta.url))], bundle: true, write: false, platform: "node", format: "esm" });
  return import("data:text/javascript," + encodeURIComponent(out.outputFiles[0].text));
};
const F = await load("../src/lib/follow.ts");
const M = await load("../src/bridge/mockScenes.ts");
const names = ["前奏", "主歌", "副歌"];
const cell = (p) => ({ ...F.DEFAULT_CELL_FOLLOW, ...p });
const scene = (p) => ({ ...F.DEFAULT_SCENE_FOLLOW, ...p });

// Every native action has a label and a note; scenes get their own wording.
assert.deepEqual(F.FOLLOW_ACTIONS.map((a) => a.value).sort(), ["again", "any", "first", "jump", "last", "next", "none", "other", "previous", "stop"]);
for (const a of [...F.FOLLOW_ACTIONS, ...F.SCENE_ACTIONS]) assert.ok(a.label && a.note, a.value);

assert.equal(F.followSummary(undefined, "cell"), "未设置后续动作");
assert.equal(F.followSummary(cell({}), "cell", 8), "一直播放，不自动切换");
assert.equal(F.followSummary(scene({}), "scene"), "停留在这个场景");
assert.equal(F.followSummary(cell({ actionA: "next" }), "cell", 8), "8 拍后：下一个");
assert.equal(F.followSummary(cell({ actionA: "next", actionB: "again", chanceA: 0.7, loops: 2 }), "cell", 4),
  "播放 2 次（8 拍）后：70% 下一个，30% 再次播放");
assert.equal(F.followSummary(cell({ actionA: "next", linked: false, followBeats: 1.5 }), "cell", 8), "1.5 拍后：下一个", "custom length ignores the clip");
assert.equal(F.followSummary(cell({ actionA: "jump", jumpIndexA: 2 }), "cell", 4, names), "4 拍后：跳到「副歌」");
assert.equal(F.followSummary(cell({ actionA: "next", chanceA: 0.25 }), "cell", 4), "4 拍后：25% 下一个，75% 继续播放", "a 'none' branch keeps playing");
assert.equal(F.followSummary(scene({ actionA: "any", bars: 4 }), "scene"), "4 小节后：随机");
assert.equal(F.cellFollowBeats(cell({ loops: 3 }), 4), 12);

assert.equal(F.followBadge(cell({})), null);
assert.deepEqual(F.followBadge(cell({ actionA: "next" })), { glyph: "↓", text: "下一个" });
assert.deepEqual(F.followBadge(cell({ actionA: "next", actionB: "again", chanceA: 0.7 })), { glyph: "↓↻", text: "70%" });
assert.deepEqual(F.followBadge(cell({ actionA: "jump", jumpIndexA: 1 }), names), { glyph: "→", text: "主歌" });
assert.deepEqual(F.followBadge(cell({ actionA: "next", actionB: "jump", chanceA: 0, jumpIndexB: 2 }), names), { glyph: "→", text: "副歌" }, "B-only jump names B's target");

// Mock bridge mirrors the native merge rules (docs/bridge-protocol.md).
const session = { tracks: [{ id: "t", kind: "instrument", name: "Keys", color: "#fff", clips: [{ id: "c", type: "midi", name: "x", startBeat: 0, lengthBeats: 4, notes: [] }] }] };
Object.assign(session, { scenes: M.mockScenes(session).scenes });
const h = M.mockSceneHandlers(() => session);
assert.throws(() => h["scene.follow_set"]({ sceneId: "scene-2", trackId: "t", enabled: true }), /non-none/, "like the host, enabling needs an action");
let r = h["scene.follow_set"]({ sceneId: "scene-2", trackId: "t", actionA: "next", chanceA: 1 });
assert.equal(r.follow.enabled, true, "the editor's switch turns on with an explicit next");
r = h["scene.follow_set"]({ sceneId: "scene-2", trackId: "t", actionB: "other", chanceA: 0.6, quantize: "immediate" });
assert.equal(r.follow.chanceB.toFixed(2), "0.40");
assert.equal(r.follow.quantize, "none");
r = h["scene.follow_set"]({ sceneId: "scene-2", trackId: "t", enabled: false });
assert.equal(r.follow.enabled, false);
assert.throws(() => h["scene.follow_set"]({ sceneId: "scene-2", trackId: "t", actionA: "sideways" }));
r = h["scene.follow_set"]({ sceneId: "scene-1", bars: 4, action: "jump", jumpIndex: 0 });
assert.equal(r.scope, "scene");
assert.equal(r.follow.bars, 4);
assert.ok(h["scene.follow_seed"]({ reroll: true }).seed > 0);
console.log("Follow action wording, badges and mock bridge passed");
