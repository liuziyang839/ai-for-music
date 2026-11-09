"""Record three real input routes and verify the batch track color transaction."""
import argparse
import json
from pathlib import Path

from test_routing import amplitude
from test_v3 import ROOT, native_host, pcm, wait_until


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    with native_host(args.exe, inputs=True, paired_inputs=True) as host:
        expected = {(1,): (220,), (2,): (330,), (1, 2): (220, 330)}
        inputs = {tuple(item["channels"]): item["id"] for item in host.read()["inputs"] if item["type"] == "audio"}
        assert set(inputs) == set(expected) and len(set(inputs.values())) == 3, inputs
        assignments = {}
        for channels, input_id in inputs.items():
            name = "Input " + " + ".join(map(str, channels))
            track_id = host.edit("track.add", {"kind": "audio", "name": name})["trackId"]
            host.edit("track.input", {"trackId": track_id, "inputId": input_id})
            host.edit("track.arm", {"trackId": track_id, "enabled": True})
            assignments[track_id] = channels
        host.edit("transport.record")
        start = host.metrics().get("frames", 0)
        wait_until(lambda: host.metrics().get("frames", 0) >= start + 48000, "Hosted recording did not advance")
        host.edit("transport.stop")
        measured = {}
        for track_id, channels in assignments.items():
            track = host.track(track_id)
            assert track["input"] == inputs[channels] and len(track["clips"]) == 1, track
            rate, samples = pcm(track["clips"][0]["file"])
            assert len(samples) == len(channels), (channels, len(samples))
            for samples_for_channel, frequency in zip(samples, expected[channels]):
                wanted = amplitude(samples_for_channel, rate, frequency, 0.2, 0.4)
                other = amplitude(samples_for_channel, rate, 550 - frequency, 0.2, 0.4)
                assert wanted > 0.1 and other < 0.001, (channels, frequency, wanted, other)
            measured["+".join(map(str, channels))] = expected[channels]

        host.edit("project.save")
        manifest = host.read()["projectPath"]
        host.edit("project.open", {"path": manifest})
        assert all(host.track(track_id)["input"] == inputs[channels] for track_id, channels in assignments.items())

        def colors():
            return {track["id"]: track["color"] for track in host.read()["tracks"]}

        before = colors()
        updates = [{"trackId": track_id, "color": "#ed9043"} for track_id in assignments]
        revision = host.read()["revision"]
        invalid = [updates[0], {**updates[1], "color": "orange"}]
        rejected = host.client.request("track.color_batch", {"tracks": invalid}, expected_revision=revision)
        assert not rejected["ok"] and colors() == before and host.read()["revision"] == revision
        duplicate = host.client.request("track.color_batch", {"tracks": [updates[0], updates[0]]}, expected_revision=revision)
        assert not duplicate["ok"] and colors() == before
        assert host.edit("track.color_batch", {"tracks": updates})["changed"] == len(updates)
        assert colors() == {track_id: "#ed9043" for track_id in assignments}
        host.edit("edit.undo")
        assert colors() == before
        host.edit("edit.redo")
        assert colors() == {track_id: "#ed9043" for track_id in assignments}
        print(json.dumps({"recorded_hz": measured, "assignments_reopened": True, "single_color_undo": True}))


if __name__ == "__main__":
    main()
