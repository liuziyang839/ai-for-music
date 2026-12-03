"""Real-host MIDI round trips and sample-exact WAV/FLAC exports.

Dependencies: python -m pip install --target .tools/python -r tests/requirements-exchange.txt
"""
import asyncio
import base64
import hashlib
import json
from pathlib import Path
import site
import shutil
import xml.etree.ElementTree as ET
from unittest.mock import patch

from test_v3 import ROOT, native_host, stable
from integration import wait_for_job
from test_routing import sine

site.addsitedir(str(ROOT / ".tools/python"))
import mido
import numpy as np
import soundfile as sf


def midi_track(name, events, end=9600):
    track = mido.MidiTrack([mido.MetaMessage("track_name", name=name)])
    previous = 0
    for tick, message in sorted(events, key=lambda item: item[0]):
        track.append(message.copy(time=tick - previous))
        previous = tick
    track.append(mido.MetaMessage("end_of_track", time=max(0, end - previous)))
    return track


def fixture(path):
    file = mido.MidiFile(type=1, ticks_per_beat=480)
    file.tracks.append(midi_track("Conductor", [
        (0, mido.MetaMessage("set_tempo", tempo=500000)),
        (1920, mido.MetaMessage("set_tempo", tempo=600000)),
        (4800, mido.MetaMessage("set_tempo", tempo=400000)),
        (0, mido.MetaMessage("time_signature", numerator=4, denominator=4)),
        (3840, mido.MetaMessage("time_signature", numerator=7, denominator=8)),
        (6720, mido.MetaMessage("time_signature", numerator=3, denominator=4)),
    ]))
    piano, mixed = [], []
    for target, channel, pitch, start, length, velocity, release in [
        (piano, 0, 60, 0, 480, 100, 17), (piano, 0, 64, 240, 720, 77, 0),
        (piano, 0, 67, 1920, 960, 101, 23), (piano, 0, 72, 6600, 1200, 99, 0),
        (piano, 0, 65, 1100, 700, 82, 14), (piano, 0, 65, 1400, 600, 73, 11),
        (mixed, 2, 48, 120, 840, 65, 12), (mixed, 2, 50, 4800, 360, 110, 0),
        (mixed, 9, 36, 0, 120, 120, 0), (mixed, 9, 38, 7200, 120, 83, 0),
    ]:
        target.extend([(start, mido.Message("note_on", channel=channel, note=pitch, velocity=velocity)),
                       (start + length, mido.Message("note_off", channel=channel, note=pitch, velocity=release))])
    piano.extend([(60, mido.Message("control_change", channel=0, control=1, value=45)),
                  (180, mido.Message("pitchwheel", channel=0, pitch=257)),
                  (0, mido.Message("program_change", channel=0, program=4))])
    file.tracks += [midi_track("Piano", piano), midi_track("Bass and drums", mixed)]
    file.save(path)


def inspect_midi(path):
    file = mido.MidiFile(path)
    notes, tempos, meters, controllers = [], [], [], []
    for track in file.tracks:
        now, active = 0, {}
        for message in track:
            now += message.time
            beat = round(now / file.ticks_per_beat, 8)
            if message.type == "note_on" and message.velocity:
                active.setdefault((message.channel, message.note), []).append((beat, message.velocity))
            elif message.type == "note_off" or message.type == "note_on" and not message.velocity:
                key = message.channel, message.note
                assert active.get(key), (key, message)
                start, velocity = active[key].pop(0)
                notes.append((message.channel, message.note, start, round(beat - start, 8), velocity, message.velocity))
            elif message.type == "set_tempo":
                tempos.append((beat, message.tempo))
            elif message.type == "time_signature":
                meters.append((beat, message.numerator, message.denominator))
            elif message.type in ("control_change", "pitchwheel", "program_change", "aftertouch", "polytouch"):
                payload = message.dict(); payload.pop("time")
                controllers.append((beat, payload))
        assert not any(active.values()), active
    return {"notes": sorted(notes), "tempos": sorted(tempos), "meters": sorted(meters), "controllers": controllers}


def musical_state(host):
    state = host.read()
    return stable({key: state[key] for key in ("tracks", "tempoMap", "timeSignatureMap", "undo", "redo", "revision")})


