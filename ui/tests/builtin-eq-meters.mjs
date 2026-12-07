import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { readFileSync } from "node:fs";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
globalThis.analysisEffects = [];
globalThis.analysisRequests = [];
globalThis.analysisChanges = [];
globalThis.analysisFrames = new Map();
globalThis.analysisState = { session: { projectPath: "private-test" }, toast: () => {} };
globalThis.analysisElement = {
  addEventListener(name, listener) { this[name] = listener; }, removeEventListener(name) { delete this[name]; },
};
let frameId = 0;
globalThis.requestAnimationFrame = (callback) => { globalThis.analysisFrames.set(++frameId, callback); return frameId; };
globalThis.cancelAnimationFrame = (id) => globalThis.analysisFrames.delete(id);
const stubs = {
  react: `export const useState = (value) => [value, () => {}]; export const useRef = (value) => ({current:value});
    export const useEffect = (effect) => globalThis.analysisEffects.push(effect); export const useLayoutEffect = () => {};`,
  menu: `export const openMenu = (event, items) => { globalThis.analysisMenu = items; };`,
  select: `export const Select = (props) => ({ type: "select", props });`,
  jsx: `export const jsx = (type, props) => { if (props?.className?.startsWith("analysis-panel")) props.ref.current = globalThis.analysisElement;
    if (props?.className?.includes("eq-plot")) props.ref.current = {getBoundingClientRect:()=>({left:0,top:0,width:600,height:205})};
    return {type, props}; }; export const jsxs = jsx; export const Fragment = "fragment";`,
  store: `const useStore = (selector) => selector(globalThis.analysisState); useStore.getState = () => globalThis.analysisState;
    export {useStore}; export const refreshSession = async () => {}; export const cmd = async () => null;
    export const backend = {request: async (method, params) => { globalThis.analysisRequests.push({method,params});
      return {ok:true,result:{fftFrames:1}}; }, on: (event, listener) => {
        globalThis.analysisMeterListener = listener; return () => {}; }};`,
  canvas: `export const useCanvas = () => ({current:null}); export const paintingCanvas = () => null;
    export const dragPointer = (event, move, up, cancel) => { globalThis.analysisDrag = {move,up,cancel}; return cancel; };`,
};
const result = await build({entryPoints:[fileURLToPath(new URL("../src/components/BuiltinAnalysis.tsx",import.meta.url))],
  bundle:true,write:false,platform:"node",format:"cjs",jsx:"automatic",plugins:[{name:"analysis-host",setup(builder) {
    builder.onResolve({filter:/^react$/},()=>({path:"react",namespace:"analysis"}));
    builder.onResolve({filter:/^react\/jsx-runtime$/},()=>({path:"jsx",namespace:"analysis"}));
    builder.onResolve({filter:/\/store$/},()=>({path:"store",namespace:"analysis"}));
    builder.onResolve({filter:/\/lib\/canvas$/},()=>({path:"canvas",namespace:"analysis"}));
    builder.onResolve({filter:/\/Menu$/},()=>({path:"menu",namespace:"analysis"}));
    builder.onResolve({filter:/\/Select$/},()=>({path:"select",namespace:"analysis"}));
    builder.onLoad({filter:/.*/,namespace:"analysis"},(args)=>({contents:stubs[args.path]}));
  }}]});
const module = {exports:{}};
new Function("require","module","exports",result.outputFiles[0].text)(require,module,module.exports);
const {BuiltinAnalysis,frequencyToPosition,positionToFrequency,normalizedParameter,isAnalysisType} = module.exports;
for (const frequency of [20,80,1000,12000,23520])
  assert.ok(Math.abs(positionToFrequency(frequencyToPosition(frequency))-frequency)<1e-7);
assert.equal(positionToFrequency(-1),20);
assert.equal(positionToFrequency(2),23520);
assert.ok(isAnalysisType("afm_spectral_eq") && isAnalysisType("afm_lufs") && isAnalysisType("afm_spectrum"));
assert.equal(isAnalysisType("afm_limiter"),false);
const params = [];
for (let band=1;band<=8;band++) for (const [name,minimum,maximum,value] of [
  ["enabled",0,1,band===1?1:0],["type",0,7,0],["frequency",20,24000,1000],["gain",-24,24,0],["q",.1,18,.707],["solo",0,1,0]]) {
  params.push({id:`b${band}.${name}`,minimum,maximum,normalized:(value-minimum)/(maximum-minimum),name,text:String(value)});
}
assert.equal(normalizedParameter(params[3],100),1);
const props = {plugin:{id:"eq",builtinType:"afm_spectral_eq"},params,
  setParameter:async(parameter,value)=>globalThis.analysisChanges.push({parameter:parameter.id,value}),reload:async()=>{},selectBand:()=>{}};
