// Minimal client for JUCE's WebBrowserComponent native integration
// (same wire protocol as juce_gui_extra/native/typescript/webview-interop).
import type { Backend, DialogKind, Response } from "./types";

interface JuceBackend {
  addEventListener(id: string, fn: (payload: unknown) => void): [string, number];
  removeEventListener(token: [string, number]): void;
  emitEvent(id: string, payload: unknown): void;
}

declare global {
  interface Window {
    __JUCE__?: {
      backend: JuceBackend;
      initialisationData: Record<string, unknown[]>;
    };
  }
}

export function hasNativeBackend(): boolean {
  const fns = window.__JUCE__?.initialisationData?.__juce__functions;
  return Array.isArray(fns) && fns.includes("afm_request");
}

export function createNativeBackend(): Backend {
  const juce = window.__JUCE__!.backend;
  let nextId = 0;
  const pending = new Map<number, (v: unknown) => void>();
  juce.addEventListener("__juce__complete", (payload) => {
    const { promiseId, result } = payload as { promiseId: number; result: unknown };
    const resolve = pending.get(promiseId);
    if (resolve) {
      pending.delete(promiseId);
      resolve(result);
    }
  });
  const call = (name: string, ...params: unknown[]) =>
    new Promise<unknown>((resolve) => {
      const resultId = nextId++;
      pending.set(resultId, resolve);
      juce.emitEvent("__juce__invoke", { name, params, resultId });
    });

  return {
    native: true,
    async request(method, params = {}, expectedRevision) {
      const id = crypto.randomUUID();
      return (await call("afm_request", { id, method, params, ...(expectedRevision === undefined ? {} : { expectedRevision }) })) as Response;
    },
    async dialog(kind: DialogKind, title?: string) {
      const r = await call("afm_dialog", { kind, title });
      return typeof r === "string" && r.length > 0 ? r : null;
    },
    async revealExport(jobId: string) {
      return await call("afm_window", { action: "reveal_export", jobId }) === true;
    },
    async uiZoom(factor?: number) {
      const r = await call("afm_window", factor === undefined ? { action: "get_zoom" } : { action: "zoom", factor });
      return typeof r === "number" ? r : 1;
    },
    on(event: string, fn: (p: any) => void) {
      const token = juce.addEventListener(event, fn);
      return () => juce.removeEventListener(token);
    },
  } as Backend;
}
