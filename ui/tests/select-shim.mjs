// esbuild plugin for UI tests that render components on a React stand-in: the pop-up Select
// (components/Select.tsx, a portal + hooks) becomes a plain <select> with the same props, so
// tests keep finding dropdowns by aria-label and calling props.onChange({ target: { value } }).
// Select itself is covered by tests/select.mjs.
import { fileURLToPath } from "node:url";

export const selectShim = {
  name: "afm-select-shim",
  setup(build) {
    build.onResolve({ filter: /(^|\/)Select$/ }, (args) =>
      args.importer.endsWith("Select.tsx") ? undefined : { path: "Select", namespace: "afm-select-shim" });
    build.onLoad({ filter: /.*/, namespace: "afm-select-shim" }, () => ({
      contents: `import { jsx } from "react/jsx-runtime"; export function Select(props) { return jsx("select", props); }`,
      resolveDir: fileURLToPath(new URL("..", import.meta.url)),
      loader: "js",
    }));
  },
};
