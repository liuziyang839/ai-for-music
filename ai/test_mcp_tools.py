"""Mocked bridge tests plus official SDK discovery. Run: python -m unittest ai.test_mcp_tools -v."""
from __future__ import annotations

import asyncio
import copy
import json
import sys
import threading
import unittest
import uuid
from pathlib import Path
from unittest.mock import Mock, patch

if __package__:
    from . import mcp_server as server
    from .tool_models import MidiNote, PlayerPieces, parse_note_pitch
else:
    import mcp_server as server
    from tool_models import MidiNote, PlayerPieces, parse_note_pitch

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client
from mcp.server.fastmcp.exceptions import ToolError


def session_state() -> dict:
    plugin = {"id": "p1", "name": "4OSC", "manufacturer": "Tracktion", "type": "instrument",
              "builtin": True, "enabled": True, "ready": True, "error": "", "hasEditor": True}
    return {
        "revision": 7, "projectName": "Song", "projectPath": "C:/Projects/Song/project.aimusic",
        "bpm": 120, "timeSig": {"numerator": 4, "denominator": 4},
        "loop": {"enabled": False, "startBeat": 0, "endBeat": 16}, "metronome": False,
        "playing": False, "recording": False,
        "inputs": [{"id": "m1", "name": "MIDI Input", "type": "midi"}, {"id": "a1", "name": "Microphone", "type": "audio"}],
        "positionBeats": 0, "positionSeconds": 0, "lengthBeats": 16,
        "canUndo": True, "canRedo": False, "undo": "notes", "redo": "",
        "master": {"gainDb": 0, "pan": 0, "plugins": [plugin]},
        "tracks": [{"id": "t1", "name": "Piano", "kind": "instrument", "color": "#abcdef",
                    "gainDb": -12, "pan": 0.25, "muted": False, "solo": True, "armed": True, "input": "m1",
                    "automation": [{"param": "volume", "name": "Volume", "points": [{"beat": 0, "value": 0.5}]}],
                    "plugins": [plugin], "clips": [
                        {"id": "c1", "type": "midi", "name": "Melody", "startBeat": 4,
                         "lengthBeats": 4, "muted": False, "offsetBeats": 0,
                         "notes": [{"pitch": 60, "startBeat": 0, "lengthBeats": 1, "velocity": 90}]},
                        {"id": "a1", "type": "audio", "name": "Audio", "startBeat": 8,
                         "lengthBeats": 8, "offsetBeats": 2, "muted": False, "file": "C:/audio.wav"},
                    ]}],
        "jobs": [],
    }


class SmartTempoToolTests(unittest.TestCase):
    def test_detection_uses_read_only_job(self):
        with patch.object(server, '_read', return_value={'jobId': 'tempo1'}) as read:
            self.assertEqual(server.detect_tempo_curve('clip1'), {'jobId': 'tempo1'})
            read.assert_called_with('tempo.detect_curve', {'clipId': 'clip1'})
            server.detect_tempo_curve('clip1', 3)
            read.assert_called_with('tempo.detect_curve', {'clipId': 'clip1', 'beatsPerBar': 3})

    def test_adaptation_defaults_to_absolute_time(self):
        with patch.object(server, '_mutate', return_value={'ok': True}) as mutate:
            server.adapt_tempo_to_clip('clip1', 'tempo1')
            mutate.assert_called_with('tempo.adapt_to_clip', {'clipId': 'clip1', 'jobId': 'tempo1', 'otherContent': 'time'})
            server.adapt_tempo_to_clip('clip1', other_content='bars')
            mutate.assert_called_with('tempo.adapt_to_clip', {'clipId': 'clip1', 'otherContent': 'bars'})

    def test_conform_passes_optional_grid_origin(self):
        with patch.object(server, '_mutate', return_value={'ok': True}) as mutate:
            server.conform_tempo_clip('clip1', 'tempo1', 8)
            mutate.assert_called_with('tempo.conform_clip', {'clipId': 'clip1', 'jobId': 'tempo1', 'targetBeat': 8})
            server.conform_tempo_clip('clip1')
            mutate.assert_called_with('tempo.conform_clip', {'clipId': 'clip1'})


class AnalysisToolTests(unittest.TestCase):
    def test_native_analysis_defaults_and_read_only_requests(self):
        with patch.object(server, '_read', return_value={'jobId': 'analysis1'}) as read:
            self.assertEqual(server.analyze_audio_to_midi('audio1'), {'jobId': 'analysis1'})
            read.assert_called_with('analysis.audio_to_midi', {'clipId': 'audio1', 'mode': 'melody', 'pitchBends': False})
            server.analyze_audio_to_midi('audio1', 'drums', True)
            read.assert_called_with('analysis.audio_to_midi', {'clipId': 'audio1', 'mode': 'drums', 'pitchBends': True})
            server.analyze_audio_to_midi('audio1', 'harmony', sensitivity=.72)
            read.assert_called_with('analysis.audio_to_midi', {'clipId': 'audio1', 'mode': 'harmony', 'pitchBends': False, 'sensitivity': .72})
            server.analyze_audio_to_midi('audio1', 'harmony')
            read.assert_called_with('analysis.audio_to_midi', {'clipId': 'audio1', 'mode': 'harmony', 'pitchBends': False, 'sensitivity': .5})
            server.analyze_audio_tempo('audio1'); read.assert_called_with('analysis.tempo', {'clipId': 'audio1'})
            server.analyze_audio_key('audio1'); read.assert_called_with('analysis.key', {'clipId': 'audio1'})
            server.get_analysis_job('analysis1'); read.assert_called_with('jobs.get', {'jobId': 'analysis1'})
            server.cancel_audio_analysis('analysis1'); read.assert_called_with('analysis.cancel', {'jobId': 'analysis1'})

    def test_explicit_result_application_defaults(self):
        with patch.object(server, '_mutate', return_value={'ok': True}) as mutate:
            server.apply_audio_midi('analysis1'); mutate.assert_called_with('analysis.apply_midi', {'jobId': 'analysis1'})
            server.apply_audio_tempo('analysis1'); mutate.assert_called_with('analysis.apply_tempo', {'jobId': 'analysis1', 'candidate': 0, 'action': 'project'})
            server.apply_audio_tempo('analysis1', 1, 'stretch'); mutate.assert_called_with('analysis.apply_tempo', {'jobId': 'analysis1', 'candidate': 1, 'action': 'stretch'})
            server.apply_audio_key('analysis1', 2); mutate.assert_called_with('analysis.apply_key', {'jobId': 'analysis1', 'candidate': 2})

    def test_invalid_mode_rejected_by_registered_schema(self):
        async def exercise():
            with patch.object(server, '_read') as read:
                with self.assertRaises(ToolError):
                    await server.mcp.call_tool('analysis.audio_to_midi', {'clip_id':'a1','mode':'unknown'})
                read.assert_not_called()
        asyncio.run(exercise())

    def test_invalid_harmony_sensitivity_never_reaches_native_bridge(self):
        async def exercise():
            with patch.object(server, '_read') as read:
                for value in [-.01,1.01,True,'0.5',float('nan'),float('inf')]:
                    with self.subTest(value=value),self.assertRaises(ToolError):
                        await server.mcp.call_tool('analysis.audio_to_midi', {'clip_id':'a1','mode':'harmony','sensitivity':value})
                read.assert_not_called()
        asyncio.run(exercise())


class NoteParsingTests(unittest.TestCase):
    def test_note_names_and_midi_numbers(self):
        for value, pitch in [(0, 0), (127, 127), ("C4", 60), ("F#3", 54), ("Bb2", 46),
                             ("C-1", 0), ("G9", 127), ("B#3", 60), ("Cb4", 59),
                             (" f♯3 ", 54), ("D♭4", 61), ("a4", 69)]:
            with self.subTest(value=value):
                self.assertEqual(parse_note_pitch(value), pitch)
                note = MidiNote(pitch=value, start_beat=0, length_beats=1)
                self.assertEqual(note.native(), {"pitch": pitch, "startBeat": 0, "lengthBeats": 1, "velocity": 100})

    def test_invalid_pitches_are_rejected_without_clamping(self):
        for value in [-1, 128, True, 60.0, 60.5, None, "60", "H4", "C", "C##4", "C-2", "G#9", "C99"]:
            with self.subTest(value=value):
                with self.assertRaises(ValueError):
                    parse_note_pitch(value)
                with self.assertRaises(ValueError):
                    MidiNote(pitch=value, start_beat=0, length_beats=1)


class AiPlayersToolTests(unittest.TestCase):
    def test_players_read_and_mutation_payloads(self):
        with patch.object(server, "_read", return_value={"players": [], "styles": []}) as read:
            self.assertEqual(server.list_players(), {"players": [], "styles": []})
            read.assert_called_once_with("players.list")

        with patch.object(server, "_mutate", return_value={"ok": True, "revision": 8, "result": {"clipId": "c9"}}) as mutate:
            server.create_player("drummer")
            mutate.assert_called_with("players.create", {"kind": "drummer"})

            server.create_player(
                "bass", track_id="t1", start_beat=4.0, length_beats=16.0, name="主歌贝斯",
                style="funk", complexity=0.6, energy=0.8, fill=0.4, swing=0.58, humanize=0.1,
                seed=4294967295, pieces=PlayerPieces(kick=True, closed_hat=False, openHat=True),
                low="E1", high=52, follow_kick=True, texture="syncopated",
                groove_track_id="t2", groove_amount=0.75, kick_track_id="t3",
            )
            mutate.assert_called_with("players.create", {
                "kind": "bass", "trackId": "t1", "startBeat": 4.0, "lengthBeats": 16.0, "name": "主歌贝斯",
                "style": "funk", "complexity": 0.6, "energy": 0.8, "fill": 0.4, "swing": 0.58,
                "humanize": 0.1, "seed": 4294967295, "low": 28, "high": 52, "followKick": True,
                "texture": "syncopated", "grooveTrackId": "t2", "grooveAmount": 0.75, "kickTrackId": "t3",
                "pieces": {"kick": True, "closedHat": False, "openHat": True},
            })

            server.set_player("c1", style="jazz", swing=0.66, groove_id="", kick_track_id="")
            mutate.assert_called_with("players.set", {"clipId": "c1", "style": "jazz", "swing": 0.66,
                                                      "grooveId": "", "kickTrackId": ""})
            server.regenerate_player("c1")
            mutate.assert_called_with("players.regenerate", {"clipId": "c1"})
            server.convert_player_to_midi("c1")
            mutate.assert_called_with("players.convert", {"clipId": "c1"})
            server.generate_player_clip("c1", "keyboard", style="bossa", texture="arpeggio", low="C3", high="C6")
            mutate.assert_called_with("players.generate", {
                "clipId": "c1", "kind": "keyboard", "style": "bossa", "texture": "arpeggio", "low": 48, "high": 84,
            })

    def test_invalid_player_inputs_never_reach_native_bridge(self):
        async def exercise():
            invalid_calls = [
                ("players.create", {"kind": "guitar"}),
                ("players.create", {"kind": "drummer", "style": "metal"}),
                ("players.create", {"kind": "keyboard", "texture": "strum"}),
                ("players.create", {"kind": "drummer", "complexity": -0.01}),
                ("players.create", {"kind": "drummer", "energy": 1.01}),
                ("players.create", {"kind": "drummer", "complexity": True}),
                ("players.create", {"kind": "drummer", "swing": 0.49}),
                ("players.create", {"kind": "drummer", "swing": 0.76}),
                ("players.create", {"kind": "drummer", "seed": True}),
                ("players.create", {"kind": "drummer", "seed": -1}),
                ("players.create", {"kind": "drummer", "seed": 4294967296}),
                ("players.create", {"kind": "drummer", "seed": 1.5}),
                ("players.create", {"kind": "drummer", "pieces": {}}),
                ("players.create", {"kind": "drummer", "pieces": {"kick": 1}}),
                ("players.create", {"kind": "drummer", "pieces": {"cowbell": True}}),
                ("players.create", {"kind": "keyboard", "low": 72, "high": 60}),
                ("players.create", {"kind": "bass", "groove_track_id": "t2", "groove_id": "g1"}),
                ("players.create", {"kind": "bass", "groove_track_id": "x" * 129}),
                ("players.set", {"clip_id": "c1"}),
                ("players.generate", {"clip_id": "c1", "kind": "bass", "follow_kick": 1}),
            ]
            with patch.object(server, "_mutate") as mutate, patch.object(server, "_read") as read:
                for tool_name, arguments in invalid_calls:
                    with self.subTest(tool=tool_name, args=arguments), self.assertRaises(ToolError):
                        await server.mcp.call_tool(tool_name, arguments)
                mutate.assert_not_called()
                read.assert_not_called()

        asyncio.run(exercise())


