"""Logic-style recording on the selected track (CommandsRecording.cpp transport.record {trackId}).

- With nothing armed, transport.record {trackId} arms that track for this pass only, with its default input
  (first audio input / all MIDI inputs), records, and disarms it once the take ends; the arm is not an undo step.
- An audio take lands on the chosen track; an instrument track is armed and released the same way.
- A track armed by hand wins: trackId is ignored and the manual arm stays after the take.
- Without trackId and with nothing armed, the host still refuses (the UI shows its own hint instead).

    python tests/smoke_auto_arm_host.py [--exe build/AIForMusic_artefacts/Release/AIForMusic.exe]
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from test_v3 import native_host, wait_until  # noqa: E402

results, failures = [], []


def check(ok, name, **values):
    results.append(dict(check=name, passed=bool(ok), **values))
    print(("ok   " if ok else "FAIL ") + name, json.dumps(values, ensure_ascii=False, default=str))
    if not ok:
        failures.append(name)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    with native_host(args.exe, inputs=True, audio_config={}) as host:
        audio = host.edit("track.add", {"kind": "audio", "name": "Vox"})["trackId"]
        keys = host.edit("track.add", {"kind": "instrument", "name": "Keys"})["trackId"]
        try:
            host.edit("transport.record", {})
            check(False, "with nothing armed and no track chosen the host still refuses")
        except Exception as error:  # noqa: BLE001 - the bridge raises the host's message
            check("No armed tracks" in str(error), "with nothing armed and no track chosen the host still refuses", error=str(error))

        # audio: the selected track records with its default input and is disarmed afterwards
        undo_before = host.read().get("undo")
        host.edit("transport.record", {"trackId": audio})
        state = host.read()
        check(state["recording"] and host.track(audio)["armed"], "nothing armed: the chosen audio track is armed for the take",
              recording=state["recording"])
        inputs = host.read()["inputs"]
        mono = {i["id"] for i in inputs if i["type"] == "audio" and len(i.get("channels") or []) == 1}
        chosen = host.track(audio).get("input")
        check(chosen in mono if mono else bool(chosen), "it took the first mono input (a mic on one channel, not the stereo pair)",
              input=chosen, mono=sorted(mono), audio=[(i["id"], i.get("channels")) for i in inputs if i["type"] == "audio"])
        wait_until(lambda: host.read()["positionBeats"] > 2, "Recording clock stalled")
        host.edit("transport.record")
        wait_until(lambda: not host.track(audio)["armed"], "The auto-armed track stayed armed after the take", timeout=5)
        check(True, "the auto arm is released when the take ends")
        wait_until(lambda: host.track(audio)["clips"], "The audio take did not land on the track", timeout=5)
        check(True, "the audio take lands on the chosen track", clips=len(host.track(audio)["clips"]))
        undo_after = host.read().get("undo")
        check(undo_after != undo_before, "the take is an undo step", undo=undo_after)
        host.edit("edit.undo")
        check(not host.track(audio)["clips"] and not host.track(audio)["armed"], "undo removes the take and leaves the track disarmed")

        # MIDI: the chosen instrument track records the scripted notes
        host.edit("transport.seek", {"beat": 0})
        host.edit("transport.record", {"trackId": keys})
        check(host.track(keys)["armed"], "nothing armed: the chosen instrument track is armed for the take")
        wait_until(lambda: host.read()["positionBeats"] > 3, "MIDI recording clock stalled")
        host.edit("transport.record")
        wait_until(lambda: not host.track(keys)["armed"], "The auto-armed instrument track stayed armed", timeout=5)
        check(True, "the instrument track's auto arm is released too (notes need a MIDI-injection build)")

        # arming by hand (R) on a new audio track picks the same default: a mono input
        manual = host.edit("track.add", {"kind": "audio", "name": "Guitar"})["trackId"]
        host.edit("track.arm", {"trackId": manual, "enabled": True})
        picked = host.track(manual).get("input")
        check(picked in mono if mono else bool(picked), "R on a new audio track also picks a mono input", input=picked)
        host.edit("track.arm", {"trackId": manual, "enabled": False})

        # a hand-armed track wins over the chosen one, and keeps its arm
        host.edit("track.arm", {"trackId": audio, "enabled": True})
        host.edit("transport.seek", {"beat": 0})
        host.edit("transport.record", {"trackId": keys})
        check(host.track(audio)["armed"] and not host.track(keys)["armed"], "a track armed by hand records; the chosen track is ignored")
        wait_until(lambda: host.read()["positionBeats"] > 1, "Recording clock stalled")
        host.edit("transport.record")
        wait_until(lambda: not host.read()["recording"], "Recording did not stop")
        check(host.track(audio)["armed"], "the hand arm stays after the take")
    print(json.dumps({"passed": len(results) - len(failures), "failed": failures}, ensure_ascii=False))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
