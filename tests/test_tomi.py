"""Real-host TOMI round trip: plan -> tomi_build (one undo step) -> linked sections -> tomi_export -> undo.

Runs the headless host with AFM_DISABLE_HARDWARE_MIDI=1 (set by native_host) and no audio device.
"""
from __future__ import annotations

import asyncio
import json
import math
from pathlib import Path
import site
import sys
import time
from unittest.mock import patch
import wave
from array import array

from test_v3 import ROOT, native_host

site.addsitedir(str(ROOT / ".tools/python"))
sys.path.insert(0, str(ROOT / "ai"))
import mcp_server  # noqa: E402
import importlib.util  # noqa: E402

_spec = importlib.util.spec_from_file_location("ai_test_tomi", ROOT / "ai/test_tomi.py")
_unit = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_unit)
sample_plan = _unit.sample_plan

RATE = 48000


def write_wav(path: Path, seconds: float, voice) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    frames = round(seconds * RATE)
    with wave.open(str(path), "wb") as output:
        output.setparams((1, 2, RATE, 0, "NONE", ""))
        output.writeframes(array("h", (round(12000 * max(-1.0, min(1.0, voice(i / RATE)))) for i in range(frames))).tobytes())
    return path


def samples(folder: Path) -> None:
    write_wav(folder / "Test Pack/Kicks/Kick_House_01.wav", 0.4, lambda t: math.sin(2 * math.pi * 55 * t) * math.exp(-t * 9))
    write_wav(folder / "Test Pack/Loops/Pad_Loop_120_Am.wav", 4.0, lambda t: 0.5 * math.sin(2 * math.pi * 220 * t))
    write_wav(folder / "Test Pack/FX/Riser_White.wav", 3.0, lambda t: (t / 3) * math.sin(2 * math.pi * (200 + 300 * t) * t))


def scan(host, folder: Path) -> None:
    assert host.read("library.folders_set", {"folders": [str(folder)]})["folders"] == [str(folder)]
    job = host.read("library.scan", {})
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        status = host.read("jobs.get", {"jobId": job["jobId"]})
        if not status["running"]:
            assert status["result"]["ok"], status
            return
        time.sleep(0.05)
    raise TimeoutError("library scan")


def clips_on(state, name):
    track = next(t for t in state["tracks"] if t["name"] == name)
    return sorted(track["clips"], key=lambda c: c["startBeat"])


def close(a, b, tol=1e-3):
    return abs(a - b) <= tol


