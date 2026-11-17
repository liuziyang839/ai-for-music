"""Chord Pads (P2) end-to-end verification suite."""
from __future__ import annotations

import asyncio
import json
import os
from pathlib import Path
import site
import sys
import time

from realtime_lock import RealtimeLock
from test_v3 import ROOT, native_host, stable, wait_until

TOOLS_PYTHON = next((p for p in (ROOT / ".tools/python", ROOT.parent.parent / ".tools/python") if p.is_dir()), None)
if TOOLS_PYTHON is not None:
    site.addsitedir(str(TOOLS_PYTHON))

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

REPORT = ROOT / ".runtime/chord-pads.json"

TONES = ["C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"]

QUALITIES: dict[str, tuple[str, list[int]]] = {
    "major": ("", [0, 4, 7]),
    "minor": ("m", [0, 3, 7]),
    "diminished": ("dim", [0, 3, 6]),
    "augmented": ("aug", [0, 4, 8]),
    "sus2": ("sus2", [0, 2, 7]),
    "sus4": ("sus4", [0, 5, 7]),
    "power": ("5", [0, 7]),
    "sixth": ("6", [0, 4, 7, 9]),
    "minor6": ("m6", [0, 3, 7, 9]),
    "dominant7": ("7", [0, 4, 7, 10]),
    "major7": ("maj7", [0, 4, 7, 11]),
    "minor7": ("m7", [0, 3, 7, 10]),
    "half_diminished7": ("m7b5", [0, 3, 6, 10]),
    "diminished7": ("dim7", [0, 3, 6, 9]),
    "minor_major7": ("mMaj7", [0, 3, 7, 11]),
    "add9": ("add9", [0, 4, 7, 14]),
    "dominant9": ("9", [0, 4, 7, 10, 14]),
    "major9": ("maj9", [0, 4, 7, 11, 14]),
    "minor9": ("m9", [0, 3, 7, 10, 14]),
}

MAJOR_DEGREES = [0, 2, 4, 5, 7, 9, 11]
MINOR_DEGREES = [0, 2, 3, 5, 7, 8, 10]


def ref_symbol(pad: dict) -> str:
    suffix, steps = QUALITIES[pad["quality"]]
    base = TONES[pad["root"]] + suffix
    if pad.get("bass") is not None and pad["bass"] != pad["root"]:
        return base + "/" + TONES[pad["bass"]]
    if pad.get("inversion", 0) > 0:
        return base + "/" + TONES[(pad["root"] + steps[pad["inversion"] % len(steps)]) % 12]
    return base


def ref_suggest(root: int, scale: str, style: str = "triads") -> list[dict]:
    minor = scale == "minor"
    degrees = MINOR_DEGREES if minor else MAJOR_DEGREES
    triads = (
        ["minor", "diminished", "major", "minor", "major", "major", "major"]
        if minor
        else ["major", "minor", "minor", "major", "major", "minor", "diminished"]
    )
    sevenths = (
        ["minor7", "half_diminished7", "major7", "minor7", "dominant7", "major7", "dominant7"]
        if minor
        else ["major7", "minor7", "minor7", "major7", "dominant7", "minor7", "half_diminished7"]
    )
    qualities = sevenths if style == "sevenths" else triads
    pads = [
        {"root": (root + d) % 12, "quality": qualities[i], "inversion": 0, "bass": None}
        for i, d in enumerate(degrees)
    ]
    if style == "sevenths":
        pads.append({"root": root % 12, "quality": "minor" if minor else "major", "inversion": 0, "bass": None})
    else:
        pads.append({"root": (root + 7) % 12, "quality": "dominant7", "inversion": 0, "bass": None})
    for p in pads:
        p["symbol"] = ref_symbol(p)
    return pads


def ref_voice_pad(pad: dict, settings: dict, previous: list[int] | None = None) -> list[int]:
    steps = QUALITIES[pad["quality"]][1]
    root_pitch = 12 * (settings["octave"] + 1) + pad["root"]

    def shape(inversion: int, shift: int) -> list[int]:
        notes = sorted(
            root_pitch + step + (12 if i < inversion else 0) + shift
            for i, step in enumerate(steps)
        )
        if settings["spread"] == "open" and len(notes) >= 3:
            notes[-2] -= 12
            notes.sort()
        return notes

    notes = shape(min(pad.get("inversion", 0), len(steps) - 1), 0)
    prev = list(previous or [])
    if settings["voiceLeading"]:
        if settings["bass"] and len(prev) > 3 and prev[0] < 48:
            prev = prev[1:]
        if prev:
            best: list[int] | None = None
            best_cost = 10**9
            for shifts in ([-12, 0, 12], [-48, -36, -24, 24, 36, 48]):
                for inv in range(len(steps)):
                    for shift in shifts:
                        cand = shape(inv, shift)
                        if cand[0] < 48 or cand[-1] > 84:
                            continue
                        cost = sum(min(abs(p - n) for p in prev) for n in cand)
                        if best is None or cost < best_cost or (cost == best_cost and cand[0] < best[0]):
                            best = cand
                            best_cost = cost
                if best is not None:
                    break
            if best is not None:
                notes = best
        elif notes[0] < 48 or notes[-1] > 84:
            while notes[0] < 48 and notes[-1] + 12 <= 84:
                notes = [n + 12 for n in notes]
            while notes[-1] > 84 and notes[0] - 12 >= 48:
                notes = [n - 12 for n in notes]

    if settings["bass"]:
        pc = (pad["bass"] if pad.get("bass") is not None else pad["root"]) % 12
        low = notes[0] - 1
        while low % 12 != pc:
            low -= 1
        notes = [low, *notes]
    return [max(0, min(127, n)) for n in notes]


