import { useState } from "react";
import type { InstrumentBus } from "../bridge/types";
import { cmd, useStore } from "../store";
import * as I from "./Icons";

export function openInstrumentOutputs(instanceId: string) {
  useStore.getState().set({ instrumentOutputsId: instanceId });
}

export function InstrumentOutputs() {
  const id = useStore((s) => s.instrumentOutputsId);
  return id ? <OutputsDialog key={id} id={id} /> : null;
}

function OutputsDialog({ id }: { id: string }) {
  const session = useStore((s) => s.session);
  const [busy, setBusy] = useState(false);
  const owner = session?.tracks.find((track) => track.plugins.some((plugin) => plugin.id === id));
  const plugin = owner?.plugins.find((effect) => effect.id === id);
  const buses = plugin?.outputBuses ?? [];
  const enabled = buses.filter((bus) => bus.index > 0 && bus.enabled).map((bus) => bus.index);
  const disabled = busy || session?.recording || buses.length < 2;
  const close = () => useStore.getState().set({ instrumentOutputsId: null });

  async function setOutputs(indices: number[]) {
    if (disabled) return;
    setBusy(true);
    await cmd("routing.instrument_outputs_set", { instanceId: id, busIndices: indices });
    setBusy(false);
  }

  function toggle(bus: InstrumentBus) {
    void setOutputs(bus.enabled ? enabled.filter((index) => index !== bus.index) : [...enabled, bus.index]);
  }

  return (
    <div className="modal-back" onPointerDown={close}>
      <div className="modal stem-dialog" role="dialog" aria-modal="true" aria-labelledby="instrument-outputs-title"
        onPointerDown={(e) => e.stopPropagation()}>
        <div className="phead">
          <I.Chain size={14} /><span id="instrument-outputs-title" className="title">{plugin?.name ?? "音源"} · 多输出</span>
          <button className="btn flat icon small" title="关闭音源输出" onClick={close}><I.X size={13} /></button>
        </div>
        <div className="stem-options">
          <p className="stem-explainer">在音源原厂界面分配各个声音的输出，再勾选要单独混音的通道。取消勾选后会保留该通道的效果和推子设置。</p>
          <div className="stem-tracks-head">
            <span className="label">额外输出 {enabled.length} / {Math.max(0, buses.length - 1)}</span>
            <button className="btn flat small" disabled={disabled} onClick={() => setOutputs(buses.filter((b) => b.index > 0).map((b) => b.index))}>全部启用</button>
            <button className="btn flat small" disabled={disabled || !enabled.length} onClick={() => setOutputs([])}>关闭额外输出</button>
          </div>
          <div className="stem-tracks">
            {buses.map((bus) => {
              const track = session?.tracks.find((t) => t.id === bus.trackId);
              return <div className="stem-track" key={bus.index}>
                <input type="checkbox" aria-label={`启用 ${bus.name}`} checked={bus.enabled}
                  disabled={disabled || bus.index === 0} onChange={() => toggle(bus)} />
                <span className="stem-track-name" title={bus.name}>{bus.name}</span>
                <span className="label">{bus.channels === 1 ? "单声道" : "立体声"}</span>
                {track ? <button className="btn flat small" title={`选中 ${track.name}`} onClick={() => {
                  useStore.getState().selectTrack(track.id);
                  close();
                }}>{bus.index === 0 ? "音源轨" : "定位通道"}</button> : <span className="label">未启用</span>}
              </div>;
            })}
            {buses.length === 0 && <div className="empty">音源的输出暂不可用。</div>}
          </div>
          {busy && <span className="label" role="status">正在更新输出通道…</span>}
        </div>
      </div>
    </div>
  );
}
