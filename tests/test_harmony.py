"""Verify the chord and key lanes, linked MIDI, and real VST3 playback."""
from __future__ import annotations

import argparse
import json
from pathlib import Path

from integration import wait_for_job
from test_routing import amplitude
from test_v3 import ROOT, native_host, pcm, rms, stable, wait_until


def chord(start, end, root, quality, **fields):
    return {"startBeat": start, "endBeat": end, "root": root, "quality": quality, **fields}


def chart(host):
    return host.read()["harmony"]


def inputs(items):
    return [{k: v for k, v in c.items() if k not in {"symbol", "pitchClasses"}} for c in items]


def notes(host, track, clip_id):
    return next(c for c in host.track(track)["clips"] if c["id"] == clip_id)["notes"]


def pitches(notes):
    return [n["pitch"] for n in notes]


def plan(host, start, end, **fields):
    return host.read("harmony.preview", {"startBeat": start, "endBeat": end, **fields})["notes"]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--instrument", type=Path)
    parser.add_argument("--effect", type=Path)
    args = parser.parse_args()
    checks, metrics = [], {}

    def check(ok, label, detail=None):
        if not ok:
            raise AssertionError((label, detail))
        checks.append(label)

    def reject(host, method, params, reason, *, stale=False):
        before = host.read()
        response = host.client.request(method, params, expected_revision=before["revision"] - int(stale))
        check(not response["ok"] and reason in response["error"], f"{method} rejects {reason}", response)
        after = host.read()
        check(all(stable(before[k]) == stable(after[k]) for k in ("harmony", "tracks", "revision", "undo", "redo")),
              "rejection keeps music, revision and history")

    with native_host(args.exe) as h:
        empty = h.read()
        catalog = h.read("harmony.get")
        check(empty["harmony"] == {"chords": [], "keys": []} and len(catalog["qualities"]) == 19
              and len(catalog["scales"]) == 12 and h.read()["revision"] == empty["revision"],
              "empty legacy-compatible map and read-only catalog")
        a = h.edit("track.add", {"kind": "instrument", "name": "Arp"})["trackId"]
        b = h.edit("track.add", {"kind": "instrument", "name": "Independent notes"})["trackId"]
        harmony = h.edit("harmony.replace", {"chords": [
            chord(0, 2, 0, "major7", bass=4, inversion=1), chord(2, 4, 7, "dominant7"),
            chord(5, 8, 2, "minor7", bass=9)], "keys": [
            {"beat": 0, "root": 0, "scale": "major"}, {"beat": 4, "root": 9, "scale": "dorian"},
            {"beat": 8, "scale": "off"}]})
        check([c["symbol"] for c in harmony["chords"]] == ["Cmaj7/E", "G7", "Dm7/A"]
              and harmony["keys"][0]["pitchClasses"] == [0, 2, 4, 5, 7, 9, 11]
              and harmony["keys"][-1]["pitchClasses"] == [], "slash chords, inversions and tonal changes are canonical")
        reject(h, "harmony.replace", {"chords": [chord(0, 2, 0, "major"), chord(1, 3, 5, "major")]}, "overlap")
        reject(h, "harmony.replace", {"keys": [{"beat": 0, "root": 0, "scale": "major"}]}, "Project changed", stale=True)
        reject(h, "harmony.replace", {"keys": [{"beat": 0, "root": 0, "scale": "major"}, {"beat": 0, "root": 2, "scale": "minor"}]},
               "one MIDI tick")
        voicing = plan(h, 0, 2)
        check(pitches(voicing) == [64, 67, 71, 72] and all(n["lengthBeats"] == 2 for n in voicing), "exact Cmaj7/E sustained voicing")
        low = plan(h, 0, 8, style="bass", stepBeats=1, gate=1)
        check(pitches(low) == [40, 40, 43, 43, 45, 45, 45] and [n["startBeat"] for n in low] == [0, 1, 2, 3, 5, 6, 7],
              "bass honors the lowest pitch class and leaves gaps silent", low)
        settings = {"style": "arp", "stepBeats": 0.5, "gate": 0.8}
        arp = plan(h, 0.62, 2, **settings)
        check(pitches(arp) == [67, 71, 72] and abs(arp[0]["lengthBeats"] - 0.28) < 1e-7
              and arp[0]["startBeat"] == 0, "a partial arpeggio keeps the chord's original rhythmic phase")
        expected = plan(h, 0, 8, **settings)
        linked = h.edit("harmony.generate", {"trackId": a, "startBeat": 0, "endBeat": 8, "midiChannel": 3, **settings})["clipId"]
        static = h.edit("harmony.generate", {"trackId": b, "startBeat": 0, "endBeat": 8, "linked": False})["clipId"]
        original_notes = notes(h, a, linked)
        static_notes = notes(h, b, static)
        check(stable(original_notes) == stable(expected) and h.track(a)["clips"][0]["midiChannel"] == 3,
              "preview and generated MIDI match and use the requested channel")
        reject(h, "harmony.generate", {"trackId": a, "startBeat": 1, "endBeat": 3}, "overlap")
        reject(h, "midi.set_notes", {"clipId": linked, "notes": []}, "Detach")
        scene = h.edit("scene.save", {"name": "Chords to scenes"})["sceneId"]
        cell = h.edit("scene.cell_set", {"sceneId": scene, "trackId": a, "clipId": linked})["clipId"]
        scene_clip = h.read()["scenes"][0]["cells"][0]["clip"]
        check(scene_clip["id"] == cell and "harmonyPart" not in scene_clip and stable(scene_clip["notes"]) == stable(original_notes),
              "a scene copy keeps the notes as standalone MIDI")

        changed = inputs(harmony["chords"])
        changed[0].update(root=2, quality="minor7", inversion=0, bass=None)
        h.edit("harmony.replace", {"chords": changed})
        updated = notes(h, a, linked)
        check(pitches(updated[:4]) == [62, 65, 69, 72] and [n["startBeat"] for n in updated] == [n["startBeat"] for n in original_notes],
              "map changes revoice linked clips while keeping their rhythm")
        check(notes(h, b, static) == static_notes and h.read()["scenes"][0]["cells"][0]["clip"]["notes"] == scene_clip["notes"],
              "standalone timeline and scene copies keep their own notes")
        h.edit("edit.undo")
        check(notes(h, a, linked) == original_notes and chart(h) == harmony, "single undo restores chord map and MIDI")
        h.edit("edit.redo")
        check(notes(h, a, linked) == updated and chart(h)["chords"][0]["symbol"] == "Dm7", "redo restores chord map and MIDI")
        project = h.read()["projectPath"]
        h.edit("project.save")
        h.edit("project.open", {"path": project})
        check(notes(h, a, linked) == updated and h.track(a)["clips"][0]["harmonyPart"]["style"] == "arp",
              "save/reopen persists the link and generated notes")
        h.edit("clip.resize", {"clipId": linked, "startBeat": 0.62, "lengthBeats": 5})
        check(stable(notes(h, a, linked)) == stable(plan(h, 0.62, 5.62, **settings)), "trimming a link replans using its new window")
        right = h.edit("clip.split", {"clipId": linked, "beat": 2.27})["clipIds"][1]
        check(stable(notes(h, a, right)) == stable(plan(h, 2.27, 5.62, **settings)), "split linked MIDI keeps phase in both windows")
        h.edit("clip.move", {"clipId": right, "startBeat": 5})
        check(stable(notes(h, a, right)) == stable(plan(h, 5, 8.35, **settings)), "moving a link follows harmony at the destination")
        h.edit("harmony.part_set", {"clipId": right, "style": "bass", "stepBeats": 1, "gate": 1})
        check(pitches(notes(h, a, right)) == [45, 45, 45], "changing the linked style regenerates the requested bass line")
        bass = notes(h, a, right)
        h.edit("harmony.detach", {"clipId": right})
        check(notes(h, a, right) == bass, "detaching retains the current notes")
        h.edit("midi.set_notes", {"clipId": right, "notes": []})
        check(notes(h, a, right) == [], "detached MIDI can be edited normally")
        h.edit("clip.resize", {"clipId": static, "startBeat": 1, "lengthBeats": 7})
        stamp = {"clipId": static, "startBeat": 3.5, "lengthBeats": 0.25, "pitch": 60, "quality": "sus4"}
        before = notes(h, b, static)
        result = h.edit("harmony.stamp", stamp)
        after = notes(h, b, static)
        check(result["noteCount"] == 3 and all(note in after for note in before)
              and pitches([n for n in after if n["startBeat"] == 3.5]) == [60, 65, 67],
              "explicit stamp preserves existing source trim and MIDI")
        check(h.edit("harmony.stamp", stamp)["noteCount"] == 0, "restamping avoids exact duplicate notes")

    with native_host(args.exe) as h:
        track = h.edit("track.add", {"kind": "instrument", "name": "Phase"})["trackId"]
        h.edit("harmony.replace", {"chords": [chord(0, 4.4, 0, "major"), chord(4.4, 6, 5, "major")], "keys": [
            {"beat": 0, "root": 0, "scale": "major"}, {"beat": 2, "root": 2, "scale": "minor"}, {"beat": 6, "scale": "off"}]})
        marker = h.edit("marker.set", {"name": "Mid chord", "startBeat": 1.25, "endBeat": 3.75})
        settings = {"style": "arp", "stepBeats": 0.5, "gate": 0.8}
        cid = h.edit("harmony.generate", {"trackId": track, "startBeat": 0, "endBeat": 6, **settings})["clipId"]
        h.edit("timesig.set", {"beat": 4, "numerator": 7, "denominator": 8})
        h.edit("tempo.replace", {"points": [{"beat": 0, "bpm": 112, "transition": "linear"},
                                           {"beat": 4, "bpm": 153, "transition": "step"}]})
        check(stable(notes(h, track, cid)) == stable(plan(h, 0, 6, **settings)), "tempo ramp and 7/8 keep linked note beats")
        source_phase = stable(plan(h, 1.25, 3.75, **settings))
        original = chart(h)
        h.edit("section.apply", {"markerId": marker["id"], "operation": "copy", "beforeBeat": 6})
        copied = chart(h)
        check(stable(plan(h, 6, 8.5, **settings)) == source_phase and
              any(abs(k["beat"] - 6.75) < 1e-6 and k["scale"] == "minor" for k in copied["keys"]),
              "section copy carries the chord phase and inherited keys", copied)
        h.edit("edit.undo")
        check(chart(h) == original, "undo restores the whole original harmony map")
        order = h.edit("chain.save", {"name": "Two middle sections", "steps": [{"markerId": marker["id"], "repeats": 2}]})
        dest = h.workspace / "Editable harmony order"
        flattened = h.edit("chain.flatten", {"chainId": order["id"], "path": str(dest)})
        check(chart(h) == original, "saving an alternate order preserves the source chart")
        h.edit("project.open", {"path": flattened["path"]})
        check(stable(plan(h, 0, 2.5, **settings)) == source_phase and stable(plan(h, 2.5, 5, **settings)) == source_phase,
              "each playback order occurrence retains its arpeggio phase")
        check(len(chart(h)["chords"]) == 2 and all(c["harmonyPart"]["style"] == "arp" for c in h.track(track)["clips"]),
              "flattened project retains independent harmony and linked MIDI")

    with native_host(args.exe, inputs=True) as h:
        track = h.edit("track.add", {"kind": "instrument", "name": "Audition", "instrument": not args.instrument})["trackId"]
        for path, prefix in ((args.instrument, "serum"), (args.effect, "pro-q")):
            if path:
                report = wait_for_job(h.client, h.edit("plugins.scan", {"path": str(path)})["jobId"])
                check(bool(report["plugins"]), f"scanned {path.name}")
                info = next(p for p in h.read("plugins.list") if p["name"].lower().startswith(prefix))
                h.edit("plugin.load", {"trackId": track, "pluginId": info["id"]})
        wait_until(lambda: h.track(track)["plugins"] and all(p["ready"] for p in h.track(track)["plugins"]), "instrument did not start")
        h.edit("track.gain", {"trackId": track, "db": 0})
        revision = h.read()["revision"]
        cue = h.edit("harmony.audition", {"trackId": track, "root": 0, "quality": "major7", "inversion": 1, "bass": 4})
        heard = wait_until(lambda: h.metrics().get("pulses"), "audition did not reach the audio device")
        check(cue["pitches"] == [64, 67, 71, 72] and heard[-1]["peak"] > .01 and h.read()["revision"] == revision,
              "audition sounds through the instrument and preserves the project revision", heard)
        # Chord assistant: explicit voice-led pitches, and stop.
        voiced = h.edit("harmony.audition", {"trackId": track, "pitches": [48, 64, 67, 71]})
        check(voiced["pitches"] == [48, 64, 67, 71] and h.read()["revision"] == revision, "audition plays explicit pitches", voiced)
        stopped = h.edit("harmony.audition", {"trackId": track, "stop": True})
        check(stopped["pitches"] == [] and h.read()["revision"] == revision, "audition stop silences guide notes", stopped)
        reject(h, "harmony.audition", {"trackId": track, "pitches": []}, "pitches must be an array of 1 to 12 MIDI notes")
        reject(h, "harmony.audition", {"trackId": track, "pitches": [60, 128]}, "pitches must be MIDI note numbers 0 to 127")
        reject(h, "harmony.audition", {"trackId": track, "pitches": [60.5]}, "pitches must be MIDI note numbers 0 to 127")
        made = h.edit("harmony.replace", {"chords": [chord(0, 2, 0, "major"), chord(2, 4, 5, "major")]})
        part = h.edit("harmony.generate", {"trackId": track, "startBeat": 0, "endBeat": 4, "style": "bass", "octave": 4,
                                           "stepBeats": 2, "gate": 1})["clipId"]
        render = lambda: wait_for_job(h.client, h.edit("render.start", {"startBeat": 0, "endBeat": 4})["jobId"])
        rate, (left, _) = pcm(render()["path"])
        c_level, f_level = amplitude(left, rate, 261.6256, .2, .55), amplitude(left, rate, 349.2282, 1.2, .55)
        metrics["first_c4_amplitude"] = c_level
        metrics["second_f4_amplitude"] = f_level
        check(min(c_level, f_level) > .005 and rms(left) > .01, "generated bass notes render at C4 and F4 through the device chain", (c_level, f_level))
        replacement = inputs(made["chords"])
        replacement[0]["root"] = 2
        h.edit("harmony.replace", {"chords": replacement})
        _, (changed, _) = pcm(render()["path"])
        d_level = amplitude(changed, rate, 293.6648, .2, .55)
        metrics["changed_d4_amplitude"] = d_level
        check(pitches(notes(h, track, part)) == [62, 65] and d_level > .005
              and amplitude(changed, rate, 261.6256, .2, .55) < d_level * .2,
              "linked chord change revoices the rendered audio from C4 to D4", d_level)

    print(json.dumps({"ok": True, "checks": checks, "metrics": metrics}, ensure_ascii=False))


if __name__ == "__main__":
    main()