def test_voicing_and_suggestions(exe: Path) -> dict:
    with native_host(exe) as host:
        track = host.edit("track.add", dict(name="Voicing", kind="instrument", instrument=False))["trackId"]

        # 1. Suggestions across all 12 keys x major/minor x triads/sevenths + read-only check
        rev_before = host.read()["revision"]
        suggest_checks = 0
        for root in range(12):
            for scale in ("major", "minor"):
                for style in ("triads", "sevenths"):
                    got = host.read("chordpads.suggest", dict(root=root, scale=scale, style=style))["pads"]
                    expected = ref_suggest(root, scale, style)
                    assert got == expected, (root, scale, style, got, expected)
                    suggest_checks += 1
        assert host.read()["revision"] == rev_before, "chordpads.suggest must not change revision"

        # Default key from harmony track at playhead
        host.edit("harmony.replace", dict(chords=[], keys=[dict(beat=0, root=9, scale="harmonic_minor")]))
        default_minor = host.read("chordpads.suggest", {})["pads"]
        assert default_minor == ref_suggest(9, "minor", "triads")

        # 2. All 19 qualities x all inversions x spread (close/open) x bass (True/False)
        voicing_combinations = 0
        for spread in ("close", "open"):
            for bass in (False, True):
                for octave in (3, 4, 5):
                    settings = dict(
                        enabled=True,
                        triggerNote=24,
                        octave=octave,
                        voiceLeading=False,
                        spread=spread,
                        bass=bass,
                        strumMs=0,
                    )
                    # Batch pads in chunks of 16
                    cases: list[dict] = []
                    for q_id, (_, steps) in QUALITIES.items():
                        for inv in range(len(steps)):
                            root = (inv * 5 + len(steps)) % 12
                            slash_bass = (root + 7) % 12 if (bass and inv == len(steps) - 1) else None
                            cases.append(dict(root=root, quality=q_id, inversion=inv, bass=slash_bass))

                    for start in range(0, len(cases), 16):
                        batch = cases[start : start + 16]
                        host.edit("chordpads.set", dict(trackId=track, pads=batch, **settings))
                        for pad_idx, pad in enumerate(batch):
                            trig = host.read("chordpads.trigger", dict(trackId=track, pad=pad_idx, on=True))
                            exp = ref_voice_pad(pad, settings)
                            assert trig["notes"] == exp, (pad, settings, trig["notes"], exp)
                            host.read("chordpads.trigger", dict(trackId=track, pad=pad_idx, on=False))
                            voicing_combinations += 1

        # 3. Voice leading on fixed progressions: C-Am-F-G-C and ii-V-I in all 12 keys
        vl_progressions = 0
        for bass in (False, True):
            for spread in ("close", "open"):
                vl_settings = dict(
                    enabled=True,
                    triggerNote=36,
                    octave=4,
                    voiceLeading=True,
                    spread=spread,
                    bass=bass,
                    strumMs=0,
                )
                # Progression A: C - Am - F - G - C
                prog_a = [
                    dict(root=0, quality="major", inversion=0, bass=None),
                    dict(root=9, quality="minor", inversion=0, bass=None),
                    dict(root=5, quality="major", inversion=0, bass=None),
                    dict(root=7, quality="major", inversion=0, bass=None),
                    dict(root=0, quality="major", inversion=0, bass=None),
                ]
                host.edit("chordpads.set", dict(trackId=track, pads=prog_a, **vl_settings))
                prev_upper: list[int] = []
                for idx, pad in enumerate(prog_a):
                    got = host.read("chordpads.trigger", dict(trackId=track, pad=idx, on=True))["notes"]
                    exp = ref_voice_pad(pad, vl_settings, prev_upper)
                    assert got == exp, ("C-Am-F-G-C", idx, got, exp)
                    upper = got[1:] if bass else got
                    assert all(48 <= n <= 84 for n in upper), ("Range 48..84 violated", upper)
                    prev_upper = upper
                    host.read("chordpads.trigger", dict(trackId=track, pad=idx, on=False))
                vl_progressions += 1

                # Progression B: ii - V - I in all 12 keys (both triads and sevenths)
                for key_root in range(12):
                    for sev in (False, True):
                        prog_b = [
                            dict(root=(key_root + 2) % 12, quality="minor7" if sev else "minor", inversion=0, bass=None),
                            dict(root=(key_root + 7) % 12, quality="dominant7" if sev else "major", inversion=0, bass=None),
                            dict(root=key_root, quality="major7" if sev else "major", inversion=0, bass=None),
                        ]
                        host.edit("chordpads.set", dict(trackId=track, pads=prog_b, **vl_settings))
                        prev_upper = []
                        for idx, pad in enumerate(prog_b):
                            got = host.read("chordpads.trigger", dict(trackId=track, pad=idx, on=True))["notes"]
                            exp = ref_voice_pad(pad, vl_settings, prev_upper)
                            assert got == exp, ("ii-V-I", key_root, sev, idx, got, exp)
                            upper = got[1:] if bass else got
                            assert all(48 <= n <= 84 for n in upper), ("Range 48..84 violated", upper)
                            prev_upper = upper
                            host.read("chordpads.trigger", dict(trackId=track, pad=idx, on=False))
                        vl_progressions += 1

        return dict(
            suggestChecks=suggest_checks,
            voicingCombinations=voicing_combinations,
            voiceLeadingProgressions=vl_progressions,
            allInRange48To84=True,
        )


