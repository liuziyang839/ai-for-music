// Dev-only design gallery for the built-in device panels: /gallery.html?type=afm_limiter&h=170
// Renders a panel with mock parameters and telemetry, independent of the session.
import "@fontsource-variable/inter";
import "@fontsource/jetbrains-mono/400.css";
import "@fontsource/jetbrains-mono/500.css";
import { useEffect, useState } from "react";
import { createRoot } from "react-dom/client";
import "./styles.css";
import "./device.css";
import type { BuiltinTelemetry, Plugin } from "./bridge/types";
import { MOCK_BUILTINS, mockBuiltinParameters, mockBuiltinTelemetry } from "./bridge/mockBuiltins";
import type { Param } from "./components/Devices";
import { DynamicsPanel, DYNAMICS_WIDTH } from "./components/device/DynamicsPanels";
import type { DeviceContext } from "./components/device/kit";

const query = new URLSearchParams(location.search);
const type = query.get("type") ?? "afm_limiter";
const height = Number(query.get("h") ?? 170);

function Gallery() {
  const [values, setValues] = useState<Record<string, number>>({});
  const [telemetry, setTelemetry] = useState<BuiltinTelemetry | null>(null);
  useEffect(() => {
    const timer = setInterval(() => setTelemetry(mockBuiltinTelemetry(type, "gallery", values)), 66);
    return () => clearInterval(timer);
  }, [values]);
  const info = MOCK_BUILTINS[type];
  const plugin = { id: "gallery", name: info?.name ?? type, builtinType: type, builtin: true, enabled: true, ready: true } as Plugin;
  const params = (mockBuiltinParameters(type, values) ?? []) as Param[];
  const ctx: DeviceContext = { plugin, reload: () => {}, set: (param, normalized) => setValues((v) => ({ ...v, [param.id]: normalized })) };
  return <div style={{ padding: 16, background: "var(--app)", minHeight: "100vh", display: "grid", gap: 16, alignContent: "start" }}>
    <div className="device builtin" style={{ width: DYNAMICS_WIDTH[type] ?? 640, height, display: "flex" }}>
      <div className="dhead"><button className="pw on" /><span className="t">{plugin.name}</span><span className="badge">内置</span></div>
      <DynamicsPanel ctx={ctx} params={params} telemetry={telemetry} />
    </div>
  </div>;
}
createRoot(document.getElementById("root")!).render(<Gallery />);
