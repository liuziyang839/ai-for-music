import { backend, cmd, useStore } from "../store";

export const isAudioSampleFile = (file: Pick<File, "name">) => /\.(wav|aif|aiff|flac|mp3|ogg)$/i.test(file.name);
export type SamplerMode = "classic" | "one_shot" | "slice";
type LoadedSampler = { trackId: string; instanceId: string };

export async function loadSamplerSource(params: Record<string, unknown> & { mode?: SamplerMode }) {
  if (params.mode === "slice") {
    const deadline = performance.now() + 30000;
    for (;;) {
      const response = await backend.request<{ status: string }>("sampler.slice_preview", params);
      if (!response.ok) throw new Error(response.error ?? "切片分析失败");
      if (response.result?.status === "ready") break;
      if (performance.now() >= deadline) throw new Error("切片分析超时");
      await new Promise((resolve) => setTimeout(resolve, 75));
    }
  }
  return cmd<LoadedSampler>("sampler.load", params);
}

/** Native requests are bounded. Stream browser File data with ordered offsets. */
export async function withUploadedSample<T>(file: File, action: (source: { uploadId: string; path: string }) => Promise<T>) {
  if (!isAudioSampleFile(file)) throw new Error("请选择 WAV、AIFF、FLAC、MP3 或 OGG 音频");
  const project = useStore.getState().session?.projectPath;
  const request = async <R,>(params: Record<string, unknown>) => {
    const response = await backend.request<R>("sampler.upload", params);
    if (!response.ok || response.result === undefined) throw new Error(response.error ?? "采样上传失败");
    return response.result;
  };
  const { uploadId } = await request<{ uploadId: string }>({ phase: "begin", filename: file.name, bytes: file.size });
  try {
    for (let offset = 0; offset < file.size; offset += 256 * 1024) {
      const bytes = new Uint8Array(await file.slice(offset, offset + 256 * 1024).arrayBuffer());
      const parts: string[] = [];
      for (let start = 0; start < bytes.length; start += 8192) parts.push(String.fromCharCode(...bytes.subarray(start, start + 8192)));
      await request({ phase: "chunk", uploadId, offset, dataBase64: btoa(parts.join("")) });
    }
    const completed = await request<{ path: string }>({ phase: "end", uploadId });
    if (useStore.getState().session?.projectPath !== project) throw new Error("工程已切换，请在当前工程重新载入采样");
    return await action({ uploadId, path: completed.path });
  } finally {
    await backend.request("sampler.upload", { phase: "cancel", uploadId });
  }
}

export async function dropSamplerFile(file: File, destination: Record<string, unknown>) {
  const loaded = await withUploadedSample(file, ({ uploadId }) => loadSamplerSource({ ...destination, uploadId }));
  if (loaded) useStore.setState({ selectedTrackId: loaded.trackId, dock: "devices", dockOpen: true });
  return loaded;
}