def test_trigger_strum_live_only_and_note_offs(exe: Path) -> dict:
    with native_host(
        exe,
        inputs=True,
        test_midi=True,
        capture_midi_output=True,
        midi_script={"clock": "manual", "events": []},
        audio_config={"loopback": True},
    ) as host:
        track = host.edit("track.add", dict(name="Live Pads", kind="instrument", instrument=True))["trackId"]
        midi_in = next(d["id"] for d in host.read()["inputs"] if d["type"] == "midi")
        host.edit("track.input", dict(trackId=track, inputId=midi_in))
        host.edit("track.arm", dict(trackId=track, enabled=True))

        (host.workspace / ".runtime/test-midi-output").write_text(track, encoding="utf8")
        wait_until(lambda: host.metrics().get("midiOutputTrack") == track, "MIDI output route not ready")

        # Verify disabled by default -> not in audio graph
        initial = host.read("chordpads.get", dict(trackId=track))
        assert initial["enabled"] is False and initial["inAudioGraph"] is False

        pads = ref_suggest(0, "major", "triads")
        settings = dict(
            enabled=True,
            pads=[{k: v for k, v in p.items() if k != "symbol"} for p in pads],
            triggerNote=36,
            octave=4,
            voiceLeading=False,
            spread="close",
            bass=True,
            strumMs=0,
        )
        enabled_state = host.edit("chordpads.set", dict(trackId=track, **settings))
        assert enabled_state["inAudioGraph"] is True
        assert enabled_state["latencySamples"] == 0

        def drain_midi_output(since_frame: int) -> list[dict]:
            return [
                e for e in host.metrics().get("midiOutput", [])
                if e["frame"] >= since_frame and (e["status"] & 0xF0) in (0x80, 0x90)
            ]

        def mark_frame() -> int:
            cur = host.metrics().get("frames", 0)
            wait_until(lambda: host.metrics().get("frames", 0) > cur, "Metrics frame did not advance")
            m = host.metrics()
            last_ev = max((e["frame"] + 1 for e in m.get("midiOutput", [])), default=0)
            return max(m.get("frames", 0), last_ev)

        def assert_balanced_notes(events: list[dict], context: str) -> tuple[int, int]:
            ons = [e for e in events if (e["status"] & 0xF0) == 0x90 and e["value"] > 0]
            offs = [e for e in events if (e["status"] & 0xF0) == 0x80 or e["value"] == 0]
            on_counts: dict[int, int] = {}
            off_counts: dict[int, int] = {}
            for e in ons:
                on_counts[e["number"]] = on_counts.get(e["number"], 0) + 1
            for e in offs:
                off_counts[e["number"]] = off_counts.get(e["number"], 0) + 1
            assert len(ons) == len(offs) and on_counts == off_counts, (context, on_counts, off_counts)
            return len(ons), len(offs)

        # 1. Trigger each of the 8 pads via MIDI input + passthrough notes outside [36..43]
        velocities = [64, 72, 80, 88, 96, 104, 112, 120]
        for pad_idx, vel in enumerate(velocities):
            trig_note = 36 + pad_idx
            f0 = mark_frame()
            host.edit("test.midi.inject", dict(messages=[
                dict(bytes=[0x90, trig_note, vel], delayMs=0),
            ]))
            exp_notes = set(ref_voice_pad(pads[pad_idx], settings))
            wait_until(
                lambda: set(host.read("chordpads.activity", dict(trackId=track))["notes"]) == exp_notes,
                f"Pad {pad_idx} activity did not light up",
            )
            act = host.read("chordpads.activity", dict(trackId=track))
            assert act["active"] == [pad_idx] and set(act["notes"]) == exp_notes

            host.edit("test.midi.inject", dict(messages=[
                dict(bytes=[0x80, trig_note, 0], delayMs=0),
            ]))
            wait_until(
                lambda: host.read("chordpads.activity", dict(trackId=track))["active"] == [],
                f"Pad {pad_idx} activity did not clear",
            )
            wait_until(
                lambda: len([e for e in drain_midi_output(f0) if (e["status"] & 0xF0) == 0x80 or e["value"] == 0]) >= len(exp_notes),
                f"Pad {pad_idx} note-offs not captured",
            )
            ev = drain_midi_output(f0)
            ons = [e for e in ev if (e["status"] & 0xF0) == 0x90 and e["value"] > 0]
            assert {e["number"] for e in ons} == exp_notes
            assert {e["value"] for e in ons} == {vel}
            assert_balanced_notes(ev, f"MIDI trigger pad {pad_idx}")

        # Passthrough notes below (24, 35) and above (44, 72) trigger range
        f_pass = mark_frame()
        for note_num, vel in [(24, 77), (35, 85), (44, 93), (72, 105)]:
            host.edit("test.midi.inject", dict(messages=[
                dict(bytes=[0x90, note_num, vel], delayMs=0),
                dict(bytes=[0x80, note_num, 0], delayMs=40),
            ]))
        wait_until(
            lambda: len(drain_midi_output(f_pass)) >= 8,
            "Passthrough notes not captured",
        )
        ev_pass = drain_midi_output(f_pass)
        assert_balanced_notes(ev_pass, "passthrough notes")
        pass_ons = [(e["number"], e["value"]) for e in ev_pass if (e["status"] & 0xF0) == 0x90 and e["value"] > 0]
        assert pass_ons == [(24, 77), (35, 85), (44, 93), (72, 105)], pass_ons

        # 2. Strum timing accuracy (<= 1 ms error between adjacent notes)
        strum_ms = 25
        host.edit("chordpads.set", dict(trackId=track, strumMs=strum_ms))
        f_strum = mark_frame()
        host.edit("test.midi.inject", dict(messages=[
            dict(bytes=[0x90, 36, 100], delayMs=0),
            dict(bytes=[0x80, 36, 0], delayMs=180),
        ]))
        wait_until(
            lambda: len([e for e in drain_midi_output(f_strum) if (e["status"] & 0xF0) == 0x80 or e["value"] == 0]) >= 4,
            "Strum chord did not finish",
        )
        ev_strum = drain_midi_output(f_strum)
        assert_balanced_notes(ev_strum, "strum chord")
        strum_ons = [e for e in ev_strum if (e["status"] & 0xF0) == 0x90 and e["value"] > 0]
        assert [e["number"] for e in strum_ons] == [48, 60, 64, 67], strum_ons
        intervals_ms = [
            (strum_ons[i + 1]["frame"] - strum_ons[i]["frame"]) * 1000.0 / 48000.0
            for i in range(len(strum_ons) - 1)
        ]
        max_strum_err_ms = max(abs(dt - strum_ms) for dt in intervals_ms)
        assert max_strum_err_ms <= 1.0, (intervals_ms, max_strum_err_ms)
        host.edit("chordpads.set", dict(trackId=track, strumMs=0))

        # 3. Live-input-only: track MIDI clip with notes in trigger range [36, 37, 38] passes through unchanged
        clip_id = host.edit("midi.add", dict(
            trackId=track,
            startBeat=0,
            lengthBeats=2,
            notes=[
                dict(pitch=36, startBeat=0.1, lengthBeats=0.2, velocity=90),
                dict(pitch=37, startBeat=0.4, lengthBeats=0.2, velocity=91),
                dict(pitch=38, startBeat=0.7, lengthBeats=0.2, velocity=92),
            ],
        ))["clipId"]
        host.edit("transport.seek", dict(beat=0))
        f_clip = mark_frame()
        host.edit("transport.play")
        wait_until(lambda: host.read()["positionBeats"] >= 1.2, "Clip playback did not advance")
        host.edit("transport.stop")
        wait_until(lambda: len(drain_midi_output(f_clip)) >= 6, "Clip MIDI output not captured")
        ev_clip = drain_midi_output(f_clip)
        clip_ons = [(e["number"], e["value"]) for e in ev_clip if (e["status"] & 0xF0) == 0x90 and e["value"] > 0]
        assert clip_ons == [(36, 90), (37, 91), (38, 92)], ("Clip notes should not trigger chord pads", clip_ons)
        assert_balanced_notes(ev_clip, "track MIDI clip passthrough")
        host.edit("clip.delete", dict(clipIds=[clip_id]))

        # 4. Chord Pads + Arpeggiator combination (afm_chord_pads feeds afm_arpeggiator)
        host.edit("arp.set", dict(trackId=track, enabled=True, mode="up", rate=0.25, gate=0.5, sync=False, rateHz=20))
        f_arp = mark_frame()
        host.read("chordpads.trigger", dict(trackId=track, pad=0, on=True, velocity=100))
        wait_until(
            lambda: len([e for e in drain_midi_output(f_arp) if (e["status"] & 0xF0) == 0x90 and e["value"] > 0]) >= 4,
            "Chord pads + Arpeggiator did not arpeggiate",
        )
        host.read("chordpads.trigger", dict(trackId=track, pad=0, on=False))
        wait_until(
            lambda: len([e for e in drain_midi_output(f_arp) if (e["status"] & 0xF0) == 0x90 and e["value"] > 0])
            == len([e for e in drain_midi_output(f_arp) if (e["status"] & 0xF0) == 0x80 or e["value"] == 0]),
            "Arpeggiator note-offs did not balance",
        )
        ev_arp = drain_midi_output(f_arp)
        arp_pitches = [e["number"] for e in ev_arp if (e["status"] & 0xF0) == 0x90 and e["value"] > 0]
        assert arp_pitches[:4] == [48, 60, 64, 67], arp_pitches
        assert_balanced_notes(ev_arp, "chord pads + arpeggiator")
        host.edit("arp.set", dict(trackId=track, enabled=False))

        # 5. Complete Note-Off guarantees across all 7 scenarios
        note_off_scenarios: dict[str, dict] = {}

        # (a) Double-trigger same pad + normal release + mid-strum release
        f_case = mark_frame()
        host.read("chordpads.trigger", dict(trackId=track, pad=0, on=True, velocity=100))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 4, "First trigger not emitted")
        host.read("chordpads.trigger", dict(trackId=track, pad=0, on=True, velocity=110))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 12, "Retrigger did not close previous + open new")
        host.read("chordpads.trigger", dict(trackId=track, pad=0, on=False))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 16, "Release not emitted")
        ons_c, offs_c = assert_balanced_notes(drain_midi_output(f_case), "double-trigger + release")
        note_off_scenarios["doubleTriggerAndRelease"] = dict(noteOns=ons_c, noteOffs=offs_c)

        # Mid-strum release (strumMs=120, released after 1st/2nd note)
        host.edit("chordpads.set", dict(trackId=track, strumMs=120))
        f_case = mark_frame()
        host.read("chordpads.trigger", dict(trackId=track, pad=0, on=True, velocity=100))
        wait_until(lambda: len([e for e in drain_midi_output(f_case) if (e["status"] & 0xF0) == 0x90 and e["value"] > 0]) >= 1, "Mid-strum noteOn not emitted")
        host.read("chordpads.trigger", dict(trackId=track, pad=0, on=False))
        wait_until(
            lambda: len([e for e in drain_midi_output(f_case) if (e["status"] & 0xF0) == 0x80 or e["value"] == 0]) >= 1,
            "Mid-strum noteOff not emitted",
        )
        ons_c, offs_c = assert_balanced_notes(drain_midi_output(f_case), "mid-strum release")
        assert ons_c < 4, f"Expected mid-strum cancellation (< 4 notes), got {ons_c}"
        note_off_scenarios["midStrumRelease"] = dict(noteOns=ons_c, noteOffs=offs_c)
        host.edit("chordpads.set", dict(trackId=track, strumMs=0))

        # (b) Editing pad/settings while held
        f_case = mark_frame()
        host.read("chordpads.trigger", dict(trackId=track, pad=1, on=True, velocity=100))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 4, "Held pad before edit not emitted")
        host.edit("chordpads.set", dict(trackId=track, octave=3))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 8, "Edit while held did not release notes")
        ons_c, offs_c = assert_balanced_notes(drain_midi_output(f_case), "edit settings while held")
        assert host.read("chordpads.activity", dict(trackId=track)) == dict(active=[], notes=[])
        note_off_scenarios["editWhileHeld"] = dict(noteOns=ons_c, noteOffs=offs_c)

        # (c) Stopping transport while held
        host.edit("transport.play")
        wait_until(lambda: host.read()["playing"], "Transport did not start")
        f_case = mark_frame()
        host.read("chordpads.trigger", dict(trackId=track, pad=2, on=True, velocity=100))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 4, "Held pad during play not emitted")
        host.edit("transport.stop")
        wait_until(lambda: len(drain_midi_output(f_case)) >= 8, "Stop transport did not release notes")
        ons_c, offs_c = assert_balanced_notes(drain_midi_output(f_case), "stop transport while held")
        assert host.read("chordpads.activity", dict(trackId=track)) == dict(active=[], notes=[])
        note_off_scenarios["stopTransportWhileHeld"] = dict(noteOns=ons_c, noteOffs=offs_c)

        # (d) Undo and Redo while held
        f_case = mark_frame()
        host.read("chordpads.trigger", dict(trackId=track, pad=3, on=True, velocity=100))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 4, "Held pad before undo not emitted")
        host.edit("edit.undo")
        wait_until(lambda: len(drain_midi_output(f_case)) >= 8, "Undo while held did not release notes")
        ons_c, offs_c = assert_balanced_notes(drain_midi_output(f_case), "undo while held")
        note_off_scenarios["undoWhileHeld"] = dict(noteOns=ons_c, noteOffs=offs_c)

        f_case = mark_frame()
        host.read("chordpads.trigger", dict(trackId=track, pad=3, on=True, velocity=100))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 4, "Held pad before redo not emitted")
        host.edit("edit.redo")
        wait_until(lambda: len(drain_midi_output(f_case)) >= 8, "Redo while held did not release notes")
        ons_c, offs_c = assert_balanced_notes(drain_midi_output(f_case), "redo while held")
        note_off_scenarios["redoWhileHeld"] = dict(noteOns=ons_c, noteOffs=offs_c)

        # (e) Disabling processor while held
        f_case = mark_frame()
        host.read("chordpads.trigger", dict(trackId=track, pad=4, on=True, velocity=100))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 4, "Held pad before disable not emitted")
        disabled_state = host.edit("chordpads.set", dict(trackId=track, enabled=False))
        assert disabled_state["inAudioGraph"] is False
        wait_until(lambda: len(drain_midi_output(f_case)) >= 8, "Disable processor did not release notes")
        ons_c, offs_c = assert_balanced_notes(drain_midi_output(f_case), "disable processor while held")
        note_off_scenarios["disableProcessorWhileHeld"] = dict(noteOns=ons_c, noteOffs=offs_c)
        host.edit("chordpads.set", dict(trackId=track, enabled=True, octave=4))

        # (f) Removing instrument plugin while held
        inst_id = host.track(track)["plugins"][0]["id"]
        f_case = mark_frame()
        host.read("chordpads.trigger", dict(trackId=track, pad=5, on=True, velocity=100))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 4, "Held pad before plugin remove not emitted")
        host.edit("plugin.remove", dict(instanceId=inst_id))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 8, "Remove instrument did not release notes")
        ons_c, offs_c = assert_balanced_notes(drain_midi_output(f_case), "remove instrument while held")
        note_off_scenarios["removeInstrumentWhileHeld"] = dict(noteOns=ons_c, noteOffs=offs_c)

        # (g) Deleting track while held
        f_case = mark_frame()
        host.read("chordpads.trigger", dict(trackId=track, pad=6, on=True, velocity=100))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 4, "Held pad before track delete not emitted")
        host.edit("track.arm", dict(trackId=track, enabled=False))
        host.edit("track.delete", dict(trackId=track))
        wait_until(lambda: len(drain_midi_output(f_case)) >= 8, "Delete track did not release notes")
        ons_c, offs_c = assert_balanced_notes(drain_midi_output(f_case), "delete track while held")
        note_off_scenarios["deleteTrackWhileHeld"] = dict(noteOns=ons_c, noteOffs=offs_c)

        return dict(
            maxStrumIntervalErrorMs=round(max_strum_err_ms, 4),
            liveInputOnlyVerified=True,
            chordPadsPlusArpeggiatorVerified=True,
            noteOffScenarios=note_off_scenarios,
        )


