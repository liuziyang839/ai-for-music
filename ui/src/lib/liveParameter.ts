export interface LiveTarget {
  method: string;
  params: Record<string, unknown>;
  toValue?: (value: number) => number;
  onSettled?: () => void | Promise<void>;
}

type Phase = "begin" | "update" | "end" | "cancel";
type GestureValue = number | number[];
export interface GestureTransport {
  send: (params: Record<string, unknown>) => Promise<void>;
  refresh: () => Promise<void>;
  frame: (callback: FrameRequestCallback) => number;
  cancelFrame: (id: number) => void;
}

/** One in-flight update and one pending value, independent of pointer event rate. */
export class LiveParameterGesture {
  private pending: GestureValue | undefined;
  private frameId = 0;
  private lastFrame = -Infinity;
  private closed = false;
  private busy = true;
  private failure: unknown;
  private inFlight: Promise<void>;

  constructor(private target: LiveTarget | LiveTarget[], private transport: GestureTransport,
    private gestureId = crypto.randomUUID()) {
    this.inFlight = this.send("begin").catch((error) => { this.failure = error; }).finally(() => {
      this.busy = false;
      if (this.pending !== undefined) this.schedule();
    });
  }

  private send(phase: Phase, value?: GestureValue) {
    if (Array.isArray(this.target)) {
      if (value !== undefined && (!Array.isArray(value) || value.length !== this.target.length))
        throw new Error("Live values must match targets");
      const values = Array.isArray(value) ? value : undefined;
      return this.transport.send({ gestureId: this.gestureId, phase,
        ...(phase === "begin" ? { targets: this.target.map((target) => ({ method: target.method, params: target.params })) } : {}),
        ...(values ? { values: this.target.map((target, index) => target.toValue?.(values[index]) ?? values[index]) } : {}) });
    }
    if (Array.isArray(value)) throw new Error("Expected one live value");
    return this.transport.send({ gestureId: this.gestureId, phase,
      ...(phase === "begin" ? { target: { method: this.target.method, params: this.target.params } } : {}),
      ...(value === undefined ? {} : { value: this.target.toValue?.(value) ?? value }) });
  }

  update(value: GestureValue) {
    if (this.closed) return;
    this.pending = value;
    this.schedule();
  }

  private schedule() {
    if (this.frameId || this.closed || this.busy) return;
    this.frameId = this.transport.frame((time) => {
      this.frameId = 0;
      if (time - this.lastFrame < 1000 / 60 - 0.1) { this.schedule(); return; }
      this.lastFrame = time;
      const value = this.pending;
      this.pending = undefined;
      if (value === undefined) return;
      this.busy = true;
      this.inFlight = this.inFlight.then(async () => {
        if (!this.closed && !this.failure) await this.send("update", value);
      }).catch((error) => { this.failure = error; }).finally(() => {
        this.busy = false;
        if (this.pending !== undefined) this.schedule();
      });
    });
  }

  async finish(value: GestureValue, cancel = false) {
    this.closed = true;
    this.transport.cancelFrame(this.frameId);
    this.frameId = 0;
    this.pending = undefined;
    await this.inFlight;
    try {
      await this.send(cancel || this.failure ? "cancel" : "end", value);
      if (this.failure) throw this.failure;
    } finally {
      await this.transport.refresh();
    }
  }
}
