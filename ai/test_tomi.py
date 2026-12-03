"""Unit tests for the TOMI checker, transformation semantics and planner. Run: python -m unittest ai.test_tomi -v"""
from __future__ import annotations

import copy
import json
import re
import unittest

try:
    from . import tomi, tomi_build
except ImportError:
    import tomi, tomi_build  # type: ignore


def sample_plan() -> dict:
    return {
        "Structure": ["Intro", "Verse1", "Chorus1", "Verse1", "Outro"],
        "Sections": [["Intro", "Intro", 4], ["Verse1", "Verse", 8], ["Chorus1", "Chorus", 8], ["Outro", "Outro", 4]],
        "Tracks": [["track_piano", "Midi"], ["track_bass", "Midi"], ["track_kick", "Audio"], ["track_pad", "Audio"],
                   ["track_fx", "Audio"]],
        "Clips": [
            ["clip_chords", "Midi", "Chord", 4, "Normal", None, [1, 6, 4, 5]],
            ["clip_bass", "Midi", "Bass", 4, "Normal", "clip_chords", None],
            ["clip_lead", "Midi", "Melody", 4, "Fast", None, None],
            ["clip_kick", "Audio", "Kick", ["Kick", "House"], False, False],
            ["clip_pad", "Audio", "Texture", ["Pad"], True, False],
            ["clip_riser", "Audio", "Riser", ["Riser"], False, False],
        ],
        "Transformations": [
            ["transform_whole", "general_transform", None],
            ["transform_four", "drum_transform", [2, 0, 0, 0] * 4],
            ["transform_riser", "fx_transform", False],
            ["transform_chop", "general_transform", [2, 0, 1, 0] * 4],
            ["transform_loop2", "general_transform", [2] + [1] * 31],
        ],
        "Links": [
            "Intro->transform_whole->clip_chords->track_piano", "Intro->transform_riser->clip_riser->track_fx",
            "Intro->transform_loop2->clip_pad->track_pad",
            "Verse1->transform_whole->clip_chords->track_piano", "Verse1->transform_whole->clip_bass->track_bass",
            "Verse1->transform_four->clip_kick->track_kick",
            "Chorus1->transform_chop->clip_chords->track_piano", "Chorus1->transform_whole->clip_bass->track_bass",
            "Chorus1->transform_four->clip_kick->track_kick", "Chorus1->transform_whole->clip_lead->track_piano",
            "Chorus1->transform_riser->clip_riser->track_fx",
            "Outro->transform_loop2->clip_pad->track_pad", "Outro->transform_whole->clip_chords->track_piano",
            "Outro->transform_whole->clip_bass->track_bass",
        ],
    }


LIBRARY = [
    {"path": "C:/s/Kick_House_01.wav", "filename": "Kick_House_01.wav", "pack": "P", "category": "kick", "kind": "oneshot",
     "durationSeconds": 0.4},
    {"path": "C:/s/Kick_Long_Boom.wav", "filename": "Kick_Long_Boom.wav", "pack": "Q", "category": "kick", "kind": "oneshot",
     "durationSeconds": 3.2},
    {"path": "C:/s/Pad_Loop_120_Am.wav", "filename": "Pad_Loop_120_Am.wav", "pack": "P", "category": "loop_melodic",
     "kind": "loop", "bpm": 120, "key": "Am", "durationSeconds": 4.0},
    {"path": "C:/s/Pad_Loop_90_C.wav", "filename": "Pad_Loop_90_C.wav", "pack": "P", "category": "loop_melodic",
     "kind": "loop", "bpm": 90, "key": "C", "durationSeconds": 5.333},
    {"path": "C:/s/Riser_White.wav", "filename": "Riser_White.wav", "pack": "P", "category": "fx", "kind": "oneshot",
     "durationSeconds": 3.0},
]


def search(params: dict) -> list[dict]:
    return [item for item in LIBRARY
            if (not params.get("category") or item["category"] == params["category"])
            and (not params.get("kind") or item["kind"] == params["kind"])
            and (not params.get("query") or params["query"] in item["filename"].lower())
            and (params.get("bpmMin") is None or (item.get("bpm") or 0) >= params["bpmMin"])
            and (params.get("bpmMax") is None or (item.get("bpm") or 999) <= params["bpmMax"])]


def codes(report: dict) -> set[str]:
    return {error["code"] for error in report["errors"]}


