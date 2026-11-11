import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";
const require=createRequire(import.meta.url);
globalThis.folderCalls=[];
const tracks=[{id:"outer",name:"外层",kind:"folder",folderCollapsed:true,clips:[]},
  {id:"inner",kind:"folder",folderId:"outer",folderCollapsed:false,clips:[]}, {id:"member",kind:"audio",folderId:"inner",clips:[]}, {id:"outside",kind:"audio",clips:[]}];
globalThis.folderState={session:{tracks},selectedTrackId:"outside",selectedClipIds:[],selectTrack:()=>{}};
async function bundle(path) {
 const output=await build({entryPoints:[fileURLToPath(new URL(path,import.meta.url))],bundle:true,write:false,format:"cjs",platform:"node",jsx:"automatic",external:["react/jsx-runtime"],
 plugins:[{name:"store",setup(b){b.onResolve({filter:/^\.\.\/store$/},()=>({path:"store",namespace:"fixture"}));b.onLoad({filter:/.*/,namespace:"fixture"},()=>({contents:"export const cmd=(...args)=>globalThis.folderCalls.push(args); export const useStore={getState:()=>globalThis.folderState};"}));}}]});
 const m={exports:{}};new Function("require","module","exports",output.outputFiles[0].text)(require,m,m.exports);return m.exports;
}
const {visibleFolderTracks}=await bundle("../src/lib/folders.ts");
const {FolderToggle,trackDropProps,folderMenuItems}=await bundle("../src/components/FolderControls.tsx");
assert.deepEqual(visibleFolderTracks(tracks).map(t=>t.id),["outer","outside"]);
FolderToggle({track:tracks[0]}).props.onClick();assert.deepEqual(globalThis.folderCalls.pop(),["folder.set_collapsed",{folderId:"outer",collapsed:false}]);
tracks[0].folderCollapsed=false;assert.equal(visibleFolderTracks(tracks).length,4);
const transfer={data:"",types:["application/x-afm-track"],setData(_,v){this.data=v},getData(){return this.data}};
const event={dataTransfer:transfer,preventDefault(){},stopPropagation(){}};
trackDropProps(tracks[3]).onDragStart(event);trackDropProps(tracks[1]).onDrop(event);
assert.deepEqual(globalThis.folderCalls.pop(),["folder.add_tracks",{folderId:"inner",trackIds:["outside"]}]);
trackDropProps(tracks[2]).onDragStart(event);trackDropProps(tracks[3]).onDrop(event);
assert.deepEqual(globalThis.folderCalls.pop(),["folder.remove_tracks",{folderId:"inner",trackIds:["member"]}]);
assert.deepEqual(folderMenuItems(tracks[0]).filter(i=>i.danger).map(i=>i.label),["删除文件夹，保留轨道","删除文件夹及所有子轨道"]);
console.log("Folder collapse, expand, drag in/out and explicit deletion choices passed");
