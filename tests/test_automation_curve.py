"""Curved native fader automation and range slices at sample resolution."""
import argparse
import math
from pathlib import Path

from realtime_lock import realtime_suite
from test_pdc import offline, phase2_capture, RATE
from test_range_edit import source_file
from test_v3 import ROOT, native_host, stable


AMPLITUDE_TOLERANCE = 3e-6


def bezier(alpha, x, y):
    # Independently invert the quadratic with bisection.
    lo, hi = 0.0, 1.0
    for _ in range(26):
        t = (lo + hi) / 2
        if 2 * (1 - t) * t * x + t * t < alpha:
            lo = t
        else:
            hi = t
    t = (lo + hi) / 2
    return 2 * (1 - t) * t * y + t * t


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
        track = h.edit("track.add", {"name": "Curved fader", "kind": "audio"})["trackId"]
        h.edit("track.gain", {"trackId": track, "db": 0})
        wav = h.workspace / "curve.wav"
        # Leave the transport's intentional seek de-click ramp in silence.
        source_file(wav, frames=120000, constant=True, lead_in=12000)
        h.edit("audio.import", {"trackId": track, "path": str(wav), "startBeat": 0})
        dry = offline(h, end=5)[0]
        target = {"trackId": track, "param": "volume"}
        points = [{"beat": 0, "value": .5}, {"beat": 2, "value": .8}, {"beat": 4, "value": .5}]
        h.edit("automation.set", {**target, "points": points})

        def lane():
            return h.track(track)["automation"][0]["points"]

        check([point["curve"] for point in lane()] == [0, 0, 0], "Omitted legacy curve defaults to zero")
        h.edit("automation.point_curve", {**target, "index": 0, "curve": .45})
        h.edit("automation.point_curve_batch", {**target, "points": [{"index": 0, "curve": .5}, {"index": 1, "curve": -.5}]})
        check([point["curve"] for point in lane()] == [.5, -.5, 0], "Single and batch curvature update the starting knot")
        h.edit("edit.undo")
        check([point["curve"] for point in stable(lane())] == [.45, 0, 0], "Batch is one undo")
        h.edit("edit.redo")
        before = stable(lane())
        check([point["curve"] for point in before] == [.5, -.5, 0], "Redo restores the batch")
        invalid = h.client.request("automation.point_curve_batch",
            {**target, "points": [{"index": 0, "curve": 0}, {"index": 2, "curve": 1}]},
            expected_revision=h.read()["revision"])
        check(not invalid["ok"] and stable(lane()) == before, "Invalid batch cannot edit a partial segment set")

        actual = offline(h, end=5)[0]
        expected = []
        for i, sample in enumerate(dry):
            if i < RATE:
                fader = .5 + .3 * bezier(i / RATE, .75, .25)
            elif i < 2 * RATE:
                fader = .8 - .3 * bezier((i - RATE) / RATE, .25, .75)
            else:
                fader = .5
            expected.append(sample * 10 ** ((20 * math.log(fader) + 6) / 20))
        error = max(abs(a - b) for a, b in zip(actual, expected))
        check(error <= AMPLITUDE_TOLERANCE, "Curved fader render matches the quadratic at each sample", error)
        live, _, metrics = phase2_capture(h, frames=len(actual), measure_from_playback=True)
        error = max(abs(a - b) for a, b in zip(actual, live[0]))
        check(error <= AMPLITUDE_TOLERANCE and metrics["captureOverflows"] == 0,
              "Live fader curve matches offline at each sample", error)

        h.edit("range.delete", {"range": {"startBeat": 1, "endBeat": 3, "trackIds": [track]}})
        ends = stable(lane())
        check(any(point.get("curveWindow") for point in ends), "Range edges keep exact subsegments in the snapshot")
        cut = offline(h, end=5)[0]
        outside = (*range(0, 24000), *range(72000, len(actual)))
        error = max(abs(cut[i] - actual[i]) for i in outside)
        check(error <= AMPLITUDE_TOLERANCE, "Automation outside the range is sample-identical within tolerance", error)
        h.edit("edit.undo")
        check(stable(lane()) == before, "Undo restores unsliced curvature")

        path = h.read()["projectPath"]
        h.edit("project.save")
        h.edit("project.new")
        h.edit("project.open", {"path": path})
        check(stable(lane()) == before, "Curvature round-trips through project save and open")

    print(f"{passed} passed")


if __name__ == "__main__":
    main()