def midi_checks(host, report):
    source = host.workspace / "multitrack.mid"
    fixture(source)
    expected = inspect_midi(source)
    host.edit("tempo.set", {"bpm": 87})
    host.edit("timesig.set", {"beat": 0, "numerator": 5, "denominator": 8})
    before = musical_state(host)
    imported = host.edit("midi.import", {"path": str(source)})
    assert len(imported["trackIds"]) == 2 and len(imported["clipIds"]) == 3
    assert host.read()["bpm"] == 87 and host.read()["timeSig"] == {"numerator": 5, "denominator": 8}
    host.edit("edit.undo")
    undone = musical_state(host)
    assert undone["tracks"] == before["tracks"] and undone["tempoMap"] == before["tempoMap"]
    imported = host.edit("midi.import", {"path": str(source), "adoptTempo": True, "adoptTimeSignatures": True})
    state = host.read()
    assert len(state["tracks"]) == 2 and sum(len(t["clips"]) for t in state["tracks"]) == 3
    assert all(t["kind"] == "instrument" for t in state["tracks"])
    selected = musical_state(host)
    path = host.edit("midi.export")["path"]
    assert musical_state(host) == selected, "MIDI export changed project revision/history"
    actual = inspect_midi(path)
    exported = mido.MidiFile(path)
    assert max(sum(message.time for message in track) / exported.ticks_per_beat for track in exported.tracks) == 20
    for key in ("notes", "tempos", "meters"):
        assert actual[key] == expected[key], (key, actual[key], expected[key])
    assert actual["controllers"] == expected["controllers"], (actual["controllers"], expected["controllers"])
    # Exporting has no undo transaction: one undo still removes the whole import and its maps.
    host.edit("edit.undo")
    assert host.read()["tracks"] == [] and host.read()["bpm"] == 87
    assert host.read()["timeSig"] == {"numerator": 5, "denominator": 8}
    host.edit("edit.redo")
    redone = host.edit("midi.export")["path"]
    assert inspect_midi(redone)["notes"] == expected["notes"]
    first = host.track(imported["trackIds"][0])
    part = host.edit("midi.export", {"scope": "track", "trackId": first["id"]})["path"]
    assert inspect_midi(part)["notes"] == [n for n in expected["notes"] if n[0] == 0]
    clip = first["clips"][0]
    part = host.edit("midi.export", {"scope": "clips", "clipIds": [clip["id"]]})["path"]
    assert inspect_midi(part)["notes"] == [n for n in expected["notes"] if n[0] == 0]
    before_export = hashlib.sha256(Path(path).read_bytes()).hexdigest()
    rejected = host.client.request("midi.export", {"path": path}, expected_revision=host.read()["revision"])
    assert not rejected["ok"] and hashlib.sha256(Path(path).read_bytes()).hexdigest() == before_export
    host.edit("project.save")
    host.edit("project.open", {"path": host.read()["projectPath"]})
    reopened = host.edit("midi.export")["path"]
    assert inspect_midi(reopened)["notes"] == expected["notes"]
    before = musical_state(host)
    bad = host.workspace / "bad.mid"; bad.write_bytes(b"not a midi file")
    rejected = host.client.request("midi.import", {"path": str(bad)}, expected_revision=host.read()["revision"])
    assert not rejected["ok"] and musical_state(host) == before
    host.edit("project.new")
    # The browser drop path sends actual file bytes rather than a guessed local path.
    dropped = host.edit("midi.import", {"dataBase64": base64.b64encode(source.read_bytes()).decode(), "name": "dropped.mid",
        "startBeat": 3, "adoptTempo": True, "adoptTimeSignatures": True})
    shifted = inspect_midi(host.edit("midi.export")["path"])
    assert shifted["notes"] == sorted((c, p, round(b + 3, 8), d, v, r) for c, p, b, d, v, r in expected["notes"])
    host.edit("edit.undo")
    assert host.read()["tracks"] == []
    # Type-0 files and multi-channel content in one source track are supported.
    merged = mido.MidiFile(type=0, ticks_per_beat=480)
    merged.tracks.append(mido.merge_tracks(mido.MidiFile(source).tracks))
    zero = host.workspace / "type-zero.mid"; merged.save(zero)
    imported_zero = host.edit("midi.import", {"path": str(zero), "adoptTempo": True, "adoptTimeSignatures": True})
    assert len(imported_zero["trackIds"]) == 1 and len(imported_zero["clipIds"]) == 3
    assert inspect_midi(host.edit("midi.export")["path"])["notes"] == expected["notes"]
    import mcp_server
    with patch.object(mcp_server, "host", host.client):
        assert Path(mcp_server.export_midi()["path"]).exists()
        host.edit("project.new")
        assert len(mcp_server.import_midi(str(source), adopt_tempo=True)["trackIds"]) == 2
    host.edit("project.new")
    loop_track = host.edit("track.add", {"kind": "instrument", "name": "Looped MIDI"})["trackId"]
    loop_clip = host.edit("midi.add", {"trackId": loop_track, "startBeat": 0, "lengthBeats": 8, "midiChannel": 5,
        "notes": [{"pitch": 60, "startBeat": .5, "lengthBeats": 1, "velocity": 90}]})["clipId"]
    host.edit("project.save")
    # Existing native projects can contain looped MIDI. Make a private fixture;
    # the ordinary command API currently has no clip-loop setter.
    original = Path(host.read()["projectPath"]).parent
    loop_project = host.workspace / "loop-fixture"
    shutil.copytree(original, loop_project, ignore=shutil.ignore_patterns(".autosave"))
    xml = ET.parse(loop_project / "session.tracktionedit")
    node = next(node for node in xml.iter() if node.get("id") == loop_clip)
    node.set("loopStartBeats", "0.0"); node.set("loopLengthBeats", "2.0")
    xml.write(loop_project / "session.tracktionedit", encoding="utf-8", xml_declaration=True)
    host.edit("project.open", {"path": str(loop_project / "project.aimusic")})
    looped = inspect_midi(host.edit("midi.export")["path"])["notes"]
    assert looped == [(4, 60, b, 1.0, 90, 0) for b in (.5, 2.5, 4.5, 6.5)], looped
    host.edit("clip.resize", {"clipId": loop_clip, "startBeat": 2.75, "lengthBeats": 3.5})
    trimmed = inspect_midi(host.edit("midi.export")["path"])["notes"]
    assert trimmed == [(4, 60, 2.75, .75, 90, 0), (4, 60, 4.5, 1.0, 90, 0)], trimmed
    host.edit("tempo.replace", {"points": [{"beat": 0, "bpm": 100, "transition": "linear"},
        {"beat": 4, "bpm": 150, "transition": "step"}]})
    ramp = inspect_midi(host.edit("midi.export")["path"])["tempos"]
    assert len(ramp) == 65 and ramp[0] == (0, 600000) and ramp[-1] == (4, 400000), ramp
    report["midi"] = {"notes_compared": len(expected["notes"]), "tempo_changes": len(expected["tempos"]),
        "time_signatures": len(expected["meters"]), "exact_note_round_trip": True,
        "release_velocities_preserved": True, "one_undo_for_maps_tracks_clips": True,
        "type_zero_and_one": True, "browser_drop_bytes": True, "mcp_tools": True, "reopened": True,
        "loops_and_trim": True, "ramp_discrete_events": len(ramp)}


