import type { StemModelProgress, StemModelStatus } from "./types";

type MockDownload = StemModelProgress & {
  kind: "stem_model_download";
  running: boolean;
  progress: number;
  result?: { ok: boolean; id?: string; cached?: boolean; cancelled?: boolean };
};

export function mockStemModels(uid: () => string, emit: (event: string, payload: unknown) => void) {
  const tiers: StemModelStatus[] = [
    { tier: "fast", id: "scnet", name: "SCNET INT8", bytes: 12900277, downloaded: true, bundled: true,
      estimatedSecondsPerMinute: 36, estimatedMeasured: false },
    { tier: "quality", id: "scnet-large", name: "SCNET-LARGE INT8", bytes: 45082486, downloaded: true, bundled: true,
      estimatedSecondsPerMinute: 81, estimatedMeasured: false },
    { tier: "vocals", id: "kim-mel-roformer", name: "Kim Mel-Band RoFormer", bytes: 464050097, downloaded: false, bundled: false,
      estimatedSecondsPerMinute: 134, estimatedMeasured: false },
  ];
  const jobs = new Map<string, MockDownload>();
  const publish = ({ jobId, id, receivedBytes, totalBytes, state }: MockDownload) =>
    emit("afm_stem_model_progress", { jobId, id, receivedBytes, totalBytes, state } satisfies StemModelProgress);
  const job = (id: string) => {
    const entry = jobs.get(id);
    return entry ? { ...entry } : undefined;
  };
  const result = (id: string) => {
    const entry = job(id);
    if (!entry) throw new Error("Job not found");
    return entry;
  };
  return {
    job,
    read: {
      "stems.models_status": () => ({ tiers: tiers.map((tier) => ({ ...tier })) }),
      "stems.model_download": ({ id }: { id: string }) => {
        const tier = tiers.find((entry) => entry.id === id && !entry.bundled);
        if (!tier) throw new Error("This stem model cannot be downloaded");
        const existing = [...jobs.values()].find((entry) => entry.id === id && entry.running);
        if (existing) return { jobId: existing.jobId, id };
        while (jobs.size >= 10) {
          const oldest = jobs.keys().next().value;
          if (oldest !== undefined) jobs.delete(oldest);
        }
        const cached = tier.downloaded;
        const entry: MockDownload = {
          jobId: uid(), id, kind: "stem_model_download", totalBytes: tier.bytes,
          receivedBytes: cached ? tier.bytes : 0, running: true, progress: cached ? 1 : 0,
          state: cached ? "verifying" : "downloading",
        };
        jobs.set(entry.jobId, entry);
        publish(entry);
        const increments = cached ? [1] : [.25, .65, 1];
        increments.forEach((progress, index) => {
          setTimeout(() => {
            if (!entry.running) return;
            entry.progress = progress;
            entry.receivedBytes = Math.floor(progress * entry.totalBytes);
            if (progress === 1) {
              entry.state = "verifying";
              publish(entry);
              tier.downloaded = true;
              entry.state = "completed";
              entry.running = false;
              entry.result = { ok: true, id, cached };
            }
            publish(entry);
          }, 150 * (index + 1));
        });
        return { jobId: entry.jobId, id };
      },
      "stems.status": ({ jobId }: { jobId: string }) => result(jobId),
      "stems.cancel": ({ jobId }: { jobId: string }) => {
        const entry = jobs.get(jobId);
        if (!entry?.running) throw new Error("Job is already finished");
        entry.running = false;
        entry.state = "cancelled";
        entry.result = { ok: false, cancelled: true };
        publish(entry);
        return true;
      },
    },
  };
}
