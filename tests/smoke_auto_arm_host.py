"""Logic-style recording on the selected track (CommandsRecording.cpp transport.record {trackId}).

- With nothing armed, transport.record {trackId} arms that track for this pass only, with its default input
  (first audio input / all MIDI inputs), records, and disarms it once the take ends; the arm is not an undo step.
- An audio take lands on the chosen track; an instrument track is armed and released the same way.
- A track armed by hand wins: trackId is ignored and the manual arm stays after the take.
- Without trackId and with nothing armed, the host still refuses (the UI shows its own hint instead).
- Recording settings: after a take the playhead returns to where Record was pressed (and stays put when that is off);
  takes go into "<project>/Audio Files"; 32-bit float writes a float WAV; bad values are refused.

    python tests/smoke_auto_arm_host.py [--exe build/AIForMusic_artefacts/Release/AIForMusic.exe]
"""
from __future__ import annotations

import argparse
import json
import struct
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from test_v3 import native_host, wait_until  # noqa: E402

results, failures = [], []


def wav_format(path):
    """(format tag, bits per sample) from a WAV's fmt chunk."""
    data = path.read_bytes()
    at = data.find(b"fmt ")
    tag, = struct.unpack_from("<H", data, at + 8)
    bits, = struct.unpack_from("<H", data, at + 22)
    return tag, bits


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

        # recording settings (application-wide; the harness runs with its own settings folder)
        settings = host.read("recording.settings")
        check(settings.get("returnToStart") is True and settings.get("bitDepth") == 24 and settings.get("audioFolder") is True
              and settings.get("offsetMs") == 0, "recording settings default to return-to-start, 24-bit WAV, the Audio Files folder", settings=settings)
        host.edit("recording.settings_set", {"bitDepth": 32})
        host.edit("transport.seek", {"beat": 4})
        host.edit("transport.record", {"trackId": audio})
        wait_until(lambda: host.read()["positionBeats"] > 6, "Recording clock stalled")
        host.edit("transport.record")
        wait_until(lambda: not host.read()["playing"] and abs(host.read()["positionBeats"] - 4) < .05,
                   "The playhead did not return to where Record was pressed", timeout=5)
        check(True, "after the take the playhead returns to where Record was pressed", position=host.read()["positionBeats"])
        take = wait_until(lambda: host.track(audio)["clips"] and host.track(audio)["clips"][-1], "The take did not land", timeout=5)
        path = Path(take.get("file") or "")
        check(path.parent.name == "Audio Files", "takes are written into the project's Audio Files folder", file=str(path))
        fmt, bits = wav_format(path) if path.is_file() else (None, None)
        check(bits == 32 and fmt in (3, 0xFFFE), "32-bit float recording writes a 32-bit float WAV", format=fmt, bits=bits)
        host.edit("recording.settings_set", {"returnToStart": False, "bitDepth": 24})
        host.edit("transport.seek", {"beat": 8})
        host.edit("transport.record", {"trackId": audio})
        wait_until(lambda: host.read()["positionBeats"] > 10, "Recording clock stalled")
        host.edit("transport.record")
        wait_until(lambda: not host.read()["recording"], "Recording did not stop")
        host.edit("transport.stop")
        time.sleep(.4)
        check(host.read()["positionBeats"] > 9.5, "with return-to-start off the playhead stays where the take ended",
              position=host.read()["positionBeats"])
        host.edit("recording.settings_set", {"returnToStart": True})
        try:
            host.edit("recording.settings_set", {"bitDepth": 20})
            check(False, "an unsupported bit depth is refused")
        except Exception as error:  # noqa: BLE001
            check("bitDepth" in str(error), "an unsupported bit depth is refused", error=str(error))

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
