"""Exercise arrangement alternatives through the native engine and real audio output."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

from test_harmony import chord
from test_midi_cycle import at_pitch, pitches, record_until, setup, TAKE_SCRIPT
from test_midi_punch import clip_on
from test_routing import amplitude
from test_takes import sine
from test_v3 import ROOT, native_host, stable, wait_until


def read(host, track, version=None):
    return host.read("track_versions.get", {"trackId": track, **({"versionId": version} if version else {})})


def targets(track_ids, version):
    return [{"trackId": track, "versionId": version} for track in track_ids]


def activate(host, track_ids, version):
    return host.edit("track_versions.activate", {"targets": targets(track_ids, version)})


def create(host, track_ids, name, source):
    return host.edit("track_versions.create", {"trackIds": track_ids, "name": name, "source": source})["versionId"]


def add_track(host, kind, name):
    track = host.edit("track.add", {"kind": kind, "name": name})["trackId"]
    host.edit("track.gain", {"trackId": track, "db": 0})
    return track


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks, measurements = [], {}

    def check(condition, description, details=None):
        if not condition:
            raise AssertionError((description, details) if details is not None else description)
        checks.append(description)

    def reject(host, method, params, reason, stale=False):
        before = host.read()
        response = host.client.request(method, params, expected_revision=before["revision"] - int(stale))
        after = host.read()
        check(not response["ok"] and reason in response["error"] and
              all(stable(before[k]) == stable(after[k]) for k in ("tracks", "revision", "undo", "redo")),
              f"{method} rejects {reason} atomically", response)

    with native_host(args.exe, inputs=True, midi_script=[]) as h:
        h.edit("tempo.set", {"bpm": 120})
        h.edit("track.gain", {"trackId": "master", "db": 0})
        lead = add_track(h, "instrument", "Lead 主旋律")
        audio = add_track(h, "audio", "Audio takes")
        warped = add_track(h, "audio", "Warped")
        group = [lead, audio, warped]
        midi_id = clip_on(h, lead, .5, 2, [(69, .1, .45)], midiChannel=2)
        h.edit("automation.set", {"trackId": lead, "param": "pan", "points": [{"beat": 0, "value": .5}, {"beat": 10, "value": .5}]})
        for hz in (220, 330):
            sine(h.workspace / f"{hz}.wav", hz)
        wav = h.edit("audio.import", {"trackId": audio, "path": str(h.workspace / "220.wav"), "startBeat": 2})["clipId"]
        wav = h.edit("takes.import", {"clipId": wav, "path": str(h.workspace / "330.wav"), "name": "Take 2"})["clipId"]
        h.edit("takes.choose", {"clipId": wav, "takeId": 2, "startBeat": 3.5, "endBeat": 5})
        wave_stack = stable(h.read("takes.get", {"clipId": wav}))
        warp_id = h.edit("audio.import", {"trackId": warped, "path": str(h.workspace / "220.wav"), "startBeat": 9})["clipId"]
        h.edit("warp.enable", {"clipId": warp_id, "sourceBpm": 120})
        h.edit("clip.resize", {"clipId": warp_id, "startBeat": 9.25, "lengthBeats": 3.5})
        warp_state = h.read("warp.get", {"clipId": warp_id})
        before = h.read()
        d = read(h, lead)
        check(d["activeVersionId"] == "original" and d["clips"][0]["clipId"] == midi_id and h.read()["revision"] == before["revision"],
              "Existing projects offer the original track contents without editing the file")
        v = create(h, group, "副歌 B", "copy")
        alt = [h.track(t)["clips"][0]["id"] for t in group]
        details = read(h, lead)
        row = next(item for item in details["versions"] if item["id"] == v)
        check([t["trackId"] for t in row["related"]] == group and all(t["sourceVersionId"] == "original" for t in row["related"])
              and all(read(h, t)["activeVersionId"] == v for t in group) and set(alt).isdisjoint({midi_id, wav, warp_id}),
              "A three-track copy shares a version set and allocates independent clip IDs", details)
        check(read(h, lead, "original")["clips"][0]["clipId"] == midi_id
              and h.track(lead)["plugins"] == next(t for t in before["tracks"] if t["id"] == lead)["plugins"],
              "Inactive placements are visible in the preview and keep the same instrument instance")
        reject(h, "clip.rename", {"clipId": midi_id, "name": "Wrong"}, "Clip not found")
        reject(h, "track_versions.activate", {"targets": targets(group[:1], "original") + targets(group[1:2], "missing")},
               "Track version not found")
        reject(h, "track_versions.activate", {"targets": targets(group, "original")}, "Project changed", stale=True)
        reject(h, "track_versions.create", {"trackIds": group, "name": "副歌 b", "source": "empty"}, "already has this name")

        h.edit("midi.set_notes", {"clipId": alt[0], "notes": [{"pitch": 76, "startBeat": .1, "lengthBeats": .45, "velocity": 100}]})
        h.edit("clip.mute", {"clipId": alt[1], "enabled": True})
        h.edit("track.gain", {"trackId": lead, "db": -1})
        alternate = h.render(14)[1]
        activate(h, group, "original")
        original = h.render(14)[1]
        lead_b = at_pitch(alternate[1][0], alternate[0], 76, .33)
        lead_a = at_pitch(original[1][0], original[0], 69, .33)
        take_a = amplitude(original[1][0], original[0], 330, 2.02, .15)
        take_b = amplitude(alternate[1][0], alternate[0], 330, 2.02, .15)
        check(min(lead_a, lead_b, take_a) > .008 and take_b < .001 and
              at_pitch(original[1][0], original[0], 76, .33) < lead_b * .15,
              "Audio render changes MIDI pitch and plays only the selected audio alternative", (lead_a, lead_b, take_a, take_b))
        measurements.update(lead_a=lead_a, lead_b=lead_b, selected_take=take_a, muted_take=take_b)
        restored_ids = [h.track(t)["clips"][0]["id"] for t in group]
        restored_takes = stable(h.read("takes.get", {"clipId": wav}))
        shared_gain = h.track(lead)["gainDb"]
        check(restored_ids == [midi_id, wav, warp_id] and restored_takes == wave_stack and abs(shared_gain + 1) < .001,
              "Switching back restores clip IDs and take selections while the mix stays shared",
              (restored_ids, restored_takes, shared_gain))
        h.edit("edit.undo")
        check(all(read(h, t)["activeVersionId"] == v for t in group), "One undo switches the whole group back")
        h.edit("edit.redo")
        check(all(read(h, t)["activeVersionId"] == "original" for t in group), "One redo restores the original combination")

        h.edit("transport.loop", {"enabled": True, "startBeat": 3.8, "endBeat": 4.8})
        h.edit("transport.seek", {"beat": 4})
        h.edit("transport.play")
        loud = wait_until(lambda: h.metrics().get("peak", 0) > .03, "Original audio was not heard during live comparison")
        activate(h, group, v)
        frame = h.metrics()["frames"]
        wait_until(lambda: (m := h.metrics())["frames"] > frame + 14400 and m["peak"] < .001,
                   "The old audio kept playing after switching the track versions")
        check(loud and h.read()["playing"], "Live group switching changes the real audio while the transport keeps running")
        h.edit("transport.stop")
        h.edit("transport.loop", {"enabled": False})

        copied = h.edit("track_versions.copy_clips", {"trackId": lead, "versionId": "original", "clipIds": [midi_id]})["clipIds"]
        check(len(copied) == 1 and copied[0] != midi_id and
              {next(iter(pitches(c["notes"]))) for c in h.track(lead)["clips"]} == {69, 76},
              "Selected material from the inactive alternative is copied into the current arrangement")
        h.edit("edit.undo")
        h.edit("tempo.replace", {"points": [{"beat": 0, "bpm": 90, "transition": "linear"}, {"beat": 12, "bpm": 156}]})
        edited_warp = h.track(warped)["clips"][0]
        expected = read(h, warped, "original")["clips"][0]
        check(abs(expected["startBeat"] - 9.25) < 1e-6 and abs(expected["endBeat"] - 12.75) < 1e-6,
              "The inactive Warp clip previews its original beats after a tempo-map edit", expected)
        activate(h, group, "original")
        restored = h.track(warped)["clips"][0]
        check(all(abs(restored[key] - edited_warp[key]) < 1e-6 for key in ("startSeconds", "lengthSeconds", "offsetBeats"))
              and h.read("warp.get", {"clipId": warp_id})["anchors"] == warp_state["anchors"],
              "Restored Warp retains its source offset, anchors and current time mapping", restored)

        copy_dir = h.workspace / "Version copy"
        h.edit("project.save_as", {"path": str(copy_dir)})
        def takes_in_copy(clip):
            takes = h.read("takes.get", {"clipId": clip})["takes"]
            return [(t["name"], Path(t["file"]).name) for t in takes] == [
                (t["name"], Path(t["file"]).name) for t in wave_stack["takes"]
            ] and all(not t["missing"] and Path(t["file"]).is_relative_to(copy_dir) for t in takes)

        check(read(h, lead)["activeVersionId"] == "original" and len(read(h, lead)["versions"]) == 2
              and takes_in_copy(wav) and Path(h.track(warped)["clips"][0]["file"]).is_relative_to(copy_dir),
              "Project copy includes its version library and uses the copied media")
        activate(h, group, v)
        check(h.track(audio)["clips"][0]["muted"] and takes_in_copy(alt[1]),
              "Previously inactive audio and its take media also reopen inside the copied project")
        duplicate = h.edit("track.duplicate", {"trackId": lead})["trackId"]
        dupe = read(h, duplicate)
        check(dupe["activeVersionId"] == v and not next(r for r in dupe["versions"] if r["id"] == v)["related"]
              and dupe["clips"][0]["clipId"] != alt[0], "Duplicating a track copies its alternatives without joining the group")
        activate(h, [duplicate], "original")
        check(h.track(duplicate)["clips"][0]["id"] != midi_id, "Duplicated inactive clips also receive fresh native IDs")
        h.edit("track_versions.rename", {"targets": targets([lead], v), "name": "第二版"})
        h.edit("track_versions.delete", {"targets": targets([lead], v)})
        check(read(h, lead)["activeVersionId"] == "original" and len(read(h, lead)["versions"]) == 1,
              "Deleting the active version restores a remaining version")
        h.edit("edit.undo")
        check(read(h, lead)["activeVersionId"] == v and h.track(lead)["trackVersions"]["name"] == "第二版",
              "Undo of deletion restores the removed arrangement and its name")
        reject(h, "track_versions.delete", {"targets": targets([add_track(h, "audio", "One version")], "original")},
               "Keep at least one")

    with native_host(args.exe) as h:
        harmony = add_track(h, "instrument", "Harmony")
        drums = add_track(h, "instrument", "Drums")
        h.edit("harmony.replace", {"chords": [chord(0, 4, 0, "major")]})
        h.edit("harmony.generate", {"trackId": harmony, "startBeat": 0, "endBeat": 4})
        pattern = h.edit("drum.pattern_save", {"name": "Beat", "stepCount": 8, "stepBeats": .25,
            "lanes": [{"note": 36, "steps": [{"index": 0}]}]})["id"]
        h.edit("drum.pattern_place", {"trackId": drums, "patternId": pattern, "startBeat": 0})
        first = pitches(h.track(harmony)["clips"][0]["notes"])
        v = create(h, [harmony, drums], "Blank", "empty")
        check(not h.track(harmony)["clips"] and not h.track(drums)["clips"], "An empty version starts with no timeline clips")
        reject(h, "drum.pattern_remove", {"patternId": pattern}, "Detach or remove")
        h.edit("harmony.replace", {"chords": [chord(0, 4, 2, "minor")]})
        h.edit("drum.pattern_save", {"patternId": pattern, "lanes": [{"note": 38, "steps": [{"index": 0}]}]})
        activate(h, [harmony, drums], "original")
        check(pitches(h.track(harmony)["clips"][0]["notes"]) != first and
              pitches(h.track(drums)["clips"][0]["notes"]) == {38},
              "A reactivated linked clip follows the current shared harmony and drum pattern")

    with native_host(args.exe, inputs=True, midi_script=TAKE_SCRIPT) as h:
        track = setup(h, "takes")
        record_until(h, 3.36)
        h.edit("transport.stop")
        clip, = h.track(track)["clips"]
        stack = stable(h.read("midi_takes.get", {"clipId": clip["id"]}))
        create(h, [track], "Alternate takes", "empty")
        activate(h, [track], "original")
        check(stable(h.read("midi_takes.get", {"clipId": clip["id"]})) == stack, "MIDI cycle takes and comp choices survive a version switch")

    report = {"ok": True, "checks": checks, "measurements": measurements,
              "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest()}
    (ROOT / ".runtime/track-versions-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"Track versions: {len(checks)} checks passed")


if __name__ == "__main__":
    main()
