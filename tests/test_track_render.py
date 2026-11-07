"""Compare native project audio across freeze, bounce, reopen and undo."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import uuid

from integration import wait_for_job
from test_routing import amplitude, sine
from test_stems import float_wav
from test_v3 import ROOT, native_host, rms, stable, wait_until


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--instrument", type=Path, help="Optional installed Serum VST3")
    args = parser.parse_args()
    checks, measurements = [], {}

    def check(value, description):
        if not value:
            raise AssertionError(description)
        checks.append(description)

    def delta(a, b):
        assert a[0] == b[0] and [len(ch) for ch in a[1]] == [len(ch) for ch in b[1]]
        return max(abs(x - y) for ca, cb in zip(a[1], b[1]) for x, y in zip(ca, cb))

    with native_host(args.exe) as host:
        def add(name, kind="audio"):
            return host.edit("track.add", {"name": name, "kind": kind})["trackId"]

        def insert(track, kind):
            return host.edit("plugin.builtin", {"trackId": track, "type": kind})["instanceId"]

        def param(instance, name, value=None):
            entry = next(p for p in host.read("plugin.parameters", {"instanceId": instance}) if p["name"] == name)
            if value is None:
                return entry["normalized"]
            host.edit("plugin.parameter_set", {"instanceId": instance, "parameterId": entry["id"], "normalized": value})

        def gain(track, db):
            host.edit("track.gain", {"trackId": track, "db": db})

        def mute(track, enabled):
            host.edit("track.mute", {"trackId": track, "enabled": enabled})

        def render_track(method, track, **params):
            response = host.edit(method, {"trackId": track, **params})
            return wait_for_job(host.client, response["jobId"])

        def finished(job_id):
            status = host.read("jobs.get", {"jobId": job_id})
            return None if status["running"] else status["result"]

        def reject(method, payload, reason):
            before = host.read()
            result = host.client.request(method, payload, expected_revision=before["revision"])
            check(not result["ok"] and reason in result["error"], f"{method} rejects {reason}")
            after = host.read()
            check(all(stable(before[k]) == stable(after[k]) for k in ("revision", "tracks", "undo", "redo")),
                  "rejected edit preserves tracks, revision and history")

        source, key = add("Bass 低音"), add("Key")
        group, pre, post = add("Band", "group"), add("Pre", "return"), add("Post", "return")
        source_clips = []
        for track, freq, beat in ((source, 220, 1), (key, 330, 3)):
            path = host.workspace / f"{freq}.wav"
            sine(path, freq)
            source_clips.append(host.edit("audio.import", {"trackId": track, "path": str(path), "startBeat": beat})["clipId"])
        clip = source_clips[0]
        host.edit("clip.audio_set", {"clipId": clip, "gainDb": -2, "fadeInMs": 20})
        host.edit("routing.output_set", {"trackIds": [source], "outputId": group})
        send = host.edit("routing.send_set", {"trackId": source, "returnId": pre, "db": -15, "preFader": True})["sendId"]
        host.edit("routing.send_set", {"trackId": source, "returnId": post, "db": -19})
        gain(source, -3)
        gain(group, -2)
        gain(key, 12)
        gain("master", -3)
        mute(key, True)
        for lane, values in (("pan", [0.3, 0.6]), (f"send:{send}", [0.65, 0.72])):
            host.edit("automation.set", {"trackId": source, "param": lane,
                "points": [{"beat": beat, "value": value} for beat, value in zip((0, 6), values)]})
        effect = insert(source, "compressor")
        for name, value in (("Threshold", 0.035), ("Ratio", 0), ("Attack", 0.01)):
            param(effect, name, value)
        host.edit("routing.sidechain_set", {"instanceId": effect, "sourceTrackId": key})
        reverse = insert(key, "compressor")
        before = host.track(source)
        baseline = host.render(8)[1]
        early, late = [amplitude(baseline[1][0], baseline[0], 220, offset, 0.2) for offset in (0.8, 1.8)]
        check(early > 0.05 and late < early * 0.65, "baseline includes the muted external detector, sends and group")
        reject("track.freeze", {"trackId": group}, "Choose an audio track")
        reject("track.freeze", {"trackId": source, "mode": "instrument"}, "requires an instrument")

        before_queue = host.read()
        request = str(uuid.uuid4())
        reply = host.client.request("track.freeze", {"trackId": source}, expected_revision=before_queue["revision"], request_id=request)
        check(reply["ok"] and reply["revision"] == before_queue["revision"], "queueing freeze leaves the edit revision alone")
        check(host.client.request("track.freeze", {"trackId": source}, expected_revision=before_queue["revision"], request_id=request) == reply,
              "retried freeze reuses the same job")
        frozen = wait_for_job(host.client, reply["result"]["jobId"])
        state = host.track(source)
        check(state["frozen"]["sourceClips"] == 1 and state["frozen"]["sourcePlugins"] == ["Compressor"]
              and not state["plugins"] and state["clips"][0]["type"] == "audio", "freeze replaces clip playback and removes the committed device from the active chain")
        check(state["clips"][0]["startBeat"] == 1 and frozen["frames"] == 96000 and frozen["sampleRate"] == 48000,
              "freeze writes an aligned 32-bit float WAV from the first clip start")
        check(all(stable(state[k]) == stable(before[k]) for k in ("gainDb", "pan", "sends", "automation", "outputId")),
              "frozen channel keeps its mixer controls and automation")
        measured = delta(baseline, host.render(8)[1])
        measurements["mix_max_delta"] = measured
        check(measured < 2e-6, f"freezing keeps the sidechain, pan automation, sends, group and master sound (max delta {measured:.8f})")
        gain(source, -9)
        check(rms(host.render(8)[1][1][0]) < rms(baseline[1][0]) * 0.9, "the frozen channel responds to a live fader")
        host.edit("edit.undo")
        reject("clip.delete", {"clipIds": [frozen["clipId"]]}, "Unfreeze the track")
        reject("tempo.set", {"bpm": 100}, "Unfreeze tracks")
        reject("routing.sidechain_set", {"instanceId": reverse, "sourceTrackId": source}, "feedback loop")
        host.edit("edit.undo")
        check(stable(host.track(source)) == stable(before), "one undo restores the source clip, sidechain and plug-in IDs")
        host.edit("edit.redo")
        check(host.track(source)["clips"][0]["id"] == frozen["clipId"], "redo reuses the same cache and clip ID")

        duplicate = host.edit("track.duplicate", {"trackId": source})["trackId"]
        host.edit("track.unfreeze", {"trackId": duplicate})
        independent = host.track(duplicate)
        check(independent["clips"][0]["id"] != clip and independent["plugins"][0]["id"] != effect
              and host.track(source)["frozen"], "duplicating a frozen track gives it independently thawable sources")
        host.edit("track.delete", {"trackId": duplicate})
        batch = wait_for_job(host.client, host.edit("render.stems", {
            "mode": "tracks", "startBeat": 0, "endBeat": 8, "trackIds": [source],
        })["jobId"])
        check(batch["frames"] == 192000 and batch["files"][0]["rms"] > 0.01, "the frozen audio participates in ordinary stem export")

        copy = host.workspace / "Saved Freeze Copy"
        host.edit("project.save_as", {"path": str(copy)})
        cached = Path(host.track(source)["clips"][0]["file"])
        check(cached.is_relative_to(copy) and cached.exists(), "Save As copies and relinks the frozen WAV")
        host.edit("track.delete", {"trackId": key})
        host.edit("track.unfreeze", {"trackId": source})
        after = host.track(source)
        check(after["plugins"][0]["sidechainSourceId"] is None, "deleting a detector while frozen also updates the archived insert")
        check(Path(after["clips"][0]["file"]).is_relative_to(copy), "Save As relinks the source audio restored after thaw")
        host.edit("edit.undo")
        host.edit("edit.undo")
        host.edit("track.unfreeze", {"trackId": source})
        check(host.track(source)["plugins"][0]["sidechainSourceId"] == key, "undoing source deletion restores the archived connection")
        check(delta(baseline, host.render(8)[1]) < 2e-6, "reopening the project copy and thawing reproduces the original mix")

        full = render_track("track.bounce", source)
        bounced = host.track(full["trackId"])
        check(host.track(source)["muted"] and bounced["kind"] == "audio" and not bounced["plugins"]
              and bounced["outputId"] == group and len(bounced["sends"]) == 2, "whole-track bounce preserves mix routing and mutes the source")
        check(len(bounced["automation"]) == 2 and bounced["sends"][0]["id"] != before["sends"][0]["id"],
              "bounce copies live mixer automation with independent send IDs")
        check(delta(baseline, host.render(8)[1]) < 2e-6, "bounced mix applies fader, panner, sends and master once")
        host.edit("clip.audio_set", {"clipId": full["clipId"], "gainDb": -6})
        host.edit("clip.split", {"clipId": full["clipId"], "beat": 3})
        check(len(host.track(full["trackId"])["clips"]) == 2, "bounced audio remains editable")
        host.edit("edit.undo")
        host.edit("edit.undo")
        host.edit("edit.undo")
        check(not host.track(source)["muted"] and all(t["id"] != full["trackId"] for t in host.read()["tracks"]),
              "one bounce undo restores the source mute and removes the added track")
        reject("track.bounce", {"trackId": source, "startBeat": 2, "endBeat": 3, "muteSource": True}, "Keep the source")
        partial = render_track("track.bounce", source, startBeat=2, endBeat=3)
        rate, complete = float_wav(full["path"])
        _, part = float_wav(partial["path"])
        check(not host.track(source)["muted"] and partial["frames"] == rate // 2 and partial["startSeconds"] == 1
              and len(part) == rate, "partial bounce keeps the source and starts at the requested beat")
        check(max(abs(x - y) for x, y in zip(part, complete[rate:2 * rate])) < 1e-7,
              "partial bounce uses preceding audio and detector history before trimming")
        host.edit("edit.undo")

        assets = copy / "Assets"
        original_files = set(assets.iterdir())
        original_tracks = len(host.read()["tracks"])
        pending = host.edit("track.bounce", {"trackId": source, "tailSeconds": 20})["jobId"]
        revision = host.read()["revision"]
        host.client.call("track.rename", {"trackId": source, "name": "Changed mid render"}, expected_revision=revision)
        stale = wait_until(lambda: finished(pending), "stale render did not finish", timeout=40)
        check(not stale["ok"] and "Project changed" in stale["error"] and set(assets.iterdir()) == original_files
              and len(host.read()["tracks"]) == original_tracks, "a concurrent edit prevents publication and cleans temporary media")
        pending = host.edit("track.bounce", {"trackId": source, "tailSeconds": 20})["jobId"]
        host.edit("jobs.cancel", {"jobId": pending})
        cancelled = wait_until(lambda: finished(pending), "cancelled render did not finish")
        check(cancelled["cancelled"] and set(assets.iterdir()) == original_files,
              "cancelling a render leaves no new track or audio")

    if args.instrument:
        with native_host(args.exe) as host:
            wait_for_job(host.client, host.edit("plugins.scan", {"path": str(args.instrument.resolve())})["jobId"])
            plugin = next(p for p in host.read("plugins.list") if p["name"] == "Serum")
            setup = host.edit("plugin.load", {"pluginId": plugin["id"], "newTrack": True})
            track, instance = setup["trackId"], setup["instanceId"]
            wait_until(lambda: host.track(track)["plugins"][0]["ready"], "Serum did not initialise")
            param(instance, "A RandPhase", 0)
            param(instance, "A Phase", 0.31)
            note = {"pitch": 57, "startBeat": 0, "lengthBeats": 3.9, "velocity": 95}
            clip = host.edit("midi.add", {"trackId": track, "startBeat": 2, "lengthBeats": 4,
                                        "midiChannel": 2, "notes": [note]})["clipId"]
            eq = insert(track, "eq")
            before = host.render(8)[1]
            frozen = render_track("track.freeze", track, mode="instrument", tailSeconds=1)
            check(frozen["frames"] == 144000 and [p["id"] for p in host.track(track)["plugins"]] == [eq],
                  "only Serum is committed and the requested release tail is available")
            measured = delta(before, host.render(8)[1])
            measurements["serum_mix_max_delta"] = measured
            check(rms(before[1][0]) > 0.01 and measured < 5e-5, "cached Serum audio matches the original performance")
            manifest = host.read()["projectPath"]
            host.edit("project.save")
            host.edit("project.open", {"path": manifest})
            cached = Path(host.track(track)["clips"][0]["file"])
            cached.rename(cached.with_suffix(".test-removed"))
            check(host.track(track)["frozen"]["missingAudio"], "a missing cache is reported without losing the archived instrument")
            host.edit("track.unfreeze", {"trackId": track})
            wait_until(lambda: host.track(track)["plugins"][0]["ready"], "restored Serum did not initialise")
            restored = host.track(track)
            check(restored["clips"][0]["id"] == clip and restored["clips"][0]["midiChannel"] == 2
                  and [p["id"] for p in restored["plugins"]] == [instance, eq],
                  "unfreeze restores MIDI channel and original plugin order from the saved project")
            check(abs(param(instance, "A Phase") - 0.31) < 1e-4 and delta(before, host.render(8)[1]) < 5e-5,
                  "Serum's parameters and audio survive a saved freeze and thaw")
            measurements["serum_version"] = plugin["version"]

    report = {"ok": True, "checksPassed": len(checks), "checks": checks, "measurements": measurements}
    (ROOT / ".runtime/track-render-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
