// Pop-up Select (components/Select.tsx): markup contract with the real React.
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
const out = await build({ entryPoints: [fileURLToPath(new URL("../src/components/Select.tsx", import.meta.url))], bundle: true, write: false,
  platform: "node", format: "cjs", jsx: "automatic", external: ["react", "react-dom", "react/jsx-runtime"] });
const mod = { exports: {} };
new Function("require", "module", "exports", out.outputFiles[0].text)(require, mod, mod.exports);
const { Select } = mod.exports;
const React = require("react");
const { renderToStaticMarkup } = require("react-dom/server");
const h = React.createElement;
const render = (props, ...children) => renderToStaticMarkup(h(Select, props, ...children));

// Selected label, chevron, and the hidden native select first (carries aria-label/value for DOM tests and forms).
const html = render({ value: "b", "aria-label": "速率", className: "input drum-num", onChange() {} },
  h("option", { value: "a" }, "1/4"), h("option", { value: "b" }, "1/8"));
assert.match(html, /^<span class="sel input drum-num"/);
assert.ok(html.indexOf("<select") < html.indexOf("<button"), "native select precedes the button");
assert.match(html, /<select class="sel-native" aria-label="速率" tabindex="-1">/);
assert.match(html, /<option value="b" selected="">1\/8<\/option>/);
assert.match(html, /<span class="sel-label">1\/8<\/span>/);
assert.match(html, /aria-haspopup="listbox" aria-expanded="false"/);
assert.match(html, /class="sel-chevron"/);

// Children: fragments, arrays, conditionals, optgroups, mixed text and numbers.
const mixed = render({ value: "3" },
  false && h("option", { value: "x" }, "never"),
  h(React.Fragment, null, h("option", { value: "1" }, "一"), [h("option", { key: 2, value: "2" }, "二")]),
  h("optgroup", { label: "更多" }, h("option", { value: "3" }, "第 ", 3, " 项")));
assert.match(mixed, /<span class="sel-label">第 3 项<\/span>/);
assert.equal((mixed.match(/<option/g) || []).length, 3, "group headers are not options");

// Uncontrolled default, missing value, disabled.
assert.match(render({ defaultValue: "b" }, h("option", { value: "a" }, "A"), h("option", { value: "b" }, "B")), /sel-label">B</);
assert.match(render({}, h("option", { value: "a" }, "A"), h("option", { value: "b" }, "B")), /sel-label">A</);
const off = render({ value: "a", disabled: true }, h("option", { value: "a" }, "A"));
assert.match(off, /class="sel disabled"/);
assert.match(off, /<select class="sel-native" disabled=""/);
assert.match(off, /<button[^>]* disabled=""/);
// Options without value use their text, like <option>.
assert.match(render({ value: "开" }, h("option", null, "开"), h("option", null, "关")), /sel-label">开</);
// data-* attributes reach the button (e.g. MIDI learn targets).
assert.match(render({ value: "a", "data-midi-target": "t1" }, h("option", { value: "a" }, "A")), /<button[^>]*data-midi-target="t1"/);
console.log("select: ok");
