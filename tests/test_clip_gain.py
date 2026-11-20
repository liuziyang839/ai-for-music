"""Clip-relative gain with an analytic sample-by-sample reference."""
import argparse
from pathlib import Path

from realtime_lock import realtime_suite
from test_pdc import offline, phase2_capture, RATE
from test_range_edit import source_file
from test_v3 import ROOT, native_host, stable


AMPLITUDE_TOLERANCE = 2e-6


@realtime_suite()
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    passed = 0

    def check(condition, message, evidence=None):
        nonlocal passed
        assert condition, (message, evidence)
        print("PASS", message, "" if evidence is None else evidence, flush=True)
        passed += 1

    with native_host(args.exe, inputs=True, audio_config={}) as h:
        track = h.edit("track.add", {"name": "Gain", "kind": "audio"})["trackId"]
        h.edit("track.gain", {"trackId": track, "db": 0})
        wav = h.workspace / "constant.wav"
        # Leave the transport's intentional seek de-click ramp in silence.
        source_file(wav, constant=True, lead_in=12000)
        clip = h.edit("audio.import", {"trackId": track, "path": str(wav), "startBeat": 0})["clipId"]

        def get(clip_id=clip):
            return next(c for c in h.track(track)["clips"] if c["id"] == clip_id)

        def set_(points):
            return h.edit("clip.gain_envelope_set", {"clipId": clip, "points": points})

        dry = offline(h)[0]
        h.edit("clip.audio_set", {"clipId": clip, "gainDb": -6, "fadeInMs": 500, "fadeOutMs": 500})
        points = [{"beatInClip": 0, "gainDb": -12}, {"beatInClip": 2, "gainDb": 0}, {"beatInClip": 4, "gainDb": -6}]
        set_(points[::-1])
        check(get()["gainEnvelope"] == points, "Gain points are sorted and reported")
        invalid = h.client.request("clip.gain_envelope_set", {"clipId": clip, "points": [points[0], points[0]]},
                                   expected_revision=h.read()["revision"])
        check(not invalid["ok"] and get()["gainEnvelope"] == points, "Duplicate point beats reject atomically")

        actual = offline(h)[0]
        expected = []
        for i, sample in enumerate(dry):
            beat = i / (RATE / 2)
            envelope_db = -12 + 6 * beat if beat <= 2 else -3 * (beat - 2)
            fade = max(0, min(1, beat, 4 - beat))
            expected.append(sample * 10 ** ((-6 + envelope_db) / 20) * fade)
        error = max(abs(a - b) for a, b in zip(actual, expected))
        check(error <= AMPLITUDE_TOLERANCE, "WAV matches dB envelope ? static gain ? fades per sample", error)
        live, _, metrics = phase2_capture(h, frames=len(actual), measure_from_playback=True)
        error = max(abs(a - b) for a, b in zip(actual, live[0]))
        check(error <= AMPLITUDE_TOLERANCE and metrics["captureOverflows"] == 0,
              "Virtual-device playback matches WAV per sample", error)

        ids = h.edit("clip.split", {"clipId": clip, "beat": 1.5})["clipIds"]
        check(get(ids[0])["gainEnvelope"][-1] == {"beatInClip": 1.5, "gainDb": -3}
              and get(ids[1])["gainEnvelope"][0] == {"beatInClip": 0, "gainDb": -3},
              "Split inserts the same boundary gain in both pieces")
        split = offline(h)[0]
        check(max(abs(a - b) for a, b in zip(actual, split)) <= AMPLITUDE_TOLERANCE, "Split WAV stays sample-aligned")
        h.edit("clip.move", {"clipId": ids[1], "startBeat": 4})
        copied = h.edit("clip.duplicate", {"clipId": ids[1], "startBeat": 7})["clipId"]
        check(get(ids[1])["gainEnvelope"] == get(copied)["gainEnvelope"] and get(copied)["startBeat"] == 7,
              "Move and duplicate preserve clip-relative points")
        h.edit("edit.undo")
        h.edit("edit.undo")
        h.edit("edit.undo")
        check(get()["gainEnvelope"] == points, "Undo restores the unsplit envelope")
        h.edit("edit.redo")
        check(len(h.track(track)["clips"]) == 2, "Redo restores both gain envelopes")
        h.edit("edit.undo")
        path = h.read()["projectPath"]
        h.edit("project.save")
        h.edit("project.new")
        h.edit("project.open", {"path": path})
        check(stable(get()["gainEnvelope"]) == points, "Gain envelope persists across project reopen")
        set_([])
        check("gainEnvelope" not in get(), "Empty array clears gain envelope")

    print(f"{passed} passed")


if __name__ == "__main__":
    main()
