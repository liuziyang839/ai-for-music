// Step through neighbouring samples (same folder / same category) for the sampler and drum pads:
// mouse wheel over a pad or the sample name swaps to the previous / next sound, like browsing in Battery
// or Logic's Drum Machine Designer.
import type { LibraryItem } from "../bridge/types";
import { backend } from "../store";

const origin = new Map<string, string>();
/** Remember which library file a pad / zone came from (copied project assets lose the original path). */
export const rememberOrigin = (key: string, path: string) => origin.set(key, path);

const dirname = (p: string) => p.replace(/[\\/][^\\/]*$/, "");
const base = (p: string) => (p.split(/[\\/]/).pop() ?? p).replace(/\.[^.]+$/, "");

/** Resolves the library item a pad's sound came from, by remembered origin or by file name. */
async function resolve(key: string, file: string | undefined, libraryPath?: string): Promise<LibraryItem | null> {
  const known = libraryPath ?? origin.get(key);
  const query = known ? base(known) : file ? base(file) : "";
  if (!query) return null;
  const r = await backend.request<{ items: LibraryItem[] }>("library.search", { query, limit: 50 });
  const items = r.ok && r.result ? r.result.items : [];
  return items.find((i) => i.path === known) ?? items.find((i) => base(i.path) === query) ?? items[0] ?? null;
}

/** The sample `dir` steps away in the same folder (wrapping), with the same kind (one-shot / loop). */
export async function neighbourSample(key: string, file: string | undefined, dir: 1 | -1, libraryPath?: string): Promise<LibraryItem | null> {
  const current = await resolve(key, file, libraryPath);
  if (!current) return null;
  const r = await backend.request<{ items: LibraryItem[] }>("library.search", { folder: dirname(current.path), kind: current.kind, sort: "name", limit: 1000 });
  const items = (r.ok && r.result ? r.result.items : []).filter((i) => dirname(i.path) === dirname(current.path));
  if (!items.length) return null;
  const at = items.findIndex((i) => i.path === current.path);
  const next = items[((at < 0 ? 0 : at) + dir + items.length) % items.length];
  rememberOrigin(key, next.path);
  return next;
}

/** Turns wheel deltas into ±1 steps (one notch = one step, trackpads accumulate). */
export function wheelStepper(onStep: (dir: 1 | -1) => void) {
  let acc = 0, busy = false;
  return (event: { deltaY: number; deltaMode: number; preventDefault(): void; stopPropagation(): void }) => {
    event.preventDefault(); event.stopPropagation();
    acc += event.deltaMode === 1 ? event.deltaY * 33 : event.deltaY;
    if (busy || Math.abs(acc) < 50) return;
    const dir: 1 | -1 = acc > 0 ? 1 : -1;
    acc = 0; busy = true;
    Promise.resolve(onStep(dir)).finally(() => { busy = false; });
  };
}
