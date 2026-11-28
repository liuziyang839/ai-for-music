import { Element, Font, SVGContext } from "vexflow/bravura";
import { SCORE_OUTLINES } from "./scoreGlyphs";
import type { ScoreFontWeight, ScoreGlyphOutline, ScoreOutlineFace } from "../bridge/types";

export type { ScoreOutlineFace } from "../bridge/types";

const metricsCache = new Map<string, TextRun>();
const supplemental = { regular: new Map<number, SupplementalGlyph>(), bold: new Map<number, SupplementalGlyph>() };
let revision = 0;
type SupplementalGlyph = { glyph: ScoreGlyphOutline; units: number; revision: number };

export function hasBuiltInScoreGlyph(codepoint: number, weight: ScoreFontWeight) {
  return !!(SCORE_OUTLINES[weight].glyphs[codepoint] ?? SCORE_OUTLINES.music.glyphs[codepoint]);
}

export function hasScoreGlyph(codepoint: number, weight: ScoreFontWeight) {
  return hasBuiltInScoreGlyph(codepoint, weight) || supplemental[weight].has(codepoint);
}

/** Cache dependency for only the text a system or page header actually uses. */
export function scoreGlyphVersion(text: string, weight: ScoreFontWeight) {
  let newest = 0;
  if (!supplemental[weight].size) return newest;
  for (const char of text) newest = Math.max(newest, supplemental[weight].get(char.codePointAt(0)!)?.revision ?? 0);
  return newest;
}

/** Merge complementary glyphs into one registry per weight. An unweighted face serves both weights. */
export function registerScoreFallbackFont(font: ScoreOutlineFace, weight?: ScoreFontWeight) {
  if (!Number.isFinite(font.units) || font.units <= 0) throw new RangeError("Invalid score font units");
  const version = revision + 1;
  let added = false;
  for (const w of weight ? [weight] : ["regular", "bold"] as const) {
    for (const [key, glyph] of Object.entries(font.glyphs)) {
      const cp = Number(key);
      if (hasScoreGlyph(cp, w)) continue;
      supplemental[w].set(cp, { glyph, units: font.units, revision: version });
      added = true;
    }
  }
  if (!added) return;
  revision = version;
  metricsCache.clear();
}

interface OutlinedGlyph { key: string; path: string; x: number; y: number; scale: number }
interface TextRun {
  glyphs: OutlinedGlyph[];
  width: number;
  actualBoundingBoxAscent: number;
  actualBoundingBoxDescent: number;
  actualBoundingBoxLeft: number;
  actualBoundingBoxRight: number;
  fontBoundingBoxAscent: number;
  fontBoundingBoxDescent: number;
}
function textRun(text: string, css: string): TextRun {
  const cacheKey = css + "|" + text;
  const cached = metricsCache.get(cacheKey);
  if (cached) return cached;
  // VexFlow's canvas shorthand uses CSS units. Its own shorthand parser
  // requires a DOM, so read the size and family directly.
  const [, prefix, fontSize, family] = css.match(/^(.*?)([\d.]+(?:px|pt|em|mm|cm|in|%))\s+(.+)$/) ?? ["", "", "10pt", "Academico"];
  const size = Font.convertSizeToPixelValue(fontSize);
  const regular = /\b(?:bold|[7-9]00)\b/.test(prefix) ? "bold" : "regular";
  const order = family.includes("Bravura") ? ["music", regular] as const : [regular, "music"] as const;
  const [primary, secondary] = order;
  const run: TextRun = {
    glyphs: [], width: 0, actualBoundingBoxAscent: 0, actualBoundingBoxDescent: 0,
    actualBoundingBoxLeft: 0, actualBoundingBoxRight: 0,
    fontBoundingBoxAscent: SCORE_OUTLINES[primary].ascent / SCORE_OUTLINES[primary].units * size,
    fontBoundingBoxDescent: -SCORE_OUTLINES[primary].descent / SCORE_OUTLINES[primary].units * size,
  };
  let inkLeft = Infinity, inkRight = -Infinity;
  for (const char of text) {
    const cp = char.codePointAt(0)!;
    const face = SCORE_OUTLINES[primary].glyphs[cp] ? primary : secondary;
    const builtIn = SCORE_OUTLINES[face].glyphs[cp];
    const extra = !builtIn ? supplemental[regular].get(cp) : undefined;
    const glyph = builtIn ?? extra?.glyph ?? SCORE_OUTLINES.regular.glyphs[63];
    const [advance, minX, minY, maxX, maxY, path] = glyph;
    const scale = size / (builtIn ? SCORE_OUTLINES[face].units : extra?.units ?? SCORE_OUTLINES.regular.units);
    const x = run.width;
    if (path && minX !== null && minY !== null && maxX !== null && maxY !== null) {
      const key = builtIn ? face + "-" + cp : extra ? "supplement-" + regular + "-" + cp : "regular-63";
      run.glyphs.push({ key, path, x, y: 0, scale });
      run.actualBoundingBoxAscent = Math.max(run.actualBoundingBoxAscent, maxY * scale);
      run.actualBoundingBoxDescent = Math.max(run.actualBoundingBoxDescent, -minY * scale);
      inkLeft = Math.min(inkLeft, x + minX * scale);
      inkRight = Math.max(inkRight, x + maxX * scale);
    }
    run.width += advance * scale;
  }
  if (inkLeft !== Infinity) {
    run.actualBoundingBoxLeft = -inkLeft;
    run.actualBoundingBoxRight = inkRight;
  }
  if (metricsCache.size >= 8192) metricsCache.clear();
  metricsCache.set(cacheKey, run);
  return run;
}

