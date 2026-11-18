"""chordpads.audition: polyphonic named voices, sustain pedal changes, stopAll, live during playback."""
from __future__ import annotations

import json
from pathlib import Path

from test_v3 import ROOT, native_host, wait_until

REPORT = ROOT / ".runtime/chord-audition.json"


def main() -> None:
    exe = ROOT / "app/AIForMusic.exe"
    with native_host(exe, inputs=True, test_midi=True, capture_midi_output=True,
                     midi_script={"clock": "manual", "events": []}, audio_config={"loopback": True}) as host:
        track = host.edit("track.add", dict(name="Audition", kind="instrument", instrument=True))["trackId"]
        (host.workspace / ".runtime/test-midi-output").write_text(track, encoding="utf8")
        wait_until(lambda: host.metrics().get("midiOutputTrack") == track, "MIDI output route not ready")
        rev = host.read()["revision"]

        def events_after(mark: int) -> list[dict]:
            return [e for e in host.metrics().get("midiOutput", []) if e["frame"] >= mark]

        def mark() -> int:
            cur = host.metrics().get("frames", 0)
            wait_until(lambda: host.metrics().get("frames", 0) > cur, "frames did not advance")
            return max((e["frame"] + 1 for e in host.metrics().get("midiOutput", [])), default=0)

        def kinds(evts: list[dict]) -> list[tuple]:
            out = []
            for e in evts:
                st = e["status"] & 0xF0
                d1, d2 = e.get("number"), e.get("value")
                if st == 0x90 and d2: out.append(("on", d1))
                elif st == 0x80 or (st == 0x90 and not d2): out.append(("off", d1))
                elif st == 0xB0: out.append(("cc", d1, d2))
            return out

        # Two voices sound together; releasing one leaves the other.
        m0 = mark()
        a = host.read("chordpads.audition", dict(trackId=track, voice="KeyQ", on=True, pitches=[48, 60, 64, 67]))
        b = host.read("chordpads.audition", dict(trackId=track, voice="KeyW", on=True, pitches=[45, 60, 64, 69]))
        assert a["pitches"] == [48, 60, 64, 67] and b["pitches"] == [45, 60, 64, 69], (a, b)
        wait_until(lambda: len([k for k in kinds(events_after(m0)) if k[0] == "on"]) >= 8, "both voices did not sound")
        m1 = mark()
        host.read("chordpads.audition", dict(trackId=track, voice="KeyQ", on=False))
        wait_until(lambda: len([k for k in kinds(events_after(m1)) if k[0] == "off"]) >= 4, "voice Q did not release")
        offs = sorted(k[1] for k in kinds(events_after(m1)) if k[0] == "off")
        assert offs == [48, 60, 64, 67], offs
        polyphonic = {"first": a["pitches"], "second": b["pitches"], "releasedOnlyFirst": offs}

        # stopAll releases everything still held.
        m2 = mark()
        host.read("chordpads.audition", dict(trackId=track, stopAll=True))
        wait_until(lambda: len([k for k in kinds(events_after(m2)) if k[0] == "off"]) >= 4, "stopAll did not release")

        # Sustain: each new chord lifts and re-presses CC64 before its notes; a non-sustain chord lifts it.
        m3 = mark()
        host.read("chordpads.audition", dict(trackId=track, voice="seq", on=True, pitches=[60, 64, 67], sustain=True))
        host.read("chordpads.audition", dict(trackId=track, voice="seq", on=True, pitches=[57, 60, 64], sustain=True))
        host.read("chordpads.audition", dict(trackId=track, voice="seq", on=True, pitches=[53, 57, 60], sustain=False))
        host.read("chordpads.audition", dict(trackId=track, stopAll=True))
        wait_until(lambda: len([k for k in kinds(events_after(m3)) if k[0] == "on"]) >= 9, "sustained chords did not sound")
        seq = kinds(events_after(m3))
        ccs = [k[2] for k in seq if k[0] == "cc" and k[1] == 64]
        assert ccs[:4] == [0, 127, 0, 127] and 0 in ccs[4:], seq
        # Events sent within one audio block may be reordered, so check counts rather than strict order:
        # two pedal changes (lift + press) for the two sustained chords, then the lift for the plain one.
        assert ccs.count(127) == 2 and ccs[-1] == 0, ccs
        sustain = {"pedal": ccs}

        # Live command: no revision change, no undo entry; rejected input names the problem.
        assert host.read()["revision"] == rev, "audition must not change the revision"
        bad = host.client.request("chordpads.audition", dict(trackId=track, voice="x", on=True, pitches=[200]))
        assert not bad["ok"] and "MIDI note" in bad.get("error", ""), bad
        bad = host.client.request("chordpads.audition", dict(trackId=track, voice="", on=True, pitches=[60]))
        assert not bad["ok"], bad

        # During playback it still sounds (pads do; the old harmony.audition refused).
        host.edit("transport.play")
        m4 = mark()
        host.read("chordpads.audition", dict(trackId=track, voice="KeyE", on=True, pitches=[62, 65, 69]))
        wait_until(lambda: len([k for k in kinds(events_after(m4)) if k[0] == "on"]) >= 3, "audition silent during playback")
        host.read("chordpads.audition", dict(trackId=track, stopAll=True))
        host.edit("transport.stop")

    results = {"polyphonic": polyphonic, "sustain": sustain, "revisionUnchanged": True, "playsDuringPlayback": True}
    REPORT.parent.mkdir(parents=True, exist_ok=True)
    REPORT.write_text(json.dumps(results, indent=2, ensure_ascii=False), encoding="utf8")
    print(json.dumps(results, indent=2, ensure_ascii=False))


if __name__ == "__main__":
    main()