def audio_checks(host, report):
    host.edit("project.new")
    source = host.workspace / "deterministic.wav"
    sine(source, 220)
    track = host.edit("track.add", {"kind": "audio", "name": "Lossless export"})["trackId"]
    host.edit("audio.import", {"trackId": track, "path": str(source), "startBeat": 0})
    host.edit("track.gain", {"trackId": track, "db": 0})
    cases = []
    for rate in (44100, 48000, 96000):
        outputs = {}
        for format in ("wav", "flac"):
            job = host.edit("render.start", {"startBeat": 0, "endBeat": 4, "format": format, "sampleRate": rate, "bitDepth": 24})
            result = wait_for_job(host.client, job["jobId"])
            assert result["audioFormat"] == format and result["sampleRate"] == rate and result["bitDepth"] == 24
            samples, actual_rate = sf.read(result["path"], dtype="int32", always_2d=True)
            assert actual_rate == rate and samples.shape[0] > rate and np.max(np.abs(samples)) > 100000
            outputs[format] = samples
        assert np.array_equal(outputs["wav"], outputs["flac"]), rate
        floating = wait_for_job(host.client, host.edit("render.start", {"seconds": .5, "sampleRate": rate, "bitDepth": 32})["jobId"])
        assert sf.info(floating["path"]).subtype == "FLOAT" and floating["floatingPoint"]
        cases.append({"sample_rate": rate, "frames": len(outputs["wav"]), "all_decoded_samples_equal": True, "float_wav": True})
    batches = {}
    for format in ("wav", "flac"):
        job = host.edit("render.stems", {"startBeat": 0, "endBeat": 4, "format": format, "bitDepth": 24,
            "sampleRate": 48000, "includeMix": True, "trackIds": [track]})
        batch = wait_for_job(host.client, job["jobId"])
        assert batch["audioFormat"] == format and len(batch["files"]) == 2
        batches[format] = {f["trackId"]: sf.read(f["path"], dtype="int32", always_2d=True)[0] for f in batch["files"]}
        manifest = json.loads((Path(batch["path"]) / "stems.json").read_text(encoding="utf-8-sig"))
        assert manifest["audioFormat"] == format and all(f["fileName"].endswith("." + format) for f in manifest["files"])
    assert all(np.array_equal(batches["wav"][key], batches["flac"][key]) for key in batches["wav"])
    for params in ({"format": "opus"}, {"format": "flac", "bitDepth": 32}, {"sampleRate": 88200}):
        before = musical_state(host)
        for method in ("render.start", "render.stems"):
            response = host.client.request(method, {"startBeat": 0, "endBeat": 4, **params}, expected_revision=host.read()["revision"])
            assert not response["ok"] and musical_state(host) == before
    import mcp_server
    with patch.object(mcp_server, "host", host.client):
        result = asyncio.run(mcp_server.render_and_analyze(0, 2, format="flac", sample_rate=44100))
        assert result["format"] == "flac" and sf.info(result["path"]).samplerate == 44100
        job = mcp_server.export_stems("tracks", 0, 2, format="flac")
        # _result maps the job ID for the public tool.
        assert wait_for_job(host.client, job["job_id"])["audioFormat"] == "flac"
    report["audio"] = {"mix_cases": cases, "stems_and_reference_sample_exact": True,
        "unsupported_formats_atomic": True, "mcp_flac_mix_and_stems": True}


