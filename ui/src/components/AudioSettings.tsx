// Audio device settings: output/input device, driver type, sample rate, buffer,
// plus a test tone so users can confirm they actually hear the app.
import { useEffect, useState } from "react";
import { createPortal } from "react-dom";
import { backend, cmd, useStore } from "../store";
import * as I from "./Icons";

export interface AudioCurrent {
  type: string; output: string; input: string; sampleRate: number; bufferSize: number;
  availableSampleRates?: number[]; availableBufferSizes?: number[];
  outputLatencyMs?: number; inputLatencyMs?: number; systemDefaultOutput?: string; isVirtual?: boolean;
}
export interface AudioDevices { types: { name: string; outputs: string[]; inputs: string[] }[]; current: AudioCurrent; error?: string }

const TYPE_NAMES: Record<string, string> = {
  "Windows Audio": "Windows 音频（共享，推荐）",
  "Windows Audio (Exclusive Mode)": "Windows 音频（独占，低延迟）",
  "Windows Audio (Low Latency Mode)": "Windows 音频（低延迟模式）",
  DirectSound: "DirectSound（兼容旧设备）",
  ASIO: "ASIO（专业声卡）",
};
export const looksVirtual = (name: string) => /virtual|虚拟|\bUU\b|VB-Audio|CABLE|Voicemeeter|Steam Streaming|NVIDIA Broadcast/i.test(name);

export function openAudioSettings() { useStore.getState().set({ showAudio: true }); }

export function AudioSettings() {
  const show = useStore((s) => s.showAudio);
  if (!show) return null;
  return <Dialog />;
}

function Dialog() {
  const close = () => useStore.getState().set({ showAudio: false });
  const [data, setData] = useState<AudioDevices | null>(null);
  const [error, setError] = useState("");
  const [busy, setBusy] = useState(false);
  const [toneOk, setToneOk] = useState<boolean | null>(null);

  const load = async () => {
    const r = await backend.request<AudioDevices>("audio.devices");
    if (r.ok && r.result) { setData(r.result); setError(r.result.error ?? ""); }
    else setError(r.error?.includes("Unknown method") ? "当前引擎版本还不支持选择音频设备，请更新后重试" : r.error ?? "无法读取音频设备");
  };
  useEffect(() => { void load(); }, []);

  const apply = async (change: Partial<AudioCurrent>) => {
    setBusy(true); setToneOk(null);
    const r = await backend.request<AudioCurrent>("audio.set", change);
    setBusy(false);
    if (!r.ok) { setError(r.error ?? "设备无法打开"); useStore.getState().toast("设备无法打开，已保持原来的设置", "error"); }
    else setError("");
    await load();
    // Refresh the status bar device name right away.
    const s = await backend.request("session.get");
    if (s.ok && s.result) useStore.getState().applySession(s.result);
  };
  const tone = async () => {
    setToneOk(null);
    const r = await cmd<{ played: boolean }>("audio.test_tone", { seconds: 1.2, frequency: 440 });
    setToneOk(!!r?.played);
  };

  const cur = data?.current;
  const type = data?.types.find((t) => t.name === cur?.type);
  const virtual = cur ? (cur.isVirtual ?? looksVirtual(cur.output)) : false;
  const realOutputs = type?.outputs.filter((o) => !looksVirtual(o)) ?? [];

  return createPortal(
    <div className="modal-back" onPointerDown={close}>
      <section className="modal audio-settings" role="dialog" aria-modal="true" aria-label="音频设置" onPointerDown={(e) => e.stopPropagation()}
        onKeyDown={(e) => { e.stopPropagation(); if (e.key === "Escape") close(); }}>
        <div className="phead"><I.Wave size={14} /><span className="title">音频设置</span>
          <button className="btn flat icon small" title="关闭" onClick={close}><I.X size={13} /></button></div>
        <div className="audio-body">
          {!data && !error && <div className="empty">正在读取音频设备…</div>}
          {error && <div className="audio-alert error">{error}</div>}
          {cur && virtual && (
            <div className="audio-alert warn">
              <b>当前输出是虚拟设备「{cur.output}」</b>
              <span>声音会被送进这个软件模拟的声卡（例如远程桌面工具），本机扬声器/耳机可能听不到。请在下面换成你的实际设备{realOutputs.length ? `，例如「${realOutputs[0]}」` : ""}。</span>
              {realOutputs[0] && <button className="btn small primary" disabled={busy} onClick={() => apply({ output: realOutputs[0] })}>改用 {realOutputs[0]}</button>}
            </div>
          )}
          {data && cur && (
            <div className="audio-grid">
              <label>驱动类型
                <select className="input" value={cur.type} disabled={busy} onChange={(e) => apply({ type: e.target.value })}>
                  {data.types.map((t) => <option key={t.name} value={t.name}>{TYPE_NAMES[t.name] ?? t.name}</option>)}
                </select>
              </label>
              <label>输出设备（声音从这里出来）
                <select className="input" value={cur.output} disabled={busy} onChange={(e) => apply({ output: e.target.value })}>
                  {(type?.outputs ?? [cur.output]).map((o) => (
                    <option key={o} value={o}>{o}{o === cur.systemDefaultOutput ? "（系统默认）" : ""}{looksVirtual(o) ? " · 虚拟设备" : ""}</option>
                  ))}
                </select>
              </label>
              <label>输入设备（录音用）
                <select className="input" value={cur.input} disabled={busy} onChange={(e) => apply({ input: e.target.value })}>
                  <option value="">无</option>
                  {(type?.inputs ?? []).map((o) => <option key={o} value={o}>{o}</option>)}
                </select>
              </label>
              <label>采样率
                <select className="input" value={cur.sampleRate} disabled={busy} onChange={(e) => apply({ sampleRate: Number(e.target.value) })}>
                  {(cur.availableSampleRates?.length ? cur.availableSampleRates : [cur.sampleRate]).map((r) => <option key={r} value={r}>{(r / 1000).toFixed(1)} kHz</option>)}
                </select>
              </label>
              <label>缓冲区（越小延迟越低，越大越不容易爆音）
                <select className="input" value={cur.bufferSize} disabled={busy} onChange={(e) => apply({ bufferSize: Number(e.target.value) })}>
                  {(cur.availableBufferSizes?.length ? cur.availableBufferSizes : [cur.bufferSize]).map((b) => (
                    <option key={b} value={b}>{b} 采样 · {(b / cur.sampleRate * 1000).toFixed(1)} ms</option>
                  ))}
                </select>
              </label>
              <div className="audio-latency">
                <span className="label">延迟</span>
                <span>输出 {cur.outputLatencyMs?.toFixed(1) ?? "—"} ms · 输入 {cur.inputLatencyMs?.toFixed(1) ?? "—"} ms</span>
              </div>
            </div>
          )}
          {data && (
            <div className="audio-test">
              <button className="btn primary" disabled={busy} onClick={tone}><I.Play size={12} />播放测试音</button>
              <span>{toneOk === null ? "播放 1 秒 440 Hz 的提示音，确认能听到声音" : toneOk ? "已发出测试音。没听到？换一个输出设备再试，或检查系统音量。" : "测试音没有播放成功"}</span>
            </div>
          )}
          <p className="audio-note">不需要外接声卡：电脑自带的 Realtek 声卡、显示器/电视的 HDMI 音频、USB 耳机都可以直接用。外接专业声卡（ASIO）主要是为了更低的录音延迟和更好的话放，后续会支持。</p>
        </div>
      </section>
    </div>,
    document.body,
  );
}
