"""Verify grouped and send/return audio at the native WAV output."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import struct
import wave

from test_v3 import ROOT, native_host, stable


def sine(path, frequency):
    values = (round(3500 * math.sin(2 * math.pi * frequency * i / 48000)) for i in range(96000))
    with wave.open(str(path), "wb") as output:
        output.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
        output.writeframes(b"".join(struct.pack("<hh", value, value) for value in values))


def amplitude(samples, rate, frequency, offset=0.5, duration=0.5):
    first, size = round(offset * rate), round(duration * rate)
    signal = samples[first:first + size]
    step = 2 * math.pi * frequency / rate
    real = sum(sample * math.cos(step * i) for i, sample in enumerate(signal))
    imag = sum(sample * math.sin(step * i) for i, sample in enumerate(signal))
    return math.hypot(real, imag) * 2 / size


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    options = parser.parse_args()
    checks, measurements = [], {}

    def check(condition, message):
        if not condition:
            raise AssertionError(message)
        checks.append(message)

    def close(actual, expected, label, tolerance=0.004):
        measurements[label] = actual
        check(abs(actual - expected) < tolerance, f"{label} (measured {actual:.5f}, expected {expected:.5f})")

    with native_host(options.exe) as host:
        def add(name, kind):
            return host.edit("track.add", {"name": name, "kind": kind})["trackId"]

        def route(ids, target):
            host.edit("routing.output_set", {"trackIds": ids, "outputId": target})

        def gain(track, db):
            host.edit("track.gain", {"trackId": track, "db": db})

        def toggle(method, track, enabled):
            host.edit(method, {"trackId": track, "enabled": enabled})

        def render_tones():
            _, (rate, channels) = host.render(4)
            return tuple(amplitude(channels[0], rate, freq) for freq in (220, 330))

        def send(track, target, **changes):
            return host.edit("routing.send_set", {"trackId": track, "returnId": target, **changes})["sendId"]

        def reject(method, payload, text):
            before = host.read()
            result = host.client.request(method, payload, expected_revision=before["revision"])
            after = host.read()
            if result["ok"] or text not in result["error"]:
                raise AssertionError(f"{method} expected {text!r}, got {result}")
            check(before["revision"] == after["revision"] and stable(before["tracks"]) == stable(after["tracks"]),
                  f"{method} rejects {text} without partial track changes")
            check(before["undo"] == after["undo"] and before["redo"] == after["redo"],
                  f"{method} rejection keeps history ({before['undo']!r}, {before['redo']!r})")

        a, b = add("Tone A", "audio"), add("Tone B", "audio")
        for track, frequency in ((a, 220), (b, 330)):
            path = host.workspace / f"{frequency}.wav"
            sine(path, frequency)
            host.edit("audio.import", {"trackId": track, "path": str(path), "startBeat": 0})
            gain(track, 0)
        original_a, original_b = render_tones()
        check(min(original_a, original_b) > 0.05, "two source tones are present")

        group, parent = add("Drums", "group"), add("Band", "group")
        route([a, b], group)
        check(all(host.track(t)["outputId"] == group for t in (a, b)), "one edit routes several tracks to the group")
        host.edit("edit.undo")
        check(all(host.track(t)["outputId"] == "master" for t in (a, b)), "undo restores all previous outputs")
        host.edit("edit.redo")
        gain(group, -6)
        grouped_a, grouped_b = render_tones()
        attenuated = 10 ** (-6 / 20)
        close(grouped_a / original_a, attenuated, "group fader changes source A by -6 dB")
        close(grouped_b / original_b, attenuated, "group fader changes source B by -6 dB")

        route([group], parent)
        reject("routing.output_set", {"trackIds": [a, parent], "outputId": group}, "feedback loop")
        reject("routing.output_set", {"trackIds": [a, "missing"], "outputId": "master"}, "Track not found")
        host.edit("track.move", {"trackId": parent, "index": 0})
        host.edit("project.save")
        host.edit("edit.undo")
        check(host.track(group)["outputId"] == parent and host.track(a)["outputId"] == group, "reorder undo preserves route identity")
        host.edit("edit.redo")
        check(host.track(group)["outputId"] == parent and host.track(a)["outputId"] == group, "reorder redo preserves route identity")
        host.edit("track.delete", {"trackId": group})
        check(all(host.track(t)["outputId"] == parent for t in (a, b)), "deleting a group connects its children to its output")
        host.edit("edit.undo")
        check(all(host.track(t)["outputId"] == group for t in (a, b)), "undo restores group routing")

        route([b], "master")
        toggle("track.solo", group, True)
        solo_a, solo_b = render_tones()
        close(solo_a / original_a, attenuated, "group solo keeps the nested group path")
        close(solo_b, 0, "group solo excludes ungrouped audio", 0.00001)
        toggle("track.solo", group, False)
        toggle("track.mute", group, True)
        muted_a, _ = render_tones()
        close(muted_a, 0, "group mute silences its input", 0.00001)
        toggle("track.mute", group, False)

        ret, spare = add("FX", "return"), add("FX 2", "return")
        gain(b, -6)
        toggle("track.solo", b, True)
        send_id = send(b, ret, db=0, preFader=False)
        check(host.track(ret)["plugins"] == [] and host.track(b)["plugins"] == [], "routing nodes stay out of effect slots")
        dry_a, dry_wet_b = render_tones()
        close(dry_wet_b / original_b, attenuated * 2, "post-fader send follows source gain and solo")
        close(dry_a, 0, "soloed source excludes unrelated tone", 0.00001)
        check(send(b, ret, db=-6) == send_id, "editing a send level does not add another send")
        host.edit("edit.undo")
        check(abs(host.track(b)["sends"][0]["db"]) < 0.001, "send gain undo restores unity")
        host.edit("edit.redo")
        check(abs(host.track(b)["sends"][0]["db"] + 6) < 0.001, "send gain redo restores -6 dB")
        host.edit("edit.undo")
        check(send(b, ret, preFader=True) == send_id, "changing tap position keeps send identity")
        _, pre = render_tones()
        close(pre / original_b, attenuated + 1, "pre-fader send remains at unity while the dry source is -6 dB")
        host.edit("track.pan", {"trackId": b, "pan": 1})
        _, pre_pan = render_tones()
        close(pre_pan / original_b, 1, "pre-fader send does not follow source pan")
        send(b, ret, preFader=False)
        _, post_pan = render_tones()
        close(post_pan, 0, "post-fader send follows source pan", 0.00001)
        host.edit("track.pan", {"trackId": b, "pan": 0})

        send(a, ret, db=0, preFader=True)
        _, active = render_tones()
        send(b, ret, enabled=False)
        excluded, bypassed = render_tones()
        close(excluded, 0, "another source cannot leak through a solo-safe return", 0.00001)
        close(bypassed / original_b, attenuated, "bypassing the send leaves dry audio")
        check(active > bypassed * 1.9, "wet signal was present before bypass")
        send(b, ret, enabled=True, preFader=True)
        toggle("track.mute", ret, True)
        _, wet_muted = render_tones()
        close(wet_muted / original_b, attenuated, "return mute leaves dry audio")
        toggle("track.mute", ret, False)
        equaliser = host.edit("plugin.builtin", {"trackId": ret, "type": "eq"})["instanceId"]
        neutral = host.edit("plugin.builtin", {"trackId": ret, "type": "eq"})["instanceId"]
        host.edit("plugin.move", {"instanceId": equaliser, "index": 1})
        for param, value in (("Low-pass freq", 1), ("Low-pass gain", 0)):
            host.edit("plugin.parameter_set", {"instanceId": equaliser, "parameterId": param, "normalized": value})
        _, filtered = render_tones()
        check(original_b * 0.3 < filtered < original_b * 0.85, "reordered EQ still processes the received audio")
        host.edit("plugin.remove", {"instanceId": equaliser})
        host.edit("plugin.remove", {"instanceId": neutral})
        toggle("track.solo", b, False)
        toggle("track.mute", b, True)
        _, source_muted = render_tones()
        close(source_muted, 0, "source mute also silences its pre-fader send", 0.00001)
        toggle("track.mute", b, False)

        route_id = "send:" + send_id
        params = host.read("automation.params", {"trackId": b})
        check(any(p["param"] == route_id for p in params), "send amount is an automation target")
        host.edit("automation.set", {"trackId": b, "param": route_id, "points": [
            {"beat": 0, "value": 0}, {"beat": 1, "value": 0},
            {"beat": 2, "value": math.exp(-6 / 20)}, {"beat": 4, "value": math.exp(-6 / 20)},
        ]})
        _, (rate, channels) = host.render(4)
        close(amplitude(channels[0], rate, 330, 0.2, 0.2) / original_b, attenuated, "send automation starts dry")
        close(amplitude(channels[0], rate, 330, 1.4, 0.2) / original_b, attenuated + 1, "send automation brings in the return")

        send(ret, spare)
        reject("routing.send_set", {"trackId": spare, "returnId": ret}, "feedback loop")
        reject("routing.send_set", {"trackId": ret, "returnId": ret}, "feedback loop")
        reject("routing.output_set", {"trackIds": [ret], "outputId": group}, "Return tracks output to the master")
        reject("midi.add", {"trackId": group, "startBeat": 0, "lengthBeats": 4, "notes": []}, "do not contain clips")
        duplicate = host.edit("track.duplicate", {"trackId": ret})["trackId"]
        check(all(send["returnId"] != duplicate for send in host.track(a)["sends"] + host.track(b)["sends"]),
              "duplicated return has a separate bus and receives no original sends")
        host.edit("track.delete", {"trackId": duplicate})
        host.edit("track.delete", {"trackId": ret})
        check(not host.track(a)["sends"] and not host.track(b)["sends"], "deleting a return removes incoming sends")
        host.edit("edit.undo")
        check(host.track(b)["sends"][0]["id"] == send_id and host.track(b)["automation"][0]["param"] == route_id,
              "undo restores the sends and their automation")
        before = stable(host.read()["tracks"])
        project = host.read()["projectPath"]
        host.edit("project.save")
        host.edit("project.open", {"path": project})
        check(stable(host.read()["tracks"]) == before, "reopening preserves group routes, send positions, levels and automation")

    result = {"ok": True, "checksPassed": len(checks), "checks": checks, "measurements": measurements}
    (ROOT / ".runtime" / "routing-verification.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
