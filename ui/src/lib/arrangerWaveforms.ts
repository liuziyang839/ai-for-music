import type { Clip } from "../bridge/types";
import { backend } from "../store";

type Task = { clipId: string; points: number };
type Request = { key: string; generation: number };
const CACHE_LIMIT = 512;
const REQUEST_LIMIT = 2;
const cache = new Map<string, { points: number; peaks: Float32Array | null }>();
const signatures = new WeakMap<Clip, string>();
const visible = new Set<string>();
const queue = new Map<string, Task>();
const inFlight = new Set<Request>();
let projectPath: string | undefined;
let generation = 0;
let timer: number | undefined;
export let waveformVersion = 0;

export function beginWaveformFrame(path: string | undefined) {
  visible.clear();
  if (projectPath === path) return;
  projectPath = path;
  generation++;
  cache.clear();
  queue.clear();
}

function storeWaveform(request: Request, points: number, peaks: number[] | null) {
  if (request.generation !== generation) return;
  cache.set(request.key, { points, peaks: peaks?.length ? Float32Array.from(peaks) : null });
  // Keep the current view stable even if it contains more entries than the cache limit.
  if (cache.size > CACHE_LIMIT) for (const key of cache.keys()) {
    if (!visible.has(key)) cache.delete(key);
    if (cache.size <= CACHE_LIMIT) break;
  }
  waveformVersion++;
}

function schedule() {
  if (timer !== undefined || !queue.size || inFlight.size >= REQUEST_LIMIT) return;
  timer = window.setTimeout(() => {
    timer = undefined;
    while (inFlight.size < REQUEST_LIMIT && queue.size) {
      const [key, task] = queue.entries().next().value!;
      queue.delete(key);
      if (!visible.has(key)) continue;
      const request = { key, generation };
      inFlight.add(request);
      backend.request<{ peaks: number[] }>("audio.peaks", { clipId: task.clipId, points: task.points })
        .then((reply) => storeWaveform(request, task.points, reply.ok ? reply.result?.peaks ?? null : null),
          () => storeWaveform(request, task.points, null))
        .finally(() => { inFlight.delete(request); schedule(); });
    }
  }, 0);
}

export function getWaveform(clip: Clip, tempoKey: string, width: number) {
  if (width < 8) return null;
  let signature = signatures.get(clip);
  if (!signature) {
    signature = JSON.stringify([clip.id, clip.file, clip.startBeat, clip.offsetBeats, clip.lengthBeats,
      clip.warp?.version, clip.takeStack?.sections ?? []]);
    signatures.set(clip, signature);
  }
  const key = signature + ":" + tempoKey;
  visible.add(key);
  const points = Math.min(1024, Math.max(32, 2 ** Math.ceil(Math.log2(width))));
  const hit = cache.get(key);
  if (!hit || hit.points < points) {
    const pending = queue.get(key);
    if (pending) pending.points = Math.max(pending.points, points);
    else if (![...inFlight].some((request) => request.key === key && request.generation === generation)) {
      queue.set(key, { clipId: clip.id, points });
      schedule();
    }
  }
  return hit?.peaks ?? null;
}