class ToolTests(unittest.TestCase):
    def setUp(self):
        self.state = session_state()
        self.parameters = [{"id": "cutoff", "name": "Filter Cutoff", "label": "Hz", "text": "440 Hz", "normalized": 0.4},
                           {"id": "gain", "name": "Output Gain", "label": "dB", "text": "0 dB", "normalized": 0.5}]
        self.automation_params = [{"param": "volume", "name": "Volume", "value": 0.77, "valueText": "0 dB"},
                                  {"param": "pan", "name": "Pan", "value": 0.5, "valueText": "Center"},
                                  {"param": "p1:cutoff", "name": "4OSC · Filter Cutoff", "value": 0.4, "valueText": "440 Hz"}]
        self.plugins = [{"id": "synth", "name": "Synth", "manufacturer": "Acme", "instrument": True, "category": "Synth"},
                        {"id": "eq", "name": "Equalizer", "manufacturer": "Other", "instrument": False, "category": "EQ"}]
        self.jobs = [{"jobId": "j1", "running": False,
                      "result": {"ok": True, "path": "C:/mix.wav", "peak": 0.5, "rms": 0.1, "audioFormat": "wav", "sampleRate": 48000, "bitDepth": 24}}]
        self.take_stack = {"crossfadeMs": 8, "takes": [
            {"takeId": 1, "startBeat": 8, "endBeat": 16, "name": "Original", "file": "C:/a.wav", "missing": False},
            {"takeId": 2, "startBeat": 8, "endBeat": 12, "name": "Another", "file": "C:/b.wav", "missing": False}],
            "sections": [{"takeId": 1, "startBeat": 8, "endBeat": 16}]}
        self.sound = {"id": "ab" * 16, "name": "Warm Pad", "kind": "device", "favorite": True,
                      "devices": [{"name": "4OSC", "manufacturer": "Tracktion"}], "missingDevices": []}
        self.marker = {"id": "cd" * 16, "name": "副歌", "startBeat": 4.0, "endBeat": 7.5, "color": "#e8913a"}
        self.chain = {"id": "ef" * 16, "name": "演出版", "steps": [{"markerId": self.marker["id"], "repeats": 2}]}
        self.chain_plan = {"chainId": self.chain["id"], "name": self.chain["name"], "endBeat": 7, "seconds": 3.5,
                           "clipCount": 2, "automationLanes": 1, "markerCount": 2, "occurrences": [
            {"markerId": self.marker["id"], "name": "副歌", "step": 0, "repeat": repeat,
             "sourceStartBeat": 4, "sourceEndBeat": 7.5, "startBeat": repeat * 3.5, "endBeat": (repeat + 1) * 3.5,
             "startSeconds": repeat * 1.75, "endSeconds": (repeat + 1) * 1.75} for repeat in range(2)]}
        self.chain_playback = {"chainId": self.chain["id"], "name": self.chain["name"], "occurrence": 1,
                               "markerId": self.marker["id"], "positionSeconds": 1.75, "positionBeat": 3.5, "seconds": 3.5}
        self.warp = {"clipId": "a1", "enabled": True, "available": True, "reason": "", "sourceDuration": 4.0,
                     "sourceStart": 1.0, "sourceEnd": 4.0, "startBeat": 8.0, "lengthBeats": 6.0, "offsetBeats": 2.0,
                     "anchors": [{"sourceSeconds": 0.0, "targetBeat": 0.0}, {"sourceSeconds": 4.0, "targetBeat": 8.0}]}
        self.harmony = {"chords": [{"id": "12" * 16, "symbol": "A#maj7/F", "startBeat": 4, "endBeat": 8,
                                   "root": 10, "quality": "major7", "inversion": 1, "bass": 5, "pitchClasses": [5, 9, 10, 2]}],
                        "keys": [{"beat": 4, "root": 10, "scale": "major", "pitchClasses": [10, 0, 2, 3, 5, 7, 9]}]}
        self.harmony_part = {"style": "arp", "octave": 4, "velocity": 91, "stepBeats": 0.5, "gate": 0.75}
        self.drum_rack = {"instanceId": "rack1", "pads": [{"note": 42, "name": "Hat", "gainDb": -6, "choke": 1,
                                                           "startSeconds": 0.03, "endSeconds": 0.12, "missing": False}]}
        self.drum_pattern = {"id": "45" * 16, "name": "Beat", "stepCount": 16, "stepBeats": 0.25, "lengthBeats": 4,
                             "swing": 0, "references": 1, "lanes": [{"note": 42, "cycle": 3, "steps": [
                                 {"index": 1, "velocity": 90, "repeats": 2, "offset": 0, "gate": 0.8}]}]}
        self.multi_pattern = {
            "id": "89" * 16, "name": "Hook", "color": "#6c83ca", "lengthBeats": 16.0, "instanceCount": 2,
            "lanes": [{"trackId": "t1", "notes": [{"pitch": 60, "startBeat": 0.0, "lengthBeats": 1.0, "velocity": 100}]}],
        }
        self.groove = {"id": "67" * 16, "name": "Pocket", "sourceType": "audio", "grid": .25, "stepCount": 8, "filled": 1,
                       "cells": [{"index": 5, "offset": .01, "velocity": 117}]}
        self.midi_takes = {"clipId": "c1", "editable": True,
                          "takes": [{"takeId": 1, "lap": 2, "name": "Phrase", "complete": True, "startBeat": 8, "endBeat": 12,
                                     "notes": [{"pitch": 70, "startBeat": .5, "lengthBeats": 1, "velocity": 88}]}],
                          "sections": [{"takeId": 1, "startBeat": 8, "endBeat": 12}]}
        self.cache = {}
        self.drop_replies = set()
        self.mock_host = Mock(spec=server.HostClient)
        self.mock_host.request.side_effect = self.reply
        self.host_patch = patch.object(server, "host", self.mock_host)
        self.host_patch.start()
        self.addCleanup(self.host_patch.stop)

    def reply(self, method, params, *, expected_revision=None, request_id=None):
        if request_id in self.cache:
            previous_method, previous_params, previous_revision, response = self.cache[request_id]
            self.assertEqual((method, params, expected_revision), (previous_method, previous_params, previous_revision))
            return copy.deepcopy(response)
        if method == "session.get":
            result = copy.deepcopy(self.state)
        elif method == "audio.devices":
            result = {"types": [{"name": "Windows Audio", "outputs": ["Speakers"], "inputs": ["Mic"]}],
                      "current": {"type": "Windows Audio", "output": "Speakers", "input": "Mic", "sampleRate": 48000,
                                  "bufferSize": 480, "availableSampleRates": [48000], "availableBufferSizes": [480],
                                  "outputLatencyMs": 10, "inputLatencyMs": 10, "systemDefaultOutput": "Speakers", "isVirtual": False}}
        elif method == "audio.set":
            result = {"type": params.get("type", "Windows Audio"), "output": params.get("output", "Speakers"),
                      "input": params.get("input", "Mic"), "sampleRate": params.get("sampleRate", 48000),
                      "bufferSize": params.get("bufferSize", 480)}
        elif method == "audio.test_tone":
            result = {"played": True, "device": "Speakers"}
        elif method in ("clip.crossfade_preview", "clip.crossfade"):
            if method == "clip.crossfade":
                if expected_revision != self.state["revision"]:
                    return {"id": request_id, "ok": False, "revision": self.state["revision"],
                            "error": "Project changed; read state again"}
                self.state["revision"] += 1
            result = {"leftClipId": params["leftClipId"], "rightClipId": params["rightClipId"], "curve": params["curve"],
                      "startBeat": 1.9, "endBeat": 2.1, "startSeconds": .95, "endSeconds": 1.05,
                      "lengthMs": 100, "requestedMs": params.get("lengthMs", 100), "clamped": False}
        elif method.startswith("monitor."):
            self.assertIsNone(expected_revision)
            monitor = self.__dict__.setdefault("monitor_state", {
                "mode": "stereo", "levelDb": 0, "dim": False, "dimDb": -20, "cut": False, "referenceOn": False,
                "referenceMatch": True, "referenceOffsetSeconds": 0, "reference": None, "mixLufs": None, "referenceGainDb": 0})
            if method == "monitor.set":
                monitor.update(params)
            elif method == "monitor.listen":
                current = [] if params.get("clear") or params.get("exclusive") else list(monitor.get("listening", []))
                if params.get("trackId") and params.get("enabled"):
                    current.append(params["trackId"])
                monitor["listening"] = current
            elif method == "monitor.reference_load":
                monitor["reference"] = {"name": "ref.wav", "path": params["path"], "durationSeconds": 180, "lufs": -9.5}
            elif method == "monitor.reference_clear":
                monitor.update(reference=None, referenceOn=False)
            result = copy.deepcopy(monitor)
        elif method in ("eq.match_status", "eq.match_learn"):
            self.assertIsNone(expected_revision)
            result = {"instanceId": params["instanceId"], "learning": bool(params.get("enabled")), "learnedSeconds": 12.0, "monitorReference": None}
        elif method in ("track.delay", "track.solo_safe", "eq.match_apply"):
            self.assertEqual(expected_revision, self.state["revision"])
            self.state["revision"] += 1
            result = {"track.delay": lambda: {"trackId": params["trackId"], "delayMs": params["ms"]},
                      "track.solo_safe": lambda: {"trackId": params["trackId"], "soloSafe": params["enabled"]},
                      "eq.match_apply": lambda: {"reference": "ref.wav", "levelOffsetDb": 2.5, "curve": [],
                                                 "bands": [{"band": i + 1, "gainDb": 1.0} for i in range(8)]}}[method]()
        elif method in ("mixer.snapshots", "mixer.snapshot_diff"):
            self.assertIsNone(expected_revision)
            result = {"snapshots": [{"id": "mix-1", "name": "Verse", "createdAt": 1, "tracks": 2, "plugins": 3}], "activeId": "mix-1"}                 if method == "mixer.snapshots" else {"matches": False, "steps": 2, "skipped": [],
                                                     "changes": [{"trackId": "t1", "trackName": "Vox", "field": "gainDb", "current": -3, "stored": 0}]}
        elif method.startswith("mixer.snapshot_"):
            self.assertEqual(expected_revision, self.state["revision"])
            self.state["revision"] += 1
            result = {"mixer.snapshot_save": {"snapshotId": params.get("snapshotId", "mix-2"), "name": params.get("name", "快照 2")},
                      "mixer.snapshot_recall": {"snapshotId": params.get("snapshotId"), "name": "Verse", "applied": 4,
                                                "skipped": [{"track": "Vox", "item": "gainDb", "reason": "automated"}]},
                      "mixer.snapshot_rename": {"snapshotId": params.get("snapshotId"), "name": params.get("name")},
                      "mixer.snapshot_delete": True}[method]
        elif method == "routing.latency":
            self.assertIsNone(expected_revision)
            result = {"sampleRate": 48000, "totalSamples": 1536, "tracks": [
                {"trackId": "t1", "plugins": [{"instanceId": "p1", "name": "Look-ahead", "latencySamples": 1024}]},
                {"trackId": "t2", "plugins": [{"instanceId": "p2", "name": "EQ", "latencySamples": 0},
                                              {"instanceId": "p3", "name": "Linear EQ", "latencySamples": 1536}]}]}
        elif method == "plugins.list":
            result = copy.deepcopy(self.plugins)
        elif method == "plugin.parameters":
            result = copy.deepcopy(self.parameters)
        elif method == "track.automation_mode":
            if expected_revision is not None:
                self.state['revision'] += 1
            result = [{'trackId': params.get('trackId', 't1'), 'mode': params.get('mode', 'read'), 'glideMs': params.get('glideMs', 50)}]
        elif method == "automation.params":
            result = copy.deepcopy(self.automation_params)
        elif method == "plugin.state":
            result = {"type": "4osc", "properties": {"waveShape1": 1, "reverbOn": False, "delay": 1.0}}
        elif method == "takes.get":
            result = self.take_stack
        elif method == "midi_takes.get":
            result = self.midi_takes
        elif method == "track_versions.get":
            result = {"trackId": params["trackId"], "revision": self.state["revision"],
                      "activeVersionId": "original", "selectedVersionId": params.get("versionId", "original"),
                      "versions": [{"id": "original", "name": "A", "midiClips": 1, "audioClips": 0, "related": []},
                                   {"id": "a" * 32, "name": "B", "midiClips": 0, "audioClips": 1,
                                    "related": [{"trackId": "t1", "name": "Lead", "versionId": "a" * 32, "active": False,
                                                 "editable": True, "sourceVersionId": "original"}]}],
                      "clips": [{"clipId": "c1", "name": "Lead", "kind": "midi", "startBeat": 4, "endBeat": 8, "muted": False}]}
        elif method == "macro.get":
            result = {"trackId": params["trackId"], "revision": self.state["revision"], "editable": True,
                      "macros": [{"id": "mc1", "name": "Brightness", "value": .4, "base": .4, "default": .5,
                                  "automated": False, "automationParam": "macro:mc1",
                                  "mappings": [{"instanceId": "p1", "parameterId": "cutoff", "device": "Serum", "name": "Cutoff",
                                                "from": .8, "to": .2, "curve": "ease_out", "available": True, "valueText": "250 Hz"}]}],
                      "variations": [{"id": "c" * 32, "name": "Verse", "macros": 1}]}
        elif method == "articulation.map_get":
            result = {"trackId": params["trackId"], "revision": self.state["revision"],
                      "slots": [{"id": 11, "name": "长音", "kind": "key", "channel": 0, "number": 24, "value": 96}]}
        elif method == "articulation.clip_get":
            result = {"clipId": params["clipId"], "trackId": "t1", "revision": self.state["revision"],
                      "lane": {"initialId": 11, "changes": [{"beat": 1.5, "id": 11}], "truncated": False}}
        elif method == "rack.preview_note":
            result = {"rackId": params["rackId"], "position": params.get("position", 0), "revision": self.state["revision"],
                      "routes": [{"branchId": "b1", "name": "Bass", "accepted": True,
                                  "pitch": params["pitch"] - 12, "velocity": params["velocity"], "audible": True}]}
        elif method == "midi.recall_preview":
            result = {"trackId": params["trackId"], "revision": self.state["revision"], "droppedEvents": False,
                      "performances": [{"id": "19", "mode": "cursor", "noteCount": 1, "ageSeconds": 2.1}],
                      "selectedId": "19", "previewId": "9" * 32, "mode": "cursor", "closedNotes": False,
                      "clips": [{"channel": 1, "startBeat": 8.0, "endBeat": 8.5, "overlapClipIds": ["c1"],
                                 "passes": [{"lap": 1, "noteCount": 1, "controllerCount": 2,
                                             "notes": [{"pitch": 60, "beat": 8.0, "length": .5, "velocity": 100}]}]}]}
        elif method == "warp.get":
            result = self.warp
        elif method == "audio.transients":
            result = {"status": "ready", "sourceVersion": "asset-1", "startSeconds": .25, "endSeconds": 2.0,
                      "limited": False, "markers": [{"sourceSeconds": .63, "beat": 1.26, "strength": .92, "editable": True}]}
        elif method in ("audio.transient_preview", "audio.transient_apply"):
            pads = params["mode"] == "pads"
            if method == "audio.transient_apply":
                if expected_revision != self.state["revision"]:
                    return {"id": request_id, "ok": False, "revision": self.state["revision"], "error": "Project changed; read state again"}
                if not pads:
                    self.state["revision"] += 1
            slice_edit = pads or params["mode"] == "slice"
            result = {"mode": params["mode"], "sourceVersion": "asset-1", "canApply": True,
                      "positions": [{"sourceSeconds": .63, "beforeBeat": 1.26, "targetBeat": 1.26 if slice_edit else 1.25,
                                     "status": "slice" if slice_edit else "aligned"}]}
            if slice_edit:
                result["sliceCount"] = 2
            if pads:
                note = params["firstNote"]
                result.update(sampleRate=48000, muteSource=params["muteSource"], pads=[
                    {"note": note, "startBeat": 0, "endBeat": 1.26, "frames": 30240},
                    {"note": note + 1, "startBeat": 1.26, "endBeat": 4, "frames": 65760}])
                if method == "audio.transient_apply":
                    result["jobId"] = "p1"
            elif slice_edit:
                if method == "audio.transient_apply":
                    result["clipIds"] = ["a1", "a2"]
            else:
                result.update(added=1, moved=1, conflicts=0,
                              anchors=[{"sourceSeconds": 0, "targetBeat": 0}, {"sourceSeconds": .63, "targetBeat": 1.25}])
                if params["mode"] == "groove":
                    result["grooveId"] = params["grooveId"]
        elif method.startswith("groove."):
            if method in ("groove.capture", "groove.midi_apply", "groove.rename", "groove.remove"):
                if expected_revision != self.state["revision"]:
                    return {"id": request_id, "ok": False, "revision": self.state["revision"], "error": "Project changed; read state again"}
                self.state["revision"] += 1
            if method == "groove.get":
                result = self.groove if "grooveId" in params else [{k: v for k, v in self.groove.items() if k != "cells"}]
            elif method in ("groove.capture_preview", "groove.capture"):
                result = {**self.groove, "name": params["name"], "id": self.groove["id"] if method == "groove.capture" else ""}
            elif method in ("groove.midi_preview", "groove.midi_apply"):
                result = {"grooveId": self.groove["id"], "changed": 1, "canApply": True,
                          "clips": [{"clipId": "c1", "name": "Bass", "lengthBeats": 4, "moved": 1, "accented": 1, "changed": 1,
                                     "blocked": 0, "positions": [{"index": 2, "pitch": 64, "beforeBeat": 1.25, "targetBeat": 1.26,
                                                                 "lengthBeats": .2, "beforeVelocity": 90, "velocity": 96,
                                                                 "status": "moved"}]}]}
            else:
                result = True
        elif method == "audio.peaks":
            result = {"channels": 1, "peaks": [-0.3, 0.5] * params["points"]}
        elif method == "tempo.convert":
            result = [{"beat": 4.0, "seconds": 2.0, "bpm": 120.0}]
        elif method == "section.preview":
            result = {"startBeat": 0, "endBeat": 3.5, "bar": 1, "affectedClips": 4, "newClips": 2,
                      "splitClips": 2, "automationLanes": 1, "addedMarkers": 0}
        elif method == "chain.preview":
            result = self.chain_plan
        elif method == "scene.get":
            result = {"scenes": self.state.get("scenes", []),
                      "followSeed": self.state.get("sceneFollowSeed", 0),
                      "playback": {"overrides": ["t1"], "activeSceneId": self.state.get("activeSceneId"),
                                   "cells": {"scene-midi": {"playing": True, "queued": None, "phaseBeat": 0.25}},
                                   "capture": None}}
        elif method == "harmony.get":
            result = {**self.harmony, "qualities": [{"id": "major7", "suffix": "maj7", "toneCount": 4}], "scales": ["major"]}
        elif method == "harmony.preview":
            result = {"startBeat": 4, "endBeat": 8, "part": self.harmony_part,
                      "notes": [{"pitch": 65, "startBeat": 0, "lengthBeats": 0.375, "velocity": 91}]}
        elif method in ("drum.rack_get", "sampler.get"):
            result = self.drum_rack
        elif method == "drum.kit_list":
            result = [{"id": 808, "name": "808"}, {"id": 909, "name": "909"}]
        elif method == "sampler.slice_preview":
            result = {"status": "ready", "markers": [0.1, 0.5]}
        elif method == "drum.pattern_get":
            result = self.drum_pattern if params else [{k: v for k, v in self.drum_pattern.items() if k != "lanes"}]
        elif method == "pattern.get":
            if params and "patternId" in params:
                result = self.multi_pattern
            else:
                result = [{
                    **{k: v for k, v in self.multi_pattern.items() if k != "lanes"},
                    "lanes": [{"trackId": l["trackId"], "noteCount": len(l["notes"])} for l in self.multi_pattern["lanes"]],
                }]
        elif method == "drum.pattern_preview":
            result = {"pattern": self.drum_pattern, "notes": [{"pitch": 42, "startBeat": 0.25, "lengthBeats": 0.1, "velocity": 90}]}
        elif method == "preset.list":
            result = {"presets": [self.sound, {**self.sound, "name": "Room FX", "kind": "effects", "favorite": False}], "unreadable": 0}
        elif method == "jobs.get":
            result = copy.deepcopy(self.jobs[0])
            if len(self.jobs) > 1:
                self.jobs.pop(0)
        elif method == "mix.analyze":
            result = {"jobId": "mix-job-1", "kind": "mix", "running": True, "revision": self.state["revision"]}
        elif method == "mix.get_plan":
            result = {"hasPlan": True, "jobId": params.get("jobId", "mix-job-1"), "revision": self.state["revision"],
                      "stale": False, "applied": False, "plan": {"goal": "balanced", "changes": [{"id": "gain:t1"}]}}
        elif method == "cue.get":
            cue_obj = {
                "id": "cue-1", "name": "Cue 1", "color": "#38bdf8", "gainDb": 0.0, "muted": False,
                "output": {"channels": [3, 4]}, "clickDb": -6.0,
                "sends": [{"id": "cs1", "trackId": "t1", "db": -3.0, "pan": 0.25, "preFader": True, "enabled": True, "automated": False}],
            }
            if params and "cueId" in params:
                result = cue_obj
            else:
                result = {"cues": [cue_obj], "cueListen": None, "metronomeTarget": "both",
                          "outputChannelNames": ["Out 1", "Out 2", "Out 3", "Out 4"]}
        elif method == "cue.listen":
            self.assertIsNone(expected_revision)
            result = {"cueListen": params.get("cueId")}
        elif method == "logical.presets":
            self.assertIsNone(expected_revision)
            result = {"factory": [{"name": "删除弱力度幽灵音", "mode": "delete", "conditions": [{"property": "velocity", "op": "lt", "value": 20}], "actions": [], "description": "删除力度低于 20 的弱音符"}],
                      "user": getattr(self, "logical_user_presets", [])}
        elif method == "logical.preset_save":
            self.assertIsNone(expected_revision)
            saved = {"name": params["name"], **params["preset"]}
            self.logical_user_presets = [p for p in getattr(self, "logical_user_presets", []) if p["name"] != params["name"]] + [saved]
            result = saved
        elif method == "logical.preset_delete":
            self.assertIsNone(expected_revision)
            self.logical_user_presets = [p for p in getattr(self, "logical_user_presets", []) if p["name"] != params["name"]]
            result = {"deleted": True, "name": params["name"]}
        elif method == "midi.logical" and (params.get("preview") or params.get("mode") == "select"):
            self.assertIsNone(expected_revision)
            result = {"changed": 0 if params.get("mode") == "select" else 1,
                      "clips": [{"clipId": t["clipId"], "matched": [0],
                                 **({"notes": [{"pitch": 72, "startBeat": 0.0, "lengthBeats": 0.5, "velocity": 100}]} if params.get("preview") else {})}
                                for t in params.get("targets", [])],
                      "matchedCount": len(params.get("targets", [])),
                      "clamped": 0,
                      "revision": self.state["revision"]}
        elif method == "modulator.get":
            self.assertIsNone(expected_revision)
            result = {
                "trackId": params["trackId"],
                "modulators": getattr(self, "mock_modulators", []),
                "revision": self.state["revision"],
            }
        elif method == "chordpads.get":
            self.assertIsNone(expected_revision)
            default_pads = [
                {"root": 0, "quality": "major", "inversion": 0, "bass": None, "symbol": "C"},
                {"root": 2, "quality": "minor", "inversion": 0, "bass": None, "symbol": "Dm"},
                {"root": 4, "quality": "minor", "inversion": 0, "bass": None, "symbol": "Em"},
                {"root": 5, "quality": "major", "inversion": 0, "bass": None, "symbol": "F"},
                {"root": 7, "quality": "major", "inversion": 0, "bass": None, "symbol": "G"},
                {"root": 9, "quality": "minor", "inversion": 0, "bass": None, "symbol": "Am"},
                {"root": 11, "quality": "diminished", "inversion": 0, "bass": None, "symbol": "Bdim"},
                {"root": 7, "quality": "dominant7", "inversion": 0, "bass": None, "symbol": "G7"},
            ]
            result = {
                "trackId": params["trackId"],
                "enabled": False,
                "pads": default_pads,
                "triggerNote": 36,
                "octave": 4,
                "voiceLeading": True,
                "spread": "close",
                "bass": True,
                "strumMs": 0,
                "latencySamples": 0,
                "revision": self.state["revision"],
                **getattr(self, "mock_chordpads", {}),
            }
        elif method == "chordpads.suggest":
            self.assertIsNone(expected_revision)
            r = params.get("root", 0)
            sc = params.get("scale", "major")
            st = params.get("style", "triads")
            result = {
                "pads": [
                    {"root": r, "quality": "minor7" if (sc == "minor" and st == "sevenths") else ("minor" if sc == "minor" else ("major7" if st == "sevenths" else "major")), "inversion": 0, "bass": None, "symbol": "C"},
                ] * 8
            }
        elif method == "chordpads.trigger":
            self.assertIsNone(expected_revision)
            result = {
                "pad": params["pad"],
                "notes": [48, 60, 64, 67] if params.get("on") else [],
            }
        else:
            if method == "warp.set" and expected_revision != self.state["revision"]:
                return {"id": request_id, "ok": False, "revision": self.state["revision"],
                        "error": "Project changed; read state again"}
            if method == "chain.save" and expected_revision != self.state["revision"]:
                return {"id": request_id, "ok": False, "revision": self.state["revision"],
                        "error": "Project changed; read state again"}
            if method == "midi.recall_apply" and expected_revision != self.state["revision"]:
                return {"id": request_id, "ok": False, "revision": self.state["revision"], "error": "Project changed; read state again"}
            if method.startswith("track_versions.") and expected_revision != self.state["revision"]:
                return {"id": request_id, "ok": False, "revision": self.state["revision"], "error": "Project changed; read state again"}
            if method.startswith(("macro.", "rack.", "articulation.")) and expected_revision != self.state["revision"]:
                return {"id": request_id, "ok": False, "revision": self.state["revision"], "error": "Project changed; read state again"}
            if method.startswith(("scene.", "harmony.", "drum.")) and expected_revision != self.state["revision"]:
                return {"id": request_id, "ok": False, "revision": self.state["revision"],
                        "error": "Project changed; read state again"}
            self.assertEqual(expected_revision, self.state["revision"])
            result = {"track.add": {"trackId": "t2"}, "track.duplicate": {"trackId": "t2"}, "midi.add": {"clipId": "c2"},
                      "clip.duplicate": {"clipId": "c2"}, "clip.split": {"clipIds": ["left", "right"]},
                      "audio.import": {"clipId": "a2"}, "plugin.load": {"instanceId": "p2"},
                      "plugin.builtin": {"instanceId": "p2"}, "plugins.scan": {"jobId": "j1"},
                      "routing.send_set": {"sendId": "s1"},
                      "plugins.scan_folder": {"jobId": "j1"}, "render.start": {"jobId": "j1"},
                      "render.cue": {"jobId": "j1"},
                      "render.stems": {"jobId": "s1", "total": 3},
                      "track.freeze": {"jobId": "f1"}, "track.bounce": {"jobId": "f1"},
                      "takes.import": {"clipId": "a2", "takeId": 2}, "takes.choose": self.take_stack,
                      "midi_takes.choose": self.midi_takes, "midi_takes.rename": self.midi_takes,
                      "midi.recall_apply": {"trackId": "t1", "clipIds": ["c2"], "mode": "cursor"},
                      "track_versions.create": {"versionId": "a" * 32, "active": [{"trackId": "t1", "versionId": "a" * 32}]},
                      "track_versions.activate": {"active": params.get("targets")},
                      "track_versions.copy_clips": {"trackId": "t1", "clipIds": ["c2"]},
                      "macro.configure": {"macroId": "mc1"}, "macro.set": {"macroId": "mc1", "value": params.get("value")},
                      "macro.capture_variation": {"variationId": "c" * 32},
                      "articulation.map_set": {"slots": [{**slot, "id": slot.get("id", 12)} for slot in params.get("slots", [])]},
                      "articulation.marker_set": {"initialId": 11, "changes": [{"beat": params.get("beat"), "id": params.get("id")}],
                                                  "truncated": False},
                      "rack.create": {"rackId": "r1", "branchId": "b1"},
                      "rack.branch_add": {"branchId": "b2"},
                      "warp.enable": self.warp, "warp.disable": {**self.warp, "enabled": False, "anchors": []},
                      "warp.set": {**self.warp, "anchors": params.get("anchors")},
                      "chain.save": {**self.chain, "steps": params.get("steps"), "name": params.get("name")},
                      "chain.play": self.chain_playback, "chain.flatten": {"path": "C:/Order/project.aimusic", "plan": self.chain_plan},
                      "scene.save": {"sceneId": "3" * 32}, "scene.cell_set": {"clipId": "scene-midi"},
                      "scene.follow_set": {"enabled": True, "actionA": params.get("actionA", params.get("action", "next")),
                                           "actionB": params.get("actionB", "none"), "chanceA": params.get("chanceA", 1.0),
                                           "chanceB": 1.0 - params.get("chanceA", 1.0),
                                           **({"linked": params.get("linked", True), "followBeats": params.get("followBeats", 4.0),
                                               "loops": params.get("loops", 1)} if "trackId" in params else {"bars": params.get("bars", 1)}),
                                           "jumpIndexA": params.get("jumpIndexA", params.get("jumpIndex", 0)),
                                           "jumpIndexB": params.get("jumpIndexB", 0), "quantize": params.get("quantize", "none")},
                      "scene.follow_seed": {"seed": params.get("seed", 123456789)},
                      "midi.note_chance_set": {"clipId": params.get("clipId", "c1"), "seed": params.get("seed", 42),
                                               "changedNotes": len(params.get("noteIndices") or [0]), "noteCount": 1},
                      "midi.logical": {"changed": len(params.get("targets", [])),
                                       "clips": [{"clipId": t.get("clipId", "c1"), "matched": [0], "noteIds": ["nid-1"]} for t in params.get("targets", []) if isinstance(t, dict)],
                                       "matchedCount": len(params.get("targets", [])),
                                       "clamped": 0,
                                       "revision": self.state["revision"] + 1},
                      "scene.launch": {"beat": 4, "clipCount": 1}, "scene.stop": {"beat": 5, "clipCount": 0},
                      "scene.capture_begin": {"state": "recording", "startBeat": 4, "lengthBeats": 0, "clipCount": 0, "error": ""},
                      "scene.capture_end": {"state": "ready", "startBeat": 4, "lengthBeats": 2, "clipCount": 1, "error": ""},
                      "scene.capture_write": {"clipIds": ["written"], "startBeat": 24},
                      "harmony.replace": self.harmony, "harmony.generate": {"clipId": "c2", "noteCount": 8, "linked": params.get("linked")},
                      "harmony.part_set": {"clipId": "c2", "noteCount": 1}, "harmony.stamp": {"clipId": "c1", "noteCount": 4},
                      "harmony.audition": {"pitches": [65, 69, 70, 74]},
                      "drum.pad_set": self.drum_rack, "drum.pad_remove": {**self.drum_rack, "pads": []},
                      "drum.pad_audition": {"note": params.get("note")},
                      "sampler.load": {"trackId": "t1", "sampler": self.drum_rack},
                      "drum.kit_load": self.drum_rack,
                      "drum.outputs_activate": {"instanceId": "rack1", "outputBuses": [
                          {"index": 1, "name": "Pad 2", "channels": 2, "enabled": True, "trackId": "out1"}]},
                      "drum.pad_send_set": {"sendId": "pad-send", "trackId": "out1"},
                      "drum.pattern_save": self.drum_pattern, "drum.pattern_clone": {**self.drum_pattern, "id": "67" * 16},
                      "drum.pattern_place": {"clipId": "drum-clip", "noteCount": 10, "linked": params.get("linked")},
                      "drum.pattern_detach": {"clipId": params.get("clipId")},
                      "pattern.save": {
                          **self.multi_pattern,
                          "id": params.get("patternId", self.multi_pattern["id"]),
                          "name": params.get("name", self.multi_pattern["name"]),
                          "color": params.get("color", self.multi_pattern["color"]),
                          "lengthBeats": params.get("lengthBeats", self.multi_pattern["lengthBeats"]),
                      },
                      "pattern.lane_set": self.multi_pattern,
                      "pattern.lane_remove": {**self.multi_pattern, "lanes": []},
                      "pattern.place": {
                          "patternId": params.get("patternId", self.multi_pattern["id"]),
                          "instanceId": "aa" * 16,
                          "lengthBeats": 16.0,
                          "clipIds": ["pc1"],
                          **({"startBeat": params["startBeat"]} if "startBeat" in params else {"sceneId": params.get("sceneId", "3" * 32)}),
                      },
                      "pattern.move_instance": {
                          "patternId": self.multi_pattern["id"], "instanceId": params.get("instanceId", "aa" * 16),
                          "startBeat": params.get("startBeat", 8.0), "lengthBeats": 16.0, "clipIds": ["pc1"],
                      },
                      "pattern.duplicate_instance": {
                          "patternId": self.multi_pattern["id"], "instanceId": "bb" * 16,
                          "startBeat": params.get("startBeat", 16.0), "lengthBeats": 16.0, "clipIds": ["pc2"],
                      },
                      "pattern.trim_instance": {
                          "patternId": self.multi_pattern["id"], "instanceId": params.get("instanceId", "aa" * 16),
                          "startBeat": params.get("startBeat") if params.get("startBeat") is not None else 2.0,
                          "endBeat": params.get("endBeat") if params.get("endBeat") is not None else 10.0,
                          "lengthBeats": (params.get("endBeat") if params.get("endBeat") is not None else 10.0)
                                         - (params.get("startBeat") if params.get("startBeat") is not None else 2.0),
                          "offsetBeats": params.get("startBeat") if params.get("startBeat") is not None else 2.0,
                          "clipIds": ["pc1"],
                      },
                      "pattern.remove_instance": {
                          "patternId": self.multi_pattern["id"], "instanceId": params.get("instanceId", "aa" * 16),
                          "removedClips": 2,
                      },
                      "pattern.make_unique": {
                          "patternId": "cc" * 16, "instanceId": params.get("instanceId", "aa" * 16),
                          "clipIds": ["pc1"],
                          "pattern": {**self.multi_pattern, "id": "cc" * 16, "name": params.get("name", "Hook (Unique)"), "instanceCount": 1},
                      },
                      "pattern.detach": {"instanceId": params.get("instanceId", "aa" * 16), "clipIds": ["pc1"]},
                      "pattern.remove": {"patternId": params.get("patternId", self.multi_pattern["id"])},
                      "pattern.from_clips": {
                          "patternId": "dd" * 16, "instanceId": "ee" * 16, "startBeat": 0.0, "lengthBeats": 4.0,
                          "clipIds": ["pc1"],
                          "pattern": {**self.multi_pattern, "id": "dd" * 16, "name": params.get("name", "Pattern 1"),
                                      "lengthBeats": 4.0, "instanceCount": 1},
                      },
                      "preset.save": self.sound, "preset.update": self.sound,
                      "preset.apply": {"trackId": "t1", "instanceIds": ["p1"], "versionDifferences": []},
                      "marker.set": self.marker, "marker.jump": self.marker, "marker.loop": self.marker,
                      "section.apply": {"startBeat": 0, "endBeat": 3.5, "bar": 1, "affectedClips": 4, "newClips": 2,
                                        "splitClips": 2, "automationLanes": 1, "addedMarkers": 0,
                                        "marker": {**self.marker, "startBeat": 0, "endBeat": 3.5}},
                      "track.polarity": {"trackId": params.get("trackId"), "polarityInverted": params.get("inverted")},
                      "track.enable": {"trackId": params.get("trackId"), "enabled": params.get("enabled", True)},
                      "cue.add": {"id": "cue-1", "name": params.get("name", "Cue 1"), "color": params.get("color", "#38bdf8"),
                                  "gainDb": 0.0, "muted": False, "output": None, "clickDb": None, "sends": []},
                      "cue.set": {"id": params.get("cueId", "cue-1"), "name": params.get("name", "Cue 1"),
                                  "color": params.get("color", "#38bdf8"), "gainDb": params.get("gainDb", 0.0),
                                  "muted": params.get("muted", False), "output": params.get("output"),
                                  "clickDb": params.get("clickDb"), "sends": []},
                      "cue.remove": {"removed": params.get("cueId", "cue-1")},
                      "cue.send_set": {"id": "cs1", "cueId": params.get("cueId", "cue-1"), "trackId": params.get("trackId", "t1"),
                                       "db": params.get("db", 0.0), "pan": params.get("pan", 0.0),
                                       "preFader": params.get("preFader", True), "enabled": params.get("enabled", True), "automated": False},
                      "cue.copy_main": {"id": params.get("cueId", "cue-1"), "name": "Cue 1", "color": "#38bdf8",
                                        "gainDb": 0.0, "muted": False, "output": None, "clickDb": None,
                                        "sends": [{"id": "cs1", "trackId": "t1", "db": -3.0, "pan": 0.0, "preFader": True, "enabled": True, "automated": False}]},
                      "transport.metronome_target": {"metronomeTarget": params.get("target", "both")},
                      "mix.audition": {"active": True, "jobId": params.get("jobId", "mix-job-1"),
                                       "mode": params.get("mode", "after"), "loudnessMatch": params.get("loudnessMatch", True),
                                       "compensationDb": -1.4},
                      "mix.audition_stop": {"active": False, "jobId": "", "mode": "off", "loudnessMatch": True,
                                            "compensationDb": 0.0},
                      "mix.apply": {"jobId": params.get("jobId", "mix-job-1"),
                                    "appliedChanges": len(params.get("changeIds") or ["gain:t1", "pan:t1"]),
                                    "insertedDevices": 1},
                      "modulator.configure": {
                          "modulatorId": params.get("modulatorId", "mod1"),
                          "modulator": {
                              "id": params.get("modulatorId", "mod1"),
                              "type": params.get("type", "lfo"),
                              "name": params.get("name", "LFO 1"),
                              "enabled": params.get("enabled", True),
                              "bipolar": params.get("bipolar", params.get("settings", {}).get("bipolar", params.get("type", "lfo") == "lfo")),
                              "targets": params.get("targets", []),
                              "value": 0.0,
                              **params.get("settings", {}),
                          },
                          "revision": self.state["revision"] + 1,
                      },
                      "modulator.remove": {"trackId": params.get("trackId", "t1"), "modulatorId": params.get("modulatorId", "mod1")},
                      "chordpads.set": {
                          "trackId": params.get("trackId", "t1"),
                          "enabled": params.get("enabled", False),
                          "pads": params.get("pads", [{"root": 0, "quality": "major", "inversion": 0, "bass": None, "symbol": "C"}]),
                          "triggerNote": params.get("triggerNote", 36),
                          "octave": params.get("octave", 4),
                          "voiceLeading": params.get("voiceLeading", True),
                          "spread": params.get("spread", "close"),
                          "bass": params.get("bass", True),
                          "strumMs": params.get("strumMs", 0),
                          "latencySamples": 0,
                          "revision": self.state["revision"] + 1,
                      },
                      "project.save": {"path": "C:/Projects/Song"}}.get(method, True)
            if method == "routing.sidechain_set":
                result = params.copy()
            if method == "routing.instrument_outputs_set":
                result = {"instanceId": params["instanceId"], "outputBuses": [
                    {"index": 1, "name": "Aux", "channels": 2, "enabled": 1 in params["busIndices"], "trackId": "out1"}]}
            if method not in ("harmony.audition", "drum.pad_audition", "mix.audition", "mix.audition_stop"):
                self.state["revision"] += 1
        response = {"id": request_id, "ok": True, "revision": self.state["revision"], "result": result}
        self.cache[request_id] = (method, copy.deepcopy(params), expected_revision, response)
        if method in self.drop_replies:
            self.drop_replies.remove(method)
            raise ConnectionResetError("Applied, but reply was lost")
        return copy.deepcopy(response)

    def tool(self, tool_name, /, **arguments):
        result = asyncio.run(server.mcp.call_tool(tool_name, arguments))
        self.assertIsInstance(result, tuple)
        return result[1]

    def calls(self, method=None):
        calls = self.mock_host.request.call_args_list
        return [call for call in calls if method is None or call.args[0] == method]

    def mutations(self):
        return [call for call in self.calls() if call.kwargs["expected_revision"] is not None]

    def assert_request(self, method, params):
        call = self.mutations()[-1]
        self.assertEqual(call.args, (method, params))
        self.assertEqual(uuid.UUID(call.kwargs["request_id"]).version, 4)

    def test_catalog_has_206_typed_tools_and_no_old_catchall(self):
        tools = {tool.name: tool for tool in asyncio.run(server.mcp.list_tools())}
        self.assertEqual(len(tools), 288)
        self.assertTrue({'players.list', 'players.create', 'players.set', 'players.regenerate',
                         'players.convert', 'players.generate',
                         'tempo.detect_curve', 'tempo.adapt_to_clip', 'tempo.conform_clip',
                         'track.polarity', 'track.enable', 'mix.analyze', 'mix.get_plan', 'mix.audition', 'mix.apply',
                         'cue.get', 'cue.add', 'cue.set', 'cue.remove', 'cue.send_set', 'cue.copy_main',
                         'cue.listen', 'transport.metronome_target', 'render.cue',
                         'scene.follow_set', 'scene.follow_seed', 'midi.note_chance_set',
                         'midi_logical', 'midi_logical_presets', 'midi_logical_preset_save', 'midi_logical_preset_delete',
                         'modulator_get', 'modulator_configure', 'modulator_remove',
                         'chordpads_get', 'chordpads_set', 'chordpads_suggest', 'chordpads_trigger',
                         'pattern.get', 'pattern.save', 'pattern.lane_set', 'pattern.lane_remove',
                         'pattern.place', 'pattern.move_instance', 'pattern.duplicate_instance',
                         'pattern.trim_instance', 'pattern.remove_instance', 'pattern.make_unique',
                         'pattern.detach', 'pattern.remove', 'pattern.from_clips'} <= set(tools))
        self.assertTrue(tools['modulator_get'].annotations.readOnlyHint)
        self.assertTrue(tools['chordpads_get'].annotations.readOnlyHint)
        self.assertTrue(tools['chordpads_suggest'].annotations.readOnlyHint)
        self.assertFalse(tools['chordpads_set'].annotations.readOnlyHint)
        self.assertFalse(tools['chordpads_trigger'].annotations.readOnlyHint)
        self.assertFalse(tools['modulator_configure'].annotations.readOnlyHint)
        self.assertFalse(tools['modulator_remove'].annotations.readOnlyHint)
        self.assertTrue(tools['midi_logical_presets'].annotations.readOnlyHint)
        self.assertFalse(tools['midi_logical'].annotations.readOnlyHint)
        self.assertFalse(tools['midi_logical_preset_save'].annotations.readOnlyHint)
        self.assertFalse(tools['midi_logical_preset_delete'].annotations.readOnlyHint)
        self.assertTrue(tools['cue.get'].annotations.readOnlyHint)
        self.assertFalse(tools['cue.listen'].annotations.readOnlyHint)
        self.assertFalse(tools['cue.add'].annotations.readOnlyHint)
        self.assertFalse(tools['render.cue'].annotations.readOnlyHint)
        self.assertTrue(tools['pattern.get'].annotations.readOnlyHint)
        self.assertTrue(tools['players.list'].annotations.readOnlyHint)
        self.assertTrue(tools['tempo.detect_curve'].annotations.readOnlyHint)
        self.assertTrue(tools['mix.analyze'].annotations.readOnlyHint)
        self.assertTrue(tools['mix.get_plan'].annotations.readOnlyHint)
        self.assertFalse(tools['mix.audition'].annotations.readOnlyHint)
        self.assertFalse(tools['mix.apply'].annotations.readOnlyHint)
        self.assertFalse(tools['track.polarity'].annotations.readOnlyHint)
        self.assertTrue({'analysis.audio_to_midi','analysis.tempo','analysis.key','get_analysis_job',
                         'cancel_audio_analysis','analysis.apply_midi','analysis.apply_tempo','analysis.apply_key'} <= set(tools))
        self.assertTrue(tools['get_track_automation_mode'].annotations.readOnlyHint)
        self.assertFalse(tools['set_track_automation_mode'].annotations.readOnlyHint)
        self.assertTrue(tools["get_audio_devices"].annotations.readOnlyHint)
        self.assertFalse(tools["set_audio_device"].annotations.readOnlyHint)
        self.assertFalse(tools["play_test_tone"].annotations.readOnlyHint)
        self.assertTrue(tools["get_clip_articulations"].annotations.readOnlyHint)
        self.assertTrue(tools["get_track_articulations"].annotations.readOnlyHint)
        self.assertIn("revision", tools["set_clip_articulation"].inputSchema["required"])
        self.assertIn("revision", tools["set_track_articulations"].inputSchema["required"])
        self.assertTrue(tools["get_midi_takes"].annotations.readOnlyHint)
        self.assertTrue(tools["preview_midi_recall"].annotations.readOnlyHint)
        self.assertTrue(tools["get_track_versions"].annotations.readOnlyHint)
        self.assertIn("revision", tools["edit_track_versions"].inputSchema["required"])
        self.assertTrue(tools["get_track_macros"].annotations.readOnlyHint)
        self.assertIn("revision", tools["edit_track_macros"].inputSchema["required"])
        self.assertIn("revision", tools["edit_track_racks"].inputSchema["required"])
        self.assertTrue(tools["get_track_racks"].annotations.readOnlyHint)
        self.assertTrue(tools["preview_rack_note"].annotations.readOnlyHint)
        self.assertEqual(tools["edit_midi_take"].inputSchema["properties"]["command"]["discriminator"]["propertyName"], "action")
        self.assertTrue(tools["preview_audio_crossfade"].annotations.readOnlyHint)
        self.assertIn("revision", tools["apply_audio_crossfade"].inputSchema["required"])
        self.assertTrue(tools["get_audio_transients"].annotations.readOnlyHint)
        self.assertTrue(tools["preview_transient_edit"].annotations.readOnlyHint)
        transient_schema = tools["apply_transient_edit"].inputSchema
        self.assertIn("source_version", transient_schema["required"])
        self.assertEqual(transient_schema["properties"]["command"]["discriminator"]["propertyName"], "mode")
        self.assertIn("groove", transient_schema["properties"]["command"]["discriminator"]["mapping"])
        for name in ("get_grooves", "preview_groove_capture", "preview_midi_groove"):
            self.assertTrue(tools[name].annotations.readOnlyHint)
        for name in ("save_groove", "apply_midi_groove"):
            self.assertIn("revision", tools[name].inputSchema["required"])
        self.assertTrue(tools["list_sound_presets"].annotations.readOnlyHint)
        self.assertTrue(tools["convert_timeline"].annotations.readOnlyHint)
        self.assertTrue(tools["get_audio_warp"].annotations.readOnlyHint)
        self.assertTrue(tools["get_arrangement_chain"].annotations.readOnlyHint)
        self.assertTrue(tools["get_scene_grid"].annotations.readOnlyHint)
        self.assertTrue(tools["get_harmony"].annotations.readOnlyHint)
        self.assertTrue(tools["preview_harmony_part"].annotations.readOnlyHint)
        for name in ("get_drum_rack", "get_drum_patterns", "preview_drum_pattern"):
            self.assertTrue(tools[name].annotations.readOnlyHint)
        self.assertEqual(tools["place_drum_pattern"].inputSchema["properties"]["destination"]["discriminator"]["propertyName"], "kind")
        self.assertNotIn("edit_project", tools)
        self.assertNotIn("get_session", tools)
        for tool in tools.values():
            self.assertTrue(tool.description)
            self.assertEqual(tool.inputSchema["type"], "object")
            self.assertNotIn("expected_revision", tool.inputSchema.get("properties", {}))
            self.assertNotIn("request_id", tool.inputSchema.get("properties", {}))
        schema = tools["transport"].inputSchema
        self.assertEqual(schema["properties"]["command"]["discriminator"]["propertyName"], "action")
        self.assertEqual(schema["$defs"]["Tempo"]["properties"]["bpm"]["minimum"], 20)
        self.assertEqual(schema["$defs"]["Tempo"]["properties"]["bpm"]["maximum"], 300)
        self.assertEqual(schema["$defs"]["TimeSignature"]["properties"]["denominator"]["enum"], [1, 2, 4, 8, 16])
        note_schema = tools["create_midi_clip"].inputSchema["$defs"]["MidiNote"]["properties"]
        self.assertIn("C4", note_schema["pitch"]["description"])
        self.assertIn("quarter-note beats", note_schema["start_beat"]["description"])
        self.assertEqual(asyncio.run(server.mcp.list_resources()), [])
        self.assertEqual(asyncio.run(server.mcp.list_prompts()), [])

    def test_audio_device_discovery_does_not_request_or_change_revision(self):
        result = self.tool("get_audio_devices")
        self.assertEqual(result["types"][0]["outputs"], ["Speakers"])
        self.assertFalse(result["current"]["isVirtual"])
        self.assertEqual(result["current"]["systemDefaultOutput"], "Speakers")
        self.assertEqual(self.calls()[0].args, ("audio.devices", {}))
        self.assertEqual(self.mutations(), [])
        self.assertEqual(self.state["revision"], 7)

    def test_audio_device_selection_maps_optional_fields_and_keeps_empty_input(self):
        result = self.tool("set_audio_device", device_type="Windows Audio", output="Speakers", input="",
                           sample_rate=48000, buffer_size=480)
        self.assertEqual(result["input"], "")
        self.assertEqual(self.calls()[0].args, ("audio.set", {"type": "Windows Audio", "output": "Speakers",
                                                             "input": "", "sampleRate": 48000, "bufferSize": 480}))
        self.tool("set_audio_device", output="Another output")
        self.assertEqual(self.calls()[-1].args, ("audio.set", {"output": "Another output"}))
        self.assertEqual(self.mutations(), [])
        self.assertEqual(self.state["revision"], 7)

    def test_audio_device_and_tone_validation_never_reaches_host(self):
        for tool, arguments in [
            ("set_audio_device", {}), ("set_audio_device", {"output": ""}),
            ("set_audio_device", {"device_type": ""}), ("set_audio_device", {"input": 42}),
            ("set_audio_device", {"sample_rate": float("nan")}), ("set_audio_device", {"sample_rate": True}),
            ("set_audio_device", {"buffer_size": 1.5}), ("set_audio_device", {"buffer_size": 0}),
            ("play_test_tone", {"seconds": .1}), ("play_test_tone", {"seconds": 3.1}),
            ("play_test_tone", {"frequency": float("inf")}), ("play_test_tone", {"frequency": 0}),
        ]:
            with self.subTest(tool=tool, arguments=arguments), self.assertRaises((ToolError, ValueError)):
                self.tool(tool, **arguments)
        self.assertEqual(self.calls(), [])

    def test_audio_test_tone_defaults_and_parameters_are_outside_project_history(self):
        self.assertEqual(self.tool("play_test_tone"), {"played": True, "device": "Speakers"})
        self.assertEqual(self.calls()[-1].args, ("audio.test_tone", {"seconds": 1.0, "frequency": 440.0}))
        self.tool("play_test_tone", seconds=.2, frequency=880)
        self.assertEqual(self.calls()[-1].args, ("audio.test_tone", {"seconds": .2, "frequency": 880}))
        self.assertEqual(self.mutations(), [])
        self.assertEqual(self.state["revision"], 7)

    def test_audio_device_native_open_error_is_reported_once(self):
        self.mock_host.request.side_effect = lambda *args, **kwargs: {
            "ok": False, "revision": 7, "error": "Could not open audio device; previous setup restored"}
        with self.assertRaisesRegex(ToolError, "previous setup restored"):
            self.tool("set_audio_device", output="Busy device")
        self.assertEqual(len(self.calls("audio.set")), 1)
        self.assertEqual(self.mutations(), [])

    def test_audio_test_tone_lost_reply_reuses_request_identity(self):
        self.drop_replies.add("audio.test_tone")
        self.assertTrue(self.tool("play_test_tone")["played"])
        calls = self.calls("audio.test_tone")
        self.assertEqual(len(calls), 2)
        self.assertEqual(calls[0], calls[1])
        self.assertEqual(self.state["revision"], 7)

    def test_compact_project_and_separate_notes(self):
        result = self.tool("get_project")
        self.assertEqual(result["bpm"], 120)
        self.assertEqual(result["harmony"], {"chords": [], "keys": []})
        self.assertEqual(result["time_signature"], {"numerator": 4, "denominator": 4})
        track = result["tracks"][0]
        self.assertEqual((track["id"], track["kind"], track["pan"], track["mute"], track["solo"]),
                         ("t1", "instrument", 0.25, False, True))
        self.assertEqual(track["clips"][0]["note_count"], 1)
        self.assertNotIn('"notes"', json.dumps(result))
        self.assertNotIn("positionSeconds", result)
        self.assertEqual(result["master"]["plugins"][0]["id"], "p1")
        notes = self.tool("get_clip_notes", clip_id="c1")
        self.assertEqual(notes["notes"], [{"pitch": 60, "start_beat": 0, "length_beats": 1, "velocity": 90}])
        self.assertEqual(self.mutations(), [])

    def test_get_clip_notes_rejects_audio_or_missing_clip(self):
        for clip_id in ["a1", "missing"]:
            with self.subTest(clip_id=clip_id), self.assertRaises(ToolError):
                self.tool("get_clip_notes", clip_id=clip_id)
        self.assertEqual(self.mutations(), [])

    def test_v3_discovery_is_read_only_and_project_preserves_recording_fields(self):
        result = self.tool("get_automation_params", track_id="t1")
        self.assertEqual(result, {"track_id": "t1", "parameters": self.automation_params, "count": 3})
        self.assertEqual(self.calls("automation.params")[0].args[1], {"trackId": "t1"})
        inputs = self.tool("get_inputs")
        self.assertEqual(inputs["inputs"], self.state["inputs"])
        self.assertEqual(inputs["count"], 2)
        project = self.tool("get_project")
        self.assertFalse(project["recording"])
        self.assertEqual(project["inputs"], self.state["inputs"])
        self.assertTrue(project["tracks"][0]["armed"])
        self.assertEqual(project["tracks"][0]["input"], "m1")
        self.assertEqual(project["tracks"][0]["automation"], self.state["tracks"][0]["automation"])
        self.assertEqual(self.mutations(), [])

    def test_v3_tools_expose_typed_schemas_and_read_annotations(self):
        tools = {tool.name: tool for tool in asyncio.run(server.mcp.list_tools())}
        for name in ("get_inputs", "get_automation_params"):
            self.assertTrue(tools[name].annotations.readOnlyHint)
        schema = tools["write_automation"].inputSchema
        self.assertEqual(schema["properties"]["points"]["maxItems"], 10000)
        point = schema["$defs"]["AutomationPoint"]["properties"]
        self.assertEqual(point["beat"]["minimum"], 0)
        self.assertEqual((point["value"]["minimum"], point["value"]["maximum"]), (0, 1))
        self.assertEqual(set(tools["set_track_input"].inputSchema["required"]), {"track_id", "input_id"})
        self.assertEqual(tools["record"].inputSchema.get("properties", {}), {})

    def test_write_automation_replaces_clears_and_preserves_plugin_parameter_id(self):
        points = [{"beat": 16, "value": 1}, {"beat": 0, "value": 0}]
        result = self.tool("write_automation", track_id="t1", param="p1:filter:cutoff", points=points)
        self.assert_request("automation.set", {"trackId": "t1", "param": "p1:filter:cutoff", "points": points})
        self.assertEqual(result["point_count"], 2)
        self.tool("write_automation", track_id="t1", param="volume", points=[])
        self.assert_request("automation.set", {"trackId": "t1", "param": "volume", "points": []})

    def test_v3_recording_and_duplicate_request_shapes(self):
        for input_id in ("m1", None):
            self.tool("set_track_input", track_id="t1", input_id=input_id)
            self.assert_request("track.input", {"trackId": "t1", "inputId": input_id})
        for enabled in (True, False):
            self.tool("arm_track", track_id="t1", enabled=enabled)
            self.assert_request("track.arm", {"trackId": "t1", "enabled": enabled})
        duplicate = self.tool("duplicate_track", track_id="t1")
        self.assert_request("track.duplicate", {"trackId": "t1"})
        self.assertEqual(duplicate["track_id"], "t2")
        self.tool("record")
        self.assert_request("transport.record", {})

    def test_v3_invalid_points_and_missing_or_invalid_input_ids_never_reach_host(self):
        cases = [("write_automation", {"track_id": "t1", "param": "volume", "points": points})
                 for points in [[{"beat": -1, "value": 0}], [{"beat": 0, "value": 1.01}],
                                [{"beat": True, "value": 0}], [{"beat": 0, "value": False}],
                                [{"beat": 0, "value": float("nan")}], [{"beat": float("inf"), "value": 0}],
                                [{"beat": 0}], [{"beat": 0, "value": 0}] * 10001]]
        cases.extend([("set_track_input", {"track_id": "t1"}),
                      ("set_track_input", {"track_id": "t1", "input_id": ""}),
                      ("set_track_input", {"track_id": "t1", "input_id": 12}),
                      ("arm_track", {"track_id": "t1"})])
        for tool, args in cases:
            with self.subTest(tool=tool), self.assertRaises(ToolError):
                self.tool(tool, **args)
        self.mock_host.request.assert_not_called()

    def test_record_lost_reply_reuses_id_and_does_not_toggle_twice(self):
        self.drop_replies.add("transport.record")
        self.tool("record")
        self.assertEqual(*self.calls("transport.record"))
        self.assertEqual(self.state["revision"], 8)

    def test_duplicate_conflict_retries_with_new_revision_and_uuid(self):
        self.conflict_once()
        self.assertEqual(self.tool("duplicate_track", track_id="t1")["track_id"], "t2")
        first, second = self.calls("track.duplicate")
        self.assertEqual([first.kwargs["expected_revision"], second.kwargs["expected_revision"]], [7, 8])
        self.assertNotEqual(first.kwargs["request_id"], second.kwargs["request_id"])

    def test_record_missing_device_native_error_is_clear_and_not_retried(self):
        def reply(method, params, **kwargs):
            if method == "transport.record":
                return {"ok": False, "error": "Armed track has no available MIDI input device"}
            return self.reply(method, params, **kwargs)
        self.mock_host.request.side_effect = reply
        with self.assertRaisesRegex(ToolError, "no available MIDI input device"):
            self.tool("record")
        self.assertEqual(len(self.calls("transport.record")), 1)

    def test_builtin_state_discovery_and_atomic_write(self):
        result = self.tool("get_plugin_state", instance_id="p1")
        self.assertEqual(result["properties"], {"waveShape1": 1, "reverbOn": False, "delay": 1.0})
        self.assertEqual(self.mutations(), [])
        properties = {"waveShape1": 3, "reverbOn": True, "delay": 0.5}
        self.tool("set_plugin_state", instance_id="p1", properties=properties)
        self.assert_request("plugin.state_set", {"instanceId": "p1", "properties": properties})
        self.assertEqual(len(self.mutations()), 1)

    def test_builtin_state_schema_rejects_non_numbers_and_non_finite_values(self):
        for properties in ({"waveShape1": "3"}, {"reverbOn": None}, {"delay": float("inf")},
                           {"delay": float("nan")}, {"voices": [1]}, {"waveShape1": {"x": 1}}):
            with self.subTest(properties=properties), self.assertRaises(ToolError):
                self.tool("set_plugin_state", instance_id="p1", properties=properties)
        self.mock_host.request.assert_not_called()

    def test_builtin_state_external_plugin_errors_are_reported(self):
        def reply(method, params, **kwargs):
            if method in ("plugin.state", "plugin.state_set"):
                return {"ok": False, "error": "External VST3 plugins: use plugin.parameter_set"}
            return self.reply(method, params, **kwargs)
        self.mock_host.request.side_effect = reply
        for name, arguments in (("get_plugin_state", {"instance_id": "external"}),
                                ("set_plugin_state", {"instance_id": "external", "properties": {"x": 1}})):
            with self.subTest(name=name), self.assertRaisesRegex(ToolError, "use plugin.parameter_set"):
                self.tool(name, **arguments)

    def test_project_jobs_omit_large_scan_payloads(self):
        self.state["jobs"] = [{"jobId": "scan1", "kind": "scan", "running": False,
                               "result": {"ok": True, "added": 3, "plugins": ["large descriptor XML"],
                                          "failed": [{"path": f"C:/VST/{i}.vst3", "error": "Crashed"} for i in range(12)]}}]
        result = self.tool("get_project")
        job = result["jobs"][0]
        self.assertEqual((job["job_id"], job["result"]["added"], job["result"]["failed_count"]), ("scan1", 3, 12))
        self.assertEqual(len(job["result"]["failures"]), 10)
        self.assertNotIn("descriptor XML", json.dumps(result))

    def test_slow_host_io_keeps_mcp_event_loop_responsive(self):
        entered, release = threading.Event(), threading.Event()

        def slow_reply(method, params, **kwargs):
            if method == "session.get":
                entered.set()
                if not release.wait(1):
                    raise TimeoutError("Test did not release the slow read")
            return self.reply(method, params, **kwargs)

        self.mock_host.request.side_effect = slow_reply

        async def probe():
            task = asyncio.create_task(server.mcp.call_tool("get_project", {}))
            try:
                self.assertTrue(await asyncio.to_thread(entered.wait, 1))
                tools = await asyncio.wait_for(server.mcp.list_tools(), timeout=0.1)
                self.assertEqual(len(tools), 288)
                self.assertFalse(task.done())
            finally:
                release.set()
                await task

        asyncio.run(probe())

    def test_vca_command_shapes(self):
        cases = [
            ('create_vca', {'name': 'VCA', 'track_ids': ['t1']}, 'vca.create', {'name': 'VCA', 'trackIds': ['t1']}),
            ('assign_vca', {'vca_id': 'v1', 'track_ids': ['t1']}, 'vca.assign', {'vcaId': 'v1', 'trackIds': ['t1']}),
            ('unassign_vca', {'vca_id': 'v1', 'track_ids': ['t1']}, 'vca.unassign', {'vcaId': 'v1', 'trackIds': ['t1']}),
            ('set_vca_gain', {'vca_id': 'v1', 'db': -6}, 'vca.gain', {'vcaId': 'v1', 'db': -6}),
            ('delete_vca', {'vca_id': 'v1'}, 'vca.delete', {'vcaId': 'v1'}),
            ('combine_vca', {'vca_id': 'v1'}, 'vca.combine', {'vcaId': 'v1'}),
        ]
        for tool, args, method, params in cases:
            with self.subTest(tool=tool):
                self.tool(tool, **args)
                self.assert_request(method, params)
        with self.assertRaises(ToolError):
            self.tool('set_vca_gain', vca_id='v1', db=13)

    def test_folder_command_shapes(self):
        cases = [
            ('create_folder', {'name': 'Folder', 'track_ids': ['t1']}, 'folder.create',
             {'name': 'Folder', 'trackIds': ['t1'], 'type': 'organizational'}),
            ('add_tracks_to_folder', {'folder_id': 'f1', 'track_ids': ['t1']}, 'folder.add_tracks',
             {'folderId': 'f1', 'trackIds': ['t1']}),
            ('remove_tracks_from_folder', {'folder_id': 'f1', 'track_ids': ['t1']}, 'folder.remove_tracks',
             {'folderId': 'f1', 'trackIds': ['t1']}),
            ('set_folder_collapsed', {'folder_id': 'f1', 'collapsed': True}, 'folder.set_collapsed',
             {'folderId': 'f1', 'collapsed': True}),
            ('set_folder_type', {'folder_id': 'f1', 'folder_type': 'summing'}, 'folder.set_type',
             {'folderId': 'f1', 'type': 'summing'}),
            ('delete_folder', {'folder_id': 'f1', 'mode': 'keep_tracks'}, 'folder.delete',
             {'folderId': 'f1', 'mode': 'keep_tracks'}),
        ]
        for tool, args, method, params in cases:
            with self.subTest(tool=tool):
                self.tool(tool, **args)
                self.assert_request(method, params)
        with self.assertRaises(ToolError):
            self.tool('set_folder_type', folder_id='f1', folder_type='invalid')

    def test_automation_mode_queries_batch_and_global_commands(self):
        self.assertEqual(self.tool('get_track_automation_mode', track_id='t1')['mode'], 'read')
        self.assertEqual(self.mutations(), [])
        self.tool('set_track_automation_mode', mode='touch', track_ids=['t1'], glide_ms=75)
        self.assert_request('track.automation_mode', {'mode':'touch','all':False,'trackIds':['t1'],'glideMs':75})
        self.tool('set_track_automation_mode', mode='off', all_tracks=True)
        self.assert_request('track.automation_mode', {'mode':'off','all':True})
        count = len(self.mutations())
        for invalid in ({'mode':'invalid','track_ids':['t1']}, {'mode':'read'},
                        {'mode':'touch','track_ids':['t1'],'all_tracks':True},
                        {'mode':'write','track_ids':['t1'],'glide_ms':0}):
            with self.subTest(invalid=invalid), self.assertRaises(ToolError):
                self.tool('set_track_automation_mode', **invalid)
        self.assertEqual(len(self.mutations()), count)

    def test_all_transport_request_shapes(self):
        cases = [({"action": "play"}, "transport.play", {}),
                 ({"action": "stop"}, "transport.stop", {}),
                 ({"action": "seek", "beat": 3.5}, "transport.seek", {"beat": 3.5}),
                 ({"action": "set_loop", "enabled": True, "start_beat": 4, "end_beat": 12},
                  "transport.loop", {"enabled": True, "startBeat": 4, "endBeat": 12}),
                 ({"action": "set_punch", "enabled": True, "start_beat": 8, "end_beat": 9.25,
                   "pre_roll_bars": 1, "post_roll_bars": 2, "count_in": True},
                  "transport.punch", {"enabled": True, "startBeat": 8, "endBeat": 9.25,
                                      "preRollBars": 1, "postRollBars": 2, "countIn": True}),
                 ({"action": "set_midi_cycle", "mode": "takes"}, "transport.midi_cycle", {"mode": "takes"}),
                 ({"action": "set_punch", "midi_mode": "layer"}, "transport.punch", {"midiMode": "layer"}),
                 ({"action": "set_tempo", "bpm": 96}, "tempo.set", {"bpm": 96}),
                 ({"action": "set_tempo", "bpm": 96, "beat": 6.5, "from_beat": 4, "transition": "linear"},
                  "tempo.set", {"bpm": 96, "beat": 6.5, "fromBeat": 4, "transition": "linear"}),
                 ({"action": "set_tempo", "bpm": 100, "end_bpm": None}, "tempo.set", {"bpm": 100, "endBpm": None}),
                 ({"action": "remove_tempo_point", "beat": 6.5}, "tempo.remove", {"beat": 6.5}),
                 ({"action": "set_tempo_map", "points": [{"beat": 0, "bpm": 100, "transition": "linear"}, {"beat": 6, "bpm": 140}]},
                  "tempo.replace", {"points": [{"beat": 0, "bpm": 100, "transition": "linear"}, {"beat": 6, "bpm": 140, "transition": "step"}]}),
                 ({"action": "set_tempo_map", "points": [{"beat": 0, "bpm": 100, "transition": "linear", "end_bpm": 135},
                                                         {"beat": 6, "bpm": 140}]},
                  "tempo.replace", {"points": [{"beat": 0, "bpm": 100, "transition": "linear", "endBpm": 135},
                                              {"beat": 6, "bpm": 140, "transition": "step"}]}),
                 ({"action": "set_time_signature", "numerator": 7, "denominator": 8},
                  "timesig.set", {"numerator": 7, "denominator": 8}),
                 ({"action": "set_time_signature", "numerator": 7, "denominator": 8, "beat": 7.5, "from_beat": 4},
                  "timesig.set", {"numerator": 7, "denominator": 8, "beat": 7.5, "fromBeat": 4}),
                 ({"action": "remove_time_signature", "beat": 7.5}, "timesig.remove", {"beat": 7.5}),
                 ({"action": "set_metronome", "accent_bars": False}, "transport.metronome", {"accentBars": False}),
                 ({"action": "set_metronome", "enabled": False}, "transport.metronome", {"enabled": False})]
        for command, method, params in cases:
            with self.subTest(command=command):
                self.tool("transport", command=command)
                self.assert_request(method, params)

    def test_partial_loop_checks_current_range(self):
        self.tool("transport", command={"action": "set_loop", "enabled": False})
        self.assert_request("transport.loop", {"enabled": False})
        with self.assertRaisesRegex(ToolError, "greater"):
            self.tool("transport", command={"action": "set_loop", "start_beat": 20})
        self.assertEqual(len(self.mutations()), 1)

    def test_tempo_discovery_and_timeline_conversion_are_read_only(self):
        self.state.update(tempoMap=[{"beat": 0, "seconds": 0, "bpm": 120, "transition": "step"},
                                    {"beat": 8, "seconds": 4, "bpm": 150, "transition": "step"}],
                          currentBpm=150, positionBeats=8, positionSeconds=4)
        result = self.tool("get_project")
        self.assertEqual((result["bpm"], result["current_bpm"], result["position_seconds"]), (120, 150, 4))
        self.assertEqual(result["tempo_map"], self.state["tempoMap"])
        for value in ({"beats": [4]}, {"seconds": [2]}):
            result = self.tool("convert_timeline", positions=value)
            self.assertEqual(result["positions"], [{"beat": 4, "seconds": 2, "bpm": 120}])
            self.assertEqual(self.calls("tempo.convert")[-1].args, ("tempo.convert", value))
        self.assertEqual(self.mutations(), [])

    def test_arrange_section_previews_without_editing_and_rejects_a_stale_preview(self):
        args = {"marker_id": self.marker["id"], "operation": "move", "before_beat": 0}
        preview = self.tool("arrange_section", **args, preview=True)
        self.assertEqual((preview["bar"], preview["split_clips"], preview["revision"]), (1, 2, 7))
        self.assertEqual(self.mutations(), [])
        with self.assertRaisesRegex(ToolError, "preview the section edit again"):
            self.tool("arrange_section", **args, preview_revision=6)
        self.assertEqual(self.mutations(), [])
        applied = self.tool("arrange_section", **args, preview_revision=preview["revision"])
        self.assertEqual(applied["marker"]["end_beat"], 3.5)
        self.assert_request("section.apply", {"markerId": self.marker["id"], "operation": "move", "beforeBeat": 0})
        self.assertEqual(self.mutations()[-1].kwargs["expected_revision"], 7)

    def test_audio_warp_discovery_and_source_waveform(self):
        self.state["tracks"][0]["clips"][1]["warp"] = {"version": "test", "anchorCount": 2}
        self.assertEqual(self.tool("get_project")["tracks"][0]["clips"][1]["warp"], {"anchor_count": 2})
        result = self.tool("get_audio_warp", clip_id="a1", waveform_points=16)
        self.assertEqual((result["revision"], result["source_start"], result["offset_beats"]), (7, 1.0, 2.0))
        self.assertEqual(result["source_waveform"], {"seconds_per_bin": 0.25, "min_max": [-0.3, 0.5] * 16})
        self.assertEqual(self.calls("audio.peaks")[-1].args, ("audio.peaks", {"clipId": "a1", "view": "source", "points": 16}))
        self.assertEqual(self.mutations(), [])

    def test_playback_order_discovery_and_expansion_are_read_only(self):
        self.state.update(chains=[self.chain], chainPlayback=self.chain_playback)
        project = self.tool("get_project")
        self.assertEqual(project["arrangement_chains"][0]["steps"], [{"marker_id": self.marker["id"], "repeats": 2}])
        self.assertEqual(project["chain_playback"]["occurrence"], 1)
        plan = self.tool("get_arrangement_chain", chain_id=self.chain["id"])
        self.assertEqual((plan["length_beats"], plan["seconds"], plan["revision"]), (7, 3.5, 7))
        self.assertEqual([item["start_beat"] for item in plan["occurrences"]], [0, 3.5])
        self.assertEqual(self.mutations(), [])

    def test_playback_order_edit_cue_stop_and_flatten_use_typed_commands(self):
        command = {"action": "save", "name": "演出版", "steps": [{"marker_id": self.marker["id"], "repeats": 2}]}
        created = self.tool("edit_arrangement_chain", command=command)
        chain_id = created["chain_id"]
        self.assert_request("chain.save", {"name": "演出版", "steps": self.chain["steps"]})
        with self.assertRaisesRegex(ToolError, "revision"):
            self.tool("edit_arrangement_chain", command={**command, "chain_id": chain_id})
        with self.assertRaisesRegex(ToolError, "Project changed"):
            self.tool("edit_arrangement_chain", command={**command, "chain_id": chain_id, "revision": 7})
        self.tool("edit_arrangement_chain", command={**command, "chain_id": chain_id, "revision": created["revision"]})
        self.assert_request("chain.save", {"chainId": chain_id, "name": "演出版", "steps": self.chain["steps"]})
        playback = self.tool("audition_arrangement_chain", action="play", chain_id=chain_id, occurrence=1)
        self.assertEqual(playback["playback"]["position_seconds"], 1.75)
        self.assert_request("chain.play", {"chainId": chain_id, "occurrence": 1})
        self.tool("audition_arrangement_chain", action="stop")
        self.assert_request("chain.stop", {})
        copy = self.tool("save_arrangement_project", chain_id=chain_id, path="C:/Order")
        self.assertEqual(copy["path"], "C:/Order/project.aimusic")
        self.assert_request("chain.flatten", {"chainId": chain_id, "path": "C:/Order"})
        self.tool("edit_arrangement_chain", command={"action": "remove", "chain_id": chain_id})
        self.assert_request("chain.remove", {"chainId": chain_id})

    def test_scene_grid_discovery_and_editable_cells(self):
        scene_id = "3" * 32
        clip = {**self.state["tracks"][0]["clips"][0], "id": "scene-midi", "startBeat": 0}
        self.state["scenes"] = [{"id": scene_id, "name": "Live", "color": "#fedcba", "stopEmpty": True,
                                 "cells": [{"trackId": "t1", "loop": True, "clip": clip}]}]
        state = self.tool("get_scene_grid")
        self.assertEqual(state["scenes"][0]["cells"][0]["clip"]["note_count"], 1)
        self.assertEqual(state["playing_cells"]["scene-midi"]["phase_beat"], 0.25)
        self.assertEqual(self.tool("get_clip_notes", clip_id="scene-midi")["notes"][0]["pitch"], 60)
        self.assertEqual(self.mutations(), [])
        saved = self.tool("edit_scene_grid", command={"action": "save", "name": "Live", "stop_empty": True})
        self.assertEqual(saved["scene_id"], scene_id)
        self.assert_request("scene.save", {"name": "Live", "stopEmpty": True})
        base = {"action": "cell", "scene_id": scene_id, "track_id": "t1"}
        with self.assertRaisesRegex(ToolError, "Project changed"):
            self.tool("edit_scene_grid", command={**base, "clear": True}, revision=state["revision"])
        copied = self.tool("edit_scene_grid", command={**base, "source_clip_id": "c1", "loop": False})
        self.assertEqual(copied["clip_id"], "scene-midi")
        self.assert_request("scene.cell_set", {"sceneId": scene_id, "trackId": "t1", "clipId": "c1", "loop": False})
        self.tool("write_notes", clip_id="scene-midi", notes=[{"pitch": "D4", "start_beat": 1, "length_beats": 0.5}])
        self.assert_request("midi.set_notes", {"clipId": "scene-midi", "notes": [
            {"pitch": 62, "startBeat": 1, "lengthBeats": 0.5, "velocity": 100}]})
        self.tool("edit_scene_grid", command={**base, "clear": True})
        self.assert_request("scene.cell_set", {"sceneId": scene_id, "trackId": "t1", "clipId": None})

    def test_scene_transport_and_capture_commands(self):
        scene_id = "3" * 32
        for args in ({"action": "launch"}, {"action": "stop", "scene_id": scene_id}, {"action": "return", "quantize": "beat"}):
            with self.assertRaises(ToolError):
                self.tool("trigger_scene", **args)
        with self.assertRaises(ToolError):
            self.tool("capture_scene_performance", action="begin", start_beat=0)
        with self.assertRaises(ToolError):
            self.tool("edit_scene_grid", command={"action": "cell", "scene_id": scene_id, "track_id": "t1",
                                                  "source_clip_id": "c1", "midi_length_beats": 4})
        self.assertEqual(self.calls(), [])
        triggered = self.tool("trigger_scene", action="launch", scene_id=scene_id, track_id="t1", quantize="half")
        self.assertEqual((triggered["scheduled_beat"], triggered["clip_count"]), (4, 1))
        self.assert_request("scene.launch", {"sceneId": scene_id, "trackId": "t1", "quantize": "half"})
        self.tool("trigger_scene", action="return", track_id="t1")
        self.assert_request("scene.return", {"trackId": "t1"})
        self.assertEqual(self.tool("capture_scene_performance", action="begin")["capture"]["state"], "recording")
        self.assertEqual(self.tool("capture_scene_performance", action="end")["capture"]["clip_count"], 1)
        result = self.tool("capture_scene_performance", action="write", start_beat=24)
        self.assertEqual((result["clip_ids"], result["start_beat"]), (["written"], 24))
        self.assert_request("scene.capture_write", {"startBeat": 24})

    def test_harmony_discovery_and_edits_use_the_reviewed_revision(self):
        harmony = self.tool("get_harmony")
        chord_id = self.harmony["chords"][0]["id"]
        self.assertEqual(harmony["chords"][0]["symbol"], "A#maj7/F")
        self.assertEqual(harmony["qualities"], [{"id": "major7", "suffix": "maj7", "tone_count": 4}])
        self.state["harmony"] = self.harmony
        self.state["tracks"][0]["clips"][0]["harmonyPart"] = self.harmony_part
        project = self.tool("get_project")
        self.assertEqual(project["harmony"]["keys"], harmony["keys"])
        self.assertEqual(project["tracks"][0]["clips"][0]["harmony_part"]["step_beats"], 0.5)
        self.assertEqual(self.mutations(), [])

        revision = harmony["revision"]
        chord = {"id": chord_id, "start_beat": 4, "end_beat": 8, "root": "Bb", "quality": "major7", "inversion": 1, "bass": "F"}
        self.tool("edit_harmony", revision=revision, chords=[chord], keys=[{"beat": 4, "root": "Bb", "scale": "major"}])
        self.assert_request("harmony.replace", {"chords": [{"id": chord_id, "startBeat": 4, "endBeat": 8, "root": 10,
                                                           "quality": "major7", "inversion": 1, "bass": 5}],
                                                "keys": [{"beat": 4, "root": 10, "scale": "major"}]})
        with self.assertRaisesRegex(ToolError, "Project changed"):
            self.tool("edit_harmony", revision=revision, chords=[])
        self.assertEqual(len(self.calls("harmony.replace")), 2)
        self.assertEqual(self.calls("harmony.replace")[-1].kwargs["expected_revision"], revision)
        for fields in ({}, {"chords": [{**chord, "root": "C4"}]}, {"chords": [{**chord, "end_beat": 1}]}):
            with self.assertRaises(ToolError):
                self.tool("edit_harmony", revision=self.state["revision"], **fields)
        self.assertEqual(len(self.calls("harmony.replace")), 2)

    def test_harmony_preview_generation_configuration_audition_and_stamp(self):
        part = {"start_beat": 4, "end_beat": 8, "style": "arp", "octave": 4, "velocity": 91, "step_beats": 0.5, "gate": 0.75}
        wire = {"startBeat": 4, "endBeat": 8, **self.harmony_part}
        preview = self.tool("preview_harmony_part", part=part)
        self.assertEqual(self.calls("harmony.preview")[-1].args, ("harmony.preview", wire))
        self.assertEqual(preview["revision"], self.state["revision"])
        self.assertEqual(preview["notes"], [{"pitch": 65, "start_beat": 0, "length_beats": 0.375, "velocity": 91}])
        self.assertEqual(self.mutations(), [])
        generated = self.tool("generate_harmony_part", track_id="t1", part=part, midi_channel=3, revision=preview["revision"])
        self.assertEqual((generated["clip_id"], generated["linked"], generated["note_count"]), ("c2", True, 8))
        self.assert_request("harmony.generate", {**wire, "trackId": "t1", "midiChannel": 3, "linked": True})
        self.tool("edit_harmony_part", clip_id="c2", action="configure", settings={"style": "bass", "step_beats": 1})
        self.assert_request("harmony.part_set", {"clipId": "c2", "style": "bass", "stepBeats": 1})
        self.tool("edit_harmony_part", clip_id="c2", action="detach")
        self.assert_request("harmony.detach", {"clipId": "c2"})
        audition = self.tool("audition_chord", track_id="t1", chord={"root": "Bb", "quality": "major7", "bass": "F"})
        self.assertEqual(audition["pitches"], [65, 69, 70, 74])
        self.assert_request("harmony.audition", {"trackId": "t1", "root": 10, "quality": "major7", "inversion": 0,
                                                "bass": 5, "octave": 4, "velocity": 92})
        self.tool("stamp_chord", clip_id="c1", start_beat=0.5, length_beats=1, pitch=70)
        self.assert_request("harmony.stamp", {"clipId": "c1", "startBeat": 0.5, "lengthBeats": 1, "pitch": 70, "velocity": 100})

    def test_drum_rack_discovery_load_remove_and_non_editing_audition(self):
        rack = self.tool("get_drum_rack", track_id="t1")
        self.assertEqual(rack["instance_id"], "rack1")
        self.assertEqual(rack["pads"][0]["start_seconds"], 0.03)
        self.assertEqual(self.mutations(), [])
        before = len(self.calls())
        for command in ({"action": "set"}, {"action": "set", "path": "relative.wav"},
                        {"action": "set", "start_seconds": 0.3, "end_seconds": 0.2}):
            with self.assertRaises(ToolError):
                self.tool("edit_drum_pad", track_id="t1", note=42, command=command)
        self.assertEqual(len(self.calls()), before)
        loaded = self.tool("edit_drum_pad", track_id="t1", note=42, revision=rack["revision"],
                           command={"action": "set", "path": "D:/Samples/闭镲.wav", "gain_db": -6, "choke": 1, "gated": False})
        self.assert_request("drum.pad_set", {"trackId": "t1", "note": 42, "path": "D:/Samples/闭镲.wav",
                                             "gainDb": -6, "choke": 1, "gated": False})
        heard = self.tool("audition_drum_pad", track_id="t1", note=42)
        self.assertEqual((heard["note"], heard["revision"]), (42, loaded["revision"]))
        self.assert_request("drum.pad_audition", {"trackId": "t1", "note": 42, "velocity": 100})
        self.assertEqual(self.tool("edit_drum_pad", track_id="t1", note=42, command={"action": "remove"})["pads"], [])

    def test_sampler_load_slice_and_asset_metadata(self):
        self.drum_rack.update(type="afm_sampler", version=2, sourceFile="D:/Original.wav")
        self.drum_rack["pads"][0].update(slot=2, detectedRoot=69, detectedFrequency=440, sampleRate=48000,
                                         zone={"keys": {"low": 60, "high": 72}})
        found = self.tool("get_sampler", instance_id="rack1")
        self.assertEqual((found["type"], found["pads"][0]["detected_root"]), ("afm_sampler", 69))
        self.assertEqual(self.mutations(), [])
        loaded = self.tool("load_sampler", source={"path": "D:/Original.wav", "instance_id": "rack1", "mode": "slice"})
        self.assertEqual(loaded["track_id"], "t1")
        self.assertEqual(len(self.calls("sampler.slice_preview")), 1)
        self.assert_request("sampler.load", {"path": "D:/Original.wav", "instanceId": "rack1", "mode": "slice",
                                              "replaceAll": False, "sensitivity": .5, "gapMs": 30})
        before = len(self.calls())
        for source in ({"path": "relative.wav"}, {"path": "D:/x.wav", "track_id": "t1", "instance_id": "rack1"},
                       {"path": "D:/x.wav", "root": 128}, {"path": "D:/x.wav", "mode": "unknown"}):
            with self.assertRaises(ToolError):
                self.tool("load_sampler", source=source)
        self.assertEqual(len(self.calls()), before)

    def test_synthesized_drum_kit_outputs_and_pad_send(self):
        self.assertEqual(len(self.tool("list_builtin_drum_kits")["kits"]), 2)
        self.assertEqual(self.mutations(), [])
        self.tool("load_builtin_drum_kit", track_id="t1", kit=909)
        self.assert_request("drum.kit_load", {"trackId": "t1", "kit": 909})
        outputs = self.tool("activate_drum_outputs", track_id="t1")
        self.assertEqual(outputs["output_buses"][0]["track_id"], "out1")
        self.tool("set_drum_pad_send", track_id="t1", note=42, return_track_id="return1", db=-6)
        self.assert_request("drum.pad_send_set", {"trackId": "t1", "note": 42, "returnId": "return1", "db": -6})
        for kit in (0, 807, "808"):
            with self.assertRaises(ToolError):
                self.tool("load_builtin_drum_kit", track_id="t1", kit=kit)

    def test_sampler_zones_and_seeded_step_probability_validation(self):
        self.tool("edit_drum_pad", track_id="t1", note=60, command={"action": "set", "root": 69, "slot": 31,
                  "mode": "classic", "zone": {"keys": {"low": 48, "high": 72}, "velocity": {"low": 1, "high": 63}}})
        self.assert_request("drum.pad_set", {"trackId": "t1", "note": 60, "root": 69, "slot": 31, "mode": "classic",
                            "zone": {"keys": {"low": 48, "high": 72, "fadeIn": 0, "fadeOut": 0},
                                     "velocity": {"low": 1, "high": 63, "fadeIn": 0, "fadeOut": 0}, "transpose": 0}})
        draft = {"name": "Seeded", "step_count": 16, "step_beats": .25, "seed": 42,
                 "lanes": [{"note": 36, "steps": [{"index": 0, "probability": .25}]}]}
        self.tool("preview_drum_pattern", pattern=draft)
        request = self.calls("drum.pattern_preview")[-1].args[1]
        self.assertEqual((request["seed"], request["lanes"][0]["steps"][0]["probability"]), (42, .25))
        for probability in (-.01, 1.01, float("nan")):
            draft["lanes"][0]["steps"][0]["probability"] = probability
            with self.assertRaises(ToolError):
                self.tool("preview_drum_pattern", pattern=draft)

    def test_drum_pattern_preview_edits_placement_and_stale_revision(self):
        pattern_id = self.drum_pattern["id"]
        loaded = self.tool("get_drum_patterns", pattern_id=pattern_id)
        self.assertEqual(loaded["pattern"]["lanes"][0]["cycle"], 3)
        self.state["drumPatterns"] = [{k: v for k, v in self.drum_pattern.items() if k != "lanes"}]
        self.state["tracks"][0]["drumRack"] = self.drum_rack
        self.state["tracks"][0]["clips"][0]["drumPatternId"] = pattern_id
        project = self.tool("get_project")
        self.assertEqual(project["drum_patterns"][0]["step_beats"], 0.25)
        self.assertEqual(project["tracks"][0]["drum_rack"]["pad_count"], 1)
        self.assertEqual(project["tracks"][0]["clips"][0]["drum_pattern_id"], pattern_id)
        draft = {"name": "Beat", "step_count": 16, "step_beats": 0.25, "lanes": self.drum_pattern["lanes"]}
        preview = self.tool("preview_drum_pattern", pattern=draft)
        self.assertEqual(self.calls("drum.pattern_preview")[-1].args[1], {"name": "Beat", "stepCount": 16, "stepBeats": 0.25,
                                                                         "lanes": draft["lanes"]})
        self.assertEqual(preview["notes"], [{"pitch": 42, "start_beat": 0.25, "length_beats": 0.1, "velocity": 90}])
        self.assertEqual(self.mutations(), [])
        invalid = {"action": "save", "name": "Bad", "lanes": [{"note": 42, "cycle": 2, "steps": [{"index": 3}]}]}
        with self.assertRaises(ToolError):
            self.tool("edit_drum_pattern", command=invalid)
        self.assertEqual(self.mutations(), [])
        saved = self.tool("edit_drum_pattern", revision=preview["revision"], command={"action": "save", **draft})
        self.assertEqual(saved["pattern"]["id"], pattern_id)
        placement = {"pattern_id": pattern_id, "track_id": "t1", "destination": {"kind": "timeline", "start_beat": 0}}
        with self.assertRaisesRegex(ToolError, "Project changed"):
            self.tool("place_drum_pattern", revision=preview["revision"], **placement)
        self.assertEqual(len(self.calls("drum.pattern_place")), 1)
        placed = self.tool("place_drum_pattern", revision=saved["revision"], **placement)
        self.assertEqual((placed["clip_id"], placed["note_count"], placed["linked"]), ("drum-clip", 10, True))
        self.assert_request("drum.pattern_place", {"patternId": pattern_id, "trackId": "t1", "startBeat": 0, "linked": True, "midiChannel": 1})
        scene_id = "99" * 16
        self.tool("place_drum_pattern", pattern_id=pattern_id, track_id="t1", linked=False, midi_channel=10,
                  destination={"kind": "scene", "scene_id": scene_id, "loop": False})
        self.assert_request("drum.pattern_place", {"patternId": pattern_id, "trackId": "t1", "sceneId": scene_id,
                                                   "loop": False, "linked": False, "midiChannel": 10})
        self.tool("edit_drum_pattern", command={"action": "clone", "pattern_id": pattern_id, "clip_id": "drum-clip"})
        self.assert_request("drum.pattern_clone", {"patternId": pattern_id, "clipId": "drum-clip"})
        self.tool("edit_drum_pattern", command={"action": "detach", "clip_id": "drum-clip"})
        self.assert_request("drum.pattern_detach", {"clipId": "drum-clip"})

    def test_drum_lane_rates_and_expanded_lane_bounds(self):
        draft = {"name": "Independent rates", "step_count": 16, "step_beats": .25, "lanes": [
            {"note": 36, "step_beats": .25, "steps": [{"index": 15}]},
            {"note": 38, "step_beats": .125, "cycle": 32, "steps": [{"index": 31}]},
            {"note": 42, "step_beats": 1/3, "steps": [{"index": 11}]},
        ]}
        self.tool("preview_drum_pattern", pattern=draft)
        wire = self.calls("drum.pattern_preview")[-1].args[1]
        self.assertEqual([lane["stepBeats"] for lane in wire["lanes"]], [.25, .125, 1/3])
        self.assertEqual(wire["lanes"][1]["steps"][0]["index"], 31)
        self.drum_pattern["lanes"][0].update(stepBeats=.125, stepCount=32)
        lane = self.tool("get_drum_patterns", pattern_id=self.drum_pattern["id"])["pattern"]["lanes"][0]
        self.assertEqual((lane["step_beats"], lane["step_count"]), (.125, 32))
        self.tool("preview_drum_pattern", pattern={"name": "Wide", "step_count": 128, "step_beats": 1,
                  "lanes": [{"note": 36, "step_beats": 1/16, "cycle": 2048, "steps": [{"index": 2047}]}]})
        for rate in (1, 1/2, 1/3, 1/4, 1/6, 1/8, 1/12, 1/16):
            self.tool("preview_drum_pattern", pattern={"name": "Rate", "step_beats": rate,
                      "lanes": [{"note": 36, "step_beats": rate, "steps": []}]})
        for lane in ({"note": 38, "step_beats": .125, "cycle": 33, "steps": []},
                     {"note": 38, "step_beats": .125, "steps": [{"index": 32}]},
                     {"note": 42, "step_beats": .3, "steps": []}):
            with self.assertRaises(ToolError):
                self.tool("preview_drum_pattern", pattern={**draft, "lanes": [lane]})
        for rate in (.3, 0, 1/32, float("nan"), float("inf")):
            with self.assertRaises(ToolError):
                self.tool("preview_drum_pattern", pattern={**draft, "step_beats": rate})
        # An update can inherit a stored pattern rate unavailable to the MCP model.
        self.tool("preview_drum_pattern", pattern={"pattern_id": self.drum_pattern["id"], "step_count": 16,
                  "lanes": [{"note": 36, "step_beats": 1/16, "steps": [{"index": 255}]}]})
        self.tool("preview_drum_pattern", pattern={"pattern_id": self.drum_pattern["id"], "step_beats": .3,
                  "lanes": [{"note": 36, "step_beats": .3, "steps": [{"index": 0}]}]})
        self.assertEqual(self.calls("drum.pattern_preview")[-1].args[1]["lanes"][0]["stepBeats"], .3)

    def test_playback_order_mix_and_stems_reject_conflicting_ranges(self):
        chain_id = self.chain["id"]
        for tool, kwargs in (("export_stems", {"mode": "mix_stems"}), ("render_and_analyze", {})):
            with self.assertRaisesRegex(ToolError, "Choose chain_id"):
                self.tool(tool, **kwargs, chain_id=chain_id, start_beat=0)
        self.assertEqual(self.calls(), [])
        result = self.tool("render_and_analyze", chain_id=chain_id, tail_seconds=1)
        self.assertEqual(result["chain_id"], chain_id)
        self.assert_request("render.start", {"chainId": chain_id, "tailSeconds": 1, "format": "wav", "sampleRate": 48000, "bitDepth": 24})
        self.tool("export_stems", mode="mix_stems", chain_id=chain_id)
        self.assert_request("render.stems", {"mode": "mix_stems", "chainId": chain_id, "sampleRate": 48000, "bitDepth": 32,
                                             "tailSeconds": 0, "includeMix": True, "format": "wav"})

    def test_warp_uses_exact_reviewed_revision_and_converts_anchor_units(self):
        result = self.tool("edit_audio_warp", clip_id="a1", command={"action": "enable", "source_bpm": 96})
        self.assert_request("warp.enable", {"clipId": "a1", "sourceBpm": 96})
        anchors = [{"source_seconds": 0, "target_beat": 0}, {"source_seconds": 1.5, "target_beat": 4},
                   {"source_seconds": 4, "target_beat": 8}]
        command = {"action": "replace_anchors", "revision": result["revision"], "anchors": anchors}
        self.assertEqual(self.tool("edit_audio_warp", clip_id="a1", command=command)["anchors"], anchors)
        self.assert_request("warp.set", {"clipId": "a1", "anchors": [
            {"sourceSeconds": a["source_seconds"], "targetBeat": a["target_beat"]} for a in anchors]})
        with self.assertRaisesRegex(ToolError, "Project changed"):
            self.tool("edit_audio_warp", clip_id="a1", command=command)
        self.assertEqual(len(self.calls("warp.set")), 2)
        self.assertFalse(self.tool("edit_audio_warp", clip_id="a1", command={"action": "disable"})["enabled"])
        self.assert_request("warp.disable", {"clipId": "a1"})

    def test_warp_rejects_reversed_anchors_before_reaching_host(self):
        anchors = [{"source_seconds": 0, "target_beat": 0}, {"source_seconds": 2, "target_beat": 4},
                   {"source_seconds": 4, "target_beat": 3}]
        with self.assertRaisesRegex(ToolError, "must advance"):
            self.tool("edit_audio_warp", clip_id="a1", command={"action": "replace_anchors", "revision": 7, "anchors": anchors})
        self.assertEqual(self.calls(), [])

    def test_song_map_discovery_and_marker_requests(self):
        self.state.update(markers=[self.marker],
                          timeSignatureMap=[{"beat": 4, "bar": 2, "numerator": 7, "denominator": 8}],
                          meter={"bar": 2, "beatInBar": 1, "barStartBeat": 4, "numerator": 7, "denominator": 8})
        project = self.tool("get_project")
        self.assertEqual(project["markers"][0]["end_beat"], 7.5)
        self.assertEqual(project["time_signatures"][0]["bar"], 2)
        self.assertEqual(project["current_meter"]["bar_start_beat"], 4)
        result = self.tool("edit_marker", command={"action": "create", "name": "副歌", "start_beat": 4, "end_beat": 7.5})
        self.assertEqual(result["marker"]["id"], self.marker["id"])
        self.assert_request("marker.set", {"name": "副歌", "startBeat": 4, "endBeat": 7.5})
        self.tool("edit_marker", command={"action": "update", "marker_id": self.marker["id"], "end_beat": None})
        self.assert_request("marker.set", {"markerId": self.marker["id"], "endBeat": None})
        self.tool("navigate_marker", action="jump", direction="next")
        self.assert_request("marker.jump", {"direction": "next", "edge": "start"})
        self.tool("navigate_marker", action="loop", marker_id=self.marker["id"])
        self.assert_request("marker.loop", {"markerId": self.marker["id"]})
        self.tool("edit_marker", command={"action": "remove", "marker_id": self.marker["id"]})
        self.assert_request("marker.remove", {"markerId": self.marker["id"]})

    def test_export_range_marker_and_reject_ambiguous_bounds(self):
        self.state["markers"] = [self.marker]
        self.tool("export_stems", mode="mix_stems", marker_id=self.marker["id"])
        self.assert_request("render.stems", {"mode": "mix_stems", "markerId": self.marker["id"],
                                             "sampleRate": 48000, "bitDepth": 32, "tailSeconds": 0, "includeMix": True, "format": "wav"})
        result = self.tool("render_and_analyze", marker_id=self.marker["id"])
        self.assertEqual((result["start_beat"], result["end_beat"]), (4, 7.5))
        self.assert_request("render.start", {"markerId": self.marker["id"], "format": "wav", "sampleRate": 48000, "bitDepth": 24})
        with self.assertRaisesRegex(ToolError, "or explicit"):
            self.tool("export_stems", mode="tracks", marker_id=self.marker["id"], start_beat=0)
        with self.assertRaisesRegex(ToolError, "requires a range"):
            self.tool("navigate_marker", action="loop", direction="next")
        self.assertEqual(len(self.mutations()), 2)

    def test_track_add_delete_and_update(self):
        result = self.tool("add_track", name="Bass", kind="instrument", color="#12ABef")
        self.assertEqual(result["track_id"], "t2")
        self.assert_request("track.add", {"name": "Bass", "kind": "instrument", "color": "#12ABef"})
        self.tool("add_track", name="Audio", kind="audio")
        self.assert_request("track.add", {"name": "Audio", "kind": "audio"})
        self.tool("delete_track", track_id="t1")
        self.assert_request("track.delete", {"trackId": "t1"})
        self.tool("update_track", track_id="t1", name="Lead", color="#000000", index=0)
        self.assertEqual([call.args for call in self.mutations()[-3:]], [
            ("track.rename", {"trackId": "t1", "name": "Lead"}),
            ("track.color", {"trackId": "t1", "color": "#000000"}),
            ("track.move", {"trackId": "t1", "index": 0})])

    def test_mix_track_and_master_keep_zero_and_false(self):
        self.tool("set_mix", track_id="t1", gain_db=0, pan=-1, mute=False, solo=False)
        self.assertEqual([call.args for call in self.mutations()], [
            ("track.gain", {"trackId": "t1", "db": 0}), ("track.pan", {"trackId": "t1", "pan": -1}),
            ("track.mute", {"trackId": "t1", "enabled": False}), ("track.solo", {"trackId": "t1", "enabled": False})])
        self.tool("set_mix", track_id="master", gain_db=-6, pan=0)
        self.assert_request("track.pan", {"trackId": "master", "pan": 0})
        revisions = [call.kwargs["expected_revision"] for call in self.mutations()]
        self.assertEqual(revisions, list(range(7, 13)))

    def test_midi_creation_parses_note_names_and_maps_beats(self):
        result = self.tool("create_midi_clip", track_id="t1", start_beat=8, length_beats=4,
                           notes=[{"pitch": "F#3", "start_beat": 0.5, "length_beats": 1, "velocity": 88}], name="Bass")
        self.assertEqual(result["clip_id"], "c2")
        self.assert_request("midi.add", {"trackId": "t1", "startBeat": 8, "lengthBeats": 4, "name": "Bass",
                                         "notes": [{"pitch": 54, "startBeat": 0.5, "lengthBeats": 1, "velocity": 88}]})
        self.tool("create_midi_clip", track_id="t1", start_beat=0, length_beats=1, notes=[])
        self.assertEqual(self.mutations()[-1].args[1]["name"], "MIDI")

    def test_replace_append_and_clear_notes(self):
        note = {"pitch": "E4", "start_beat": 1, "length_beats": 1}
        result = self.tool("write_notes", clip_id="c1", notes=[note], mode="replace")
        self.assertEqual(result["note_count"], 1)
        self.assert_request("midi.set_notes", {"clipId": "c1", "notes": [{"pitch": 64, "startBeat": 1, "lengthBeats": 1, "velocity": 100}]})
        result = self.tool("write_notes", clip_id="c1", notes=[note], mode="add")
        self.assertEqual(result["note_count"], 2)
        self.tool("write_notes", clip_id="c1", notes=[])
        self.assert_request("midi.set_notes", {"clipId": "c1", "notes": []})

    def test_clip_edit_shapes(self):
        cases = [
            ("move_clip", {"clip_id": "c1", "start_beat": 10, "track_id": "t2"}, "clip.move", {"clipId": "c1", "startBeat": 10, "trackId": "t2"}),
            ("resize_clip", {"clip_id": "c1", "start_beat": 2, "length_beats": 2}, "clip.resize", {"clipId": "c1", "startBeat": 2, "lengthBeats": 2}),
            ("duplicate_clip", {"clip_id": "c1", "start_beat": 0, "track_id": "t2"}, "clip.duplicate", {"clipId": "c1", "startBeat": 0, "trackId": "t2"}),
            ("duplicate_clip", {"clip_id": "c1"}, "clip.duplicate", {"clipId": "c1"}),
            ("split_clip", {"clip_id": "c1", "beat": 6}, "clip.split", {"clipId": "c1", "beat": 6}),
            ("delete_clips", {"clip_ids": ["c1", "a1", "c1"]}, "clip.delete", {"clipIds": ["c1", "a1"]}),
            ("quantize", {"clip_id": "c1", "grid": 0.25, "strength": 0.7}, "midi.quantize", {"clipId": "c1", "grid": 0.25, "strength": 0.7}),
        ]
        for tool, args, method, params in cases:
            with self.subTest(tool=tool, args=args):
                result = self.tool(tool, **args)
                self.assert_request(method, params)
                if tool == "split_clip":
                    self.assertEqual(result["clip_ids"], ["left", "right"])

    def test_audio_import_uses_beats(self):
        self.tool("import_audio", track_id="t1", path="C:/Samples/kick.wav", start_beat=4)
        self.assert_request("audio.import", {"trackId": "t1", "path": "C:/Samples/kick.wav", "startBeat": 4})

    def test_route_multiple_tracks_and_update_a_send(self):
        self.tool("add_track", name="Drums", kind="group")
        self.assert_request("track.add", {"name": "Drums", "kind": "group"})
        self.tool("add_track", name="Reverb", kind="return")
        self.assert_request("track.add", {"name": "Reverb", "kind": "return"})
        result = self.tool("set_track_output", track_ids=["t1", "t2", "t1"], output_id="g1")
        self.assert_request("routing.output_set", {"trackIds": ["t1", "t2"], "outputId": "g1"})
        self.assertEqual(result["track_ids"], ["t1", "t2"])
        send = self.tool("set_send", track_id="t1", return_id="r1", gain_db=0, pre_fader=False, enabled=False)
        self.assertEqual(send["send_id"], "s1")
        self.assert_request("routing.send_set", {"trackId": "t1", "returnId": "r1", "db": 0, "preFader": False, "enabled": False})
        self.tool("remove_send", track_id="t1", return_id="r1")
        self.assert_request("routing.send_remove", {"trackId": "t1", "returnId": "r1"})

    def test_plugin_sidechain_discovery_and_configuration(self):
        effect = {"id": "compressor", "name": "Compressor", "sidechainChannels": 1, "sidechainSourceId": "key"}
        self.state["tracks"][0]["plugins"].append(effect)
        info = next(p for p in self.tool("get_project")["tracks"][0]["plugins"] if p["id"] == "compressor")
        self.assertEqual((info["sidechain_channels"], info["sidechain_source_track_id"]), (1, "key"))
        for source in ("new-key", None):
            with self.subTest(source=source):
                result = self.tool("set_plugin_sidechain", instance_id="compressor", source_track_id=source)
                self.assert_request("routing.sidechain_set", {"instanceId": "compressor", "sourceTrackId": source})
                self.assertEqual((result["instance_id"], result["source_track_id"]), ("compressor", source))
        with self.assertRaises(ToolError):
            self.tool("set_plugin_sidechain", instance_id="compressor")

    def test_sidechain_sources_shape(self):
        self.tool("set_plugin_sidechain_sources", instance_id="compressor", sources=[
            {"track_id": "kick"}, {"track_id": "snare", "gain_db": -6, "pre_fader": True}])
        self.assert_request("routing.sidechain_set", {"instanceId": "compressor", "sources": [
            {"trackId": "kick", "gainDb": 0, "preFader": False}, {"trackId": "snare", "gainDb": -6, "preFader": True}]})
        self.tool("set_plugin_sidechain_sources", instance_id="compressor", sources=[])
        self.assert_request("routing.sidechain_set", {"instanceId": "compressor", "sources": []})
        for bad in ([{"track_id": "kick", "gain_db": 20}], [{"track_id": "k"}] * 9):
            with self.subTest(bad=len(bad)), self.assertRaises(ToolError):
                self.tool("set_plugin_sidechain_sources", instance_id="compressor", sources=bad)

    def test_latency_report_is_read_only_and_ranks_plugins(self):
        report = self.tool("get_latency_report")
        self.assertEqual([p["instance_id"] for p in report["largest_plugins"]], ["p3", "p1"])
        self.assertEqual(report["largest_plugins"][0]["latency_ms"], 32.0)

    def test_monitor_section_is_engine_only(self):
        state = self.tool("set_monitor", mode="mono", dim=True)
        self.assertEqual((state["mode"], state["dim"]), ("mono", True))
        self.assertEqual(self.calls("monitor.set")[-1].args, ("monitor.set", {"mode": "mono", "dim": True}))
        with self.assertRaises(ToolError):
            self.tool("set_monitor")
        with self.assertRaises(ToolError):
            self.tool("set_monitor", mode="surround")
        with self.assertRaises(ToolError):
            self.tool("set_monitor_reference", path="relative.wav")
        loaded = self.tool("set_monitor_reference", path="C:/refs/ref.wav")
        self.assertEqual(loaded["reference"]["lufs"], -9.5)
        self.assertIsNone(self.tool("set_monitor_reference")["reference"])
        self.assertEqual(self.mutations(), [])

    def test_channel_listen_delay_and_solo_safe(self):
        state = self.tool("listen_to_channel", track_id="t1", mode="pfl")
        self.assertEqual((state["listen_mode"], state["listening_track_ids"]), ("pfl", ["t1"]))
        self.assertEqual(self.calls("monitor.listen")[-1].args, ("monitor.listen", {"trackId": "t1", "enabled": True, "exclusive": True}))
        self.assertEqual(self.tool("listen_to_channel", clear=True)["listening_track_ids"], [])
        self.assertEqual(self.mutations(), [], "listening never touches the project")
        delayed = self.tool("set_track_delay", track_id="t1", ms=-3.5)
        self.assert_request("track.delay", {"trackId": "t1", "ms": -3.5})
        self.assertEqual(delayed["delay_ms"], -3.5)
        with self.assertRaises(ToolError):
            self.tool("set_track_delay", track_id="t1", ms=400)
        safe = self.tool("set_solo_safe", track_id="t1", enabled=True)
        self.assert_request("track.solo_safe", {"trackId": "t1", "enabled": True})
        self.assertTrue(safe["solo_safe"])
        self.tool("recall_mixer_snapshot", snapshot_id="mix-1", include=["delay"])
        self.assert_request("mixer.snapshot_recall", {"snapshotId": "mix-1", "include": ["delay"]})

    def test_match_eq(self):
        self.assertFalse(self.tool("match_eq", instance_id="p1", action="status")["learning"])
        self.assertTrue(self.tool("match_eq", instance_id="p1", action="learn")["learning"])
        self.assertEqual(self.calls("eq.match_learn")[-1].args, ("eq.match_learn", {"instanceId": "p1", "enabled": True}))
        with self.assertRaises(ToolError):
            self.tool("match_eq", instance_id="p1", action="apply", reference_path="ref.wav")
        matched = self.tool("match_eq", instance_id="p1", action="apply", amount=50, reference_path="C:/refs/ref.wav")
        self.assert_request("eq.match_apply", {"instanceId": "p1", "amount": 50, "referencePath": "C:/refs/ref.wav"})
        self.assertEqual(len(matched["bands"]), 8)
        self.assertEqual(matched["level_offset_db"], 2.5)

    def test_mixer_snapshots(self):
        self.assertEqual(self.tool("list_mixer_snapshots")["snapshots"][0]["snapshot_id"], "mix-1")
        saved = self.tool("save_mixer_snapshot", name="Chorus")
        self.assert_request("mixer.snapshot_save", {"name": "Chorus"})
        self.assertEqual(saved["snapshot_id"], "mix-2")
        recalled = self.tool("recall_mixer_snapshot", snapshot_id="mix-1", include=["levels", "levels", "sends"], track_ids=["t1"])
        self.assert_request("mixer.snapshot_recall", {"snapshotId": "mix-1", "include": ["levels", "sends"], "trackIds": ["t1"]})
        self.assertEqual((recalled["applied"], recalled["skipped"][0]["reason"]), (4, "automated"))
        diff = self.tool("compare_mixer_snapshot", snapshot_id="mix-1")
        self.assertFalse(diff["matches"])
        self.tool("edit_mixer_snapshot", snapshot_id="mix-1", name="Verse 2")
        self.assert_request("mixer.snapshot_rename", {"snapshotId": "mix-1", "name": "Verse 2"})
        self.tool("edit_mixer_snapshot", snapshot_id="mix-1", delete=True)
        self.assert_request("mixer.snapshot_delete", {"snapshotId": "mix-1"})
        with self.assertRaises(ToolError):
            self.tool("edit_mixer_snapshot", snapshot_id="mix-1")
        with self.assertRaises(ToolError):
            self.tool("recall_mixer_snapshot", snapshot_id="mix-1", include=["faders"])

    def test_instrument_output_discovery_and_selection(self):
        output = {"index": 1, "name": "Aux", "channels": 2, "enabled": True, "trackId": "out1"}
        self.state["tracks"][0]["plugins"][0]["outputBuses"] = [output]
        expected = {"index": 1, "name": "Aux", "channels": 2, "enabled": True, "track_id": "out1"}
        plugin = self.tool("get_project")["tracks"][0]["plugins"][0]
        self.assertEqual(plugin["output_buses"], [expected])
        result = self.tool("set_instrument_outputs", instance_id="p1", bus_indices=[1, 1])
        self.assert_request("routing.instrument_outputs_set", {"instanceId": "p1", "busIndices": [1]})
        self.assertEqual(result["output_buses"], [expected])
        self.tool("set_instrument_outputs", instance_id="p1", bus_indices=[])
        self.assert_request("routing.instrument_outputs_set", {"instanceId": "p1", "busIndices": []})
        with self.assertRaises(ToolError):
            self.tool("set_instrument_outputs", instance_id="p1", bus_indices=[0])

    def test_midi_clip_channels_are_discoverable_and_editable(self):
        self.state["tracks"][0]["clips"][0]["midiChannel"] = 5
        self.assertEqual(self.tool("get_clip_notes", clip_id="c1")["midi_channel"], 5)
        self.tool("set_midi_channel", clip_id="c1", midi_channel=16)
        self.assert_request("midi.channel_set", {"clipId": "c1", "midiChannel": 16})
        self.tool("create_midi_clip", track_id="t1", start_beat=0, length_beats=4, notes=[], midi_channel=2)
        self.assert_request("midi.add", {"trackId": "t1", "startBeat": 0, "lengthBeats": 4,
                                         "notes": [], "name": "MIDI", "midiChannel": 2})
        with self.assertRaises(ToolError):
            self.tool("set_midi_channel", clip_id="c1", midi_channel=17)

    def test_routing_discovery_and_validation(self):
        self.state["tracks"][0].update(outputId="g1", sends=[{
            "id": "s1", "returnId": "r1", "db": -18, "preFader": True, "enabled": True,
        }])
        track = self.tool("get_project")["tracks"][0]
        self.assertEqual(track["output_id"], "g1")
        self.assertEqual(track["sends"], [{"id": "s1", "return_id": "r1", "gain_db": -18, "pre_fader": True, "enabled": True}])
        for name, args in [
            ("set_track_output", {"track_ids": [], "output_id": "master"}),
            ("set_send", {"track_id": "t1", "return_id": "r1", "gain_db": 7}),
            ("set_send", {"track_id": "t1", "return_id": "r1", "pre_fader": "true"}),
        ]:
            with self.subTest(name=name), self.assertRaises(ToolError):
                self.tool(name, **args)
        self.assertEqual(self.mutations(), [])

    def test_audio_processing_fields_and_normalize(self):
        self.tool("set_audio_clip", clip_id="a1", transpose=0.5, reversed=True,
                  polarity_inverted=True, channels="swap", pan=-1)
        self.assert_request("clip.audio_set", {"clipId": "a1", "transpose": 0.5, "reversed": True,
                            "polarityInverted": True, "channels": "swap", "pan": -1})
        self.tool("clip_normalize", clip_id="a1", target_db=-1)
        self.assert_request("clip.normalize", {"clipId": "a1", "targetDb": -1, "mode": "peak"})
        for tool, args in [("set_audio_clip", {"transpose": 25}), ("set_audio_clip", {"pan": 2}),
                           ("set_audio_clip", {"channels": "bad"}), ("clip_normalize", {"target_db": 1})]:
            with self.subTest(tool=tool, args=args), self.assertRaises(ToolError):
                self.tool(tool, clip_id="a1", **args)
        self.assertEqual(len(self.mutations()), 2)

    def test_clip_gain_fades_and_midi_steps_use_one_native_edit_each(self):
        self.tool("set_audio_clip", clip_id="a1", gain_db=-3, fade_in_ms=0, fade_out_ms=120)
        self.assert_request("clip.audio_set", {"clipId": "a1", "gainDb": -3, "fadeInMs": 0, "fadeOutMs": 120})
        self.tool("set_midi_step", clip_id="c1", pitch=36, start_beat=0.5, enabled=True, length_beats=0.2, velocity=90)
        self.assert_request("midi.step_set", {"clipId": "c1", "pitch": 36, "startBeat": 0.5,
                                             "enabled": True, "lengthBeats": 0.2, "velocity": 90})
        self.tool("set_midi_step", clip_id="c1", pitch=36, start_beat=0.5, enabled=False)
        self.assert_request("midi.step_set", {"clipId": "c1", "pitch": 36, "startBeat": 0.5, "enabled": False})

    def test_crossfade_preview_is_read_only_and_apply_uses_the_reviewed_revision(self):
        pair = {"left_clip_id": "a1", "right_clip_id": "a2", "length_ms": 100, "curve": "linear"}
        wire = {"leftClipId": "a1", "rightClipId": "a2", "lengthMs": 100, "curve": "linear"}
        preview = self.tool("preview_audio_crossfade", **pair)
        self.assertEqual(self.calls("clip.crossfade_preview")[-1].args[1], wire)
        self.assertEqual(self.mutations(), [])
        self.assertEqual(preview["crossfade"]["start_seconds"], .95)
        result = self.tool("apply_audio_crossfade", revision=preview["revision"], **pair)
        self.assertEqual(result["crossfade"], preview["crossfade"])
        self.assert_request("clip.crossfade", wire)
        self.assertEqual(self.mutations()[-1].kwargs["expected_revision"], preview["revision"])
        with self.assertRaisesRegex(ToolError, "Project changed"):
            self.tool("apply_audio_crossfade", revision=preview["revision"], **pair)
        self.assertEqual(len(self.mutations()), 2)

    def test_fade_handles_and_curves_have_typed_inputs(self):
        self.tool("set_audio_clip", clip_id="a1", fade_in_end_beat=3.5, fade_out_curve="smooth")
        self.assert_request("clip.audio_set", {"clipId": "a1", "fadeInEndBeat": 3.5, "fadeOutCurve": "smooth"})
        for name, args in [
            ("set_audio_clip", {"clip_id": "a1", "fade_in_ms": 10, "fade_in_end_beat": 3}),
            ("set_audio_clip", {"clip_id": "a1", "fade_out_curve": "bogus"}),
            ("preview_audio_crossfade", {"left_clip_id": "a1", "right_clip_id": "a1"}),
            ("preview_audio_crossfade", {"left_clip_id": "a1", "right_clip_id": "a2", "length_ms": -1}),
            ("apply_audio_crossfade", {"left_clip_id": "a1", "right_clip_id": "a2"}),
        ]:
            with self.subTest(name=name), self.assertRaises(ToolError):
                self.tool(name, **args)
        self.assertEqual(len(self.mutations()), 1)
        self.assertEqual(self.calls("clip.crossfade_preview"), [])

    def test_transient_analysis_and_alignment_share_the_reviewed_plan(self):
        analysis = self.tool("get_audio_transients", clip_id="a1", sensitivity=.75, minimum_gap_ms=85,
                             start_seconds=.25, end_seconds=2)
        self.assertEqual(self.calls("audio.transients")[-1].args[1],
                         {"clipId": "a1", "sensitivity": .75, "minimumGapMs": 85, "startSeconds": .25, "endSeconds": 2})
        self.assertEqual(analysis["markers"][0], {"source_seconds": .63, "beat": 1.26, "strength": .92, "editable": True})
        command = {"mode": "quantize", "grid": .25, "source_seconds": [.63]}
        preview = self.tool("preview_transient_edit", clip_id="a1", source_version=analysis["source_version"], command=command)
        self.assertEqual(preview["positions"][0]["target_beat"], 1.25)
        self.assertEqual(preview["anchors"][-1], {"source_seconds": .63, "target_beat": 1.25})
        self.assertEqual(self.mutations(), [])
        applied = self.tool("apply_transient_edit", clip_id="a1", source_version=preview["source_version"],
                            revision=preview["revision"], command=command)
        self.assert_request("audio.transient_apply", {"clipId": "a1", "sourceVersion": "asset-1", "mode": "quantize",
                                                      "sourceSeconds": [.63], "grid": .25, "strength": 1})
        self.assertEqual(applied["positions"], preview["positions"])
        with self.assertRaisesRegex(ToolError, "Project changed"):
            self.tool("apply_transient_edit", clip_id="a1", source_version=preview["source_version"],
                      revision=preview["revision"], command=command)

    def test_transient_slicing_returns_ids_and_rejects_invalid_inputs(self):
        command = {"mode": "slice", "source_seconds": [.63]}
        preview = self.tool("preview_transient_edit", clip_id="a1", command=command)
        self.assertEqual(preview["slice_count"], 2)
        result = self.tool("apply_transient_edit", clip_id="a1", source_version=preview["source_version"],
                           revision=preview["revision"], command=command)
        self.assertEqual(result["clip_ids"], ["a1", "a2"])
        for name, kwargs in [
            ("get_audio_transients", {"start_seconds": 2, "end_seconds": 1}),
            ("get_audio_transients", {"minimum_gap_ms": 11}),
            ("preview_transient_edit", {"command": {"mode": "slice", "source_seconds": [.1, .1]}}),
            ("preview_transient_edit", {"command": {"mode": "quantize", "source_seconds": [.1], "grid": .01}}),
            ("apply_transient_edit", {"command": command, "revision": result["revision"]}),
        ]:
            with self.subTest(name=name), self.assertRaises(ToolError):
                self.tool(name, clip_id="a1", **kwargs)
        self.assertEqual(len(self.mutations()), 1)

    def test_transient_pad_preview_and_async_apply_use_reviewed_mappings(self):
        command = {"mode": "pads", "source_seconds": [.63], "first_note": 48, "mute_source": False}
        preview = self.tool("preview_transient_edit", clip_id="a1", command=command)
        self.assertEqual(preview["pads"], [{"note": 48, "start_beat": 0, "end_beat": 1.26, "frames": 30240},
                                          {"note": 49, "start_beat": 1.26, "end_beat": 4, "frames": 65760}])
        self.assertEqual(preview["sample_rate"], 48000)
        self.assertFalse(preview["mute_source"])
        result = self.tool("apply_transient_edit", clip_id="a1", source_version=preview["source_version"],
                           revision=preview["revision"], command=command)
        self.assertEqual(result, {**preview, "job_id": "p1"})
        self.assert_request("audio.transient_apply", {"clipId": "a1", "sourceVersion": "asset-1", "mode": "pads",
                                                     "sourceSeconds": [.63], "firstNote": 48, "muteSource": False})
        self.jobs = [{"jobId": "p1", "kind": "track_render", "running": False,
                      "result": {"ok": True, "operation": "slice_pads", "padCount": 2, "sourceClipId": "a1",
                                 "trackId": "t2", "clipId": "c2", "sourceMuted": False}}]
        job = self.tool("get_track_render", job_id="p1")
        self.assertFalse(job["running"])
        self.assertEqual(job["result"], {"ok": True, "operation": "slice_pads", "pad_count": 2, "source_clip_id": "a1",
                                        "track_id": "t2", "clip_id": "c2", "source_muted": False})
        for invalid in [{"first_note": 127}, {"first_note": 1.5}, {"source_seconds": [i / 10 for i in range(32)]}]:
            with self.subTest(invalid=invalid), self.assertRaises(ToolError):
                self.tool("preview_transient_edit", clip_id="a1", command={**command, **invalid})

    def test_audio_groove_capture_and_alignment_preserve_the_reviewed_source(self):
        source = {"clip_id": "a1", "name": "Pocket", "grid": .25, "step_count": 8,
                  "audio": {"source_version": "asset-1", "hits": [{"source_seconds": .63, "strength": .92}, {"source_seconds": .9}]}}
        preview = self.tool("preview_groove_capture", source=source)
        self.assertEqual(self.mutations(), [])
        wire = {"clipId": "a1", "name": "Pocket", "grid": .25, "stepCount": 8,
                "audio": {"sourceVersion": "asset-1", "hits": [{"sourceSeconds": .63, "strength": .92}, {"sourceSeconds": .9}]}}
        self.assertEqual(self.calls("groove.capture_preview")[-1].args[1], wire)
        saved = self.tool("save_groove", source=source, revision=preview["revision"])
        self.assert_request("groove.capture", wire)
        groove_id = saved["groove"]["id"]
        self.assertEqual(self.tool("get_grooves", groove_id=groove_id)["groove"]["cells"],
                         [{"index": 5, "offset_beats": .01, "reference_velocity": 117}])
        with self.assertRaisesRegex(ToolError, "Project changed"):
            self.tool("save_groove", source=source, revision=preview["revision"])
        command = {"mode": "groove", "source_seconds": [.63], "groove_id": groove_id, "timing": .8, "phase": "bar"}
        proposed = self.tool("preview_transient_edit", clip_id="a1", command=command, source_version="asset-1")
        self.assertEqual(proposed["groove_id"], groove_id)
        applied = self.tool("apply_transient_edit", clip_id="a1", command=command, revision=proposed["revision"], source_version="asset-1")
        self.assertEqual(applied["anchors"], proposed["anchors"])
        self.assert_request("audio.transient_apply", {"clipId": "a1", "sourceVersion": "asset-1", "mode": "groove", "sourceSeconds": [.63],
                                                     "grooveId": groove_id, "phase": "bar", "capture": 1, "timing": .8})

    def test_midi_groove_can_select_notes_in_a_batch_and_rejects_stale_or_ambiguous_targets(self):
        groove_id = self.groove["id"]
        target = {"clip_id": "c1", "note_indices": [2]}
        command = {"groove_id": groove_id, "targets": [target, {"clip_id": "c2"}], "timing": .65, "velocity": .5, "capture": .8}
        preview = self.tool("preview_midi_groove", command=command)
        self.assertEqual(preview["clips"][0]["positions"][0],
                         {"index": 2, "pitch": 64, "before_beat": 1.25, "target_beat": 1.26, "length_beats": .2,
                          "before_velocity": 90, "velocity": 96, "status": "moved"})
        self.assertEqual(self.mutations(), [])
        result = self.tool("apply_midi_groove", command=command, revision=preview["revision"])
        self.assertEqual(result["clips"], preview["clips"])
        self.assert_request("groove.midi_apply", {"grooveId": groove_id, "targets": [{"clipId": "c1", "noteIndices": [2]}, {"clipId": "c2"}],
                                                 "timing": .65, "velocity": .5, "capture": .8, "phase": "clip"})
        with self.assertRaisesRegex(ToolError, "Project changed"):
            self.tool("apply_midi_groove", command=command, revision=preview["revision"])
        before = len(self.calls("groove.midi_preview"))
        for invalid in [{"targets": [target, target]}, {"targets": [{"clip_id": "c1", "note_indices": [0, 0]}]}, {"capture": 1.5}]:
            with self.subTest(invalid=invalid), self.assertRaises(ToolError):
                self.tool("preview_midi_groove", command={**command, **invalid})
        self.assertEqual(len(self.calls("groove.midi_preview")), before)

    def test_new_clip_tools_validate_before_sending_mutations(self):
        for name, args in [
            ("set_audio_clip", {"clip_id": "a1"}),
            ("set_audio_clip", {"clip_id": "a1", "fade_in_ms": -1}),
            ("set_midi_step", {"clip_id": "c1", "pitch": 36, "start_beat": 0.5, "enabled": True}),
            ("set_midi_step", {"clip_id": "c1", "pitch": 128, "start_beat": 0.5, "enabled": False}),
        ]:
            with self.subTest(name=name, args=args), self.assertRaises(ToolError):
                self.tool(name, **args)
        self.assertEqual(self.mutations(), [])

    def test_plugin_list_filters_name_manufacturer_category_and_type(self):
        result = self.tool("list_available_plugins", filter="ACME", type="instrument")
        self.assertEqual([plugin["id"] for plugin in result["plugins"]], ["synth"])
        result = self.tool("list_available_plugins", filter="eq", type="effect")
        self.assertEqual([plugin["id"] for plugin in result["plugins"]], ["eq"])
        self.assertEqual(self.tool("list_available_plugins", filter="none")["count"], 0)

    def test_preset_search_and_mutation_payloads(self):
        self.assertEqual(self.tool("list_sound_presets", query="tracktion", favorite_only=True)["count"], 1)
        self.assertEqual(self.tool("list_sound_presets", query="room", kind="effects")["presets"][0]["name"], "Room FX")
        self.assertEqual(self.mutations(), [])
        saved = self.tool("save_sound_preset", kind="device", name="Warm Pad", instance_id="p1")
        preset_id = saved["preset"]["id"]
        self.assert_request("preset.save", {"kind": "device", "name": "Warm Pad", "instanceId": "p1"})
        self.tool("update_sound_preset", preset_id=preset_id, favorite=False)
        self.assert_request("preset.update", {"presetId": preset_id, "favorite": False})
        result = self.tool("load_sound_preset", preset_id=preset_id, instance_id="p1")
        self.assert_request("preset.apply", {"presetId": preset_id, "instanceId": "p1"})
        self.assertEqual(result["instance_ids"], ["p1"])
        self.tool("load_sound_preset", preset_id=preset_id, track_id="t1", replace_effects=True)
        self.assert_request("preset.apply", {"presetId": preset_id, "trackId": "t1", "replaceEffects": True})

    def test_preset_rejects_invalid_destinations_and_names(self):
        for tool, arguments in [
            ("save_sound_preset", {"kind": "device", "name": "Pad", "track_id": "t1"}),
            ("save_sound_preset", {"kind": "track", "name": "two\nlines", "track_id": "t1"}),
            ("load_sound_preset", {"preset_id": "../../escape", "new_track": True}),
            ("load_sound_preset", {"preset_id": self.sound["id"], "track_id": "t1", "new_track": True}),
            ("update_sound_preset", {"preset_id": self.sound["id"]}),
        ]:
            with self.subTest(tool=tool, arguments=arguments), self.assertRaises(ToolError):
                self.tool(tool, **arguments)
        self.assertEqual(self.mutations(), [])
        self.assertEqual(self.mutations(), [])

    def test_scan_selects_file_bundle_folder_and_default(self):
        for path, method, params in [("C:/VST/Synth.VST3", "plugins.scan", {"path": "C:/VST/Synth.VST3"}),
                                     ("C:/VST/Synth.vst3/", "plugins.scan", {"path": "C:/VST/Synth.vst3/"}),
                                     ("C:/VST", "plugins.scan_folder", {"path": "C:/VST"}),
                                     (None, "plugins.scan_folder", {})]:
            with self.subTest(path=path):
                self.assertEqual(self.tool("scan_plugins", path=path)["job_id"], "j1")
                self.assert_request(method, params)

    def test_external_and_all_builtin_plugin_types(self):
        self.assertEqual(self.tool("add_plugin", track_id="master", plugin_id="eq")["instance_id"], "p2")
        self.assert_request("plugin.load", {"trackId": "master", "pluginId": "eq"})
        for kind in ["4osc", "eq", "reverb", "delay", "compressor", "chorus", "drum_rack", "afm_spectral_eq", "afm_lufs", "afm_spectrum"]:
            with self.subTest(kind=kind):
                self.tool("add_plugin", track_id="t1", builtin_type=kind)
                self.assert_request("plugin.builtin", {"trackId": "t1", "type": kind})

    def test_add_plugin_can_create_its_track_in_one_request(self):
        self.tool("add_plugin", new_track_name="Bass", plugin_id="synth")
        self.assert_request("plugin.load", {"newTrack": True, "name": "Bass", "pluginId": "synth"})
        with self.assertRaises(ToolError):
            self.tool("add_plugin", track_id="t1", new_track_name="Bass", plugin_id="synth")
        self.assertEqual(len(self.mutations()), 1)

    def test_plugin_controls(self):
        for command, method, extras in [({"action": "remove"}, "plugin.remove", {}),
                                         ({"action": "set_enabled", "enabled": False}, "plugin.enable", {"enabled": False}),
                                         ({"action": "open_editor"}, "plugin.editor", {})]:
            with self.subTest(command=command):
                self.tool("control_plugin", instance_id="p1", command=command)
                self.assert_request(method, {"instanceId": "p1", **extras})

    def test_spectrum_read_releases_subscription_and_master_reset_is_transient(self):
        with patch.object(server, '_read', side_effect=[{}, {'fftFrames': 2, 'frozen': True}, {}]) as read:
            result = self.tool('get_builtin_spectrum', instance_id='p1')
            self.assertEqual(result['status'], 'ready')
            self.assertEqual(read.call_args_list[0].args[0], 'plugin.analysis_subscribe')
            self.assertTrue(read.call_args_list[0].args[1]['enabled'])
            self.assertFalse(read.call_args_list[-1].args[1]['enabled'])
        with patch.object(server, '_read', return_value={'instanceId': 'master'}) as read:
            self.tool('reset_builtin_analysis', instance_id='master')
            read.assert_called_once_with('plugin.analysis_reset', {'instanceId': 'master'})

    def test_spectrum_subscription_released_after_read_failure(self):
        with patch.object(server, '_read', side_effect=[{}, RuntimeError('measurement unavailable'), {}]) as read:
            with self.assertRaises(ToolError):
                self.tool('get_builtin_spectrum', instance_id='p1')
            self.assertFalse(read.call_args_list[-1].args[1]['enabled'])

    def test_parameter_search_and_batch_shapes(self):
        result = self.tool("get_plugin_parameters", instance_id="p1", search="HZ")
        self.assertEqual(result["parameters"][0]["parameter_id"], "cutoff")
        self.assertEqual(result["count"], 1)
        result = self.tool("set_plugin_parameters", instance_id="p1", values=[
            {"parameter_id": "cutoff", "normalized": 0.25}, {"parameter_id": "gain", "normalized": 1}])
        self.assertEqual(result["parameter_ids"], ["cutoff", "gain"])
        self.assertEqual([call.args for call in self.mutations()], [
            ("plugin.parameter_set", {"instanceId": "p1", "parameterId": "cutoff", "normalized": 0.25}),
            ("plugin.parameter_set", {"instanceId": "p1", "parameterId": "gain", "normalized": 1})])

    def test_parameter_values_in_units_for_builtins(self):
        self.parameters = [{"id": "threshold", "name": "阈值", "label": "", "text": "-18.00 dB", "normalized": 0.7,
                            "minimum": -60, "maximum": 0, "unit": "dB"},
                           {"id": "detector", "name": "检测方式", "label": "", "text": "峰值", "normalized": 0,
                            "minimum": 0, "maximum": 1, "unit": "", "choices": ["峰值", "RMS"]},
                           {"id": "gain", "name": "Output Gain", "label": "dB", "text": "0 dB", "normalized": 0.5}]
        self.tool("set_plugin_parameters", instance_id="p1", values=[
            {"parameter_id": "threshold", "value": -24}, {"parameter_id": "detector", "value": 1},
            {"parameter_id": "gain", "normalized": 0.25}])
        self.assertEqual([call.args[1]["normalized"] for call in self.mutations()], [0.6, 1.0, 0.25])
        for values in [[{"parameter_id": "threshold", "value": 6}],           # above maximum
                       [{"parameter_id": "gain", "value": -3}],               # third-party: no unit range
                       [{"parameter_id": "threshold", "value": -3, "normalized": 0.5}],
                       [{"parameter_id": "threshold"}]]:
            with self.subTest(values=values), self.assertRaises(ToolError):
                self.tool("set_plugin_parameters", instance_id="p1", values=values)
        self.assertEqual(len(self.mutations()), 3)

    def test_synth_fx_order_and_randomize(self):
        order = ["eq", "dist", "comp", "chorus", "phaser", "delay", "reverb"]
        self.tool("set_synth_fx_order", instance_id="p1", order=order)
        self.assert_request("plugin.synth_fx_order", {"instanceId": "p1", "order": order})
        self.tool("set_synth_fx_order", instance_id="p1", reset=True)
        self.assert_request("plugin.synth_fx_order", {"instanceId": "p1", "reset": True})
        for kwargs in [dict(), dict(order=order, reset=True), dict(order=["dist"] * 7), dict(order=order[:6]),
                       dict(order=order[:6] + ["flanger"])]:
            with self.subTest(kwargs=kwargs), self.assertRaises(ToolError):
                self.tool("set_synth_fx_order", instance_id="p1", **kwargs)
        self.tool("randomize_synth", instance_id="p1", style="pad", seed=7)
        self.assert_request("plugin.synth_randomize", {"instanceId": "p1", "style": "pad", "amount": 1, "seed": 7})
        self.tool("randomize_synth", instance_id="p1", amount=.2, groups=["filter", "fx"])
        self.assert_request("plugin.synth_randomize", {"instanceId": "p1", "style": "any", "amount": .2, "groups": ["filter", "fx"]})
        for kwargs in [dict(style="dubstep"), dict(amount=1.5), dict(groups=[]), dict(groups=["osc", "osc"]), dict(groups=["voices"]), dict(seed=0)]:
            with self.subTest(kwargs=kwargs), self.assertRaises(ToolError):
                self.tool("randomize_synth", instance_id="p1", **kwargs)
        self.assertEqual(len(self.mutations()), 4)

    def test_match_synth_sound(self):
        polls = []
        original = self.mock_host.request.side_effect

        def reply(method, params, *, expected_revision=None, request_id=None):
            if method == "plugin.synth_match":
                if params.get("action") == "start":
                    self.state["revision"] += 1
                    return {"id": request_id, "ok": True, "revision": self.state["revision"], "result": {"running": True, "progress": 0}}
                polls.append(params["action"])
                done = len(polls) >= 3
                return {"id": request_id, "ok": True, "revision": self.state["revision"], "result": {
                    "running": not done, "progress": 1 if done else .4, "distance": 4.2, "applied": done, "source": "cello.wav",
                    **({"startDistance": 15.0, "startedFrom": "拨弦", "note": 57, "cents": -3.0, "holdSeconds": 1.1} if done else {})}}
            return original(method, params, expected_revision=expected_revision, request_id=request_id)
        self.mock_host.request.side_effect = reply
        with patch.object(server.time, "sleep"):
            result = self.tool("match_synth_sound", instance_id="p1", path="E:/rec/cello.wav", note=57, seed=3)
        self.assert_request("plugin.synth_match", {"instanceId": "p1", "action": "start", "path": "E:/rec/cello.wav", "seconds": 3,
                                                   "evaluations": 2000, "note": 57, "seed": 3})
        self.assertTrue(result["applied"])
        self.assertEqual((result["distance"], result["startDistance"], result["startedFrom"], result["holdSeconds"]), (4.2, 15.0, "拨弦", 1.1))
        status = self.tool("match_synth_sound", instance_id="p1", action="status")
        self.assertTrue(status["status"]["applied"])
        self.tool("match_synth_sound", instance_id="p1", path="E:/rec/cello.wav", wait=False, evaluations=64)
        for kwargs in [dict(), dict(action="status", path="E:/a.wav"), dict(path="E:/a.wav", evaluations=8), dict(path="E:/a.wav", seconds=10),
                       dict(path="relative.wav")]:
            with self.subTest(kwargs=kwargs), self.assertRaises(ToolError):
                self.tool("match_synth_sound", instance_id="p1", **kwargs)
        self.assertEqual(len(self.mutations()), 2)

    def test_multisample_tools(self):
        loads = []
        original = self.mock_host.request.side_effect

        def reply(method, params, *, expected_revision=None, request_id=None):
            if method == "multisample.get":
                loads.append(method)
                status = "loading" if len(loads) < 2 else "ready"
                return {"id": request_id, "ok": True, "revision": self.state["revision"], "result": {
                    "status": status, "instrument": {"name": "Piano", "regions": 480}, "problems": [], "unsupported": [], "keyswitches": []}}
            if method in ("multisample.library", "multisample.presets"):
                return {"id": request_id, "ok": True, "revision": self.state["revision"], "result": {"method": method, **params}}
            if method == "multisample.load":
                self.state["revision"] += 1
                return {"id": request_id, "ok": True, "revision": self.state["revision"], "result": {"instanceId": params["instanceId"], "path": params["path"]}}
            return original(method, params, expected_revision=expected_revision, request_id=request_id)
        self.mock_host.request.side_effect = reply
        with patch.object(server.time, "sleep"):
            result = self.tool("load_multisample_instrument", instance_id="p1", path="E:/lib/Piano.sfz")
        self.assertEqual(result["status"], "ready")
        self.assertEqual(result["instrument"]["regions"], 480)
        self.assert_request("multisample.load", {"instanceId": "p1", "path": "E:/lib/Piano.sfz"})
        self.tool("load_multisample_instrument", instance_id="p1", path="E:/lib/GM.sf2", program=3, wait=False)
        self.assert_request("multisample.load", {"instanceId": "p1", "path": "E:/lib/GM.sf2", "program": 3})
        self.tool("load_multisample_instrument", instance_id="p1")
        self.assert_request("multisample.load", {"instanceId": "p1", "path": ""})
        listed = self.tool("list_multisample_library", query="piano", limit=5)
        self.assertEqual((listed["method"], listed["query"], listed["limit"]), ("multisample.library", "piano", 5))
        self.assertEqual(self.tool("list_soundfont_presets", path="E:/lib/GM.sf2")["path"], "E:/lib/GM.sf2")
        self.assertEqual(self.tool("get_multisample_instrument", instance_id="p1")["status"], "ready")
        with self.assertRaises(ToolError):
            self.tool("load_multisample_instrument", instance_id="p1", path="E:/lib/GM.sf2", program=-1)
        self.assertEqual(len(self.mutations()), 3)

    def test_granular_source_tool(self):
        original = self.mock_host.request.side_effect
        def reply(method, params, expected_revision=None, request_id=None):
            if method == "granular.load":
                self.state["revision"] += 1
                return {"id": request_id, "ok": True, "revision": self.state["revision"],
                        "result": {"instanceId": params["instanceId"], "path": params["path"], "loadError": "", "seconds": 2.5}}
            return original(method, params, expected_revision=expected_revision, request_id=request_id)
        self.mock_host.request.side_effect = reply
        result = self.tool("load_granular_source", instance_id="g1", path="E:/audio/pad.wav")
        self.assert_request("granular.load", {"instanceId": "g1", "path": "E:/audio/pad.wav"})
        self.assertIn("2.5 s", result["summary"])
        self.tool("load_granular_source", instance_id="g1")
        self.assert_request("granular.load", {"instanceId": "g1", "path": ""})
        self.assertEqual(len(self.mutations()), 2)

    def test_parameter_choice_labels_for_builtins(self):
        self.parameters = [{"id": "f1.type", "name": "滤波1 类型", "label": "", "text": "低通24", "normalized": 0.1,
                            "minimum": 0, "maximum": 10, "unit": "", "choices": ["低通12", "低通24", "高通12", "高通24", "带通",
                                                                                 "陷波", "峰值", "梯形低通", "梳状+", "梳状-", "元音"]},
                           {"id": "f1.cutoff", "name": "滤波1 截止频率", "label": "", "text": "20000 Hz", "normalized": 1,
                            "minimum": 20, "maximum": 20000, "unit": "Hz", "choices": []}]
        self.tool("set_plugin_parameters", instance_id="p1", values=[
            {"parameter_id": "f1.type", "choice": "梯形低通"}, {"parameter_id": "f1.cutoff", "value": 10010}])
        self.assertEqual([call.args[1]["normalized"] for call in self.mutations()], [0.7, 0.5])
        for values in [[{"parameter_id": "f1.type", "choice": "Moog"}],          # unknown option
                       [{"parameter_id": "f1.cutoff", "choice": "低通12"}],       # not a choice parameter
                       [{"parameter_id": "f1.type", "choice": "峰值", "value": 6}]]:
            with self.subTest(values=values), self.assertRaises(ToolError):
                self.tool("set_plugin_parameters", instance_id="p1", values=values)
        self.assertEqual(len(self.mutations()), 2)

    def test_synth_wavetable_sources(self):
        self.tool("set_synth_wavetable", instance_id="p1", oscillator="b", harmonics=[[1, 0, .5], [0, 1]], name="AI 频谱")
        self.assert_request("plugin.synth_wavetable", {"instanceId": "p1", "oscillator": "b", "select": True, "action": "set",
                                                       "harmonics": [[1, 0, .5], [0, 1]], "name": "AI 频谱"})
        self.tool("set_synth_wavetable", instance_id="p1", oscillator="a", path="C:/Samples/vox.wav", mode="windows", window_samples=1024)
        self.assert_request("plugin.synth_wavetable", {"instanceId": "p1", "oscillator": "a", "select": True, "action": "import",
                                                       "path": "C:/Samples/vox.wav", "mode": "windows", "windowSamples": 1024})
        self.tool("set_synth_wavetable", instance_id="p1", oscillator="c", clear=True)
        self.assert_request("plugin.synth_wavetable", {"instanceId": "p1", "oscillator": "c", "select": True, "action": "clear"})
        for kwargs in [dict(oscillator="a"),                                                   # no source
                       dict(oscillator="a", clear=True, harmonics=[[1]]),                      # two sources
                       dict(oscillator="a", cycles=[[0.0] * 8]),                               # too short
                       dict(oscillator="a", harmonics=[[1, 1]], phases=[[0]]),                 # shape mismatch
                       dict(oscillator="a", harmonics=[[1]], window_samples=512),              # import-only option
                       dict(oscillator="d", harmonics=[[1]])]:
            with self.subTest(kwargs=kwargs), self.assertRaises(ToolError):
                self.tool("set_synth_wavetable", instance_id="p1", **kwargs)
        self.assertEqual(len(self.mutations()), 3)

    def test_synth_lfo_shape_sources(self):
        self.tool("set_synth_lfo_shape", instance_id="p1", lfo=2, points=[[0, 0], [.5, 1, .3], [1, 0]])
        self.assert_request("plugin.synth_lfo_shape", {"instanceId": "p1", "lfo": 2, "points": [[0, 0], [.5, 1, .3], [1, 0]], "select": True})
        self.tool("set_synth_lfo_shape", instance_id="p1", lfo=1, steps=[1, -1, .5, 0], glide=.2)
        self.assert_request("plugin.synth_lfo_shape", {"instanceId": "p1", "lfo": 1, "steps": [1, -1, .5, 0], "glide": .2, "select": True})
        self.tool("set_synth_lfo_shape", instance_id="p1", lfo=4, clear=True)
        self.assert_request("plugin.synth_lfo_shape", {"instanceId": "p1", "lfo": 4, "clear": True})
        for kwargs in [dict(lfo=1), dict(lfo=5, steps=[0]), dict(lfo=1, points=[[.5, 0], [.2, 1]]),
                       dict(lfo=1, points=[[-.1, 0], [1, 0]]), dict(lfo=1, points=[[0, 0], [1, 1]], glide=.5),
                       dict(lfo=1, steps=[2])]:
            with self.subTest(kwargs=kwargs), self.assertRaises(ToolError):
                self.tool("set_synth_lfo_shape", instance_id="p1", **kwargs)
        self.assertEqual(len(self.mutations()), 3)

    def test_load_impulse_response_shape(self):
        self.tool("load_impulse_response", instance_id="p1", path="C:/Impulses/Hall.wav")
        self.assertEqual([call.args for call in self.mutations()],
                         [("plugin.state_set", {"instanceId": "p1", "properties": {"impulse": "C:/Impulses/Hall.wav"}})])
        with self.assertRaises(ToolError):
            self.tool("load_impulse_response", instance_id="p1", path="relative/Hall.wav")

    def test_synth_tuning_sources(self):
        self.tool("set_synth_tuning", instance_id="p1", edo=19)
        self.assert_request("plugin.synth_tuning", {"instanceId": "p1", "rootNote": 60, "rootFrequency": 261.6255653, "edo": 19})
        self.tool("set_synth_tuning", instance_id="p1", edo=13, period=3, root_note=57, root_frequency_hz=220)
        self.assert_request("plugin.synth_tuning", {"instanceId": "p1", "rootNote": 57, "rootFrequency": 220, "edo": 13, "period": 3})
        self.tool("set_synth_tuning", instance_id="p1", scala_text="Just\n2\n3/2\n2/1\n")
        self.assert_request("plugin.synth_tuning", {"instanceId": "p1", "rootNote": 60, "rootFrequency": 261.6255653, "scala": "Just\n2\n3/2\n2/1\n"})
        self.tool("set_synth_tuning", instance_id="p1", clear=True)
        self.assert_request("plugin.synth_tuning", {"instanceId": "p1", "clear": True})
        for kwargs in [dict(), dict(edo=12, clear=True), dict(scala_text="x\n1\n2/1", edo=5), dict(scala_path="C:/a.scl", period=3), dict(edo=0)]:
            with self.subTest(kwargs=kwargs), self.assertRaises(ToolError):
                self.tool("set_synth_tuning", instance_id="p1", **kwargs)
        self.assertEqual(len(self.mutations()), 4)

    def test_history_and_save_shapes(self):
        for action in ["undo", "redo"]:
            self.assertTrue(self.tool("edit_history", action=action)["applied"])
            self.assert_request(f"edit.{action}", {})
        self.assertEqual(self.tool("save_project")["path"], "C:/Projects/Song")
        self.assert_request("project.save", {})

    def test_new_uuid_and_fresh_revision_for_each_mutation(self):
        self.tool("add_track", name="A", kind="audio")
        self.tool("add_track", name="B", kind="audio")
        self.assertEqual([call.args[0] for call in self.calls()], ["session.get", "track.add", "session.get", "track.add"])
        self.assertEqual([call.kwargs["expected_revision"] for call in self.mutations()], [7, 8])
        ids = [call.kwargs["request_id"] for call in self.calls()]
        self.assertEqual(len(ids), len(set(ids)))

    def conflict_once(self, change=None):
        conflicted = False

        def reply(method, params, **kwargs):
            nonlocal conflicted
            if kwargs.get("expected_revision") is not None and not conflicted:
                conflicted = True
                self.state["revision"] += 1
                if change:
                    change()
                return {"ok": False, "revision": self.state["revision"], "error": "Project changed; read state again"}
            return self.reply(method, params, **kwargs)

        self.mock_host.request.side_effect = reply

    def test_conflict_rereads_revision_and_retries_once_with_new_uuid(self):
        self.conflict_once()
        result = self.tool("add_track", name="A", kind="audio")
        self.assertEqual(result["revision"], 9)
        self.assertEqual([call.args[0] for call in self.calls()], ["session.get", "track.add", "session.get", "track.add"])
        first, second = self.mutations()
        self.assertEqual([first.kwargs["expected_revision"], second.kwargs["expected_revision"]], [7, 8])
        self.assertNotEqual(first.kwargs["request_id"], second.kwargs["request_id"])

    def test_repeated_conflicts_stop_after_one_retry(self):
        def conflict(method, params, **kwargs):
            if method == "session.get":
                return self.reply(method, params, **kwargs)
            return {"ok": False, "error": "Project changed; read state again"}
        self.mock_host.request.side_effect = conflict
        with self.assertRaisesRegex(ToolError, "Project changed"):
            self.tool("delete_track", track_id="t1")
        self.assertEqual(len(self.mutations()), 2)
        self.assertEqual(len(self.calls("session.get")), 2)

    def test_lost_mutation_reply_reuses_same_id_content_and_revision(self):
        self.drop_replies.add("track.add")
        result = self.tool("add_track", name="A", kind="audio")
        self.assertEqual(result["track_id"], "t2")
        first, second = self.mutations()
        self.assertEqual(first, second)
        self.assertEqual(len(self.calls("session.get")), 1)
        self.assertEqual(self.state["revision"], 8)

    def test_transport_retry_is_bounded(self):
        def broken(method, params, **kwargs):
            if method == "session.get":
                return self.reply(method, params, **kwargs)
            raise TimeoutError("wire timeout")
        self.mock_host.request.side_effect = broken
        with self.assertRaisesRegex(ToolError, "wire timeout"):
            self.tool("delete_track", track_id="t1")
        self.assertEqual(len(self.mutations()), 2)
        self.assertEqual(*self.mutations())
        self.assertEqual(len(self.calls("session.get")), 1)

    def test_conflict_then_lost_reply_preserves_second_attempt_id(self):
        self.conflict_once()
        self.drop_replies.add("track.add")
        self.tool("add_track", name="A", kind="audio")
        first, second, third = self.mutations()
        self.assertNotEqual(first.kwargs["request_id"], second.kwargs["request_id"])
        self.assertEqual(second, third)
        self.assertEqual(self.state["revision"], 9)

    def test_reads_also_retry_transport_with_same_id(self):
        self.drop_replies.add("plugins.list")
        self.assertEqual(self.tool("list_available_plugins")["count"], 2)
        first, second = self.calls("plugins.list")
        self.assertEqual(first, second)

    def test_non_conflict_native_error_is_not_retried(self):
        def fail(method, params, **kwargs):
            if method == "session.get":
                return self.reply(method, params, **kwargs)
            return {"ok": False, "error": "Track not found"}
        self.mock_host.request.side_effect = fail
        with self.assertRaisesRegex(ToolError, "Track not found"):
            self.tool("delete_track", track_id="missing")
        self.assertEqual(len(self.mutations()), 1)

    def test_note_append_rebases_after_conflict_without_losing_concurrent_notes(self):
        concurrent = {"pitch": 67, "startBeat": 2, "lengthBeats": 1, "velocity": 70}
        self.conflict_once(lambda: self.state["tracks"][0]["clips"][0]["notes"].append(concurrent))
        result = self.tool("write_notes", clip_id="c1", mode="add",
                           notes=[{"pitch": "E4", "start_beat": 1, "length_beats": 1}])
        first, second = self.mutations()
        self.assertEqual(len(first.args[1]["notes"]), 2)
        self.assertEqual(len(second.args[1]["notes"]), 3)
        self.assertIn(concurrent, second.args[1]["notes"])
        self.assertEqual(result["note_count"], 3)

    def test_invalid_schema_inputs_make_no_host_requests(self):
        cases = [("transport", {"command": {"action": "seek"}}),
                 ("transport", {"command": {"action": "play", "bpm": 120}}),
                 ("transport", {"command": {"action": "set_tempo", "bpm": 301}}),
                 ("transport", {"command": {"action": "set_tempo", "bpm": 90, "from_beat": 4}}),
                 ("transport", {"command": {"action": "remove_tempo_point", "beat": 0}}),
                 ("transport", {"command": {"action": "set_tempo_map", "points": [{"beat": 4, "bpm": 120}]}}),
                 ("transport", {"command": {"action": "set_tempo_map", "points": [{"beat": 0, "bpm": 120},
                                                                                 {"beat": 0, "bpm": 150}]}}),
                 ("convert_timeline", {"positions": {"beats": [1], "seconds": [2]}}),
                 ("transport", {"command": {"action": "set_time_signature", "numerator": 0, "denominator": 4}}),
                 ("transport", {"command": {"action": "set_time_signature", "numerator": 3, "denominator": 3}}),
                 ("transport", {"command": {"action": "set_loop"}}),
                 ("transport", {"command": {"action": "set_punch"}}),
                 ("transport", {"command": {"action": "set_punch", "pre_roll_bars": 9}}),
                 ("transport", {"command": {"action": "set_punch", "start_beat": 12, "end_beat": 8}}),
                 ("add_track", {"name": "A", "kind": "midi"}),
                 ("add_track", {"name": "A", "kind": "audio", "color": "red"}),
                 ("set_mix", {"track_id": "t1", "gain_db": 13}),
                 ("set_mix", {"track_id": "t1", "pan": float("nan")}),
                 ("quantize", {"clip_id": "c1", "grid": 0}),
                 ("quantize", {"clip_id": "c1", "grid": 0.25, "strength": 1.1}),
                 ("move_clip", {"clip_id": "c1", "start_beat": -1}),
                 ("delete_clips", {"clip_ids": []}),
                 ("import_audio", {"track_id": "t1", "path": "relative.wav", "start_beat": 0}),
                 ("control_plugin", {"instance_id": "p1", "command": {"action": "set_enabled"}}),
                 ("set_plugin_parameters", {"instance_id": "p1", "values": [{"parameter_id": "gain", "normalized": float("inf")}]})]
        for pitch, start, length, velocity in [(128, 0, 1, 100), (True, 0, 1, 100), ("G#9", 0, 1, 100),
                                               (60, -1, 1, 100), (60, 0, 0, 100), (60, 0, 1, 129)]:
            cases.append(("create_midi_clip", {"track_id": "t1", "start_beat": 0, "length_beats": 4,
                          "notes": [{"pitch": pitch, "start_beat": start, "length_beats": length, "velocity": velocity}]}))
        for tool, args in cases:
            with self.subTest(tool=tool, args=args), self.assertRaises(ToolError):
                self.tool(tool, **args)
        self.mock_host.request.assert_not_called()

    def test_cross_field_validation_rejects_before_mutation(self):
        cases = [("set_mix", {"track_id": "master", "mute": True}), ("set_mix", {"track_id": "t1"}),
                 ("update_track", {"track_id": "t1"}), ("add_plugin", {"track_id": "t1"}),
                 ("add_plugin", {"track_id": "t1", "plugin_id": "eq", "builtin_type": "eq"}),
                 ("create_midi_clip", {"track_id": "t1", "start_beat": 0, "length_beats": 1,
                                      "notes": [{"pitch": 60, "start_beat": 0.9, "length_beats": 0.2}]}),
                 ("write_notes", {"clip_id": "c1", "notes": [{"pitch": 60, "start_beat": 3.9, "length_beats": 0.2}]})]
        for tool, args in cases:
            with self.subTest(tool=tool), self.assertRaises(ToolError):
                self.tool(tool, **args)
        self.assertEqual(self.mutations(), [])

    def test_parameter_batch_prevalidation_and_partial_failure(self):
        for values in [[{"parameter_id": "missing", "normalized": 0}],
                       [{"parameter_id": "gain", "normalized": 0}, {"parameter_id": "gain", "normalized": 1}],
                       [{"parameter_id": "gain", "normalized": 0}, {"parameter_id": "cutoff", "normalized": 2}]]:
            with self.subTest(values=values), self.assertRaises(ToolError):
                self.tool("set_plugin_parameters", instance_id="p1", values=values)
        self.assertEqual(self.mutations(), [])

        def fail_second(method, params, **kwargs):
            if method == "plugin.parameter_set" and params["parameterId"] == "gain":
                return {"ok": False, "error": "Plugin disappeared"}
            return self.reply(method, params, **kwargs)
        self.mock_host.request.side_effect = fail_second
        with self.assertRaisesRegex(ToolError, "Partial update: 1/2 changes completed"):
            self.tool("set_plugin_parameters", instance_id="p1", values=[
                {"parameter_id": "cutoff", "normalized": 0}, {"parameter_id": "gain", "normalized": 1}])
        self.assertEqual(len(self.mutations()), 2)

    def test_stem_export_has_selection_format_status_and_cancel(self):
        result = self.tool("export_stems", mode="tracks", track_ids=["t1", "t2", "t1"],
                           start_beat=1, sample_rate=44100, bit_depth=24, include_mix=False)
        self.assert_request("render.stems", {"mode": "tracks", "trackIds": ["t1", "t2"], "startBeat": 1,
                                            "endBeat": 16, "sampleRate": 44100, "bitDepth": 24,
                                            "tailSeconds": 0, "includeMix": False, "format": "wav"})
        self.assertEqual((result["job_id"], result["total_files"]), ("s1", 3))
        self.jobs = [{"jobId": "s1", "kind": "stems", "running": True, "result": {"completed": 1, "total": 3}}]
        status = self.tool("get_stem_export", job_id="s1")
        self.assertEqual(status, {"job_id": "s1", "running": True, "result": {"completed": 1, "total": 3}})
        self.tool("cancel_stem_export", job_id="s1")
        self.assert_request("jobs.cancel", {"jobId": "s1"})

    def test_stem_export_rejects_invalid_inputs_before_queueing(self):
        for args in [
            {"mode": "wrong"}, {"mode": "mix_stems", "track_ids": []},
            {"mode": "tracks", "start_beat": 6, "end_beat": 5},
            {"mode": "tracks", "tail_seconds": 31}, {"mode": "tracks", "bit_depth": 16},
        ]:
            with self.subTest(args=args), self.assertRaises(ToolError):
                self.tool("export_stems", **args)
        self.assertEqual(self.mutations(), [])

    def test_track_freeze_bounce_and_restore_share_the_native_jobs(self):
        result = self.tool("freeze_track", track_id="t1", mode="instrument", tail_seconds=2)
        self.assertEqual(result["job_id"], "f1")
        self.assert_request("track.freeze", {"trackId": "t1", "mode": "instrument", "tailSeconds": 2})
        self.state["tracks"][0].update(canFreeze=True, frozen={"mode": "instrument", "sourceClips": 2,
                                                             "sourcePlugins": ["Serum"], "missingAudio": False})
        self.assertEqual(self.tool("get_project")["tracks"][0]["frozen"]["source_plugins"], ["Serum"])
        self.tool("unfreeze_track", track_id="t1")
        self.assert_request("track.unfreeze", {"trackId": "t1"})
        result = self.tool("bounce_track_to_audio", track_id="t1", start_beat=1, end_beat=4, mute_source=False)
        self.assertEqual(result["job_id"], "f1")
        self.assert_request("track.bounce", {"trackId": "t1", "startBeat": 1, "endBeat": 4, "tailSeconds": 0, "muteSource": False})
        self.jobs = [{"jobId": "f1", "kind": "track_render", "running": True,
                      "result": {"trackId": "t1", "operation": "bounce"}}]
        self.assertEqual(self.tool("get_track_render", job_id="f1")["result"]["track_id"], "t1")
        self.tool("cancel_track_render", job_id="f1")
        self.assert_request("jobs.cancel", {"jobId": "f1"})

    def test_track_render_validates_range_and_mode_before_editing(self):
        for method, args in [
            ("freeze_track", {"mode": "master"}), ("freeze_track", {"tail_seconds": 31}),
            ("bounce_track_to_audio", {"start_beat": 2}), ("bounce_track_to_audio", {"start_beat": 2, "end_beat": 1}),
            ("bounce_track_to_audio", {"mute_source": 1}),
        ]:
            with self.subTest(method=method, args=args), self.assertRaises(ToolError):
                self.tool(method, track_id="t1", **args)
        self.assertEqual(self.mutations(), [])

    def test_midi_takes_discovery_and_edits(self):
        stack = self.tool("get_midi_takes", clip_id="c1")
        self.assertEqual(stack["takes"][0]["notes"][0]["start_beat"], .5)
        self.assertEqual(stack["sections"], [{"take_id": 1, "start_beat": 8, "end_beat": 12}])
        self.tool("edit_midi_take", command={"action": "choose", "clip_id": "c1", "take_id": 1,
                                              "start_beat": 8.5, "end_beat": 11})
        self.assert_request("midi_takes.choose", {"clipId": "c1", "takeId": 1, "startBeat": 8.5, "endBeat": 11})
        self.tool("edit_midi_take", command={"action": "audition", "clip_id": "c1", "take_id": 1})
        self.assert_request("midi_takes.audition", {"clipId": "c1", "takeId": 1})
        self.tool("edit_midi_take", command={"action": "stop_audition"})
        self.assert_request("midi_takes.audition_stop", {})
        self.tool("edit_midi_take", command={"action": "rename", "clip_id": "c1", "take_id": 1, "name": "Verse"})
        self.assert_request("midi_takes.rename", {"clipId": "c1", "takeId": 1, "name": "Verse"})

    def test_midi_recall_uses_the_reviewed_preview_revision(self):
        preview = self.tool("preview_midi_recall", track_id="t1", performance_id="19", anchor_beat=8.0)
        self.assertEqual(self.calls("midi.recall_preview")[-1].args,
                         ("midi.recall_preview", {"trackId": "t1", "performanceId": "19", "anchorBeat": 8.0}))
        self.assertEqual(preview["clips"][0]["passes"][0]["notes"][0]["length_beats"], .5)
        self.assertEqual(preview["clips"][0]["overlap_clip_ids"], ["c1"])
        self.assertEqual(self.mutations(), [])
        applied = self.tool("apply_midi_recall", preview_id=preview["preview_id"], revision=preview["revision"])
        self.assertEqual(applied["clip_ids"], ["c2"])
        self.assert_request("midi.recall_apply", {"previewId": "9" * 32})
        with self.assertRaisesRegex(Exception, "Project changed"):
            self.tool("apply_midi_recall", preview_id=preview["preview_id"], revision=preview["revision"])

    def test_track_versions_edit_discovered_arrangements_in_one_revision(self):
        alt = "a" * 32
        data = self.tool("get_track_versions", track_id="t1", version_id=alt)
        self.assertEqual(data["selected_version_id"], alt)
        self.assertEqual(data["versions"][1]["related"][0]["source_version_id"], "original")
        self.assertEqual(data["clips"][0]["start_beat"], 4)
        self.assertEqual(self.mutations(), [])
        create = self.tool("edit_track_versions", revision=data["revision"],
                           command={"action": "create", "track_ids": ["t1"], "name": "B", "source": "copy"})
        self.assertEqual(create["version_id"], alt)
        self.assert_request("track_versions.create", {"trackIds": ["t1"], "name": "B", "source": "copy"})
        target = {"track_id": "t1", "version_id": "original"}
        with self.assertRaisesRegex(Exception, "Project changed"):
            self.tool("edit_track_versions", revision=data["revision"], command={"action": "activate", "targets": [target]})
        changed = self.tool("edit_track_versions", revision=create["revision"], command={"action": "activate", "targets": [target]})
        self.assertEqual(changed["active"], [target])
        self.assert_request("track_versions.activate", {"targets": [{"trackId": "t1", "versionId": "original"}]})
        self.tool("edit_track_versions", revision=changed["revision"],
                  command={"action": "copy_clips", "track_id": "t1", "version_id": alt, "clip_ids": ["c1"]})
        self.assert_request("track_versions.copy_clips", {"trackId": "t1", "versionId": alt, "clipIds": ["c1"]})

    def test_macro_mapping_keeps_inversion_and_exact_revision(self):
        bank = self.tool("get_track_macros", track_id="t1")
        macro = bank["macros"][0]
        self.assertEqual(macro["automation_param"], "macro:mc1")
        self.assertEqual((macro["mappings"][0]["from_value"], macro["mappings"][0]["to_value"]), (.8, .2))
        self.assertEqual(self.mutations(), [])
        result = self.tool("edit_track_macros", track_id="t1", revision=bank["revision"],
                           command={"action": "configure", "name": "Brightness", "mappings": [
                               {"instance_id": "p1", "parameter_id": "cutoff", "from_value": .8, "to_value": .2, "curve": "ease_out"}]})
        self.assertEqual(result["macro_id"], "mc1")
        self.assert_request("macro.configure", {"trackId": "t1", "name": "Brightness", "mappings": [
            {"instanceId": "p1", "parameterId": "cutoff", "from": .8, "to": .2, "curve": "ease_out"}]})
        set_pos = {"action": "set", "macro_id": "mc1", "value": .25}
        with self.assertRaisesRegex(Exception, "Project changed"):
            self.tool("edit_track_macros", track_id="t1", revision=bank["revision"], command=set_pos)
        moved = self.tool("edit_track_macros", track_id="t1", revision=result["revision"], command=set_pos)
        self.assertEqual(moved["value"], .25)
        self.assert_request("macro.set", {"trackId": "t1", "macroId": "mc1", "value": .25})

    def test_parallel_rack_discovery_and_branch_destinations(self):
        track = self.state["tracks"][0]
        device = track["plugins"][0]
        track["plugins"] = [{"id": "r1", "name": "Layers", "type": "instrument", "enabled": True, "ready": True,
                             "branches": [{"id": "b1", "name": "Lead", "gainDb": -3, "pan": .2, "muted": False,
                                           "solo": False, "gainParam": "b1:volume", "panParam": "b1:pan",
                                           "gainAutomated": True, "panAutomated": False, "devices": [device]}]}]
        data = self.tool("get_track_racks", track_id="t1")
        branch = data["racks"][0]["branches"][0]
        self.assertEqual((branch["gain_param"], branch["devices"][0]["id"]), ("b1:volume", device["id"]))
        self.assertTrue(branch["gain_automated"])
        self.assertEqual(self.tool("get_project")["tracks"][0]["plugins"][0]["branch_count"], 1)
        self.assertEqual(self.mutations(), [])
        new = self.tool("edit_track_racks", track_id="t1", revision=data["revision"],
                        command={"action": "branch_add", "rack_id": "r1", "name": "Bass"})
        self.assertEqual(new["branch_id"], "b2")
        self.assert_request("rack.branch_add", {"trackId": "t1", "rackId": "r1", "name": "Bass"})
        with self.assertRaisesRegex(Exception, "Project changed"):
            self.tool("edit_track_racks", track_id="t1", revision=data["revision"],
                      command={"action": "branch_set", "rack_id": "r1", "branch_id": "b2", "gain_db": -6})
        self.tool("edit_track_racks", track_id="t1", revision=new["revision"],
                  command={"action": "branch_set", "rack_id": "r1", "branch_id": "b2", "gain_db": -6, "muted": False})
        self.assert_request("rack.branch_set", {"trackId": "t1", "rackId": "r1", "branchId": "b2", "gainDb": -6, "muted": False})
        self.tool("add_plugin", builtin_type="4osc", branch={"rack_id": "r1", "branch_id": "b2"})
        self.assert_request("plugin.builtin", {"rackId": "r1", "branchId": "b2", "type": "4osc"})

    def test_rack_zone_edit_and_note_preview(self):
        preview = self.tool("preview_rack_note", rack_id="r1", pitch="C4", velocity=72, position=31)
        self.assertEqual((preview["position"], preview["routes"][0]["branch_id"], preview["routes"][0]["pitch"]), (31, "b1", 48))
        self.assertEqual(self.mutations(), [])
        command = {"action": "zones_set", "rack_id": "r1", "zones": [{"branch_id": "b1",
                   "zone": {"keys": {"low": 0, "high": 65, "fade_out": 5}, "transpose": -12}}]}
        self.tool("edit_track_racks", track_id="t1", revision=preview["revision"], command=command)
        self.assert_request("rack.zones_set", {"trackId": "t1", "rackId": "r1", "zones": [{"branchId": "b1",
                            "zone": {"keys": {"low": 0, "high": 65, "fadeIn": 0, "fadeOut": 5}, "transpose": -12}}]})
        with self.assertRaisesRegex(Exception, "Project changed"):
            self.tool("edit_track_racks", track_id="t1", revision=preview["revision"],
                      command={"action": "selector_set", "rack_id": "r1", "position": 64})
        with self.assertRaisesRegex(Exception, "contain both fades"):
            self.tool("edit_track_racks", track_id="t1", revision=self.state["revision"],
                      command={"action": "zones_set", "rack_id": "r1", "zones": [{"branch_id": "b1",
                                "zone": {"velocity": {"low": 30, "high": 40, "fade_in": 12}}}]})

    def test_articulations_keep_slot_ids_and_require_the_read_revision(self):
        track = self.tool("get_track_articulations", track_id="t1")
        clip = self.tool("get_clip_articulations", clip_id="c1")
        self.assertEqual((clip["track_id"], clip["initial_id"], clip["changes"]), ("t1", 11, [{"beat": 1.5, "id": 11}]))
        self.assertEqual(self.mutations(), [])
        slots = [track["slots"][0], {"name": "断奏", "kind": "cc", "channel": 2, "number": 32, "value": 80}]
        result = self.tool("set_track_articulations", track_id="t1", slots=slots, revision=track["revision"])
        self.assertEqual([slot["id"] for slot in result["slots"]], [11, 12])
        self.assert_request("articulation.map_set", {"trackId": "t1", "slots": slots})
        with self.assertRaisesRegex(ToolError, "Project changed"):
            self.tool("set_clip_articulation", clip_id="c1", beat=0, articulation_id=12, revision=clip["revision"])
        self.tool("set_clip_articulation", clip_id="c1", beat=0, articulation_id=0, revision=result["revision"])
        self.assert_request("articulation.marker_set", {"clipId": "c1", "beat": 0.0, "id": 0})

    def test_articulation_output_validation_does_not_edit_the_project(self):
        for slot in [{"name": " ", "kind": "program", "number": 4}, {"name": "Key", "kind": "key", "number": 12},
                     {"name": "CC", "kind": "cc", "number": 120, "value": 40},
                     {"name": "Program", "kind": "program", "number": 127, "channel": True}]:
            with self.subTest(slot=slot), self.assertRaises(ToolError):
                self.tool("set_track_articulations", track_id="t1", slots=[slot], revision=0)
        self.assertEqual(self.mutations(), [])

    def test_audio_takes_discovery_and_edits(self):
        self.state["tracks"][0]["clips"][1]["takeStack"] = self.take_stack
        self.assertEqual(self.tool("get_project")["tracks"][0]["clips"][1]["take_stack"]["count"], 2)
        result = self.tool("get_audio_takes", clip_id="a1")
        self.assertEqual(result["sections"], [{"take_id": 1, "start_beat": 8, "end_beat": 16}])
        self.assertEqual(result["takes"][1]["end_beat"], 12)
        self.assertEqual(self.mutations(), [])
        added = self.tool("add_audio_take", clip_id="a1", path="C:/takes/alto.wav", name="Alto", offset_seconds=0.125)
        self.assertEqual((added["clip_id"], added["take_id"]), ("a2", 2))
        self.assert_request("takes.import", {"clipId": "a1", "path": "C:/takes/alto.wav", "name": "Alto", "offsetSeconds": 0.125})
        self.tool("choose_audio_take", clip_id="a2", take_id=2, start_beat=8, end_beat=10)
        self.assert_request("takes.choose", {"clipId": "a2", "takeId": 2, "startBeat": 8, "endBeat": 10})
        self.tool("rename_audio_take", clip_id="a2", take_id=2, name="Verse")
        self.assert_request("takes.rename", {"clipId": "a2", "takeId": 2, "name": "Verse"})
        self.tool("set_take_crossfade", clip_id="a2", milliseconds=12)
        self.assert_request("takes.crossfade_set", {"clipId": "a2", "milliseconds": 12})
        self.tool("audition_audio_take", clip_id="a2", take_id=2)
        self.assert_request("takes.audition", {"clipId": "a2", "takeId": 2})
        self.tool("stop_take_audition")
        self.assert_request("takes.audition_stop", {})

    def test_audio_takes_reject_invalid_ranges_and_ids(self):
        for method, args in [
            ("choose_audio_take", {"take_id": 0}), ("audition_audio_take", {"take_id": True}),
            ("choose_audio_take", {"take_id": 2, "start_beat": 3}),
            ("audition_audio_take", {"take_id": 2, "start_beat": 3, "end_beat": 2}),
            ("set_take_crossfade", {"milliseconds": 101}),
        ]:
            with self.subTest(method=method, args=args), self.assertRaises(ToolError):
                self.tool(method, clip_id="a1", **args)
        self.assertEqual(self.mutations(), [])

    def test_render_default_range_polls_and_converts_linear_amplitudes(self):
        self.jobs.insert(0, {"jobId": "j1", "running": True, "result": None})
        with patch.object(server, "JOB_POLL_SECONDS", 0):
            result = self.tool("render_and_analyze")
        self.assert_request("render.start", {"startBeat": 0, "endBeat": 16, "format": "wav", "sampleRate": 48000, "bitDepth": 24})
        self.assertEqual((result["path"], result["peak_dbfs"], result["rms_dbfs"]), ("C:/mix.wav", -6.02, -20))
        self.assertEqual(len(self.calls("jobs.get")), 2)
        self.assertEqual(self.calls("jobs.get")[0].args[1], {"jobId": "j1"})

    def test_render_explicit_range_and_silence_are_json_safe(self):
        self.jobs[0]["result"].update(peak=0, rms=0)
        result = self.tool("render_and_analyze", start_beat=2, end_beat=6)
        self.assert_request("render.start", {"startBeat": 2, "endBeat": 6, "format": "wav", "sampleRate": 48000, "bitDepth": 24})
        self.assertEqual((result["peak_dbfs"], result["rms_dbfs"]), ("-inf", "-inf"))
        json.dumps(result, allow_nan=False)

    def test_render_worker_error_is_reported_without_resubmitting(self):
        self.jobs[0]["result"] = {"ok": False, "error": "Worker crashed"}
        with self.assertRaisesRegex(ToolError, "j1.*Worker crashed"):
            self.tool("render_and_analyze")
        self.assertEqual(len(self.calls("render.start")), 1)

    def test_render_timeout_is_bounded_and_names_existing_job(self):
        self.jobs = [{"jobId": "j1", "running": True, "result": None}]
        with patch.object(server, "JOB_TIMEOUT_SECONDS", 0.02), patch.object(server, "JOB_POLL_SECONDS", 0.01):
            with self.assertRaisesRegex(ToolError, "j1"):
                self.tool("render_and_analyze")
        self.assertEqual(len(self.calls("render.start")), 1)

    def test_invalid_render_range_never_starts_job(self):
        for args in [{"start_beat": 8, "end_beat": 4}, {"end_beat": 0}]:
            with self.subTest(args=args), self.assertRaises(ToolError):
                self.tool("render_and_analyze", **args)
        self.state["lengthBeats"] = 0
        with self.assertRaises(ToolError):
            self.tool("render_and_analyze")
        self.assertEqual(self.mutations(), [])

    def test_render_start_and_poll_transport_retries_do_not_start_extra_jobs(self):
        self.drop_replies.update(["render.start", "jobs.get"])
        self.tool("render_and_analyze")
        self.assertEqual(*self.calls("render.start"))
        self.assertEqual(*self.calls("jobs.get"))
        self.assertEqual(self.state["revision"], 8)

    def test_legacy_host_client_call_contract_is_preserved(self):
        client = server.HostClient("unused-session.json")
        envelope = {"ok": True, "revision": 3, "result": {"trackId": "t1"}}
        with patch.object(client, "request", return_value=envelope) as request:
            self.assertEqual(client.call("track.add", {"name": "A"}, expected_revision=2), envelope)
            request.assert_called_once_with("track.add", {"name": "A"}, expected_revision=2)
        with patch.object(client, "request", return_value={"ok": False, "error": "Invalid"}):
            with self.assertRaisesRegex(RuntimeError, "Invalid"):
                client.call("anything")


    def test_project_summary_exposes_player_clip_metadata(self):
        self.state["tracks"][0]["clips"][0]["player"] = {
            "kind": "keyboard", "style": "jazz", "complexity": 0.65, "energy": 0.5,
            "fill": 0.4, "swing": 0.66, "humanize": 0.12, "seed": 42,
        }
        clip = self.tool("get_project")["tracks"][0]["clips"][0]
        self.assertEqual(clip["player"], {"kind": "keyboard", "style": "jazz", "complexity": 0.65, "energy": 0.5})

    def test_mix_assistant_and_polarity_tools(self):
        start_rev = self.state["revision"]
        pol = self.tool("track.polarity", track_id="t1", inverted=True)
        self.assertEqual((pol["track_id"], pol["polarity_inverted"], pol["revision"]), ("t1", True, start_rev + 1))
        self.assert_request("track.polarity", {"trackId": "t1", "inverted": True})
        master_pol = self.tool("track.polarity", track_id="master", inverted=False)
        self.assertEqual((master_pol["track_id"], master_pol["polarity_inverted"]), ("master", False))
        self.assert_request("track.polarity", {"trackId": "master", "inverted": False})

        self.state["tracks"][0]["polarityInverted"] = True
        self.state["master"] = {"gainDb": 0.0, "pan": 0.0, "polarityInverted": True}
        self.state["mixAudition"] = {"active": True, "jobId": "mix-job-1", "mode": "after", "loudnessMatch": True}
        proj = self.tool("get_project")
        self.assertTrue(proj["tracks"][0]["polarity_inverted"])
        self.assertTrue(proj["master"]["polarity_inverted"])
        self.assertEqual(proj["mix_audition"]["mode"], "after")

        job = self.tool("mix.analyze", goal="vocal_focus", ceiling_dbtp=-1.2, target_loudness_lufs=-14.0,
                        reference_clip_id="a1", track_ids=["t1"], roles={"t1": "kick"},
                        start_beat=0.0, end_beat=8.0, max_evaluations=96, seed=1234)
        self.assertEqual(job["jobId"], "mix-job-1")
        self.assertEqual(self.calls("mix.analyze")[-1].args[1], {
            "goal": "vocal_focus", "ceilingDbTp": -1.2, "targetLoudnessLufs": -14.0,
            "referenceClipId": "a1", "trackIds": ["t1"], "roles": {"t1": "kick"},
            "startBeat": 0.0, "endBeat": 8.0, "maxEvaluations": 96, "seed": 1234,
        })

        plan = self.tool("mix.get_plan", job_id="mix-job-1")
        self.assertTrue(plan["hasPlan"])
        self.assertEqual(self.calls("mix.get_plan")[-1].args[1], {"jobId": "mix-job-1"})
        self.tool("mix.get_plan")
        self.assertEqual(self.calls("mix.get_plan")[-1].args[1], {})

        rev_before_audition = self.state["revision"]
        aud = self.tool("mix.audition", mode="before", loudness_match=False, restart=True, job_id="mix-job-1")
        self.assertEqual((aud["active"], aud["mode"], aud["loudnessMatch"]), (True, "before", False))
        self.assert_request("mix.audition", {"mode": "before", "loudnessMatch": False, "restart": True, "jobId": "mix-job-1"})
        off = self.tool("mix.audition", mode="off")
        self.assertFalse(off["active"])
        self.assert_request("mix.audition_stop", {})
        self.assertEqual(self.state["revision"], rev_before_audition)

        applied = self.tool("mix.apply", job_id="mix-job-1", change_ids=["gain:t1"])
        self.assertEqual((applied["job_id"], applied["applied_changes"], applied["inserted_devices"], applied["revision"]),
                         ("mix-job-1", 1, 1, rev_before_audition + 1))
        self.assert_request("mix.apply", {"jobId": "mix-job-1", "changeIds": ["gain:t1"]})

    def test_mix_assistant_rejects_invalid_arguments_without_mutating(self):
        before = len(self.mutations())
        for tool_name, kwargs in [
            ("track.polarity", {"track_id": "t1", "inverted": 1}),
            ("mix.analyze", {"reference_path": "C:/ref.wav", "reference_clip_id": "a1"}),
            ("mix.analyze", {"reference_path": "relative/ref.wav"}),
            ("mix.analyze", {"start_beat": 4.0}),
            ("mix.analyze", {"start_beat": 4.0, "end_beat": 4.1}),
            ("mix.analyze", {"ceiling_dbtp": 0.5}),
            ("mix.analyze", {"target_loudness_lufs": -3.0}),
            ("mix.analyze", {"max_evaluations": 8}),
            ("mix.audition", {"mode": "invalid"}),
            ("mix.apply", {"change_ids": []}),
        ]:
            with self.subTest(tool_name=tool_name, kwargs=kwargs), self.assertRaises(ToolError):
                self.tool(tool_name, **kwargs)
        self.assertEqual(len(self.mutations()), before)

    def test_follow_actions_and_note_probability_commands_and_exports(self):
        scene_id = "3" * 32
        target_id = "4" * 32
        self.state["sceneFollowSeed"] = 777
        self.state["activeSceneId"] = scene_id
        clip_with_prob = {
            **self.state["tracks"][0]["clips"][0],
            "id": "scene-midi", "startBeat": 0, "seed": 999,
            "notes": [{"pitch": 60, "startBeat": 0, "lengthBeats": 1, "velocity": 90,
                       "chance": 0.65, "velocityRange": -18}],
        }
        self.state["scenes"] = [{
            "id": scene_id, "name": "Intro", "color": "#fedcba", "stopEmpty": True,
            "follow": {"enabled": True, "actionA": "next", "actionB": "other", "chanceA": 0.7, "chanceB": 0.3,
                       "bars": 2, "jumpIndexA": 0, "jumpIndexB": 0, "quantize": "none"},
            "cells": [{"trackId": "t1", "loop": True, "clip": clip_with_prob,
                       "follow": {"enabled": True, "actionA": "next", "actionB": "again", "chanceA": 0.8,
                                  "chanceB": 0.2, "linked": False, "followBeats": 2.0, "loops": 3,
                                  "jumpIndexA": 0, "jumpIndexB": 0, "quantize": "beat"}}],
        }]
        grid = self.tool("get_scene_grid")
        self.assertEqual(grid["follow_seed"], 777)
        self.assertEqual(grid["active_scene_id"], scene_id)
        self.assertEqual(grid["scenes"][0]["follow"]["action_a"], "next")
        self.assertEqual(grid["scenes"][0]["follow"]["bars"], 2)
        self.assertEqual(grid["scenes"][0]["cells"][0]["follow"]["follow_beats"], 2.0)
        self.assertEqual(grid["scenes"][0]["cells"][0]["clip"]["seed"], 999)

        clip_notes = self.tool("get_clip_notes", clip_id="scene-midi")
        self.assertEqual(clip_notes["seed"], 999)
        self.assertEqual(clip_notes["notes"][0], {
            "pitch": 60, "start_beat": 0, "length_beats": 1, "velocity": 90,
            "chance": 0.65, "velocity_range": -18,
        })

        cell_follow = self.tool("scene.follow_set", scene_id=scene_id, track_id="t1",
                                action_a="next", action_b="jump", chance_a=0.7,
                                linked=False, follow_beats=2.5, loops=2,
                                jump_scene_id_b=target_id, quantize="beat")
        self.assertEqual(cell_follow["follow"]["action_a"], "next")
        self.assert_request("scene.follow_set", {
            "sceneId": scene_id, "trackId": "t1", "actionA": "next", "actionB": "jump",
            "chanceA": 0.7, "linked": False, "followBeats": 2.5, "loops": 2,
            "jumpSceneIdB": target_id, "quantize": "beat",
        })

        row_follow = self.tool("scene.follow_set", scene_id=scene_id, action="other", bars=4)
        self.assertEqual(row_follow["follow"]["bars"], 4)
        self.assert_request("scene.follow_set", {"sceneId": scene_id, "action": "other", "bars": 4})

        seeded = self.tool("scene.follow_seed", seed=424242)
        self.assertEqual(seeded["seed"], 424242)
        self.assert_request("scene.follow_seed", {"seed": 424242})
        rerolled = self.tool("scene.follow_seed", reroll=True)
        self.assertEqual(rerolled["seed"], 123456789)
        self.assert_request("scene.follow_seed", {"reroll": True})

        self.tool("create_midi_clip", track_id="t1", start_beat=20, length_beats=4, seed=31415,
                  notes=[{"pitch": "C4", "start_beat": 0, "length_beats": 1, "velocity": 80,
                          "chance": 0.5, "velocity_range": 12},
                         {"pitch": "E4", "start_beat": 1, "length_beats": 1, "velocity": 90,
                          "chance": 1, "velocity_range": 0}])
        self.assert_request("midi.add", {
            "trackId": "t1", "startBeat": 20, "lengthBeats": 4, "name": "MIDI", "seed": 31415,
            "notes": [{"pitch": 60, "startBeat": 0, "lengthBeats": 1, "velocity": 80,
                       "chance": 0.5, "velocityRange": 12},
                      {"pitch": 64, "startBeat": 1, "lengthBeats": 1, "velocity": 90}],
        })

        note_chance = self.tool("midi.note_chance_set", clip_id="c1", chance=0.25,
                                velocity_range=-20, note_indices=[0], seed=8080)
        self.assertEqual((note_chance["seed"], note_chance["changed_notes"]), (8080, 1))
        self.assert_request("midi.note_chance_set", {
            "clipId": "c1", "chance": 0.25, "velocityRange": -20, "noteIndices": [0], "seed": 8080,
        })

        self.tool("render_and_analyze", scene_id=scene_id, end_beat=8)
        self.assert_request("render.start", {
            "sceneId": scene_id, "startBeat": 0.0, "endBeat": 8,
            "format": "wav", "sampleRate": 48000, "bitDepth": 24,
        })
        self.tool("export_stems", mode="tracks", scene_id=scene_id, end_beat=8)
        self.assert_request("render.stems", {
            "mode": "tracks", "sampleRate": 48000, "bitDepth": 32, "format": "wav",
            "tailSeconds": 0, "includeMix": True, "sceneId": scene_id, "startBeat": 0, "endBeat": 8,
        })
        self.tool("freeze_track", track_id="t1", scene_id=scene_id, end_beat=8)
        self.assert_request("track.freeze", {"trackId": "t1", "mode": "pre_fader", "tailSeconds": 0,
                                             "sceneId": scene_id, "endBeat": 8})
        self.tool("bounce_track_to_audio", track_id="t1", scene_id=scene_id, end_beat=8)
        self.assert_request("track.bounce", {"trackId": "t1", "tailSeconds": 0, "sceneId": scene_id, "endBeat": 8})

    def test_follow_actions_and_note_probability_reject_invalid_inputs(self):
        scene_id = "3" * 32
        before = len(self.calls())
        for tool_name, kwargs in [
            ("scene.follow_set", {"scene_id": scene_id}),
            ("scene.follow_set", {"scene_id": "bad", "action": "next"}),
            ("scene.follow_set", {"scene_id": scene_id, "action": "invalid"}),
            ("scene.follow_set", {"scene_id": scene_id, "action": "next", "action_a": "stop"}),
            ("scene.follow_set", {"scene_id": scene_id, "track_id": "t1", "bars": 2, "action": "next"}),
            ("scene.follow_set", {"scene_id": scene_id, "follow_beats": 4, "action": "next"}),
            ("scene.follow_set", {"scene_id": scene_id, "loops": 2, "action": "next"}),
            ("scene.follow_set", {"scene_id": scene_id, "linked": True, "action": "next"}),
            ("scene.follow_set", {"scene_id": scene_id, "track_id": "t1", "chance_a": -0.1, "action": "next"}),
            ("scene.follow_set", {"scene_id": scene_id, "track_id": "t1", "chance_a": 1.1, "action": "next"}),
            ("scene.follow_set", {"scene_id": scene_id, "track_id": "t1", "chance_a": True, "action": "next"}),
            ("scene.follow_set", {"scene_id": scene_id, "track_id": "t1", "follow_beats": 0.01, "action": "next"}),
            ("scene.follow_set", {"scene_id": scene_id, "track_id": "t1", "loops": 0, "action": "next"}),
            ("scene.follow_set", {"scene_id": scene_id, "bars": 0, "action": "next"}),
            ("scene.follow_set", {"scene_id": scene_id, "jump_index": 0, "jump_index_a": 1, "action": "jump"}),
            ("scene.follow_set", {"scene_id": scene_id, "enabled": True, "action": "none"}),
            ("scene.follow_seed", {"seed": -1}),
            ("scene.follow_seed", {"seed": 4294967296}),
            ("scene.follow_seed", {"seed": True}),
            ("scene.follow_seed", {"seed": 12, "reroll": True}),
            ("scene.follow_seed", {"reroll": False}),
            ("midi.note_chance_set", {"clip_id": "c1"}),
            ("midi.note_chance_set", {"clip_id": "c1", "chance": 1.5}),
            ("midi.note_chance_set", {"clip_id": "c1", "chance": -0.1}),
            ("midi.note_chance_set", {"clip_id": "c1", "chance": True}),
            ("midi.note_chance_set", {"clip_id": "c1", "velocity_range": 128}),
            ("midi.note_chance_set", {"clip_id": "c1", "velocity_range": -128}),
            ("midi.note_chance_set", {"clip_id": "c1", "chance": 0.5, "note_indices": [1, 1]}),
            ("midi.note_chance_set", {"clip_id": "c1", "seed": 10, "note_indices": [0]}),
            ("midi.note_chance_set", {"clip_id": "c1", "seed": 10, "reroll": True}),
            ("create_midi_clip", {"track_id": "t1", "start_beat": 0, "length_beats": 4,
                                  "notes": [{"pitch": 60, "start_beat": 0, "length_beats": 1, "chance": 2.0}]}),
            ("create_midi_clip", {"track_id": "t1", "start_beat": 0, "length_beats": 4,
                                  "notes": [{"pitch": 60, "start_beat": 0, "length_beats": 1, "velocity_range": 200}]}),
            ("freeze_track", {"track_id": "t1", "end_beat": 8}),
            ("render_and_analyze", {"scene_id": scene_id, "marker_id": self.marker["id"]}),
        ]:
            with self.subTest(tool_name=tool_name, kwargs=kwargs), self.assertRaises(ToolError):
                self.tool(tool_name, **kwargs)
        self.assertEqual(len(self.calls()), before)

    def test_multi_pattern_tools_cover_lifecycle_and_project_summaries(self):
        pat_id = self.multi_pattern["id"]
        inst_id = "aa" * 16
        scene_id = "3" * 32
        self.state["patterns"] = [{
            "id": pat_id, "name": "Hook", "color": "#6c83ca", "lengthBeats": 16.0, "instanceCount": 2,
            "lanes": [{"trackId": "t1", "noteCount": 1}],
        }]
        self.state["tracks"][0]["clips"][0]["patternId"] = pat_id
        self.state["tracks"][0]["clips"][0]["patternInstanceId"] = inst_id

        project = self.tool("get_project")
        self.assertEqual(project["patterns"], [{
            "id": pat_id, "name": "Hook", "color": "#6c83ca", "length_beats": 16.0, "instance_count": 2,
            "lanes": [{"track_id": "t1", "note_count": 1}],
        }])
        self.assertEqual(project["tracks"][0]["clips"][0]["pattern_id"], pat_id)
        self.assertEqual(project["tracks"][0]["clips"][0]["pattern_instance_id"], inst_id)

        clip_notes = self.tool("get_clip_notes", clip_id="c1")
        self.assertEqual((clip_notes["pattern_id"], clip_notes["pattern_instance_id"]), (pat_id, inst_id))

        listing = self.tool("pattern.get")
        self.assertEqual(listing["patterns"][0]["lanes"][0]["note_count"], 1)
        detail = self.tool("pattern.get", pattern_id=pat_id)
        self.assertEqual(detail["pattern"]["lanes"][0]["notes"][0]["pitch"], 60)

        saved = self.tool("pattern.save", name="Chorus", color="#ff8844", length_beats=8.0,
                          lanes=[{"track_id": "t1", "notes": [{"pitch": "C4", "start_beat": 0, "length_beats": 1}]}])
        self.assertEqual(saved["pattern_id"], pat_id)
        self.assert_request("pattern.save", {
            "name": "Chorus", "color": "#ff8844", "lengthBeats": 8.0,
            "lanes": [{"trackId": "t1", "notes": [{"pitch": 60, "startBeat": 0.0, "lengthBeats": 1.0, "velocity": 100}]}],
        })

        lane_updated = self.tool("pattern.lane_set", pattern_id=pat_id, track_id="t1",
                                 notes=[{"pitch": 64, "start_beat": 0.5, "length_beats": 0.5, "velocity": 95}], midi_channel=2)
        self.assertEqual(lane_updated["track_id"], "t1")
        self.assert_request("pattern.lane_set", {
            "patternId": pat_id, "trackId": "t1", "midiChannel": 2,
            "notes": [{"pitch": 64, "startBeat": 0.5, "lengthBeats": 0.5, "velocity": 95}],
        })

        lane_removed = self.tool("pattern.lane_remove", pattern_id=pat_id, track_id="t1")
        self.assertEqual(lane_removed["pattern"]["lanes"], [])
        self.assert_request("pattern.lane_remove", {"patternId": pat_id, "trackId": "t1"})

        placed_tl = self.tool("pattern.place", pattern_id=pat_id, start_beat=16.0)
        self.assertEqual((placed_tl["instance_id"], placed_tl["start_beat"]), (inst_id, 16.0))
        self.assert_request("pattern.place", {"patternId": pat_id, "startBeat": 16.0})

        placed_sc = self.tool("pattern.place", pattern_id=pat_id, scene_id=scene_id, loop=False)
        self.assertEqual((placed_sc["instance_id"], placed_sc["scene_id"]), (inst_id, scene_id))
        self.assert_request("pattern.place", {"patternId": pat_id, "sceneId": scene_id, "loop": False})

        moved = self.tool("pattern.move_instance", instance_id=inst_id, start_beat=32.0)
        self.assertEqual(moved["start_beat"], 32.0)
        self.assert_request("pattern.move_instance", {"instanceId": inst_id, "startBeat": 32.0})

        duped = self.tool("pattern.duplicate_instance", instance_id=inst_id, start_beat=48.0)
        self.assertEqual((duped["instance_id"], duped["start_beat"]), ("bb" * 16, 48.0))
        self.assert_request("pattern.duplicate_instance", {"instanceId": inst_id, "startBeat": 48.0})

        trimmed = self.tool("pattern.trim_instance", instance_id=inst_id, start_beat=4.0, end_beat=12.0)
        self.assertEqual((trimmed["length_beats"], trimmed["offset_beats"]), (8.0, 4.0))
        self.assert_request("pattern.trim_instance", {"instanceId": inst_id, "startBeat": 4.0, "endBeat": 12.0})

        unique = self.tool("pattern.make_unique", instance_id=inst_id, name="Bridge")
        self.assertEqual((unique["pattern_id"], unique["pattern"]["name"]), ("cc" * 16, "Bridge"))
        self.assert_request("pattern.make_unique", {"instanceId": inst_id, "name": "Bridge"})

        detached = self.tool("pattern.detach", instance_id=inst_id)
        self.assertEqual(detached["clip_ids"], ["pc1"])
        self.assert_request("pattern.detach", {"instanceId": inst_id})

        removed_inst = self.tool("pattern.remove_instance", instance_id=inst_id)
        self.assertEqual(removed_inst["removed_clips"], 2)
        self.assert_request("pattern.remove_instance", {"instanceId": inst_id})

        removed_pat = self.tool("pattern.remove", pattern_id=pat_id)
        self.assertEqual(removed_pat["pattern_id"], pat_id)
        self.assert_request("pattern.remove", {"patternId": pat_id})

        from_clips = self.tool("pattern.from_clips", clip_ids=["c1"], name="Synth Hook", color="#112233")
        self.assertEqual((from_clips["pattern_id"], from_clips["instance_id"]), ("dd" * 16, "ee" * 16))
        self.assert_request("pattern.from_clips", {"clipIds": ["c1"], "name": "Synth Hook", "color": "#112233"})

    def test_multi_pattern_tools_reject_invalid_inputs(self):
        pat_id = self.multi_pattern["id"]
        inst_id = "aa" * 16
        scene_id = "3" * 32
        before = len(self.calls())
        for tool_name, kwargs in [
            ("pattern.get", {"pattern_id": "bad"}),
            ("pattern.save", {"name": "   "}),
            ("pattern.save", {"name": "x" * 81}),
            ("pattern.save", {"length_beats": 0.01}),
            ("pattern.save", {"length_beats": 5000}),
            ("pattern.save", {"length_beats": True}),
            ("pattern.save", {"lanes": [{"track_id": "t1", "notes": []}, {"track_id": "t1", "notes": []}]}),
            ("pattern.save", {"length_beats": 4.0, "lanes": [{"track_id": "t1", "notes": [{"pitch": 60, "start_beat": 3.5, "length_beats": 1.0}]}]}),
            ("pattern.lane_set", {"pattern_id": "bad", "track_id": "t1", "notes": []}),
            ("pattern.place", {"pattern_id": pat_id}),
            ("pattern.place", {"pattern_id": pat_id, "start_beat": 0.0, "scene_id": scene_id}),
            ("pattern.place", {"pattern_id": pat_id, "start_beat": True}),
            ("pattern.move_instance", {"instance_id": inst_id, "start_beat": -1}),
            ("pattern.trim_instance", {"instance_id": inst_id}),
            ("pattern.trim_instance", {"instance_id": inst_id, "start_beat": 8.0, "end_beat": 8.0}),
            ("pattern.trim_instance", {"instance_id": inst_id, "start_beat": 8.0, "end_beat": 4.0}),
            ("pattern.from_clips", {"clip_ids": []}),
            ("pattern.from_clips", {"clip_ids": ["c1", "c1"]}),
        ]:
            with self.subTest(tool_name=tool_name, kwargs=kwargs), self.assertRaises(ToolError):
                self.tool(tool_name, **kwargs)
        self.assertEqual(len(self.calls()), before)

    def test_cue_mix_tools_and_validation(self):
        listed = self.tool("cue.get")
        self.assertEqual(listed["metronome_target"], "both")
        self.assertEqual(listed["output_channel_names"], ["Out 1", "Out 2", "Out 3", "Out 4"])
        self.assertEqual(listed["cues"][0]["id"], "cue-1")
        self.assertEqual(listed["cues"][0]["sends"][0]["track_id"], "t1")

        single = self.tool("cue.get", cue_id="cue-1")
        self.assertEqual(single["cue"]["id"], "cue-1")

        added = self.tool("cue.add", name="Vocal Cue", color="#34d399")
        self.assert_request("cue.add", {"name": "Vocal Cue", "color": "#34d399"})
        self.assertEqual(added["cue"]["name"], "Vocal Cue")

        updated = self.tool("cue.set", cue_id="cue-1", gain_db=-3.5, muted=False, output_channels=[3, 4], click_db=-9.0)
        self.assert_request("cue.set", {"cueId": "cue-1", "gainDb": -3.5, "muted": False,
                                        "output": {"channels": [3, 4]}, "clickDb": -9.0})
        self.assertEqual(updated["cue"]["output"], {"channels": [3, 4]})

        cleared = self.tool("cue.set", cue_id="cue-1", clear_output=True, clear_click=True)
        self.assert_request("cue.set", {"cueId": "cue-1", "output": None, "clickDb": None})
        self.assertIsNone(cleared["cue"]["output"])

        send = self.tool("cue.send_set", cue_id="cue-1", track_id="t1", db=-6.0, pan=-0.5, pre_fader=True, enabled=True)
        self.assert_request("cue.send_set", {"cueId": "cue-1", "trackId": "t1", "db": -6.0, "pan": -0.5, "preFader": True, "enabled": True})
        self.assertEqual(send["send"]["db"], -6.0)

        copied = self.tool("cue.copy_main", cue_id="cue-1")
        self.assert_request("cue.copy_main", {"cueId": "cue-1"})
        self.assertEqual(len(copied["cue"]["sends"]), 1)

        rev_before = self.state["revision"]
        listened = self.tool("cue.listen", cue_id="cue-1")
        self.assertEqual(listened, {"cue_listen": "cue-1"})
        self.assertEqual(self.state["revision"], rev_before)
        unlistened = self.tool("cue.listen")
        self.assertEqual(unlistened, {"cue_listen": None})

        mt = self.tool("transport.metronome_target", target="cues")
        self.assert_request("transport.metronome_target", {"target": "cues"})
        self.assertEqual(mt["metronome_target"], "cues")

        en = self.tool("track.enable", track_id="t1", enabled=False)
        self.assert_request("track.enable", {"trackId": "t1", "enabled": False})
        self.assertFalse(en["enabled"])

        self.jobs = [{"jobId": "j1", "kind": "render", "running": False,
                      "result": {"ok": True, "path": "C:/Exports/Cue-1.wav", "audioFormat": "wav",
                                 "sampleRate": 48000, "bitDepth": 24, "peak": 0.5, "rms": 0.25}}]
        rendered = self.tool("render.cue", cue_id="cue-1", start_beat=0.0, end_beat=4.0)
        self.assertEqual(rendered["path"], "C:/Exports/Cue-1.wav")
        self.assertEqual(rendered["cue_id"], "cue-1")

        self.tool("cue.remove", cue_id="cue-1")
        self.assert_request("cue.remove", {"cueId": "cue-1"})

        before = len(self.calls())
        for bad_tool, bad_kwargs in [
            ("cue.add", {"name": "   "}),
            ("cue.add", {"color": "red"}),
            ("cue.set", {"cue_id": "cue-1"}),
            ("cue.set", {"cue_id": "cue-1", "output_channels": [1, 2]}),
            ("cue.set", {"cue_id": "cue-1", "output_channels": [3, 3]}),
            ("cue.set", {"cue_id": "cue-1", "output_channels": [3, 4], "clear_output": True}),
            ("cue.set", {"cue_id": "cue-1", "click_db": -6.0, "clear_click": True}),
            ("cue.set", {"cue_id": "cue-1", "gain_db": 20.0}),
            ("cue.send_set", {"cue_id": "cue-1", "track_id": "t1", "pan": 2.0}),
            ("transport.metronome_target", {"target": "headphones"}),
            ("render.cue", {"cue_id": "cue-1", "format": "flac", "bit_depth": 32}),
        ]:
            with self.subTest(bad_tool=bad_tool, bad_kwargs=bad_kwargs):
                with self.assertRaises(Exception):
                    self.tool(bad_tool, **bad_kwargs)
        self.assertEqual(len(self.calls()), before)

    def test_logical_editor_tools_presets_and_validation(self):
        presets = self.tool("midi_logical_presets")
        self.assertEqual(len(presets["factory"]), 1)
        self.assertEqual(presets["user"], [])

        saved = self.tool("midi_logical_preset_save", name="Octave Up", preset={
            "mode": "copy",
            "conditions": [{"property": "velocity", "op": "ge", "value": 80}],
            "actions": [{"property": "pitch", "op": "add", "value": 12}],
            "description": "Copy strong notes up an octave",
        })
        self.assertEqual(saved["preset"]["name"], "Octave Up")
        self.assertEqual(len(self.tool("midi_logical_presets")["user"]), 1)

        prev = self.tool("midi_logical", targets=[{"clipId": "c1", "noteIndices": [0]}], mode="transform",
                         conditions=[{"property": "pitch", "op": "inside", "value": 48, "value2": 72}],
                         actions=[{"property": "velocity", "op": "add", "value": 10}], preview=True, seed=7)
        self.assertEqual(prev["matchedCount"], 1)
        self.assertIn("notes", prev["clips"][0])

        sel = self.tool("midi_logical", targets=[{"clip_id": "c1"}], mode="select",
                        conditions=[{"property": "chordRank", "op": "eq", "value": -1}])
        self.assertEqual(sel["changed"], 0)

        mut = self.tool("midi_logical", targets=[{"clipId": "c1"}], presetName="Octave Up", seed=99)
        self.assert_request("midi.logical", {"targets": [{"clipId": "c1"}], "preview": False, "seed": 99, "presetName": "Octave Up"})
        self.assertEqual(mut["changed"], 1)

        deleted = self.tool("midi_logical_preset_delete", name="Octave Up")
        self.assertTrue(deleted["deleted"])

        before = len(self.calls())
        for bad_tool, bad_kwargs in [
            ("midi_logical", {"targets": [{"clipId": "c1"}], "presetName": "Octave Up", "conditions": []}),
            ("midi_logical", {"targets": [{"clipId": "c1"}], "presetName": "Octave Up", "actions": [{"property": "pitch", "op": "add", "value": 12}]}),
            ("midi_logical", {"targets": [{"clipId": "c1"}]}),
            ("midi_logical", {"targets": [{"clipId": "c1"}], "mode": "select", "actions": [{"property": "pitch", "op": "add", "value": 12}]}),
            ("midi_logical", {"targets": [{"clipId": "c1"}], "mode": "transform", "actions": []}),
            ("midi_logical", {"targets": [{"clipId": "c1"}], "mode": "delete", "conditions": [
                {"property": "pitch", "op": "ge", "value": 36},
                {"property": "muted", "op": "eq", "value": False},
                {"property": "velocity", "op": "in", "values": [60, 70]},
            ]}),
            ("midi_logical_preset_save", {"name": "x" * 61, "preset": {"mode": "delete"}}),
        ]:
            with self.subTest(bad_tool=bad_tool, bad_kwargs=bad_kwargs):
                with self.assertRaises(Exception):
                    self.tool(bad_tool, **bad_kwargs)
        self.assertEqual(len(self.calls()), before)

    def test_modulator_tools_and_validation(self):
        self.mock_modulators = [{
            "id": "mod1", "type": "lfo", "name": "LFO 1", "enabled": True, "bipolar": True,
            "shape": "sine", "sync": "tempo", "rate": 1.0, "phase": 0.0, "retrigger": "transport", "smooth": 0.0,
            "targets": [{"instanceId": "p1", "parameterId": "cutoff", "depth": 0.5}], "value": 0.0,
        }]
        got = self.tool("modulator_get", track_id="t1")
        self.assertEqual(got["track_id"], "t1")
        self.assertEqual(len(got["modulators"]), 1)
        self.assertEqual(self.mutations(), [])

        created = self.tool(
            "modulator_configure",
            track_id="t1",
            type="lfo",
            name="Wobble",
            settings={"shape": "triangle", "sync": "tempo", "rate": 0.5, "phase": 0.25, "retrigger": "note"},
            targets=[
                {"instance_id": "p1", "parameter_id": "cutoff", "depth": 0.4},
                {"macro_id": "mc1", "depth": -0.5},
            ],
        )
        self.assertEqual(created["modulator_id"], "mod1")
        self.assert_request("modulator.configure", {
            "trackId": "t1",
            "type": "lfo",
            "name": "Wobble",
            "settings": {"shape": "triangle", "sync": "tempo", "rate": 0.5, "phase": 0.25, "retrigger": "note"},
            "targets": [
                {"instanceId": "p1", "parameterId": "cutoff", "depth": 0.4},
                {"macroId": "mc1", "depth": -0.5},
            ],
        })

        env = self.tool(
            "modulator_configure",
            track_id="t1",
            type="envelope",
            settings={"source": "", "attack_ms": 15, "release_ms": 200, "gain_db": 3.5},
        )
        self.assertEqual(env["modulator"]["type"], "envelope")
        self.assert_request("modulator.configure", {
            "trackId": "t1",
            "type": "envelope",
            "settings": {"source": "", "attackMs": 15.0, "releaseMs": 200.0, "gainDb": 3.5},
        })

        step = self.tool(
            "modulator_configure",
            track_id="t1",
            type="step",
            settings={"steps": [1, 0.5, 0.25, 0], "step_beats": 0.5, "glide": 0.25},
        )
        self.assertEqual(step["modulator"]["type"], "step")
        self.assert_request("modulator.configure", {
            "trackId": "t1",
            "type": "step",
            "settings": {"steps": [1.0, 0.5, 0.25, 0.0], "stepBeats": 0.5, "glide": 0.25},
        })

        removed = self.tool("modulator_remove", track_id="t1", modulator_id="mod1")
        self.assertEqual(removed["modulator_id"], "mod1")
        self.assert_request("modulator.remove", {"trackId": "t1", "modulatorId": "mod1"})

        before = len(self.calls())
        for bad_tool, bad_kwargs in [
            ("modulator_configure", {"track_id": "t1"}),
            ("modulator_configure", {"track_id": "t1", "type": "adsr"}),
            ("modulator_configure", {"track_id": "t1", "type": "lfo", "settings": {"rate": 0.02}}),
            ("modulator_configure", {"track_id": "t1", "type": "lfo", "settings": {"sync": "free", "rate": 50}}),
            ("modulator_configure", {"track_id": "t1", "type": "lfo", "settings": {"attack_ms": 10}}),
            ("modulator_configure", {"track_id": "t1", "type": "envelope", "settings": {"attack_ms": 0.05}}),
            ("modulator_configure", {"track_id": "t1", "type": "step", "settings": {"steps": []}}),
            ("modulator_configure", {"track_id": "t1", "type": "step", "settings": {"steps": [1.5]}}),
            ("modulator_configure", {"track_id": "t1", "type": "lfo", "targets": [{"instance_id": "p1", "depth": 0.5}]}),
            ("modulator_configure", {"track_id": "t1", "type": "lfo", "targets": [{"instance_id": "p1", "parameter_id": "cutoff", "macro_id": "mc1", "depth": 0.5}]}),
            ("modulator_configure", {"track_id": "t1", "type": "lfo", "targets": [{"macro_id": "mc1", "depth": 1.5}]}),
            ("modulator_configure", {"track_id": "t1", "type": "lfo", "targets": [{"macro_id": "mc1", "depth": 0.5}, {"macro_id": "mc1", "depth": -0.2}]}),
        ]:
            with self.subTest(bad_tool=bad_tool, bad_kwargs=bad_kwargs):
                with self.assertRaises(Exception):
                    self.tool(bad_tool, **bad_kwargs)
        self.assertEqual(len(self.calls()), before)

    def test_chordpads_tools_and_validation(self):
        got = self.tool("chordpads_get", track_id="t1")
        self.assertEqual(got["track_id"], "t1")
        self.assertFalse(got["enabled"])
        self.assertEqual(len(got["pads"]), 8)
        self.assertEqual(got["trigger_note"], 36)
        self.assertEqual(self.mutations(), [])

        suggested = self.tool("chordpads_suggest", root="D", scale="major", style="sevenths")
        self.assertEqual(len(suggested["pads"]), 8)
        self.assertEqual(self.calls("chordpads.suggest")[-1].args[1], {"root": 2, "scale": "major", "style": "sevenths"})
        self.assertEqual(self.mutations(), [])

        updated = self.tool(
            "chordpads_set",
            track_id="t1",
            enabled=True,
            pads=[
                {"root": "C", "quality": "major7", "inversion": 1, "bass": "G"},
                {"root": 9, "quality": "minor7", "inversion": 0, "bass": None},
            ],
            trigger_note=48,
            octave=3,
            voice_leading=True,
            spread="open",
            bass=False,
            strum_ms=25,
        )
        self.assertTrue(updated["enabled"])
        self.assertEqual(updated["octave"], 3)
        self.assert_request("chordpads.set", {
            "trackId": "t1",
            "enabled": True,
            "pads": [
                {"root": 0, "quality": "major7", "inversion": 1, "bass": 7},
                {"root": 9, "quality": "minor7", "inversion": 0, "bass": None},
            ],
            "triggerNote": 48,
            "octave": 3,
            "voiceLeading": True,
            "spread": "open",
            "bass": False,
            "strumMs": 25,
        })

        rev_before = self.state["revision"]
        trig_on = self.tool("chordpads_trigger", track_id="t1", pad=0, on=True, velocity=110)
        self.assertEqual(trig_on["pad"], 0)
        self.assertEqual(trig_on["notes"], [48, 60, 64, 67])
        self.assertEqual(self.calls("chordpads.trigger")[-1].args[1], {"trackId": "t1", "pad": 0, "on": True, "velocity": 110})
        trig_off = self.tool("chordpads_trigger", track_id="t1", pad=0, on=False)
        self.assertEqual(trig_off["notes"], [])
        self.assertEqual(self.calls("chordpads.trigger")[-1].args[1], {"trackId": "t1", "pad": 0, "on": False})
        self.assertEqual(self.state["revision"], rev_before)

        before = len(self.calls())
        for bad_tool, bad_kwargs in [
            ("chordpads_set", {"track_id": "t1"}),
            ("chordpads_set", {"track_id": "t1", "pads": []}),
            ("chordpads_set", {"track_id": "t1", "pads": [{"root": 0, "quality": "major"}] * 17}),
            ("chordpads_set", {"track_id": "t1", "pads": [{"root": 12, "quality": "major"}]}),
            ("chordpads_set", {"track_id": "t1", "pads": [{"root": 0, "quality": "unknown"}]}),
            ("chordpads_set", {"track_id": "t1", "pads": [{"root": 0, "quality": "major", "inversion": 3}]}),
            ("chordpads_set", {"track_id": "t1", "pads": [{"root": 0, "quality": "power", "inversion": 2}]}),
            ("chordpads_set", {"track_id": "t1", "octave": 0}),
            ("chordpads_set", {"track_id": "t1", "octave": 8}),
            ("chordpads_set", {"track_id": "t1", "strum_ms": -1}),
            ("chordpads_set", {"track_id": "t1", "strum_ms": 201}),
            ("chordpads_set", {"track_id": "t1", "spread": "wide"}),
            ("chordpads_set", {"track_id": "t1", "trigger_note": 125, "pads": [{"root": 0, "quality": "major"}] * 4}),
            ("chordpads_suggest", {"root": 12, "scale": "major"}),
            ("chordpads_suggest", {"root": 0, "scale": "dorian"}),
            ("chordpads_suggest", {"root": 0, "scale": "major", "style": "fifths"}),
            ("chordpads_trigger", {"track_id": "t1", "pad": -1, "on": True}),
            ("chordpads_trigger", {"track_id": "t1", "pad": 16, "on": True}),
            ("chordpads_trigger", {"track_id": "t1", "pad": 0, "on": True, "velocity": 0}),
            ("chordpads_trigger", {"track_id": "t1", "pad": 0, "on": True, "velocity": 128}),
        ]:
            with self.subTest(bad_tool=bad_tool, bad_kwargs=bad_kwargs):
                with self.assertRaises(Exception):
                    self.tool(bad_tool, **bad_kwargs)
        self.assertEqual(len(self.calls()), before)