let measuring = false;
const measurementContext = { font: "10pt Academico", measureText(text: string) { return textRun(text, this.font); } };
const measurementCanvas = { getContext: () => measurementContext } as unknown as HTMLCanvasElement;

/** Keep the clip editor's existing canvas and cached metrics independent. */
export function withScoreMetrics<T>(draw: () => T): T {
  if (measuring) return draw();
  const previous = Element.getTextMeasurementCanvas();
  Element.setTextMeasurementCanvas(measurementCanvas);
  Element.clearTextMeasurementCache();
  measuring = true;
  try { return draw(); }
  finally {
    // The public setter accepts only a present canvas. Restore the absent state
    // as well when a Node caller has never supplied a canvas.
    (Element.setTextMeasurementCanvas as (canvas?: HTMLCanvasElement | OffscreenCanvas) => void)(previous);
    Element.clearTextMeasurementCache();
    measuring = false;
  }
}

/** Minimal sink for SVGContext. Drawing stays identical in Node and in WebView. */
export class ScoreVectorNode {
  readonly attrs: Record<string, string> = {};
  readonly children: ScoreVectorNode[] = [];
  readonly style: Record<string, string> = {};
  textContent = "";
  constructor(readonly nodeName: string) {}
  setAttribute(key: string, value: unknown) {
    if (key !== "id" && key !== "class") this.attrs[key] = String(value);
  }
  setAttributeNS(_ns: null, key: string, value: unknown) { this.setAttribute(key, value); }
  appendChild(node: ScoreVectorNode) { this.children.push(node); return node; }
}

export class ScoreVectorContext extends SVGContext {
  readonly vector: ScoreVectorNode;
  constructor() {
    const host = new ScoreVectorNode("div");
    super(host as unknown as HTMLDivElement);
    this.vector = host.children[0];
  }
  create(type: "g"): SVGGElement;
  create(type: "path"): SVGPathElement;
  create(type: "rect"): SVGRectElement;
  create(type: "svg"): SVGSVGElement;
  create(type: "text"): SVGTextElement;
  create(type: string): SVGElement;
  create(type: string): SVGElement { return new ScoreVectorNode(type) as unknown as SVGElement; }
}

const attr = (v: string) => v.replace(/[&<>"']/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&apos;" })[c]!);
export const vectorNumber = (n: number) => String(Math.round(n * 1000) / 1000);

