import type { PlayerKind } from "../bridge/types";
import { LiveParameterGesture } from "./liveParameter";
import { backend, refreshSession } from "../store";

export const PLAYER_KINDS = ["drummer", "bass", "keyboard"] as const;
export const PLAYER_NAMES = { drummer: "鼓手", bass: "贝斯", keyboard: "键盘" };
export const PLAYER_STYLES = [
  { id: "pop", name: "流行", swing: .5 }, { id: "rock", name: "摇滚", swing: .5 },
  { id: "rnb", name: "R&B", swing: .58 }, { id: "lofi", name: "Lo-fi", swing: .6 },
  { id: "electronic", name: "电子", swing: .5 }, { id: "jazz", name: "爵士", swing: 2 / 3 },
  { id: "funk", name: "Funk", swing: .54 }, { id: "bossa", name: "Bossa", swing: .5 },
] as const;
export const DRUM_PIECES = { kick: "底鼓", snare: "军鼓", closedHat: "闭镲", openHat: "开镲",
  toms: "通鼓", crash: "吊镲", percussion: "打击乐", clap: "拍手" };

export function playerPosition(x: number, y: number, width: number, height: number) {
  return [Math.max(0, Math.min(1, x / width)), Math.max(0, Math.min(1, 1 - y / height))];
}

export function createPlayerGesture(clipId: string) {
  return new LiveParameterGesture(["complexity", "energy"].map((field) => ({
    method: "players.set", params: { clipId, field },
  })), {
    send: async (value) => {
      const values = value.values as number[] | undefined;
      const response = await backend.request("players.set", {
        clipId, gestureId: value.gestureId, phase: value.phase,
        ...(values ? { complexity: values[0], energy: values[1] } : {}),
      });
      if (!response.ok) throw new Error(response.error ?? "演奏员调节失败");
    },
    refresh: refreshSession,
    frame: (callback) => requestAnimationFrame(callback),
    cancelFrame: (id) => cancelAnimationFrame(id),
  });
}

export function drawPlayerClip(ctx: CanvasRenderingContext2D, x: number, y: number, width: number, height: number,
  kind: PlayerKind, ink: string) {
  ctx.save();
  ctx.beginPath(); ctx.rect(x, y + 15, width, height - 15); ctx.clip();
  ctx.strokeStyle = ink; ctx.lineWidth = .7; ctx.globalAlpha *= .15;
  for (let offset = -height; offset < width; offset += 12) {
    ctx.beginPath(); ctx.moveTo(x + offset, y + height); ctx.lineTo(x + offset + height, y + 15); ctx.stroke();
  }
  ctx.restore();
  if (width < 30) return;
  ctx.save(); ctx.strokeStyle = ink; ctx.lineWidth = 1.2;
  if (kind === "keyboard") {
    ctx.strokeRect(x + 5, y + 4, 11, 8);
    for (const offset of [9, 12]) { ctx.beginPath(); ctx.moveTo(x + offset, y + 4); ctx.lineTo(x + offset, y + 12); ctx.stroke(); }
  } else if (kind === "drummer") {
    ctx.beginPath(); ctx.ellipse(x + 10, y + 9, 5, 3, 0, 0, Math.PI * 2); ctx.stroke();
    ctx.beginPath(); ctx.moveTo(x + 5, y + 3); ctx.lineTo(x + 11, y + 8);
    ctx.moveTo(x + 16, y + 3); ctx.lineTo(x + 10, y + 8); ctx.stroke();
  } else {
    ctx.beginPath(); ctx.ellipse(x + 8, y + 10, 3, 3, 0, 0, Math.PI * 2); ctx.stroke();
    ctx.beginPath(); ctx.moveTo(x + 10, y + 8); ctx.lineTo(x + 15, y + 3); ctx.stroke();
  }
  ctx.restore();
}
