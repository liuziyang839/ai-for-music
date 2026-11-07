"""Exercise one real VST3 instance with independent main, stereo and mono output buses."""
from __future__ import annotations

import argparse
import json
from pathlib import Path

from integration import wait_for_job
from test_routing import amplitude
from test_v3 import ROOT, native_host, pcm, stable

FIXTURE = ROOT / "build/AFMMultiOutTest_artefacts/Release/VST3/AFM Multi Out Test.vst3"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--plugin", type=Path, default=FIXTURE)
    args = parser.parse_args()
    checks = []

    def check(value, description):
        if not value:
            raise AssertionError(description)
        checks.append(description)

    def tones(audio):
        rate, samples = audio
        return [[amplitude(channel, rate, hz) for hz in (220, 330, 440)] for channel in samples]

    def signals(audio, expected, description):
        actual = tones(audio)
        check(len(actual) == 2 and all(abs(a - b) < 0.002
            for row, expected_row in zip(actual, expected) for a, b in zip(row, expected_row)),
            f"{description} (L/R amplitudes {[[round(x, 5) for x in row] for row in actual]})")

    with native_host(args.exe) as host:
        def set_outputs(indices, instance=None):
            return host.edit("routing.instrument_outputs_set",
                {"instanceId": instance or instrument, "busIndices": indices})["outputBuses"]

        def gain(track, db):
            host.edit("track.gain", {"trackId": track, "db": db})

        def toggle(method, track, enabled):
            host.edit(method, {"trackId": track, "enabled": enabled})

        def parameter(effect, name, value=None):
            params = host.read("plugin.parameters", {"instanceId": effect})
            param = next(p for p in params if p["name"] == name)
            if value is None:
                return param["normalized"]
            host.edit("plugin.parameter_set", {"instanceId": effect, "parameterId": param["id"], "normalized": value})

        def reject(method, payload, expected):
            before = host.read()
            response = host.client.request(method, payload, expected_revision=before["revision"])
            after = host.read()
            check(not response["ok"] and expected in response["error"],
                  f"{method} rejects {expected}")
            check(all(stable(before[k]) == stable(after[k]) for k in ("tracks", "revision", "undo", "redo")),
                  "validation preserves track state and edit history")

        path = args.plugin.resolve()
        job = host.edit("plugins.scan", {"path": str(path)})["jobId"]
        check(wait_for_job(host.client, job)["ok"], "the VST3 fixture scans in the worker")
        desc = next(p for p in host.read("plugins.list") if p["name"] == "AFM Multi Out Test"
                    and Path(p["path"]).resolve().is_relative_to(path))
        setup = host.edit("plugin.load", {"newTrack": True, "pluginId": desc["id"]})
        owner, instrument = setup["trackId"], setup["instanceId"]
        buses = host.track(owner)["plugins"][0]["outputBuses"]
        check([(b["index"], b["channels"], b["enabled"]) for b in buses] == [(0, 2, True), (1, 2, False), (2, 1, False)],
              "the host discovers the named stereo and mono buses without creating tracks")
        gain("master", 0)
        gain(owner, 0)
        parameter(instrument, "Tone Level", 0.2)
        notes = [{"pitch": 60, "startBeat": 0, "lengthBeats": 3.9, "velocity": 90}]
        for channel in (1, 2, 1):
            clip = host.edit("midi.add", {"trackId": owner, "name": "Part", "startBeat": 0, "lengthBeats": 4,
                                         "midiChannel": channel, "notes": notes})["clipId"]
        reject("midi.channel_set", {"clipId": clip, "midiChannel": 17}, "Out of range")
        host.edit("midi.channel_set", {"clipId": clip, "midiChannel": 3})
        check([c["midiChannel"] for c in host.track(owner)["clips"]] == [1, 2, 3], "overlapping clips can address separate MIDI channels")
        host.edit("edit.undo")
        check(host.track(owner)["clips"][-1]["midiChannel"] == 1, "MIDI channel changes undo independently")
        host.edit("edit.redo")
        direct = [[0.2, 0, 0], [0.1, 0, 0]]
        combined = [[0.2, 0.2, 0.2], [0.1, 0.1, 0.2]]
        signals(host.render(4)[1], direct, "main stereo plays with additional outputs disabled")
        reject("routing.instrument_outputs_set", {"instanceId": instrument, "busIndices": [1, 9]}, "unavailable")
        buses = set_outputs([2, 1, 1])
        pair, mono = buses[1]["trackId"], buses[2]["trackId"]
        check([t["id"] for t in host.read()["tracks"]] == [owner, pair, mono], "one operation adds two output channels next to the instrument")
        check(all(host.track(t)["kind"] == "instrument_output" and not host.track(t)["plugins"] for t in (pair, mono)),
              "the output connections are fixed parts of independent mixer channels")
        host.edit("edit.undo")
        check(len(host.read()["tracks"]) == 1 and host.track(owner)["plugins"][0]["id"] == instrument,
              "undo restores the original instrument and removes both extra channels")
        signals(host.render(4)[1], direct, "main audio survives undoing the initial connection")
        host.edit("edit.redo")
        check([t["id"] for t in host.read()["tracks"]] == [owner, pair, mono], "redo restores the same output IDs")
        check(abs(parameter(instrument, "Tone Level") - 0.2) < 1e-6, "the original VST3 parameter value and instance ID survive routing")
        signals(host.render(4)[1], combined, "stereo pins remain separate and the mono bus is copied to both sides")
        toggle("track.solo", pair, True)
        signals(host.render(4)[1], [[0, 0.2, 0], [0, 0.1, 0]], "soloing the stereo output keeps its MIDI source without leaking the main or mono")
        toggle("track.solo", pair, False)
        toggle("track.mute", owner, True)
        signals(host.render(4)[1], [[0, 0.2, 0.2], [0, 0.1, 0.2]], "muting the main channel leaves extra outputs independent")
        toggle("track.mute", owner, False)

        host.edit("track.rename", {"trackId": pair, "name": "Drum Pair"})
        gain(pair, -6)
        compressor = host.edit("plugin.builtin", {"trackId": pair, "type": "compressor"})["instanceId"]
        for name, value in (("Threshold", 0.03), ("Ratio", 0), ("Attack", 0.01)):
            parameter(compressor, name, value)
        processed = tones(host.render(4)[1])
        check(processed[0][1] < 0.08 and abs(processed[0][0] - 0.2) < 0.002 and abs(processed[0][2] - 0.2) < 0.002,
              "a downstream insert processes only the assigned output")
        disabled = set_outputs([2])
        check(not disabled[1]["enabled"] and disabled[1]["trackId"] == pair, "disabling preserves the receiving track ID")
        signals(host.render(4)[1], [[0.2, 0, 0.2], [0.1, 0, 0.2]], "a disabled output is silent")
        enabled = set_outputs([1, 2])
        check(enabled[1]["trackId"] == pair and host.track(pair)["name"] == "Drum Pair"
              and host.track(pair)["plugins"][0]["id"] == compressor and abs(host.track(pair)["gainDb"] + 6) < 0.001,
              "re-enabling keeps the channel name, fader and insert chain")
        check(any(p["param"].startswith(instrument + ":") for p in host.read("automation.params", {"trackId": owner})),
              "the wrapped instrument still exposes its native automation targets")
        reject("midi.add", {"trackId": pair, "startBeat": 0, "lengthBeats": 4, "notes": []}, "do not contain clips")

        copy = host.edit("track.duplicate", {"trackId": owner})["trackId"]
        duplicate = host.track(copy)["plugins"][0]
        check(duplicate["id"] != instrument and not any(b["enabled"] for b in duplicate["outputBuses"] if b["index"] > 0),
              "duplicating creates a new instrument instance without duplicating the original output channels")
        parameter(duplicate["id"], "Tone Level", 0.1)
        check(abs(parameter(instrument, "Tone Level") - 0.2) < 1e-6, "the duplicate's parameters are independent")
        host.edit("track.delete", {"trackId": copy})

        group = host.edit("track.add", {"name": "Drums", "kind": "group"})["trackId"]
        host.edit("routing.output_set", {"trackIds": [pair], "outputId": group})
        project = host.read()["projectPath"]
        host.edit("project.save")
        host.edit("project.open", {"path": project})
        check(host.track(owner)["plugins"][0]["id"] == instrument and [c["midiChannel"] for c in host.track(owner)["clips"]] == [1, 2, 3],
              "instrument identity, output settings and clip channels survive reopen")
        signals(host.render(4)[1], processed, "reopened routing reproduces the same audio")

        for mode, target in (("tracks", pair), ("mix_stems", group)):
            job = host.edit("render.stems", {"mode": mode, "trackIds": [target, mono], "startBeat": 0, "endBeat": 4,
                                            "bitDepth": 24, "includeMix": True})["jobId"]
            batch = wait_for_job(host.client, job)
            assert batch["ok"], batch
            files = {f["trackId"]: f["path"] for f in batch["files"]}
            check(set(files) == {target, mono, "master"} and batch["frames"] == 96000, f"{mode} publishes three aligned files")
            signals(pcm(files[target]), [[0, processed[0][1], 0], [0, processed[1][1], 0]], f"{mode} keeps the grouped stereo output isolated")
            signals(pcm(files[mono]), [[0, 0, 0.2], [0, 0, 0.2]], f"{mode} keeps the mono output isolated")

        host.edit("track.delete", {"trackId": owner})
        check(host.track(pair)["instrumentOutput"] is None and host.track(pair)["plugins"][0]["id"] == compressor,
              "deleting the owner disconnects the outputs while keeping their inserts")
        host.edit("edit.undo")
        signals(host.render(4)[1], processed, "one undo restores the removed source and its output audio")
        host.edit("edit.redo")
        check(host.track(mono)["instrumentOutput"] is None, "redo disconnects the removed instrument again")

    report = {"ok": True, "checksPassed": len(checks), "checks": checks, "combinedAmplitudes": combined}
    (ROOT / ".runtime/multiout-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
