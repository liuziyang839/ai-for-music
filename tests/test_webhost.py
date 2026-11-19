"""Exercise the actual WebView2 bridge with a local test page (no ui/ changes)."""
from __future__ import annotations

import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import threading
import time
import uuid
import wave

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "ai"))
from client import HostClient

PAGE = r"""<!doctype html><html><style>body{background:#0e1014;color:white}</style>
<h1>Native bridge verification</h1><pre id="status">Running...</pre><script type="module">
import {getNativeFunction, getBackendResourceAddress} from '/interop.js';
const call = getNativeFunction('afm_request');
const dialog = getNativeFunction('afm_dialog');
const windowAction = getNativeFunction('afm_window');
const events = {afm_state: [], afm_transport: [], afm_meters: [], afm_activity: [], afm_quit_requested: []};
for (const key of Object.keys(events)) window.__JUCE__.backend.addEventListener(key, payload => {
  events[key].push({at: performance.now(), payload});
});
const sleep = ms => new Promise(r => setTimeout(r, ms));
const check = (condition, why) => { if (!condition) throw new Error(why); };
const checks = [];
const req = async (method, params={}) => {
  const response = await call({id: crypto.randomUUID(), method, params});
  check(response.ok, `${method}: ${JSON.stringify(response)}`);
  return response.result;
};
try {
  let state = await req('session.get');
  const resources = await fetch(getBackendResourceAddress(''));
  check(resources.ok && resources.headers.get('content-type').includes('text/html'), 'Resource provider HTML/MIME');
  checks.push('WebView2 native functions and cross-origin resource provider');
  await sleep(700);
  const stateCount = events.afm_state.length;
  await sleep(650);
  check(events.afm_state.length === stateCount, 'Unchanged state was re-emitted');
  checks.push('diffed state suppresses unchanged snapshots');
  const start = performance.now(), transportCount = events.afm_transport.length;
  await sleep(1100);
  const hz = (events.afm_transport.length - transportCount) / ((performance.now() - start) / 1000);
  check(hz > 20 && hz < 40, `Transport frequency ${hz}`);
  checks.push('transport event at 30 Hz');
  const track = (await req('track.add', {name:'Browser track', kind:'audio'})).trackId;
  const clip = (await req('audio.import', {trackId:track, path:__SOURCE__, startBeat:0})).clipId;
  check(track && clip, 'UI edits without expectedRevision');
  const failed = await call({id: crypto.randomUUID(), method:'track.pan', params:{trackId:track, pan:5}});
  check(!failed.ok, 'Invalid UI mutation accepted');
  await sleep(450);
  check(events.afm_activity.some(e => e.payload.source === 'ui' && e.payload.method === 'track.add' && e.payload.ok), 'UI activity missing');
  check(events.afm_activity.some(e => e.payload.source === 'ui' && !e.payload.ok && e.payload.error), 'Failure activity missing');
  checks.push('UI revision exemption and successful/failed UI activity');
  check(events.afm_state.some(e => e.payload.tracks.some(t => t.id === track)), 'State event did not include UI edit');
  checks.push('state event contains extended session');
  const eq = (await req('plugin.builtin', {trackId:track,type:'eq'})).instanceId;
  check(await req('plugin.editor', {instanceId:eq}) === true, 'Built-in editor failed');
  await req('plugin.remove', {instanceId:eq});
  checks.push('native generic built-in editor opens and closes on removal');
  await fetch('/tcp-edit', {method:'POST'});
  await sleep(300);
  check(events.afm_activity.some(e => e.payload.source === 'ai' && e.payload.method === 'track.rename' && e.payload.ok
        && typeof e.payload.at === 'number' && typeof e.payload.revision === 'number'), 'TCP activity missing');
  checks.push('AI activity from the TCP request path');
  const group = (await req('track.add', {name:'Audio Group', kind:'group'})).trackId;
  const returnTrack = (await req('track.add', {name:'FX Return', kind:'return'})).trackId;
  await req('routing.output_set', {trackIds:[track], outputId:group});
  const send = (await req('routing.send_set', {trackId:track, returnId:returnTrack, db:-3})).sendId;
  check(send && (await req('session.get')).tracks.find(t => t.id === track).outputId === group, 'UI routing change not in session');
  await req('automation.set', {trackId:track, param:'volume', points:[{beat:0,value:0.35},{beat:32,value:0.8}]});
  await req('automation.set', {trackId:track, param:'pan', points:[{beat:0,value:0.1},{beat:32,value:0.9}]});
  await req('transport.play');
  await sleep(1400);
  const automatedStateCount = events.afm_state.length;
  await sleep(500);
  check(events.afm_state.length === automatedStateCount, 'Automation continuously changed afm_state');
  checks.push('automation curves drive audio without continuously changing state snapshots');
  check(events.afm_meters.some(e => e.payload.master.some(v => v > 0.001)
        && e.payload.tracks[track]?.some(v => v > 0.001)), 'Track or master meter is silent');
  check(events.afm_transport.some(e => e.payload.playing && e.payload.positionBeats > 0), 'Playing transport not reported');
  const activeMeters = events.afm_meters.filter(e => e.payload.master.some(v => v > 0));
  check(activeMeters.length > 20, 'Meter event frequency too low');
  checks.push('live track and master peak meters during playback');
  check(events.afm_meters.some(e => e.payload.tracks[group]?.some(v => v > 0.001)
        && e.payload.tracks[returnTrack]?.some(v => v > 0.001)), 'Group and return must meter audio in real-time playback');
  checks.push('live group and return peak meters during playback');
  await req('edit.undo');
  await sleep(100);
  check(!(await req('session.get')).playing, 'Undo play did not stop transport');
  await req('edit.redo');
  await sleep(100);
  check((await req('session.get')).playing, 'Redo play did not start transport');
  checks.push('live transport play undo and redo');
  await req('transport.stop');
  await sleep(400);
  const stopped = events.afm_meters.at(-1).payload;
  check(stopped.master.every(v => v === 0) && stopped.tracks[track].every(v => v === 0), 'Meters not reset on stop');
  const meterCount = events.afm_meters.length;
  await sleep(350);
  check(events.afm_meters.length === meterCount, 'Meters kept emitting after stop');
  checks.push('single zero meter event on stop');
  check(await dialog({kind:'invalid'}) === null, 'Dialog cancellation/null promise');
  checks.push('dialog native function null result');
  await req('track.delete', {trackId:track});
  await req('edit.undo');
  await req('transport.seek', {beat:0});
  await req('transport.play');
  await sleep(700);
  check(events.afm_meters.at(-1).payload.tracks[track]?.some(v => v > 0.001), 'Track meter not rebuilt after undo');
  await req('transport.stop');
  checks.push('meter subscriptions rebuilt after track deletion and undo');
  await windowAction({action:'toggle_maximize'});
  await windowAction({action:'toggle_maximize'});
  checks.push('native window actions');
  const projectBeforeQuit = await req('session.get');
  check(projectBeforeQuit.project.dirty, 'Window quit fixture was unexpectedly clean');
  await windowAction({action:'close'});
  const quitDeadline = performance.now() + 1500;
  while (!events.afm_quit_requested.length && performance.now() < quitDeadline) await sleep(25);
  const prompt = events.afm_quit_requested.at(-1)?.payload;
  check(prompt?.errorCode === 'unsaved_changes' && prompt.projectName === projectBeforeQuit.projectName,
    'Window close did not request an unsaved choice');
  check((await req('session.get')).project.dirty, 'Window close discarded edits before confirmation');
  checks.push('native window close requests save or discard');
  const result = {ok:true, checksPassed:checks.length, checks, transportHz:hz,
    counts:Object.fromEntries(Object.entries(events).map(([key,value])=>[key,value.length]))};
  document.querySelector('#status').textContent = JSON.stringify(result,null,2);
  await fetch('/result', {method:'POST',headers:{'content-type':'application/json'},body:JSON.stringify(result)});
  await req('app.quit', {unsaved:'save'});
} catch (error) {
  const result = {ok:false,error:String(error.stack || error),checks,events};
  document.querySelector('#status').textContent = result.error;
  await fetch('/result', {method:'POST',headers:{'content-type':'application/json'},body:JSON.stringify(result)});
}
</script></html>"""


