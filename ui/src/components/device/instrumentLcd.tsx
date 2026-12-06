// The live scope on the header LCD of the built-in instrument windows (multisample, drum synth, electric piano, organ),
// matching the synth window: the instrument's output from the plugin's InstrumentScope tap, drawn as dark LCD segments
// that cast a soft shadow onto the mirror behind the liquid crystal (colours from the --lcd-* tokens in device.css).
// The big screens are paper figure panels and draw without it.
import { useCanvas } from "../../lib/canvas";
import { paint, scaleText } from "./MultisamplePanel";
import { tracePath } from "./theme";

type Draw = (g: CanvasRenderingContext2D, w: number, h: number) => void;

/** Is this canvas on an instrument window's header LCD (the scope), rather than a paper screen or a docked panel? */
export const inLcd = (g: CanvasRenderingContext2D) => !!g.canvas.parentElement?.closest(".synth-window .ms-window .ms-scope");

/** The segment shadow: down and to the right, offsets in device pixels (canvas shadows ignore the transform). */
export function lcdShadow(g: CanvasRenderingContext2D, on = true) {
  const k = g.getTransform().a || 1;
  g.shadowColor = on ? paint(g, "--lcd-cast") : "transparent";
  g.shadowOffsetX = k; g.shadowOffsetY = 1.2 * k; g.shadowBlur = .7 * k;
}

/** Wrap a draw: on the header LCD everything it draws casts the segment shadow. */
export function lcd(draw: Draw): Draw {
  return (g, w, h) => {
    if (!inLcd(g)) { draw(g, w, h); return; }
    g.save(); lcdShadow(g);
    draw(g, w, h);
    g.restore();
  };
}

const NOTE_LETTERS = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
/** Live output on the header LCD, like the scope on a hardware instrument's screen: about two cycles from the same
 *  rising zero crossing each time, so a held note stands still; the detected pitch in the corner (pitch = false for
 *  the drum machine, whose hits have no steady pitch). Quiet output is magnified up to 10 dB so it still reads. */
export function LiveScope({ trace, hz, pitch = true }: { trace?: number[]; hz?: number; pitch?: boolean }) {
  const canvas = useCanvas(lcd((g, w, h) => {
    const top = 12, half = (h - top - 3) / 2, centre = top + half, mid = Math.round(centre) + .5;
    g.lineWidth = 1;
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.beginPath(); g.moveTo(0, mid); g.lineTo(w, mid); g.stroke();
    g.strokeStyle = paint(g, "--dev-grid"); g.setLineDash([1, 2.5]);
    for (const f of [.25, .5, .75]) { g.beginPath(); g.moveTo(Math.round(f * w) + .5, top); g.lineTo(Math.round(f * w) + .5, h - 2); g.stroke(); }
    g.setLineDash([]);
    const values = trace ?? [];
    const peak = values.reduce((m, v) => Math.max(m, Math.abs(v)), 0), gain = (half - 1) / Math.max(.3, peak);
    const points: [number, number][] = values.length > 1
      ? values.map((v, i) => [2 + i / (values.length - 1) * (w - 4), Math.max(top, Math.min(h - 1.5, centre - v * gain))])
      : [[2, centre], [w - 2, centre]];
    g.strokeStyle = paint(g, "--dev-ink"); g.lineWidth = 1.6; g.lineJoin = "round"; g.lineCap = "round";
    if (tracePath(g, points)) g.stroke();
    scaleText(g, "OUT", 2, 8.5, "left");
    if (pitch && hz && hz >= 20 && values.length > 1) {
      const note = Math.round(69 + 12 * Math.log2(hz / 440));
      scaleText(g, `${NOTE_LETTERS[(note % 12 + 12) % 12]}${Math.floor(note / 12) - 1} · ${hz < 1000 ? hz.toFixed(1) : (hz / 1000).toFixed(2) + "k"} Hz`, w - 2, 8.5, "right");
    }
  }), { followZoom: true, signature: () => [trace, hz] });
  return <div className="dev-display ms-scope" role="img" aria-label="输出波形（实时）"><canvas ref={canvas} /></div>;
}