def test_recording(exe: Path) -> dict:
    # 1. Recording via MIDI input (trigger keys + passthrough note)
    script = {
        "clock": "recording",
        "events": [
            # Pad 0 (triggerNote 36 -> C major [48, 60, 64, 67]) at 0.20s .. 0.55s, vel 95
            {"seconds": 0.20, "kind": "on", "number": 36, "value": 95},
            {"seconds": 0.55, "kind": "off", "number": 36, "value": 0},
            # Passthrough melody note 72 (C5) at 0.30s .. 0.65s, vel 108
            {"seconds": 0.30, "kind": "on", "number": 72, "value": 108},
            {"seconds": 0.65, "kind": "off", "number": 72, "value": 0},
        ],
    }
    with native_host(exe, inputs=True, test_midi=True, midi_script=script, audio_config={"loopback": True}) as host:
        track = host.edit("track.add", dict(name="Rec MIDI", kind="instrument", instrument=True))["trackId"]
        midi_in = next(d["id"] for d in host.read()["inputs"] if d["type"] == "midi")
        host.edit("track.input", dict(trackId=track, inputId=midi_in))
        host.edit("track.arm", dict(trackId=track, enabled=True))
        host.edit("chordpads.set", dict(
            trackId=track,
            enabled=True,
            triggerNote=36,
            octave=4,
            voiceLeading=False,
            spread="close",
            bass=True,
            strumMs=0,
        ))

        host.edit("transport.seek", dict(beat=0))
        host.edit("transport.record")
        wait_until(lambda: host.read()["positionSeconds"] >= 0.85, "MIDI recording did not advance")
        host.edit("transport.stop")

        clips = host.track(track)["clips"]
        assert len(clips) == 1, clips
        notes = clips[0]["notes"]
        pitches = sorted(n["pitch"] for n in notes)
        assert 36 not in pitches, ("Trigger key 36 must not be recorded", notes)
        assert pitches == [48, 60, 64, 67, 72], pitches
        # At 120 BPM, 1 beat = 0.5s, 1 audio block = 10ms = 0.02 beats
        chord_notes = [n for n in notes if n["pitch"] in (48, 60, 64, 67)]
        melody_note = next(n for n in notes if n["pitch"] == 72)
        clip_start_beat = clips[0]["startBeat"]
        max_midi_beat_err = max(
            max(abs((clip_start_beat + n["startBeat"]) - 0.40) for n in chord_notes),
            abs((clip_start_beat + melody_note["startBeat"]) - 0.60),
        )
        # 1 audio block = 10 ms = 0.02 beats at 120 BPM
        assert max_midi_beat_err <= 0.025, ("MIDI record timing error exceeded 1 block", max_midi_beat_err, notes)
        midi_rec_count = len(notes)

    # 2. Recording via chordpads.trigger (mouse/computer keyboard) with empty MIDI script
    from test_pdc import capture_blocks
    with native_host(
        exe,
        inputs=True,
        test_midi=True,
        capture_midi_output=True,
        midi_script={"clock": "recording", "events": []},
        audio_config={"loopback": True},
    ) as host:
        track = host.edit("track.add", dict(name="Rec UI", kind="instrument", instrument=True))["trackId"]
        midi_in = next(d["id"] for d in host.read()["inputs"] if d["type"] == "midi")
        host.edit("track.input", dict(trackId=track, inputId=midi_in))
        host.edit("track.arm", dict(trackId=track, enabled=True))
        (host.workspace / ".runtime/test-midi-output").write_text(track, encoding="utf8")
        wait_until(lambda: host.metrics().get("midiOutputTrack") == track, "MIDI output route not ready")
        host.edit("chordpads.set", dict(
            trackId=track,
            enabled=True,
            triggerNote=36,
            octave=4,
            voiceLeading=False,
            spread="close",
            bass=True,
            strumMs=0,
        ))
        host.edit("transport.seek", dict(beat=0))
        first_rec_frame = host.metrics()["frames"]
        host.edit("transport.record")
        wait_until(lambda: host.read()["positionSeconds"] >= 0.15, "Trigger record did not start")
        host.read("chordpads.trigger", dict(trackId=track, pad=3, on=True, velocity=102))
        time.sleep(0.25)
        host.read("chordpads.trigger", dict(trackId=track, pad=3, on=False))
        wait_until(lambda: host.read()["positionSeconds"] >= 0.55, "Trigger record did not advance")
        host.edit("transport.stop")
        wait_until(
            lambda: len([e for e in host.metrics().get("midiOutput", []) if e["frame"] >= first_rec_frame and (e["status"] & 0xF0) == 0x90 and e["value"] > 0]) >= 4,
            "UI trigger MIDI output not captured",
        )
        first_on_frame = next(
            e["frame"] for e in host.metrics()["midiOutput"]
            if e["frame"] >= first_rec_frame and (e["status"] & 0xF0) == 0x90 and e["value"] > 0
        )
        wait_until(lambda: host.metrics().get("capturedFrames", 0) > first_on_frame + 480, "Audio block capture did not advance")
        blocks = capture_blocks(host, first_rec_frame)
        blk = next(b for b in blocks if b[0] <= first_on_frame < b[0] + 480)
        emitted_beat = ((blk[1] + first_on_frame - blk[0]) / 48000.0) * 2.0

        clips2 = host.track(track)["clips"]
        assert len(clips2) == 1, clips2
        notes2 = clips2[0]["notes"]
        pitches2 = sorted(n["pitch"] for n in notes2)
        # Pad 3 in C major triads is F major: [53, 65, 69, 72] with bass=True, voiceLeading=False
        assert pitches2 == [53, 65, 69, 72], pitches2
        assert all(n["velocity"] == 102 for n in notes2), notes2
        onset_beat = clips2[0]["startBeat"] + notes2[0]["startBeat"]
        trigger_beat_err = abs(onset_beat - emitted_beat)
        assert trigger_beat_err <= 0.02, ("Trigger record onset error exceeded 1 audio block", onset_beat, emitted_beat)

        return dict(
            midiInputRecordedNotes=midi_rec_count,
            midiInputMaxBeatError=round(max_midi_beat_err, 5),
            uiTriggerRecordedNotes=len(notes2),
            uiTriggerOnsetBeatError=round(trigger_beat_err, 5),
        )