def main() -> int:
    report: dict = {"ok": False}
    try:
        with native_host(ROOT / "app/AIForMusic.exe") as host:
            folder = host.workspace / "Samples"
            samples(folder)
            scan(host, folder)
            before = host.read()
            assert not before["tracks"] and not before["markers"], "expected an empty project"
            with patch.object(mcp_server, "host", host.client):
                library = mcp_server.search_sample_library(query="kick")
                assert library["total"] == 1 and library["items"][0]["category"] == "kick", library
                check = mcp_server.tomi_validate(sample_plan())
                assert check["ok"], check
                dry = mcp_server.tomi_build(sample_plan(), bpm=120, key="A minor", dry_run=True)
                assert dry["ok"] and not dry["applied"] and not dry["missing_samples"], dry
                assert host.read()["revision"] == before["revision"], "dry run changed the project"
                built = mcp_server.tomi_build(sample_plan(), bpm=120, key="A minor")
            assert built["applied"], built
            report["build"] = {key: built[key] for key in ("summary", "samples", "steps", "warnings")}
            state = host.read()
            assert state["revision"] == before["revision"] + 1, "build must be one revision"

            names = [t["name"] for t in state["tracks"]]
            assert names == ["piano", "bass", "kick", "pad", "fx"], names
            markers = [(m["name"], m["startBeat"], m["endBeat"]) for m in state["markers"]]
            assert markers == [("Intro", 0, 16), ("Verse1", 16, 48), ("Chorus1", 48, 80), ("Verse1", 80, 112),
                               ("Outro", 112, 128)], markers

            piano = clips_on(state, "piano")
            assert [c["startBeat"] for c in piano] == [0, 16, 48, 80, 112], [c["startBeat"] for c in piano]
            assert all(c.get("patternInstanceId") for c in piano)
            assert piano[1]["patternId"] == piano[3]["patternId"], "repeated Verse1 must share a pattern"
            kick_track = next(t for t in state["tracks"] if t["name"] == "kick")
            kick_pad = next(p for p in kick_track["drumRack"]["pads"] if p["note"] == 36)
            assert kick_pad["name"] == "kick" and kick_pad["file"].endswith("Kick_House_01.wav"), kick_pad["file"]
            kick = clips_on(state, "kick")
            verse_kicks = [n for n in kick[0]["notes"]] if kick else []
            assert len(kick) == 3 and len(verse_kicks) == 32, (len(kick), len(verse_kicks))

            pad = [(round(c["startBeat"], 3), round(c["lengthBeats"], 3)) for c in clips_on(state, "pad")]
            assert pad == [(0, 8), (8, 8), (112, 8), (120, 8)], pad
            riser = [(round(c["startBeat"], 3), round(c["startBeat"] + c["lengthBeats"], 3)) for c in clips_on(state, "fx")]
            assert riser == [(10, 16), (74, 80)], riser
            assert state["harmony"]["keys"][0]["root"] == 9 and state["harmony"]["keys"][0]["scale"] == "minor"
            assert len(state["harmony"]["chords"]) >= 8
            report["placements"] = {"piano": len(piano), "pad": pad, "riser": riser, "kick_notes_per_verse": len(verse_kicks)}

            # Linked sections: editing the first Verse1 updates the second.
            notes = [dict(n) for n in piano[1]["notes"]]
            notes.append({"pitch": 84, "startBeat": 30.0, "lengthBeats": 1.0, "velocity": 99})
            host.edit("midi.set_notes", {"clipId": piano[1]["id"], "notes": [
                {k: n[k] for k in ("pitch", "startBeat", "lengthBeats", "velocity")} for n in notes]})
            linked = clips_on(host.read(), "piano")[3]
            assert any(n["pitch"] == 84 and close(n["startBeat"], 30.0) for n in linked["notes"]), "Verse1 copies not linked"
            host.edit("edit.undo")
            report["linked_sections"] = True

            with patch.object(mcp_server, "host", host.client):
                exported = mcp_server.tomi_export()
            tomi = exported["tomi"]
            report["export"] = {"validation": exported["validation"], "warnings": exported["warnings"],
                                "counts": {k: len(v) for k, v in tomi.items()}}
            assert exported["validation"]["ok"], exported["validation"]
            assert tomi["Structure"] == ["Intro", "Verse1", "Chorus1", "Verse1", "Outro"], tomi["Structure"]
            assert tomi["Sections"] == [["Intro", "Intro", 4], ["Verse1", "Verse", 8], ["Chorus1", "Chorus", 8],
                                        ["Outro", "Outro", 4]], tomi["Sections"]
            assert sorted(t[0] for t in tomi["Tracks"]) == sorted(["track_piano", "track_bass", "track_kick", "track_pad", "track_fx"])
            kick_links = [link for link in tomi["Links"] if link.endswith("->track_kick")]
            assert len(kick_links) == 2 and len({link.split("->")[1] for link in kick_links}) == 1, kick_links
            drum = next(t for t in tomi["Transformations"] if t[1] == "drum_transform")
            assert drum[2] == [2, 0, 0, 0] * 4, drum
            assert any(t[1] == "fx_transform" and t[2] is False for t in tomi["Transformations"])
            bass = {link.split("->")[0]: link.split("->")[2] for link in tomi["Links"] if link.endswith("->track_bass")}
            assert bass["Verse1"] == bass["Chorus1"] != bass["Outro"], bass  # 8-bar sections play the 4-bar clip once
            assert all(name.startswith("clip_bass") for name in bass.values()), bass

            with patch.object(mcp_server, "host", host.client):
                score = asyncio.run(mcp_server.measure_structure_consistency())
            assert score["bars"] == 32 and math.isfinite(score["ils_ms"]["ils"]) and math.isfinite(score["ils_wf"]["ils"]), score
            assert Path(score["detail_path"]).exists()
            report["ils"] = {"ms": round(score["ils_ms"]["ils"], 3), "wf": round(score["ils_wf"]["ils"], 3)}

            # Poly-Dis: keep the chord track, write a new texture under the Verse piano part, then undo it.
            if mcp_server._polydis.status()["available"]:
                tracks_before = len(host.read()["tracks"])
                with patch.object(mcp_server, "host", host.client):
                    textured = mcp_server.change_texture(clips_on(host.read(), "piano")[1]["id"], texture="example1")
                state_after = host.read()
                new_clip = clips_on(state_after, "piano 织体")[0]
                assert textured["segments"] == 4 and textured["note_count"] > 40, textured
                assert (new_clip["startBeat"], new_clip["lengthBeats"]) == (16, 32), new_clip
                host.edit("edit.undo")
                assert len(host.read()["tracks"]) == tracks_before
                report["poly_dis"] = {k: textured[k] for k in ("note_count", "segments")}
            else:
                report["poly_dis"] = "skipped: environment not set up"

            # Melody skeleton (Wang et al., melody reduction) on the Chorus piano part, then undo it.
            tracks_before = len(host.read()["tracks"])
            with patch.object(mcp_server, "host", host.client):
                reduced = mcp_server.melody_skeleton(clips_on(host.read(), "piano")[2]["id"])
            assert 0 < reduced["skeleton_notes"] < reduced["melody_notes"], reduced
            skeleton_state = host.read()
            assert len(skeleton_state["tracks"]) == tracks_before + 1 and skeleton_state["tracks"][1]["name"] == "piano 骨干"
            host.edit("edit.undo")
            assert len(host.read()["tracks"]) == tracks_before
            report["melody_skeleton"] = {k: reduced[k] for k in ("melody_notes", "skeleton_notes", "reduction_rate")}

            host.edit("edit.undo")
            after = host.read()
            assert not after["tracks"] and not after["markers"], (len(after["tracks"]), len(after["markers"]))
            assert not host.read("pattern.get"), "pattern library should be empty after one undo"
            report["one_undo_restores_empty_project"] = True
            report["ok"] = True
    except Exception as error:  # report and fail
        report["error"] = repr(error)
    text = json.dumps(report, indent=2, ensure_ascii=False, default=str)
    print(text if len(text) < 20000 else text[:20000] + "...")
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
