import "@fontsource-variable/inter";
import "@fontsource/jetbrains-mono/400.css";
import "@fontsource/jetbrains-mono/500.css";
import { createRoot } from "react-dom/client";
import { App } from "./App";
import "./styles.css";
import "./mixer.css";
import "./device.css";

createRoot(document.getElementById("root")!).render(<App />);
