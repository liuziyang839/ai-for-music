// Follow actions (Ableton 11 model): what a scene cell or a whole scene does
// after it has played for a while. Pure helpers so wording and badges are tested.
import type { CellFollowAction, FollowActionType, FollowQuantize, SceneFollowAction } from "../bridge/types";

export type FollowInfo = { value: FollowActionType; label: string; glyph: string; note: string };

export const FOLLOW_ACTIONS: FollowInfo[] = [
  { value: "none", label: "无", glyph: "", note: "保持播放，不做动作" },
  { value: "next", label: "下一个", glyph: "↓", note: "同一列的下一个片段，到底后回到顶部" },
  { value: "previous", label: "上一个", glyph: "↑", note: "同一列的上一个片段，到顶后转到底部" },
  { value: "again", label: "再次播放", glyph: "↻", note: "从头重新播放自己" },
  { value: "first", label: "第一个", glyph: "⤒", note: "同一列最上面的片段" },
  { value: "last", label: "最后一个", glyph: "⤓", note: "同一列最下面的片段" },
  { value: "any", label: "随机", glyph: "⚄", note: "同一列任意片段，可能还是自己" },
  { value: "other", label: "随机其他", glyph: "⚂", note: "同一列除自己以外的任意片段" },
  { value: "jump", label: "跳到…", glyph: "→", note: "指定的场景行；那一格为空则停止" },
  { value: "stop", label: "停止", glyph: "■", note: "停止这个片段" },
];

export const SCENE_ACTIONS: FollowInfo[] = FOLLOW_ACTIONS.map((a) => ({
  ...a,
  note: {
    none: "保持在这个场景",
    next: "下一个场景，到底后回到第一个",
    previous: "上一个场景，到顶后转到最后一个",
    again: "重新启动这个场景",
    first: "第一个场景",
    last: "最后一个场景",
    any: "任意场景，可能还是这一个",
    other: "除这一个以外的任意场景",
    jump: "指定的场景",
    stop: "停止所有场景片段",
  }[a.value],
}));

export const FOLLOW_QUANTIZE: { value: FollowQuantize; label: string }[] = [
  { value: "none", label: "准点" },
  { value: "beat", label: "下一拍" },
  { value: "half", label: "下一半拍" },
  { value: "bar", label: "下一小节" },
];

export const actionInfo = (value: FollowActionType) => FOLLOW_ACTIONS.find((a) => a.value === value) ?? FOLLOW_ACTIONS[0];

export const DEFAULT_CELL_FOLLOW: CellFollowAction = {
  enabled: false, actionA: "none", actionB: "none", chanceA: 1, chanceB: 0, linked: true, followBeats: 4, loops: 1,
  jumpIndexA: 0, jumpIndexB: 0, quantize: "none",
};
export const DEFAULT_SCENE_FOLLOW: SceneFollowAction = {
  enabled: false, actionA: "none", actionB: "none", chanceA: 1, chanceB: 0, bars: 1, jumpIndexA: 0, jumpIndexB: 0, quantize: "none",
};

const beats = (value: number) => {
  const text = Number.isInteger(value) ? String(value) : value.toFixed(2).replace(/0+$/, "").replace(/\.$/, "");
  return text + " 拍";
};

/** Beats a cell plays before its follow action fires. */
export function cellFollowBeats(follow: CellFollowAction, clipBeats: number) {
  return (follow.linked ? clipBeats : follow.followBeats) * Math.max(1, follow.loops);
}

const branch = (value: FollowActionType, jump: number, sceneNames: string[]) =>
  value === "jump" ? "跳到「" + (sceneNames[jump] ?? "场景 " + (jump + 1)) + "」" : actionInfo(value).label;

/** The two branches, ordered and with their chances; empty when the follow action does nothing. */
export function followBranches(follow: CellFollowAction | SceneFollowAction, sceneNames: string[] = []) {
  const parts: { label: string; chance: number; value: FollowActionType }[] = [];
  const a = Math.round(follow.chanceA * 100), b = 100 - a;
  if (follow.actionA !== "none" && a > 0) parts.push({ label: branch(follow.actionA, follow.jumpIndexA, sceneNames), chance: a, value: follow.actionA });
  if (follow.actionB !== "none" && b > 0) parts.push({ label: branch(follow.actionB, follow.jumpIndexB, sceneNames), chance: b, value: follow.actionB });
  return parts;
}

/** One plain sentence, e.g. "播放 2 次（8 拍）后：70% 下一个，30% 再次播放". */
export function followSummary(follow: CellFollowAction | SceneFollowAction | undefined, scope: "cell" | "scene",
  clipBeats = 4, sceneNames: string[] = []) {
  if (!follow) return "未设置后续动作";
  const parts = followBranches(follow, sceneNames);
  if (!parts.length) return scope === "cell" ? "一直播放，不自动切换" : "停留在这个场景";
  const when = scope === "scene"
    ? (follow as SceneFollowAction).bars + " 小节后"
    : (() => {
      const cell = follow as CellFollowAction;
      const total = cellFollowBeats(cell, clipBeats);
      return cell.loops > 1 ? `播放 ${cell.loops} 次（${beats(total)}）后` : beats(total) + "后";
    })();
  const what = parts.length === 1 && parts[0].chance === 100 ? parts[0].label
    : parts.map((p) => `${p.chance}% ${p.label}`).join("，");
  const remainder = 100 - parts.reduce((sum, p) => sum + p.chance, 0);
  return when + "：" + what + (remainder > 0 ? `，${remainder}% 继续播放` : "");
}

/** Short badge for a grid cell or scene row; null when nothing happens. */
export function followBadge(follow: CellFollowAction | SceneFollowAction | undefined, sceneNames: string[] = []) {
  if (!follow) return null;
  const parts = followBranches(follow, sceneNames);
  if (!parts.length) return null;
  const glyphs = parts.map((p) => actionInfo(p.value).glyph).join("");
  if (parts.length > 1 || parts[0].chance < 100) return { glyph: glyphs, text: `${parts[0].chance}%` };
  const only = parts[0];
  const jump = follow.actionA === "jump" && follow.chanceA > 0.005 ? follow.jumpIndexA : follow.jumpIndexB;
  const text = only.value === "jump" ? sceneNames[jump] ?? "第 " + (jump + 1) + " 行" : actionInfo(only.value).label;
  return { glyph: glyphs, text };
}
