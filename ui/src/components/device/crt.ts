// Convex CRT glass for the retro synth window: a display is drawn into an offscreen canvas and copied back through a
// slight barrel distortion (the centre bulges ~3.5 %, the corners fall away to black) with a hint of red/blue
// fringing towards the edges. Pointer positions are mapped through the same formula (crtSource), so dragging on a
// distorted display still lands on the curve under the pointer. Outside a .synth-window the draw runs unchanged.

/** Barrel strength: k magnifies the centre by 1 / (1 - k) and keeps the edge midpoints in place. 0 = flat glass:
 *  the fisheye was tried at 0.035 and turned off (2026-12-05); crt() then draws straight through. */
export const CRT_BARREL = 0;

/** Normalised output position (-1..1 on each axis) -> the source position it shows. */
export function crtWarp(u: number, v: number, k = CRT_BARREL): [number, number] {
  const f = 1 + k * (u * u + v * v - 1);
  return [u * f, v * f];
}

/** Pointer position inside a distorted display (px from its top-left) -> the undistorted position the draw used. */
export function crtSource(x: number, y: number, width: number, height: number): [number, number] {
  if (CRT_BARREL === 0) return [x, y];
  const [u, v] = crtWarp(x / width * 2 - 1, y / height * 2 - 1);
  return [(u + 1) / 2 * width, (v + 1) / 2 * height];
}

/** Is this element inside the retro window (where the displays are CRT glass)? */
export const isCrt = (element: Element | null | undefined) => !!element?.closest(".synth-window");

type Lut = { width: number; height: number; red: Int32Array; green: Int32Array; blue: Int32Array };
// One table per display size (a window shows a dozen displays of a few sizes).
const luts = new Map<string, Lut>();
function lut(width: number, height: number): Lut {
  const key = `${width}x${height}`;
  const cached = luts.get(key);
  if (cached) return cached;
  const size = width * height;
  const red = new Int32Array(size), green = new Int32Array(size), blue = new Int32Array(size);
  const sample = (u: number, v: number, k: number) => {
    const [su, sv] = crtWarp(u, v, k);
    const x = Math.round((su + 1) / 2 * width - .5), y = Math.round((sv + 1) / 2 * height - .5);
    return x < 0 || y < 0 || x >= width || y >= height ? -1 : y * width + x;
  };
  for (let y = 0; y < height; y++) for (let x = 0; x < width; x++) {
    const u = (x + .5) / width * 2 - 1, v = (y + .5) / height * 2 - 1, i = y * width + x;
    // Lateral colour: red lands a little further out than blue, growing towards the edges.
    green[i] = sample(u, v, CRT_BARREL);
    red[i] = sample(u, v, CRT_BARREL + .006);
    blue[i] = sample(u, v, CRT_BARREL - .006);
  }
  const made = { width, height, red, green, blue };
  if (luts.size > 32) luts.clear();
  luts.set(key, made);
  return made;
}

const scratch = new Map<string, { canvas: HTMLCanvasElement; context: CanvasRenderingContext2D }>();
function offscreen(width: number, height: number) {
  const key = `${width}x${height}`;
  let entry = scratch.get(key);
  if (!entry) {
    const canvas = document.createElement("canvas");
    canvas.width = width; canvas.height = height;
    const context = canvas.getContext("2d", { willReadFrequently: true })!;
    entry = { canvas, context };
    if (scratch.size > 24) scratch.clear();
    scratch.set(key, entry);
  }
  return entry;
}

type Draw = (g: CanvasRenderingContext2D, w: number, h: number) => void;
/** Wrap a useCanvas draw so it renders through the CRT glass inside the synth window. The offscreen context keeps a
 *  link to the visible display (`afmScope`) so colour lookups resolve the window's CRT palette. */
export function crt(draw: Draw): Draw {
  return (g, w, h) => {
    const element = g.canvas.parentElement;
    if (!isCrt(element) || CRT_BARREL === 0) { draw(g, w, h); return; }
    const width = g.canvas.width, height = g.canvas.height;
    const { context } = offscreen(width, height);
    (context as CanvasRenderingContext2D & { afmScope?: Element | null }).afmScope = element;
    context.setTransform(1, 0, 0, 1, 0, 0);
    context.clearRect(0, 0, width, height);
    context.setTransform(width / w, 0, 0, height / h, 0, 0);
    context.save();
    draw(context, w, h);
    context.restore();
    const source = context.getImageData(0, 0, width, height).data;
    const output = g.createImageData(width, height);
    const target = output.data;
    const map = lut(width, height);
    for (let i = 0, n = width * height; i < n; i++) {
      const r = map.red[i], c = map.green[i], b = map.blue[i], o = i * 4;
      if (c < 0) continue;  // beyond the glass: transparent, the bezel shows through
      target[o] = r < 0 ? 0 : source[r * 4];
      target[o + 1] = source[c * 4 + 1];
      target[o + 2] = b < 0 ? 0 : source[b * 4 + 2];
      target[o + 3] = Math.max(source[c * 4 + 3], r < 0 ? 0 : source[r * 4 + 3], b < 0 ? 0 : source[b * 4 + 3]);
    }
    g.putImageData(output, 0, 0);
  };
}