function inherited(node: ScoreVectorNode, parent: Record<string, string>) {
  return { ...parent, ...node.attrs };
}
// A drawn text node is a snapshot. Exporting an older page still uses the
// glyphs and metrics with which its positions were engraved.
const drawnText = new WeakMap<ScoreVectorNode, TextRun>();
function vectorText(style: Record<string, string>, node: ScoreVectorNode) {
  const cached = drawnText.get(node);
  if (cached) return cached;
  const css = [style["font-style"], style["font-weight"],
    style["font-size"] ?? "10pt", style["font-family"] ?? "Academico"].filter(Boolean).join(" ");
  const run = textRun(node.textContent, css);
  drawnText.set(node, run);
  return run;
}
const labelRun = (text: string, size: number, bold: boolean) => textRun(text, (bold ? "bold " : "") + size + "px Academico");
export function scoreTextWidth(text: string, size: number, bold = false) {
  const run = labelRun(text, size, bold);
  return Math.max(run.width, run.actualBoundingBoxLeft + run.actualBoundingBoxRight);
}
export function scoreText(ctx: ScoreVectorContext, text: string, x: number, y: number, size: number, align: "left" | "center" | "right" = "left", bold = false) {
  if (align !== "left") {
    const run = labelRun(text, size, bold);
    x -= align === "center" ? (run.actualBoundingBoxRight - run.actualBoundingBoxLeft) / 2 : run.actualBoundingBoxRight;
  }
  ctx.setFont("Academico", size + "px", bold ? "bold" : "normal").fillText(text, x, y);
}

type VectorPlacement = { root: ScoreVectorNode; x: number; y: number; scale?: number };

export function scoreSvg(width: number, height: number, placements: readonly VectorPlacement[], namespace: string, label: string) {
  const defs = new Map<string, string>();
  const fragments: string[] = [];
  const write = (node: ScoreVectorNode, parent: Record<string, string>) => {
    const kind = node.nodeName;
    const style = inherited(node, parent);
    if (kind === "text") {
      const run = vectorText(style, node);
      const x = +(node.attrs.x ?? 0), y = +(node.attrs.y ?? 0);
      for (const item of run.glyphs) {
        const id = namespace + "-" + item.key;
        if (!defs.has(id)) defs.set(id, item.path);
        fragments.push('<use href="#' + id + '" fill="' + attr(style.fill ?? "black") + '" stroke="none" transform="translate('
          + vectorNumber(x + item.x) + ' ' + vectorNumber(y - item.y) + ') scale(' + item.scale + ' ' + -item.scale + ')"/>');
      }
    } else {
      const tag = kind === "svg" ? "g" : kind;
      const attrs = Object.entries(node.attrs).filter(([key]) => !key.startsWith("font-") && !key.startsWith("shadow"))
        .map(([key, value]) => " " + key + '="' + attr(value) + '"').join("");
      if (!node.children.length) fragments.push("<" + tag + attrs + "/>");
      else {
        fragments.push("<" + tag + attrs + ">");
        node.children.forEach(child => write(child, style));
        fragments.push("</" + tag + ">");
      }
    }
  };
  placements.forEach(({ root, x, y, scale }) => {
    fragments.push('<g transform="translate(' + vectorNumber(x) + ' ' + vectorNumber(y) + ') scale(' + (scale ?? 1) + ')">');
    write(root, {});
    fragments.push("</g>");
  });
  return '<svg xmlns="http://www.w3.org/2000/svg" role="img" aria-label="' + attr(label) + '" viewBox="0 0 '
    + vectorNumber(width) + ' ' + vectorNumber(height) + '"><defs>'
    + [...defs].map(([id, d]) => '<path id="' + id + '" d="' + attr(d) + '"/>').join("")
    + "</defs>" + fragments.join("") + "</svg>";
}

const matrixScale = (value: number) => value.toFixed(8);
const pdfMatrix = (x: number, y: number, scaleX: number, scaleY: number) =>
  matrixScale(scaleX) + " 0 0 " + matrixScale(scaleY) + " " + vectorNumber(x) + " " + vectorNumber(y) + " cm\n";