def live_export_check(report):
    with native_host(ROOT / "app/AIForMusic.exe", inputs=True) as host:
        track = host.edit("track.add", {"name": "Export while auditioning", "kind": "instrument"})["trackId"]
        host.edit("midi.add", {"trackId": track, "startBeat": 0, "lengthBeats": 16,
            "notes": [{"pitch": 60, "startBeat": 0, "lengthBeats": 8, "velocity": 75}]})
        marker = host.edit("marker.set", {"name": "Audition", "startBeat": 0, "endBeat": 16})
        chain = host.edit("chain.save", {"name": "Live export", "steps": [{"markerId": marker["id"], "repeats": 2}]})
        host.edit("chain.play", {"chainId": chain["id"]})
        before = musical_state(host)
        assert host.read()["chainPlayback"] is not None
        host.edit("midi.export")
        assert host.read()["chainPlayback"] is not None and musical_state(host) == before
        host.edit("chain.stop")
    report["midi"]["export_preserves_live_audition"] = True


def timestretch_proxy_export_check(report):
    """Ensure autoTempo/autoPitch clips (e.g. *_128_Em.wav) generate offline proxies without deadlocking RenderTask."""
    with native_host(ROOT / "app/AIForMusic.exe") as host:
        host.edit("tempo.set", {"bpm": 128})
        loop_wav = host.workspace / "synth_loop_128_Em.wav"
        sr = 48000
        # 90001 frames (~1.87502s) with '_128_Em' suffix triggers Tracktion LoopInfo bpm=127.9986 -> autoTempo=1 + autoPitch=1
        t = np.arange(90001, dtype=np.float32) / sr
        tone = (0.4 * np.sin(2.0 * np.pi * 329.63 * t)).astype(np.float32)
        sf.write(loop_wav, np.column_stack([tone, tone]), sr, subtype="PCM_24")

        tr = host.edit("track.add", {"name": "AutoTempo Loop", "kind": "audio"})["trackId"]
        host.edit("track.gain", {"trackId": tr, "db": 0})
        host.edit("audio.import", {"trackId": tr, "path": str(loop_wav), "startBeat": 8})
        job = host.edit("render.start", {"startBeat": 0, "endBeat": 12, "format": "wav", "sampleRate": 48000, "bitDepth": 24})
        res = wait_for_job(host.client, job["jobId"])
        rendered, r_sr = sf.read(res["path"], dtype="float32", always_2d=True)
        # Beat 8..12 @ 128 BPM = 3.75s..5.625s -> frames 180000..270000 must contain rendered loop audio
        tail_peak = float(np.max(np.abs(rendered[int(3.8 * r_sr):int(5.5 * r_sr)])))
        assert tail_peak > 0.1, f"Expected stretched proxy audio in beats 8..12, got peak={tail_peak}"
    report["audio"]["timestretch_proxy_offline_export"] = True


def main():
    report = {"ok": False}
    try:
        with native_host(ROOT / "app/AIForMusic.exe") as host:
            report["workspace"] = str(host.workspace)
            midi_checks(host, report)
            audio_checks(host, report)
        live_export_check(report)
        timestretch_proxy_export_check(report)
        report["ok"] = True
    except Exception as error:
        report["error"] = repr(error)
        raise
    finally:
        (ROOT / ".runtime/file-exchange-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
