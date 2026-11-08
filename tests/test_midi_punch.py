"""Exercise marked MIDI punch capture, retained takes and actual playback."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import xml.etree.ElementTree as ET

from test_midi_cycle import at_pitch, event, note, pitches
from test_v3 import ROOT, native_host, stable, wait_until


PUNCH = {"enabled": True, "startBeat": 5.5, "endBeat": 7.5, "preRollBars": 1, "postRollBars": 1}
SCRIPT = [*note(57, -.92, -.73), *note(71, -.24, .17), *note(69, .28, .48, 103),
          event(.23, "cc", 64, 127), event(.53, "cc", 64, 0), *note(76, .65, 1.12), *note(81, .91, 1.2)]


def instrument(host):
    host.edit("tempo.set", {"bpm": 150})
    host.edit("timesig.set", {"numerator": 7, "denominator": 8})
    track = host.edit("track.add", {"kind": "instrument", "name": "Lead 乐器"})["trackId"]
    host.edit("track.arm", {"trackId": track, "enabled": True})
    for channel in (track, "master"):
        host.edit("track.gain", {"trackId": channel, "db": 0})
    return track


def clip_on(host, track, start, length, notes, **extras):
    notes = [{"pitch": pitch, "startBeat": pos, "lengthBeats": dur, "velocity": 95} for pitch, pos, dur in notes]
    return host.edit("midi.add", {"trackId": track, "name": "Lead", "startBeat": start,
        "lengthBeats": length, "notes": notes, **extras})["clipId"]


def span(clip):
    return round(clip["startBeat"], 7), round(clip["startBeat"] + clip["lengthBeats"], 7)


def portions(clip, start, end):
    origin = clip["startBeat"]
    out = []
    for n in clip["notes"]:
        a = max(start, origin + n["startBeat"])
        b = min(end, origin + n["startBeat"] + n["lengthBeats"])
        if b > a + 1e-6:
            out.append((n["pitch"], round(a, 6), round(b, 6), n["velocity"]))
    return sorted(out)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks, metrics = [], {}

    def check(condition, description, details=None):
        if not condition:
            raise AssertionError((description, details) if details is not None else description)
        checks.append(description)

    def reject(host, method, params, reason):
        before = host.read()
        response = host.client.request(method, params, expected_revision=before["revision"])
        after = host.read()
        check(not response["ok"] and reason in response["error"]
              and all(stable(before[k]) == stable(after[k]) for k in ("tracks", "punch", "undo", "redo", "revision")),
              f"{method} rejects {reason} atomically", response)

    with native_host(args.exe, inputs=True, midi_script=SCRIPT) as host:
        lead = instrument(host)
        cid = clip_on(host, lead, 3.5, 7, [(60, .55, .65), (62, 1.7, .6), (65, 2.5, .9),
            (63, 3.8, .8), (67, 4.7, .85)], midiChannel=2)
        host.edit("clip.resize", {"clipId": cid, "startBeat": 3.75, "lengthBeats": 6.75})
        params = {"clipId": cid}
        read_clip = lambda: next(c for c in host.track(lead)["clips"] if c["id"] == cid)
        stack = lambda: host.read("midi_takes.get", params)
        original = read_clip()
        original_audio = host.render(11)[1]
        audio = host.edit("track.add", {"kind": "audio", "name": "Mic"})["trackId"]
        silent = next(entry["id"] for entry in host.read()["inputs"] if entry["name"] == "Test silence")
        host.edit("track.input", {"trackId": audio, "inputId": silent})
        host.edit("track.arm", {"trackId": audio, "enabled": True})
        reject(host, "transport.punch", {"midiMode": "wrong"}, "MIDI punch mode")
        host.edit("transport.punch", PUNCH)
        host.edit("transport.record")
        s = host.read()
        check(s["recording"] and s["punch"]["phase"] == "pre_roll" and 1.98 <= s["positionBeats"] < 2.5,
              "A 7/8 pre-roll leads into the armed MIDI and audio punch", s["positionBeats"])
        host.edit("transport.stop")
        check(stable(read_clip()) == stable(original) and not host.track(audio)["clips"], "Aborting in pre-roll keeps both tracks intact")
        wait_until(lambda: host.metrics().get("midiOrigin", -1) < 0, "Test input did not reset")

        host.edit("transport.record")
        revision = host.read()["revision"]
        reject(host, "transport.punch", {"midiMode": "layer"}, "Stop recording")
        wait_until(lambda: host.read()["punch"]["phase"] == "capturing", "MIDI punch did not reach the in marker")
        check(stable(read_clip()) == stable(original), "Recording keeps the prior comp available until punch-out")
        wait_until(lambda: not host.read()["recording"], "Marked MIDI and audio punch did not commit")
        after = host.read()
        check(after["playing"] and after["punch"]["phase"] == "post_roll" and after["revision"] == revision + 1,
              "Both inputs commit at punch-out and the transport continues through post-roll")
        wait_until(lambda: not host.read()["playing"], "Post-roll did not stop")
        check(abs(host.read()["positionBeats"] - 11) < .04, "Automatic stop lands on the next 7/8 bar offset within an audio buffer")

        comp = read_clip()
        data = stack()
        check(span(comp) == span(original) and comp["offsetBeats"] == original["offsetBeats"] and comp["midiChannel"] == 2,
              "The trimmed original clip keeps its ID, source offset, length and MIDI channel")
        check([(t["kind"], round(t["startBeat"], 6), round(t["endBeat"], 6)) for t in data["takes"]]
              == [("original", 3.75, 10.5), ("punch", 5.5, 7.5)], "Original and punch takes show their own available ranges", data)
        check([(round(x["startBeat"], 6), round(x["endBeat"], 6), x["takeId"]) for x in data["sections"]]
              == [(3.75, 5.5, 1), (5.5, 7.5, 2), (7.5, 10.5, 1)], "Only the marked phrase switches to the punch take")
        new = {n["pitch"]: n for n in data["takes"][1]["notes"]}
        check(set(new) == {69, 71, 76}, "Pre-roll and post-range notes are excluded", new)
        check(abs(comp["startBeat"] + new[71]["startBeat"] - 5.5) < 1e-7
              and abs(comp["startBeat"] + new[76]["startBeat"] + new[76]["lengthBeats"] - 7.5) < 1e-7,
              "Notes held across either boundary are clipped to the marked range")
        check(portions(comp, 0, 5.5) == portions(original, 0, 5.5)
              and portions(comp, 7.5, 11) == portions(original, 7.5, 11), "Original note portions before and after punch are preserved")
        check(span(host.track(audio)["clips"][0]) == (5.5, 7.5), "Audio capture shares the exact MIDI boundaries")

        _, (rate, (samples, _)) = host.render(11)
        amplitudes = [at_pitch(samples, rate, pitch, at) for pitch, at in ((60, 1.69), (69, 2.52), (67, 3.39))]
        old_inside = at_pitch(samples, rate, 65, 2.52)
        check(min(amplitudes) > .04 and old_inside < amplitudes[1] * .35,
              "A WAV render plays the old opening, the newly performed phrase and the old ending", (amplitudes, old_inside))
        metrics["rendered_tone_amplitudes"] = amplitudes
        host.edit("edit.undo")
        check(stable(read_clip()) == stable(original) and not host.track(audio)["clips"], "One undo restores the pre-punch state of both tracks")
        host.edit("edit.redo")
        check(stable(stack()) == stable(data) and stable(read_clip()) == stable(comp), "Redo restores exactly the same source takes and selection")
        reject(host, "midi_takes.choose", {**params, "takeId": 2, "startBeat": 5.2, "endBeat": 6}, "startBeat")
        for take_id in (1, 2):
            before = host.read()
            host.edit("midi_takes.audition", {**params, "takeId": take_id})
            wait_until(lambda: host.metrics().get("peak", 0) > .01, "The selected MIDI take was silent")
            host.edit("midi_takes.audition_stop")
            check(host.read()["revision"] == before["revision"] and stable(stack()) == stable(data), f"Take {take_id} auditions without editing the comp")
        host.edit("midi_takes.choose", {**params, "takeId": 1})
        check(stable(read_clip()["notes"]) == stable(original["notes"]), "Choosing the original restores its complete performance")
        a0 = at_pitch(original_audio[1][0], original_audio[0], 65, 2.52)
        r0 = host.render(11)[1]
        check(abs(at_pitch(r0[1][0], r0[0], 65, 2.52) - a0) < .04, "The selected original sounds in the marked range again")
        host.edit("edit.undo")
        host.edit("track.arm", {"trackId": audio, "enabled": False})

        host.edit("transport.punch", {"postRollBars": 0})
        host.edit("transport.record")
        wait_until(lambda: host.read()["positionBeats"] >= 6.55, "Early stop did not reach the MIDI phrase")
        host.edit("transport.stop")
        early = stack()
        end = early["takes"][2]["endBeat"]
        check(len(early["takes"]) == 3 and early["takes"][2]["startBeat"] == 5.5 and 6.5 < end < 7.5,
              "An early stop appends a separate take covering the part already recorded", early)
        check(any(s["takeId"] == 2 and abs(s["startBeat"] - end) < 1e-7 and s["endBeat"] == 7.5 for s in early["sections"]),
              "The previous take remains chosen after an early stop")
        host.edit("edit.undo")
        check(stable(stack()) == stable(data), "Undo removes the appended pass without shifting earlier take IDs")
        host.edit("edit.redo")
        check(stable(stack()) == stable(early), "Redo restores the appended pass and its coverage")

        path = Path(host.edit("project.save")["path"])
        tree = ET.parse(path / "session.tracktionedit")
        saved = next(c for c in tree.iter("MIDICLIP") if c.attrib.get("id") == cid)
        lanes = saved.find("TAKES").findall("SEQUENCE")
        check(lanes[1].attrib["channelNumber"] == "2" and len(lanes[1].findall("CONTROL")) >= 2,
              "The stored source retains controllers and uses the original instrument channel")
        host.edit("project.open", {"path": str(path / "project.aimusic")})
        check(stable(stack()) == stable(early) and host.read()["punch"]["midiMode"] == "replace",
              "Save and reopen retain all alternative MIDI takes, coverage and punch mode")

        old_clip = read_clip()
        host.edit("transport.punch", {"midiMode": "layer"})
        host.edit("transport.record")
        wait_until(lambda: not host.read()["recording"], "Layer punch did not stop")
        layer, = [c for c in host.track(lead)["clips"] if c["id"] != cid]
        check(stable(read_clip()) == stable(old_clip) and span(layer) == (5.5, 7.5) and pitches(layer["notes"]) == {69, 71, 76},
              "Layer mode adds an independent editable clip and preserves the earlier comp")

    channels = [event(-.6, "off", 50), {**event(.05, "off", 51), "channel": 3},
                *[message | {"channel": 2} for message in SCRIPT]]
    with native_host(args.exe, inputs=True, midi_script=channels) as host:
        lead = instrument(host)
        left = clip_on(host, lead, 3.5, 2.5, [(60, .2, 1.0), (63, 1.4, .7)])
        right = clip_on(host, lead, 6, 4.5, [(64, 0, .7), (65, 1.8, .7)])
        original = stable(host.track(lead)["clips"])
        host.edit("transport.punch", {**PUNCH, "postRollBars": 0})
        host.edit("transport.record")
        wait_until(lambda: not host.read()["recording"], "Cross-clip punch did not stop")
        clips = host.track(lead)["clips"]
        check([span(c) for c in clips] == [(3.5, 5.5), (5.5, 7.5), (7.5, 10.5)] and clips[0]["id"] == left and clips[2]["id"] == right,
              "Punch across adjacent MIDI clips preserves both outside pieces", clips)
        check(pitches(clips[0]["notes"]) == {60, 63} and pitches(clips[2]["notes"]) == {65}, "Both trimmed sides retain their original visible notes")
        check(clips[1]["midiChannel"] == 2, "MIDI from inside the markers sets the capture channel instead of stray releases")
        host.edit("edit.undo")
        check(stable(host.track(lead)["clips"]) == original, "One undo restores both overlapping source clips")

    with native_host(args.exe, inputs=True, midi_script=[*note(50, -.6, -.4), *note(80, .95, 1.2)]) as host:
        lead = instrument(host)
        cid = clip_on(host, lead, 3.5, 7, [(64, 2, 2)])
        before = stable(host.track(lead)["clips"])
        host.edit("transport.punch", {**PUNCH, "postRollBars": 0})
        host.edit("transport.record")
        wait_until(lambda: not host.read()["recording"], "Empty MIDI punch did not stop")
        check(stable(host.track(lead)["clips"]) == before, "A pass with input only outside the markers leaves the previous performance")

    report = {"ok": True, "checks": checks, "measurements": metrics,
              "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest()}
    (ROOT / ".runtime/midi-punch-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