def test_undo_persistence_presets_and_rejections(exe: Path) -> dict:
    with native_host(exe) as host:
        inst = host.edit("track.add", dict(name="Keys", kind="instrument", instrument=True))["trackId"]
        audio = host.edit("track.add", dict(name="Audio", kind="audio"))["trackId"]
        group = host.edit("track.add", dict(name="Bus", kind="group"))["trackId"]

        def musical() -> dict:
            s = host.read()
            return stable({k: s.get(k) for k in ("tracks", "harmony")})

        # 1. Undo / Redo
        before = musical()
        custom_pads = ref_suggest(2, "minor", "sevenths")
        patch = dict(
            trackId=inst,
            enabled=True,
            pads=[{k: v for k, v in p.items() if k != "symbol"} for p in custom_pads],
            triggerNote=48,
            octave=3,
            voiceLeading=False,
            spread="open",
            bass=False,
            strumMs=30,
        )
        applied = host.edit("chordpads.set", patch)
        after = musical()
        assert before != after
        host.edit("edit.undo")
        assert musical() == before, "Undo did not restore exact state"
        assert host.read("chordpads.get", dict(trackId=inst))["enabled"] is False
        host.edit("edit.redo")
        assert musical() == after, "Redo did not restore exact state"
        got = host.read("chordpads.get", dict(trackId=inst))
        for k in ("enabled", "triggerNote", "octave", "voiceLeading", "spread", "bass", "strumMs"):
            assert got[k] == applied[k], (k, got[k], applied[k])
        assert got["pads"] == custom_pads

        # 2. Save & Reopen project
        host.edit("project.save")
        manifest = host.read()["projectPath"]
        host.edit("project.open", dict(path=manifest))
        reopened = host.read("chordpads.get", dict(trackId=inst))
        assert reopened["pads"] == custom_pads and reopened["octave"] == 3 and reopened["spread"] == "open"
        assert reopened["strumMs"] == 30 and reopened["enabled"] is True

        # 3. Track duplicate
        dup_id = host.edit("track.duplicate", dict(trackId=inst))["trackId"]
        dup_pads = host.read("chordpads.get", dict(trackId=dup_id))
        assert dup_pads["pads"] == custom_pads and dup_pads["octave"] == 3 and dup_pads["enabled"] is True

        # 4. Track preset save & apply to new track
        preset = host.edit("preset.save", dict(kind="track", name="ChordPadPreset", trackId=inst))
        applied_preset = host.edit("preset.apply", dict(presetId=preset["id"], newTrack=True))
        preset_track = applied_preset["trackId"]
        loaded_pads = host.read("chordpads.get", dict(trackId=preset_track))
        assert loaded_pads["pads"] == custom_pads and loaded_pads["octave"] == 3 and loaded_pads["spread"] == "open"
        assert loaded_pads["strumMs"] == 30 and loaded_pads["enabled"] is True

        # 5. Rejections leave project and revision unchanged
        # Create a clip on dup_id and freeze dup_id to test frozen track rejection
        host.edit("midi.add", dict(
            trackId=dup_id,
            startBeat=0,
            lengthBeats=2,
            notes=[dict(pitch=60, startBeat=0, lengthBeats=1, velocity=90)],
        ))
        freeze_job = host.edit("track.freeze", dict(trackId=dup_id))["jobId"]
        wait_until(lambda: not host.read("jobs.get", dict(jobId=freeze_job))["running"], "Freeze job did not complete", timeout=20)
        assert host.track(dup_id)["frozen"] is not None

        snap_before = musical()
        rev_before = host.read()["revision"]
        invalid_requests = [
            ("chordpads.set", dict(trackId=audio, enabled=True), "instrument track"),
            ("chordpads.set", dict(trackId=group, enabled=True), "instrument track"),
            ("chordpads.set", dict(trackId=dup_id, enabled=False), "Unfreeze"),
            ("chordpads.trigger", dict(trackId=dup_id, pad=0, on=True), "Unfreeze"),
            ("chordpads.set", dict(trackId=inst, pads=[]), "between 1 and 16 pads"),
            ("chordpads.set", dict(trackId=inst, pads=[dict(root=0, quality="major")] * 17), "between 1 and 16 pads"),
            ("chordpads.set", dict(trackId=inst, pads=[dict(root=0, quality="bogus")]), "Unknown chord quality"),
            ("chordpads.set", dict(trackId=inst, pads=[dict(root=12, quality="major")]), "Pad root"),
            ("chordpads.set", dict(trackId=inst, pads=[dict(root=0, quality="major", bass=12)]), "Pad bass"),
            ("chordpads.set", dict(trackId=inst, pads=[dict(root=0, quality="major", inversion=3)]), "Pad inversion"),
            ("chordpads.set", dict(trackId=inst, pads=[dict(root=0, quality="power", inversion=2)]), "Pad inversion"),
            ("chordpads.set", dict(trackId=inst, triggerNote=-1), "triggerNote"),
            ("chordpads.set", dict(trackId=inst, triggerNote=128), "triggerNote"),
            ("chordpads.set", dict(trackId=inst, triggerNote=122), "127"),
            ("chordpads.set", dict(trackId=inst, octave=0), "octave"),
            ("chordpads.set", dict(trackId=inst, octave=8), "octave"),
            ("chordpads.set", dict(trackId=inst, strumMs=-1), "strumMs"),
            ("chordpads.set", dict(trackId=inst, strumMs=201), "strumMs"),
            ("chordpads.set", dict(trackId=inst, spread="wide"), "spread"),
            ("chordpads.trigger", dict(trackId=inst, pad=-1, on=True), "out of range"),
            ("chordpads.trigger", dict(trackId=inst, pad=8, on=True), "out of range"),
            ("chordpads.trigger", dict(trackId=inst, pad=0, on=True, velocity=0), "velocity"),
            ("chordpads.suggest", dict(root=12, scale="major"), "Key root"),
            ("chordpads.suggest", dict(root=0, scale="dorian"), "scale"),
            ("chordpads.suggest", dict(root=0, scale="major", style="fifths"), "style"),
        ]
        for method, params, expected_err in invalid_requests:
            res = host.client.request(method, params, expected_revision=rev_before if method == "chordpads.set" else None)
            assert not res["ok"], (method, params, "Expected rejection")
            assert expected_err in res["error"], (method, params, res["error"], expected_err)

        assert host.read()["revision"] == rev_before, "Failed requests must not change revision"
        assert musical() == snap_before, "Failed requests must not change project state"

        return dict(
            undoRedoVerified=True,
            saveReopenVerified=True,
            trackDuplicateVerified=True,
            trackPresetVerified=True,
            rejectedCount=len(invalid_requests),
        )