class CheckerTests(unittest.TestCase):
    def test_valid_plan(self):
        report = tomi.validate(sample_plan())
        self.assertTrue(report["ok"], report)
        self.assertEqual(report["stats"]["structure_bars"], 32)
        self.assertEqual(report["stats"]["links"], 14)

    def test_json_string_and_bad_json(self):
        self.assertTrue(tomi.validate(json.dumps(sample_plan()))["ok"])
        self.assertIn("json", codes(tomi.validate("{not json")))

    def test_missing_keys(self):
        report = tomi.validate({"Structure": []})
        self.assertFalse(report["ok"])
        self.assertIn("missing", codes(report))

    def test_enum_errors_carry_hints(self):
        plan = sample_plan()
        plan["Sections"][1][1] = "verse"
        plan["Tracks"][0][1] = "MIDI"
        plan["Clips"][3][2] = "kick"
        report = tomi.validate(plan)
        hints = {error["path"]: error.get("hint") for error in report["errors"]}
        self.assertEqual(hints["Sections[1][1]"], "Use 'Verse'")
        self.assertEqual(hints["Tracks[0][1]"], "Use 'Midi'")
        self.assertEqual(hints["Clips[3][2]"], "Use 'Kick'")

    def test_references_and_order(self):
        plan = sample_plan()
        plan["Links"].append("Verse1->clip_kick->transform_four->track_kick")
        plan["Links"].append("Bridge->transform_whole->clip_chords->track_piano")
        report = tomi.validate(plan)
        self.assertIn("unknown_transformation", codes(report))
        self.assertIn("unknown_section", codes(report))
        order_hint = [e for e in report["errors"] if e["code"] == "unknown_transformation"][0]
        self.assertIn("section->transformation->clip->track", order_hint["hint"])

    def test_track_type_mismatch(self):
        plan = sample_plan()
        plan["Links"].append("Verse1->transform_whole->clip_kick->track_piano")
        self.assertIn("track_type", codes(tomi.validate(plan)))

    def test_duplicate_names_across_types(self):
        plan = sample_plan()
        plan["Tracks"].append(["clip_kick", "Audio"])
        self.assertIn("duplicate_name", codes(tomi.validate(plan)))

    def test_action_sequences(self):
        plan = sample_plan()
        plan["Transformations"][1][2] = [2, 1, 0, 0] * 4
        plan["Transformations"][3][2] = [0, 1] * 4
        plan["Transformations"][4][2] = [0] * 16
        report = tomi.validate(plan)
        paths = {error["path"]: error["code"] for error in report["errors"]}
        self.assertEqual(paths["Transformations[1][2]"], "enum")
        self.assertEqual(paths["Transformations[3][2]"], "range")
        self.assertEqual(paths["Transformations[4][2]"], "no_onset")

    def test_dependent_rules(self):
        plan = sample_plan()
        plan["Clips"][2][5] = "clip_bass"
        self.assertIn("chained_dependency", codes(tomi.validate(plan)))
        plan = sample_plan()
        plan["Clips"][1][5] = "clip_missing"
        self.assertIn("unknown_clip", codes(tomi.validate(plan)))

    def test_ranges(self):
        plan = sample_plan()
        plan["Sections"][0][2] = 0
        plan["Clips"][0][3] = 65
        plan["Clips"][0][6] = [1, 8]
        report = tomi.validate(plan)
        self.assertEqual(len([e for e in report["errors"] if e["code"] == "range"]), 3)

    def test_warnings(self):
        plan = sample_plan()
        plan["Structure"] = ["Verse1", "Chorus1", "Intro", "Outro"]
        report = tomi.validate(plan)
        self.assertTrue(report["ok"])
        self.assertIn("intro_first", {w["code"] for w in report["warnings"]})


class SemanticsTests(unittest.TestCase):
    def test_null_plays_clip_once(self):
        steps = tomi.expand_actions(None, 32, 64)
        self.assertEqual(tomi.audible_segments(steps, 32), [(0, 32, 0)])

    def test_demo_guitar_loop(self):
        # 1-bar [2,1x15] on a 4-bar clip over 8 bars plays the clip twice (TOMI demo page).
        steps = tomi.expand_actions(tuple([2] + [1] * 15), 64, 128)
        self.assertEqual(steps.count(2), 2)
        self.assertEqual(tomi.audible_segments(steps, 64), [(0, 64, 0), (64, 64, 0)])

    def test_demo_delayed_start(self):
        # Four bars of sustain then an onset reveal the last four bars of an 8-bar clip.
        actions = tuple([1] * 64 + [2] + [1] * 63)
        self.assertEqual(tomi.audible_segments(tomi.expand_actions(actions, 128, 128), 128), [(64, 64, 64)])

    def test_chop_resumes_position(self):
        steps = tomi.expand_actions(tuple([2, 0] + [1, 0] * 7), 64, 64)
        segments = tomi.audible_segments(steps, 64)
        self.assertEqual(segments[:3], [(0, 1, 0), (2, 1, 2), (4, 1, 4)])
        self.assertEqual(len(segments), 32)

    def test_drum_hits_loop(self):
        self.assertEqual(tomi.drum_hits(tuple([2, 0, 0, 0] * 4), 32), list(range(0, 32, 4)))


