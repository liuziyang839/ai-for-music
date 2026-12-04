// Dev-only design gallery for the built-in device panels: /gallery.html?type=afm_limiter&h=170
// Loads the device into the browser mock and renders the real device chain
// panel, so what is reviewed here is exactly what the app shows.
import "@fontsource-variable/inter";
import "@fontsource/jetbrains-mono/400.css";
import "@fontsource/jetbrains-mono/500.css";
import { useEffect, useState } from "react";
import { createRoot } from "react-dom/client";
import "./styles.css";
import "./device.css";
import type { Plugin, Session } from "./bridge/types";
import { backend, refreshSession, useStore } from "./store";
import { DeviceForGallery } from "./components/Devices";

const query = new URLSearchParams(location.search);
const type = query.get("type") ?? "afm_limiter";
const height = Number(query.get("h") ?? 170);

function Gallery() {
  const [plugin, setPlugin] = useState<{ plugin: Plugin; trackId: string } | null>(null);
  useEffect(() => {
    void (async () => {
      const session = (await backend.request<Session>("session.get")).result!;
      const track = session.tracks.find((t) => t.kind !== "group" && t.kind !== "return") ?? session.tracks[0];
      const added = await backend.request<{ instanceId: string }>("plugin.builtin", { trackId: track.id, type });
      const demo: Record<string, [number, number, number][]> = {
        // [band, parameter value pairs] for a realistic EQ preview: low cut, a cut, a boost and a shelf.
        afm_spectral_eq: [],
      };
      const set = (parameterId: string, value: number, min: number, max: number) => backend.request("plugin.parameter_set",
        { instanceId: added.result!.instanceId, parameterId, normalized: (value - min) / (max - min) });
      if (type === "afm_spectral_eq") {
        for (const [band, kind, frequency, gain, q] of [[1, 3, 70, 0, .7], [2, 0, 280, -3.5, 1.2], [3, 0, 3200, 4, .9], [4, 2, 10000, 2.5, .7]]) {
          await set(`b${band}.enabled`, 1, 0, 1); await set(`b${band}.type`, kind, 0, 7);
          await set(`b${band}.frequency`, frequency, 20, 24000); await set(`b${band}.gain`, gain, -24, 24); await set(`b${band}.q`, q, .1, 18);
        }
      }
      void demo;
      // ?sidechain=N keys the device from N other tracks (alternating post/pre-fader) to preview that editor.
      const sidechain = Number(query.get("sidechain") ?? 0);
      if (sidechain > 0) {
        const others = session.tracks.filter((t) => t.id !== track.id && t.kind !== "group" && t.kind !== "return").slice(0, sidechain);
        await backend.request("routing.sidechain_set", { instanceId: added.result!.instanceId,
          sources: others.map((t, i) => ({ trackId: t.id, gainDb: i ? -6 : 0, preFader: i % 2 === 1 })) });
      }
      await refreshSession();
      const latest = useStore.getState().session!;
      const found = latest.tracks.flatMap((t) => t.plugins.map((p) => ({ p, t }))).find(({ p }) => p.id === added.result?.instanceId)
        ?? latest.tracks.flatMap((t) => t.plugins.map((p) => ({ p, t }))).find(({ p }) => p.builtinType === type);
      if (found) setPlugin({ plugin: found.p, trackId: found.t.id });
    })();
  }, []);
  // Follow the session, so commands issued from the panel (sidechain, presets, ...) show up here as in the app.
  const live = useStore((s) => plugin ? s.session?.tracks.find((t) => t.id === plugin.trackId)?.plugins.find((p) => p.id === plugin.plugin.id) : undefined);
  return <div style={{ padding: 16, background: "var(--app)", minHeight: "100vh" }}>
    <div className="devices" style={{ position: "relative", height, padding: 0 }}>
      {plugin ? <DeviceForGallery plugin={live ?? plugin.plugin} trackId={plugin.trackId} /> : <span className="label">加载中…</span>}
    </div>
  </div>;
}
createRoot(document.getElementById("root")!).render(<Gallery />);