def test_realtime_performance(exe: Path) -> dict:
    with RealtimeLock(lane="chord-pads"):
        with native_host(
            exe,
            inputs=True,
            test_midi=True,
            midi_script={"clock": "playing", "events": []},
            audio_config={"loopback": True},
        ) as host:
            track = host.edit("track.add", dict(name="Realtime Pads", kind="instrument", instrument=True))["trackId"]
            host.edit("chordpads.set", dict(trackId=track, enabled=True, octave=4, voiceLeading=True, bass=True, strumMs=15))
            host.edit("transport.play")
            wait_until(lambda: host.read()["playing"], "Playback did not start")

            for i in range(8):
                host.read("chordpads.trigger", dict(trackId=track, pad=i, on=True, velocity=95))
                if i % 2 == 1:
                    host.edit("chordpads.set", dict(
                        trackId=track,
                        spread="open" if (i % 4 == 1) else "close",
                        octave=3 + (i % 3),
                        strumMs=(i * 10) % 60,
                    ))
                time.sleep(0.02)
                host.read("chordpads.trigger", dict(trackId=track, pad=i, on=False))

            host.edit("transport.stop")
            metrics = host.metrics()
            overruns = metrics.get("callbackOverruns", 0)
            graph_latency = metrics.get("graphLatencySamples", 0)
            assert overruns == 0, f"Realtime callbackOverruns = {overruns}"
            assert graph_latency == 0, f"Expected 0 graphLatencySamples, got {graph_latency}"

            disabled = host.edit("chordpads.set", dict(trackId=track, enabled=False))
            assert disabled["inAudioGraph"] is False

            return dict(
                callbackOverruns=overruns,
                maxProcessingMicros=metrics.get("maxProcessingMicros", 0),
                latencySamples=0,
                graphLatencySamples=graph_latency,
                removedFromGraphWhenDisabled=True,
            )