const view = BuiltinAnalysis(props);
const panel = view.type(view.props);
function elements(node) {
  if (!node || typeof node!=="object") return [];
  const children = node.props?.children;
  return [node,...(Array.isArray(children)?children.flat(Infinity):[children]).flatMap(elements)];
}
const all = elements(panel);
const realPerformance = globalThis.performance, realInterval = globalThis.setInterval, realClearInterval = globalThis.clearInterval;
let clock = 0;
const timers = [];
globalThis.performance = {now: () => clock};
globalThis.setInterval = (callback) => { timers.push(callback); return timers.length; };
globalThis.clearInterval = () => {};
const cleanups = globalThis.analysisEffects.map((effect)=>effect()).filter((cleanup)=>typeof cleanup==="function");
const settle = async () => { for (let i=0;i<8;i++) await Promise.resolve(); };
await settle();
const telemetryCount = () => globalThis.analysisRequests.filter((row)=>row.method==="plugin.telemetry").length;
assert.equal(telemetryCount(),1);
globalThis.analysisMeterListener({plugins:{eq:{fftFrames:2}}});
clock = 1000;
timers.forEach((callback)=>callback()); await settle();
assert.equal(telemetryCount(),1,"Live meter events avoid redundant full-FFT polling");
clock = 3000;
timers.forEach((callback)=>callback()); await settle();
assert.equal(telemetryCount(),2,"Telemetry refresh resumes when meter events stop");
const flushFrames = async () => {
  await settle();
  const callbacks = [...globalThis.analysisFrames.values()]; globalThis.analysisFrames.clear();
  callbacks.forEach((callback)=>callback(20)); await settle();
};
const node = all.find((element)=>element.props?.["data-eq-band"]===0);
assert.ok(node);
const pointer = {button:0,altKey:false,clientX:100,clientY:100,preventDefault(){},stopPropagation(){},
  currentTarget:{parentElement:{getBoundingClientRect:()=>({width:600,height:205})}}};
node.props.onPointerDown(pointer);
await settle();
globalThis.analysisDrag.move(60,-20);
await flushFrames();
globalThis.analysisDrag.up();
await settle();
const begins = globalThis.analysisRequests.filter((row)=>row.method==="parameter.live" && row.params.phase==="begin");
assert.equal(begins.length,1);
assert.deepEqual(begins[0].params.targets.map((target)=>target.params.parameterId),["b1.frequency","b1.gain"]);
assert.equal(globalThis.analysisRequests.filter((row)=>row.params.phase==="end").length,1);
assert.equal(globalThis.analysisRequests.find((row)=>row.params.phase==="end").params.values.length,2);
node.props.onPointerDown({...pointer,altKey:true});
await flushFrames(); globalThis.analysisDrag.up(); await settle();
assert.ok(globalThis.analysisRequests.some((row)=>row.params.phase==="begin" && row.params.target?.params.parameterId==="b1.solo"));
assert.ok(globalThis.analysisRequests.some((row)=>row.params.phase==="cancel"));
globalThis.analysisElement.wheel({target:{closest:()=>({dataset:{eqBand:"0"}})},deltaY:120,preventDefault(){},stopPropagation(){}});
await settle();
assert.equal(globalThis.analysisChanges.at(-1).parameter,"b1.q");
const plot = all.find((element)=>element.props?.className?.includes("eq-plot"));
await plot.props.onDoubleClick({clientX:300,clientY:100,target:{closest:()=>null}});
await settle();
assert.deepEqual(globalThis.analysisChanges.slice(-4).map((row)=>row.parameter),["b2.type","b2.frequency","b2.gain","b2.enabled"]);
assert.equal(globalThis.analysisChanges.at(-4).value,0,"a band added mid-range is a bell");
const before = globalThis.analysisChanges.length;
await plot.props.onDoubleClick({clientX:300,clientY:100,target:{closest:()=>({})}});
assert.equal(globalThis.analysisChanges.length,before,"double-clicking a node or the toolbar does not add a band");
node.props.onDoubleClick({stopPropagation(){}}); await settle();
assert.deepEqual(globalThis.analysisChanges.at(-1),{parameter:"b1.enabled",value:0},"double-clicking a node removes the band");
cleanups.forEach((cleanup)=>cleanup()); await settle();
globalThis.performance = realPerformance;
globalThis.setInterval = realInterval;
globalThis.clearInterval = realClearInterval;
const subscriptions = globalThis.analysisRequests.filter((row)=>row.method==="plugin.analysis_subscribe");
assert.equal(subscriptions[0].params.enabled,true);
assert.equal(subscriptions.at(-1).params.enabled,false);
assert.equal(subscriptions[0].params.subscriptionId,subscriptions.at(-1).params.subscriptionId);
const deviceSource = readFileSync(new URL("../src/components/Devices.tsx",import.meta.url),"utf8");
assert.match(deviceSource,/analysis-device/);
const mixer = readFileSync(new URL("../src/components/Mixer.tsx",import.meta.url),"utf8");
assert.match(mixer,/<MasterLoudness\s*\/>/);
console.log("EQ node XY gestures, Alt restoration, wheel Q, double-click addition, FFT subscription cleanup and master loudness wiring passed");