class StdioDiscoveryTests(unittest.IsolatedAsyncioTestCase):
    async def test_official_sdk_handshake_discovery_and_validation(self):
        params = StdioServerParameters(command=sys.executable, args=[str(Path(server.__file__).resolve())])
        async with stdio_client(params) as (read, write):
            async with ClientSession(read, write) as client:
                await client.initialize()
                tools = await client.list_tools()
                names = [tool.name for tool in tools.tools]
                self.assertEqual(len(tools.tools), 288)
                for expected in ("players.list", "players.create", "players.set",
                                 "players.regenerate", "players.convert", "players.generate",
                                 "tempo.detect_curve", "tempo.adapt_to_clip", "tempo.conform_clip",
                                 "track.polarity", "track.enable", "mix.analyze", "mix.get_plan", "mix.audition", "mix.apply",
                                 "cue.get", "cue.add", "cue.set", "cue.remove", "cue.send_set", "cue.copy_main",
                                 "cue.listen", "transport.metronome_target", "render.cue",
                                 "scene.follow_set", "scene.follow_seed", "midi.note_chance_set",
                                 "midi_logical", "midi_logical_presets", "midi_logical_preset_save", "midi_logical_preset_delete",
                                 "modulator_get", "modulator_configure", "modulator_remove",
                                 "chordpads_get", "chordpads_set", "chordpads_suggest", "chordpads_trigger",
                                 "pattern.get", "pattern.save", "pattern.lane_set", "pattern.lane_remove",
                                 "pattern.place", "pattern.move_instance", "pattern.duplicate_instance",
                                 "pattern.trim_instance", "pattern.remove_instance", "pattern.make_unique",
                                 "pattern.detach", "pattern.remove", "pattern.from_clips"):
                    self.assertIn(expected, names)
                self.assertNotIn("edit_project", names)
                invalid = await client.call_tool("transport", {"command": {"action": "seek"}})
                self.assertTrue(invalid.isError)
                self.assertIn("beat", invalid.content[0].text)


if __name__ == "__main__":
    unittest.main()