const pdfCoords = (values: readonly number[]) => values.map(vectorNumber).join(" ");
function pdfPath(path: string) {
  const parts = path.match(/[MLCQAZ]|-?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:e[+-]?[0-9]+)?/gi) ?? [];
  let out = "", x = 0, y = 0;
  for (let i = 0; i < parts.length;) {
    const op = parts[i++];
    const count = op === "C" ? 6 : op === "Q" ? 4 : op === "A" ? 7 : op === "Z" ? 0 : 2;
    const points = parts.slice(i, i + count).map(Number); i += count;
    if (op === "M" || op === "L") out += pdfCoords(points) + (op === "M" ? " m\n" : " l\n");
    else if (op === "C") out += pdfCoords(points) + " c\n";
    else if (op === "Q") {
      const [cx, cy, endX, endY] = points;
      out += pdfCoords([x + 2 / 3 * (cx - x), y + 2 / 3 * (cy - y), endX + 2 / 3 * (cx - endX), endY + 2 / 3 * (cy - endY), endX, endY]) + " c\n";
    } else if (op === "A") {
      // SVGContext draws circular arcs. VexFlow's full circles are two semicircles.
      const [radius, , , large, sweep, endX, endY] = points;
      const dx = (x - endX) / 2, dy = (y - endY) / 2, d = Math.hypot(dx, dy);
      const r = Math.max(radius, d), h = Math.sqrt(Math.max(0, r * r - d * d)) * (large === sweep ? -1 : 1);
      if (d && r) {
        const cx = (x + endX) / 2 - dy * h / d, cy = (y + endY) / 2 + dx * h / d;
        const start = Math.atan2(y - cy, x - cx), end = Math.atan2(endY - cy, endX - cx);
        let span = end - start;
        if (sweep && span < 0) span += 2 * Math.PI;
        if (!sweep && span > 0) span -= 2 * Math.PI;
        const segments = Math.max(1, Math.ceil(Math.abs(span) / (Math.PI / 2)));
        for (let j = 0; j < segments; j++) {
          const a = start + j * span / segments, b = start + (j + 1) * span / segments;
          const k = 4 / 3 * Math.tan((b - a) / 4);
          out += pdfCoords([cx + r * (Math.cos(a) - k * Math.sin(a)), cy + r * (Math.sin(a) + k * Math.cos(a)),
            cx + r * (Math.cos(b) + k * Math.sin(b)), cy + r * (Math.sin(b) - k * Math.cos(b)), cx + r * Math.cos(b), cy + r * Math.sin(b)]) + " c\n";
        }
      }
    } else if (op === "Z") out += "h\n";
    if (count) [x, y] = points.slice(-2);
  }
  return out;
}

export function scorePdfStream(pageHeightPt: number, unitPt: number, placements: readonly VectorPlacement[]) {
  const parts = [pdfMatrix(0, pageHeightPt, unitPt, -unitPt), "0 g 0 G\n"];
  const glyphPaths = new Map<string, string>();
  const write = (node: ScoreVectorNode, parent: Record<string, string>) => {
    const style = inherited(node, parent);
    const x = +(node.attrs.x ?? 0), y = +(node.attrs.y ?? 0);
    if (node.nodeName === "text") {
      for (const item of vectorText(style, node).glyphs) {
        let path = glyphPaths.get(item.key);
        if (path === undefined) {
          path = pdfPath(item.path);
          glyphPaths.set(item.key, path);
        }
        parts.push("q\n", pdfMatrix(x + item.x, y - item.y, item.scale, -item.scale), path, "f\nQ\n");
      }
    } else if (node.nodeName === "path" || node.nodeName === "rect") {
      if (style.opacity === "0") return;
      const fill = style.fill !== "none", stroke = style.stroke !== "none";
      if (stroke) parts.push((style["stroke-width"] ?? "1") + " w\n");
      parts.push(node.nodeName === "path" ? pdfPath(node.attrs.d ?? "")
        : pdfCoords([x, y, +(node.attrs.width ?? 0), +(node.attrs.height ?? 0)]) + " re\n");
      parts.push(fill && stroke ? "B\n" : fill ? "f\n" : stroke ? "S\n" : "n\n");
    }
    node.children.forEach(child => write(child, style));
  };
  for (const { root, x, y, scale = 1 } of placements) {
    parts.push("q\n", pdfMatrix(x, y, scale, scale));
    write(root, {});
    parts.push("Q\n");
  }
  return parts.join("");
}