async def _run_mcp_stdio(endpoint: Path) -> dict:
    env = dict(os.environ, AI_FOR_MUSIC_ENDPOINT=str(endpoint))
    if TOOLS_PYTHON is not None:
        env["PYTHONPATH"] = str(TOOLS_PYTHON)
    params = StdioServerParameters(
        command=sys.executable,
        args=[str(ROOT / "ai/mcp_server.py")],
        env=env,
    )
    async with stdio_client(params) as (read, write):
        async with ClientSession(read, write) as client:
            await client.initialize()
            tools = {t.name for t in (await client.list_tools()).tools}
            for name in ("chordpads_get", "chordpads_set", "chordpads_suggest", "chordpads_trigger"):
                assert name in tools, f"Missing MCP tool {name}"

            proj = json.loads((await client.call_tool("get_project", {})).content[0].text)
            assert "tracks" in proj
            added = json.loads((await client.call_tool("add_track", {"name": "MCP Keys", "kind": "instrument"})).content[0].text)
            track_id = added["track_id"]

            got = json.loads((await client.call_tool("chordpads_get", {"track_id": track_id})).content[0].text)
            assert got["enabled"] is False and len(got["pads"]) == 8

            sugg = json.loads((await client.call_tool("chordpads_suggest", {"root": "G", "scale": "major", "style": "triads"})).content[0].text)
            assert len(sugg["pads"]) == 8 and sugg["pads"][0]["symbol"] == "G"

            updated = json.loads((await client.call_tool("chordpads_set", {
                "track_id": track_id,
                "enabled": True,
                "pads": sugg["pads"],
                "trigger_note": 36,
                "octave": 4,
                "spread": "open",
                "strum_ms": 20,
            })).content[0].text)
            assert updated["enabled"] is True and updated["spread"] == "open" and updated["strum_ms"] == 20

            trig_on = json.loads((await client.call_tool("chordpads_trigger", {
                "track_id": track_id, "pad": 0, "on": True, "velocity": 105,
            })).content[0].text)
            assert trig_on["pad"] == 0 and len(trig_on["notes"]) == 4

            trig_off = json.loads((await client.call_tool("chordpads_trigger", {
                "track_id": track_id, "pad": 0, "on": False,
            })).content[0].text)
            assert trig_off["notes"] == []

            # Invalid MCP calls must return isError=True
            for bad_tool, bad_args in [
                ("chordpads_set", {"track_id": track_id, "octave": 9}),
                ("chordpads_set", {"track_id": track_id, "pads": [{"root": 0, "quality": "major", "inversion": 4}]}),
                ("chordpads_suggest", {"root": 0, "scale": "phrygian"}),
                ("chordpads_trigger", {"track_id": track_id, "pad": 12, "on": True}),
            ]:
                err_res = await client.call_tool(bad_tool, bad_args)
                assert err_res.isError, (bad_tool, bad_args)

            return dict(toolsVerified=4, invalidRejected=4)


def test_mcp_end_to_end(exe: Path) -> dict:
    with native_host(exe) as host:
        return asyncio.run(_run_mcp_stdio(host.workspace / ".runtime/session.json"))


def main() -> None:
    exe = ROOT / "app/AIForMusic.exe"
    results = {
        "voicingAndSuggestions": test_voicing_and_suggestions(exe),
        "triggerStrumLiveOnlyAndNoteOffs": test_trigger_strum_live_only_and_note_offs(exe),
        "recording": test_recording(exe),
        "undoPersistencePresetsAndRejections": test_undo_persistence_presets_and_rejections(exe),
        "realtime": test_realtime_performance(exe),
        "mcp": test_mcp_end_to_end(exe),
    }
    REPORT.parent.mkdir(parents=True, exist_ok=True)
    REPORT.write_text(json.dumps(results, indent=2, ensure_ascii=False), encoding="utf8")
    print(json.dumps(results, indent=2, ensure_ascii=False))


if __name__ == "__main__":
    main()
