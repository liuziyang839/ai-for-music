"""Native range commands with synthetic audio and MIDI, including undo and redo."""
import argparse
import math
from pathlib import Path
import struct
import wave

from realtime_lock import realtime_suite
from test_pdc import offline
from test_v3 import ROOT, native_host, stable, wait_until
from test_warp import ANCHORS, TEMPO, describe as warp, import_audio as import_warp_source


def clip_rows(host, track):
    return host.track(track)["clips"]


def score(host, track):
    return [(round(c["startBeat"], 7), round(c["lengthBeats"], 7)) for c in clip_rows(host, track)]


def source_file(path, frames=96000, constant=False, lead_in=0):
    with wave.open(str(path), "wb") as writer:
        writer.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
        frame = struct.Struct("<hh")
        writer.writeframes(b"".join(frame.pack(v, v) for v in (
            0 if i < lead_in else (4096 if constant else round(4096 * math.sin(i * 0.037))) for i in range(frames)
        )))


def rms_error(a, b):
    assert len(a) == len(b), (len(a), len(b))
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)) / len(a))


@realtime_suite()
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks = []

    def check(condition, name, evidence=None):
        assert condition, (name, evidence)
        checks.append(name)
        print(f"PASS {name}" + (f" {evidence}" if evidence is not None else ""), flush=True)

    with native_host(args.exe, inputs=True, audio_config={}) as h:
        audio = h.edit("track.add", {"name": "Audio", "kind": "audio"})["trackId"]
        gap = h.edit("track.add", {"name": "Unselected", "kind": "audio"})["trackId"]
        midi = h.edit("track.add", {"name": "MIDI", "kind": "instrument"})["trackId"]
        dest_audio, _, dest_midi = [h.edit("track.add", {"name": name, "kind": kind})["trackId"]
                                   for name, kind in (("Destination audio", "audio"), ("Gap", "audio"), ("Destination MIDI", "instrument"))]
        wav = h.workspace / "range.wav"
        source_file(wav)
        audio_id = h.edit("audio.import", {"trackId": audio, "path": str(wav), "startBeat": 0})["clipId"]
        h.edit("track.gain", {"trackId": audio, "db": 0})
        h.edit("clip.audio_set", {"clipId": audio_id, "gainDb": -3, "fadeInMs": 750, "fadeOutMs": 750})
        for track in [midi, gap]:
            h.edit("midi.add", {"trackId": track, "startBeat": 0, "lengthBeats": 4,
                               "notes": [{"pitch": 62, "startBeat": .25, "lengthBeats": 3.5, "velocity": 91}]})
        for track in [midi, gap]:
            h.edit("track.mute", {"trackId": track, "enabled": True})
        dry = offline(h, end=6)[0]
        range_ = {"startBeat": 1, "endBeat": 3, "trackIds": [midi, audio]}
        selection = {"range": range_}
        h.edit("range.split", selection)
        check(score(h, audio) == score(h, midi) == [(0, 1), (1, 2), (3, 1)], "Split both boundaries on both tracks")
        check(score(h, gap) == [(0, 4)], "Unselected track stays intact")
        pieces = clip_rows(h, midi)
        check([(c["notes"][0]["startBeat"], c["notes"][0]["lengthBeats"]) for c in pieces] ==
              [(.25, .75), (0, 2), (0, .75)], "Split sustained MIDI notes create boundary onsets")
        wet = offline(h, end=6)[0]
        error = max(abs(a - b) for a, b in zip(dry, wet))
        check(error <= 2e-6, "Audio split preserves phase and anchored fades, max abs <= 2e-6", error)
        h.edit("edit.undo")
        check(score(h, audio) == score(h, midi) == [(0, 4)], "One undo reverts all split clips")
        h.edit("edit.redo")
        check(score(h, audio) == [(0, 1), (1, 2), (3, 1)], "One redo restores split clips")
        h.edit("edit.undo")

        h.edit("range.delete", {**selection, "close": True})
        check(score(h, audio) == score(h, midi) == [(0, 1), (1, 1)], "Delete closes the gap")
        closed = offline(h, end=6)[0]
        check(max(abs(closed[i] - dry[i + 48000]) for i in range(24000, 48000)) <= 2e-6,
              "Closed audio retains source sample offset")
        h.edit("edit.undo")

        h.edit("range.insert_silence", selection)
        check(score(h, audio) == score(h, midi) == [(0, 1), (3, 3)], "Insert splits then moves following material")
        inserted = offline(h, end=6)[0]
        check(max(abs(sample) for sample in inserted[24000:72000]) <= 2e-7
              and rms_error(inserted[72000:144000], dry[24000:96000]) <= 2e-6,
              "Inserted time is silent and tail is sample-aligned")
        h.edit("edit.undo")

        h.edit("range.copy", selection)
        check(score(h, audio) == [(0, 4)] and h.read()["undo"] == "range.copy", "Copy writes one clipboard undo transaction")
        h.edit("range.paste", {"atBeat": 4, "trackId": dest_audio})
        check(score(h, dest_audio) == score(h, dest_midi) == [(4, 2)], "Paste is anchored on the first selected track and preserves track gaps")
        h.edit("edit.undo")
        check(not score(h, dest_audio) and not score(h, dest_midi), "Paste is one undo across destination tracks")
        h.edit("range.paste", {"atBeat": 2, "insert": True})
        check(score(h, audio) == score(h, midi) == [(0, 2), (2, 2), (4, 2)], "Insert paste shifts the existing tail")
        h.edit("edit.undo")

        h.edit("range.cut", selection)
        check(score(h, audio) == score(h, midi) == [(0, 1), (3, 1)], "Cut preserves gaps and stores the selected excerpt")
        h.edit("edit.undo")
        h.edit("range.duplicate", selection)
        check(score(h, audio) == score(h, midi) == [(0, 4), (3, 2)], "Duplicate copies the range at its end")
        h.edit("edit.undo")

        def automated(track):
            return h.track(track)["automation"][0]["points"]

        h.edit("automation.set", {"trackId": midi, "param": "pan",
                                  "points": [{"beat": 0, "value": .2}, {"beat": 4, "value": .8}]})
        before = stable(automated(midi))
        h.edit("range.delete", selection)
        points = stable(automated(midi))
        check([(p["beat"], p["value"]) for p in points] == [(0, .2), (1, .35), (3, .35), (3, .65), (4, .8)],
              "Delete holds the boundary value and leaves the following segment unchanged", points)
        h.edit("edit.undo")
        check(stable(automated(midi)) == before, "Automation participates in range undo")
        h.edit("range.delete", {**selection, "close": True})
        points = stable(automated(midi))
        check([(p["beat"], p["value"]) for p in points] == [(0, .2), (1, .35), (1, .65), (2, .8)],
              "Close preserves both one-sided automation values", points)
        h.edit("edit.undo")

        h.edit("range.copy", selection)
        h.edit("range.paste", {"atBeat": 5, "trackId": dest_audio})
        pasted = stable(automated(dest_midi))
        check([(p["beat"], p["value"]) for p in pasted if p["value"] != .5] == [(5, .35), (7, .65)],
              "Cross-track paste carries automation and both range values", pasted)
        h.edit("edit.undo")
        check(not h.track(dest_midi)["automation"], "Undo removes new destination automation")
        h.edit("edit.redo")
        check(stable(automated(dest_midi)) == pasted, "Redo restores destination automation")
        h.edit("edit.undo")

        h.edit("range.insert_silence", {"range": {"startBeat": 5, "endBeat": 6, "trackIds": "*"}})
        check(score(h, gap) == [(0, 4)], "All-track selector accepted")
        h.edit("track.gain", {"trackId": dest_audio, "db": 0})
        h.edit("track.mute", {"trackId": dest_midi, "enabled": True})
        h.edit("track.mute", {"trackId": audio, "enabled": True})
        h.edit("range.copy", selection)
        h.edit("tempo.replace", {"points": [{"beat": 0, "bpm": 60, "transition": "step"}]})
        h.edit("range.paste", {"atBeat": 5, "trackId": dest_audio})
        check(score(h, dest_audio) == [(5, 1)] and score(h, dest_midi) == [(5, 2)],
              "Tempo changes after copy keep the audio sample duration and MIDI beat duration")
        pasted_audio = offline(h, end=6)[0][240000:288000]
        error = max(abs(a - b) for a, b in zip(pasted_audio, dry[24000:72000]))
        check(len(pasted_audio) == 48000 and error <= 2e-6,
              "Clipboard keeps the captured audio source samples after a tempo change", error)
        h.edit("edit.undo")
        h.edit("edit.undo")
        h.edit("track.mute", {"trackId": audio, "enabled": False})

        input_id = wait_until(lambda: next((i["id"] for i in h.read()["inputs"] if i["name"] == "Test sine"), None),
                              "Virtual input unavailable")
        h.edit("track.input", {"trackId": audio, "inputId": input_id})
        h.edit("track.arm", {"trackId": audio, "enabled": True})
        h.edit("transport.record")
        try:
            for method in ["copy", "cut", "split", "delete", "duplicate", "insert_silence", "paste"]:
                s = h.read()
                reply = h.client.request("range." + method, {"atBeat": 0} if method == "paste" else selection,
                                         expected_revision=s["revision"])
                assert not reply["ok"] and "Stop recording" in reply["error"], reply
                assert h.read()["revision"] == s["revision"]
        finally:
            h.edit("transport.stop")
        check(True, "All seven commands reject during virtual recording")

        warptrack, warpclip = import_warp_source(h, "Warp fixture")
        h.edit("warp.enable", {"clipId": warpclip})
        h.edit("warp.set", {"clipId": warpclip, "anchors": ANCHORS})
        h.edit("tempo.replace", {"points": TEMPO})
        marker = h.edit("marker.set", {"name": "Global position", "startBeat": 4, "endBeat": 7})
        tempo_before = h.read()["tempoMap"]
        original = warp(h, warpclip)
        h.edit("range.split", {"range": {"startBeat": 2.4, "endBeat": 5.7, "trackIds": [warptrack]}})
        warped = [warp(h, c["id"]) for c in clip_rows(h, warptrack)]
        check(len(warped) == 3 and all(c["anchors"] == ANCHORS for c in warped) and
              all(abs(a["sourceEnd"] - b["sourceStart"]) <= 1e-8 for a, b in zip(warped, warped[1:])) and
              abs(warped[0]["sourceStart"] - original["sourceStart"]) <= 1e-8 and
              abs(warped[-1]["sourceEnd"] - original["sourceEnd"]) <= 1e-8,
              "Warp boundaries keep the source sample position across a tempo ramp")
        h.edit("range.insert_silence", {"range": {"startBeat": 1, "endBeat": 2, "trackIds": [warptrack]}})
        current = h.read()
        check(current["tempoMap"] == tempo_before and
              next(m for m in current["markers"] if m["id"] == marker["id"])["startBeat"] == 4,
              "Ripple operations keep the global marker and tempo in place")

    print(f"{len(checks)} passed")


if __name__ == "__main__":
    main()
