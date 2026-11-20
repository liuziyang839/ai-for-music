"""Verify library kits, source priority, pad replacement and rendered samples."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
from tempfile import TemporaryDirectory

from realtime_lock import realtime_suite
from test_library import audio, scan
from test_project_hub import launch
from test_v3 import ROOT, stable


MAPPING = {
    36: "kick", 38: "snare", 39: "clap", 42: "hihat_closed", 46: "hihat_open",
    45: "tom", 47: "tom", 50: "tom", 49: "crash", 51: "ride", 54: "perc", 56: "perc",
}


def strength(samples, rate, frequency):
    angles = [2 * math.pi * frequency * i / rate for i in range(len(samples))]
    return math.hypot(sum(v * math.cos(a) for v, a in zip(samples, angles)),
                      sum(v * math.sin(a) for v, a in zip(samples, angles)))


def run(exe, base):
    root = base / "Packs"
    frequencies = {}
    primary = "Harbor Drums"
    alternate = "Night Signals"
    for index, category in enumerate(dict.fromkeys(MAPPING.values())):
        for pack in (primary, alternate):
            if category == "ride" and pack == primary:
                continue
            for variation in range(3):
                hz = 250 + index * 260 + variation * 70 + (33 if pack == alternate else 0)
                path = audio(root / pack / category / f"{category} {variation}.wav", hz=hz)
                frequencies[str(path)] = hz

    with launch(exe, base / "Host") as host:
        project = host.edit("project.create", {"name": "Drum source test"})["project"]["path"]
        track = host.edit("track.add", {"name": "Kit", "kind": "instrument"})["trackId"]
        args = {"trackId": track}
        assert scan(host, folders=[str(root)])["updated"] == len(frequencies)
        before = stable(host.track(track))
        first = host.edit("drum.kit_from_library", {**args, "pack": primary, "seed": 0})
        assert {p["note"]: p["category"] for p in first["pads"]} == MAPPING, first
        assert all(p["path"] in frequencies for p in first["pads"])
        assert all((p["pack"], p["fallback"]) == ((alternate, True) if p["note"] == 51 else (primary, False))
                   for p in first["pads"]), first
        first_state = stable(host.track(track))
        assert first_state["drumRack"]["type"] == "afm_drum_machine"
        assert len(first_state["plugins"]) == 1
        host.edit("edit.undo")
        assert stable(host.track(track)) == before
        host.edit("edit.redo")
        assert stable(host.track(track)) == first_state

        second = host.edit("drum.kit_from_library", {**args, "pack": primary, "seed": 1})
        slot = lambda kit, note: next(p for p in kit["pads"] if p["note"] == note)
        kick = slot(second, 36)
        assert kick["path"] != slot(first, 36)["path"]
        assert len({p["path"] for p in second["pads"] if p["category"] == "tom"}) == 3
        candidates = host.read("drum.pad_candidates", {**args, "note": 36, "limit": 6})
        assert candidates["category"] == "kick"
        assert [p["pack"] for p in candidates["items"]] == [primary] * 3 + [alternate] * 3
        assert all(p["category"] == "kick" for p in candidates["items"])
        replacement = next(p for p in candidates["items"] if p["path"] != kick["path"])
        rack = lambda: host.read("drum.rack_get", args)
        pad = lambda: slot(rack(), 36)
        host.edit("drum.pad_set", {**args, "note": 36, "gainDb": -5, "tune": 0,
                                    "attack": .001, "decay": .23, "sustain": .7, "pan": -.2})
        old_pad = pad()
        replace_args = {**args, "note": 36, "path": replacement["path"]}
        host.edit("drum.pad_replace", replace_args)
        new_pad = pad()
        for key in ("gainDb", "tune", "attack", "decay", "sustain", "pan", "startSeconds", "endSeconds"):
            assert new_pad[key] == old_pad[key], (key, old_pad, new_pad)
        assert new_pad["libraryPath"] == replacement["path"] and new_pad["libraryCategory"] == "kick", new_pad
        assert Path(new_pad["file"]).is_relative_to(Path(project).parent / "Assets" / "Drums")
        assert Path(new_pad["file"]).read_bytes() == Path(replacement["path"]).read_bytes()
        host.edit("edit.undo")
        assert stable(pad()) == stable(old_pad), {k: (old_pad[k], pad().get(k)) for k in old_pad if stable(old_pad[k]) != stable(pad().get(k))}
        host.edit("edit.redo")
        assert stable(pad()) == stable(new_pad)

        host.edit("midi.add", {**args, "startBeat": 0, "lengthBeats": 2,
                               "notes": [{"pitch": 36, "startBeat": 0, "lengthBeats": .5, "velocity": 110}]})
        _, (rate, channels) = host.render(2)
        segment = channels[0][round(.045 * rate):round(.18 * rate)]
        expected = strength(segment, rate, frequencies[replacement["path"]])
        original = strength(segment, rate, frequencies[kick["path"]])
        assert expected > 1 and expected > 12 * original, (expected, original)
        return {"assignments": len(second["pads"]), "fallback": 1, "candidateCount": len(candidates["items"]),
                "expectedFrequencyStrength": expected, "previousFrequencyStrength": original}


@realtime_suite()
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    with TemporaryDirectory(dir=ROOT / ".runtime", prefix="drum-library-") as tmp:
        result = run(args.exe, Path(tmp))
    (ROOT / ".runtime/drum-library.json").write_text(json.dumps(result, indent=2), encoding="utf8")
    print(json.dumps(result, indent=2))
    print("1 passed")


if __name__ == "__main__":
    main()