from realtime_lock import realtime_suite


@realtime_suite()
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app" / "AIForMusic.exe")
    options = parser.parse_args()
    workspace = ROOT / ".runtime" / ("webhost-" + uuid.uuid4().hex[:8])
    workspace.mkdir(parents=True)
    source = workspace / "meter.wav"
    with wave.open(str(source), "wb") as output:
        output.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
        one_second = b"".join(struct.pack("<hh", *([round(math.sin(i * 2 * math.pi * 440 / 48000) * 8192)] * 2))
                              for i in range(48000))
        output.writeframes(one_second * 20)
    endpoint = workspace / ".runtime" / "session.json"
    result = {}
    done = threading.Event()
    interop = ROOT / ".deps/tracktion_engine/modules/juce/modules/juce_gui_extra/native/typescript/webview-interop/dist/index.js"

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            data = interop.read_bytes() if self.path == "/interop.js" else PAGE.replace("__SOURCE__", json.dumps(str(source))).encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/javascript" if self.path == "/interop.js" else "text/html")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def do_POST(self):
            data = self.rfile.read(int(self.headers.get("Content-Length", 0)))
            if self.path == "/result":
                result.update(json.loads(data))
                done.set()
            elif self.path == "/tcp-edit":
                client = HostClient(endpoint)
                state = client.call("session.get")["result"]
                client.call("track.rename", {"trackId": state["tracks"][0]["id"], "name": "AI renamed"},
                            expected_revision=state["revision"])
            self.send_response(200)
            self.send_header("Content-Length", "0")
            self.end_headers()

        def log_message(self, *_):
            pass

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    child = subprocess.Popen([str(options.exe), "--test-inputs", "--workspace", str(workspace), "--dev-ui", f"http://127.0.0.1:{server.server_port}",
                              "--settings-dir", str(workspace / ".runtime/settings")], cwd=ROOT)
    try:
        deadline = time.monotonic() + 45
        while not done.wait(0.1):
            if child.poll() is not None:
                raise AssertionError(f"Native GUI exited before bridge test: {child.returncode}")
            if time.monotonic() > deadline:
                raise TimeoutError("WebView2 did not complete the bridge test")
        (ROOT / ".runtime" / "webhost-verification.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
        if not result.get("ok"):
            raise AssertionError(result.get("error"))
        child.wait(timeout=15)
        recent = json.loads((workspace / ".runtime" / "recent.txt").read_text(encoding="utf-8-sig"))
        manifest = Path(recent[0]["path"])
        if not manifest.is_file():
            raise AssertionError("Confirmed save on window close did not publish the project")
        saved_edit = manifest.with_name("session.tracktionedit").read_text(encoding="utf-8-sig")
        if "AI renamed" not in saved_edit:
            raise AssertionError("Window close did not persist the latest edits")
        print(json.dumps(result, indent=2))
    finally:
        server.shutdown()
        server.server_close()
        if child.poll() is None:
            child.terminate()
            child.wait(timeout=10)


if __name__ == "__main__":
    main()