class PlannerTests(unittest.TestCase):
    def setUp(self):
        self.plan, report = tomi.parse(sample_plan())
        self.assertIsNotNone(self.plan, report.errors)
        self.key = tomi_build.Key(9, "minor")

    def test_key_parsing(self):
        self.assertEqual(tomi_build.parse_key("A minor"), (9, "minor"))
        self.assertEqual(tomi_build.parse_key("F#"), (6, "major"))
        self.assertEqual(tomi_build.parse_key("Bbm"), (10, "minor"))
        self.assertEqual(tomi_build.library_key("C#m"), (1, "minor"))
        with self.assertRaises(tomi_build.BuildError):
            tomi_build.parse_key("H dur")

    def test_sample_ranking(self):
        samples, missing = tomi_build.choose_samples(self.plan, search, 120, self.key)
        self.assertEqual(missing, [])
        self.assertEqual(samples["clip_kick"].path, "C:/s/Kick_House_01.wav")
        self.assertEqual(samples["clip_pad"].path, "C:/s/Pad_Loop_120_Am.wav")
        self.assertEqual(samples["clip_riser"].path, "C:/s/Riser_White.wav")

    def test_transpose_to_song_key(self):
        self.assertEqual(tomi_build.transpose_to((0, "major"), self.key), 0)  # C major is relative to A minor
        self.assertEqual(tomi_build.transpose_to((11, "minor"), self.key), -2)

    def test_midi_generation_is_deterministic_and_in_range(self):
        for clip in self.plan.clips.values():
            if isinstance(clip, tomi.MidiClip):
                dependent = self.plan.clips.get(clip.dependent) if clip.dependent else None
                first = tomi_build.generate_midi(clip, self.key, dependent)
                self.assertEqual(first, tomi_build.generate_midi(clip, self.key, dependent))
                self.assertTrue(first, clip.name)
                for note in first:
                    self.assertTrue(0 <= note["startBeat"] < clip.bars * 4, note)
                    self.assertLessEqual(note["startBeat"] + note["lengthBeats"], clip.bars * 4 + 1e-6, note)
                    pcs = {(self.key.root + step) % 12 for step in self.key.steps}
                    self.assertIn(note["pitch"] % 12, pcs, (clip.name, note))

    def test_bass_follows_dependent_roots(self):
        bass = tomi_build.generate_midi(self.plan.clips["clip_bass"], self.key, self.plan.clips["clip_chords"])
        roots = [self.key.degree_pc(d) for d in (1, 6, 4, 5)]
        for bar in range(4):
            first = min((n for n in bass if bar * 4 <= n["startBeat"] < bar * 4 + 4), key=lambda n: n["startBeat"])
            self.assertEqual(first["pitch"] % 12, roots[bar])

    def test_compile_refs_and_structure(self):
        samples, _ = tomi_build.choose_samples(self.plan, search, 120, self.key)
        compiled = tomi_build.compile_plan(self.plan, tomi_build.BuildContext(bpm=120, key=self.key, samples=samples))
        steps = compiled["steps"]
        for index, step in enumerate(steps):
            for match in re.finditer(r"\$ref:(\d+)\.", json.dumps(step["params"])):
                self.assertLess(int(match.group(1)), index)
        methods = [step["method"] for step in steps]
        self.assertEqual(methods.count("marker.set"), 5)
        self.assertEqual(methods.count("pattern.save"), 4)
        self.assertEqual(methods.count("pattern.place"), 5)
        self.assertEqual(methods.count("drum.pad_set"), 1)
        self.assertEqual(methods.count("audio.import"), 2)
        places = [step["params"]["startBeat"] for step in steps if step["method"] == "pattern.place"]
        self.assertEqual(places, [0.0, 16.0, 80.0, 48.0, 112.0])
        riser = [step for step in steps if step["method"] == "clip.resize"][0]["params"]
        self.assertEqual((riser["startBeat"], riser["lengthBeats"]), (10.0, 6.0))  # ends at the Intro end
        self.assertEqual(compiled["summary"]["bars"], 32)

    def test_presets_by_role(self):
        presets = [
            {"id": "a" * 32, "name": "Song PN Brilliant Piano Soft", "kind": "device", "devices": [{"instrument": True}]},
            {"id": "b" * 32, "name": "Song 808 Mr. Clean", "kind": "device", "devices": [{"instrument": True}]},
            {"id": "c" * 32, "name": "TEST Init", "kind": "device", "devices": [{"instrument": True}]},
            {"id": "d" * 32, "name": "Bus Glue", "kind": "effects", "devices": [{"instrument": False}]},
        ]
        chosen = tomi_build.choose_presets(self.plan, presets)
        self.assertEqual(chosen["track_piano"]["id"], "a" * 32)
        self.assertEqual(chosen["track_bass"]["id"], "b" * 32)

    def test_missing_sample_skips_links(self):
        plan = copy.deepcopy(sample_plan())
        plan["Clips"][5][2] = "SubDrop"
        parsed, _ = tomi.parse(plan)
        samples, missing = tomi_build.choose_samples(parsed, lambda params: [], 120, self.key)
        self.assertEqual(len(missing), 3)
        compiled = tomi_build.compile_plan(parsed, tomi_build.BuildContext(bpm=120, key=self.key, samples=samples))
        self.assertEqual([s["method"] for s in compiled["steps"]].count("audio.import"), 0)
        self.assertTrue(compiled["warnings"])


if __name__ == "__main__":
    unittest.main()
