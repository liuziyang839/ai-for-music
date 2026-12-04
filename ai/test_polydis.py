"""Poly-Dis integration tests. Run from ai/: python -m unittest test_polydis -v
The live test runs only when scripts/setup-polydis.ps1 has been run."""
from __future__ import annotations

import unittest

try:
    from . import polydis, tomi, tomi_build
    from .test_tomi import sample_plan
except ImportError:
    import polydis, tomi, tomi_build  # type: ignore
    from test_tomi import sample_plan  # type: ignore


class EncodingTests(unittest.TestCase):
    def test_chord_row(self):
        row = polydis.chord_row(9, [9, 0, 4], bass=4)  # A minor, first inversion
        self.assertEqual(row[9], 1.0)
        self.assertEqual([i - 12 for i in range(12, 24) if row[i]], [0, 4, 9])
        self.assertEqual(row[24 + 7], 1.0)  # E is 7 semitones above A
        self.assertEqual(sum(row), 5)

    def test_segments_pad_to_two_bars(self):
        rows = [polydis.chord_row(0, [0, 4, 7])] * 5 + [polydis.chord_row(7, [7, 11, 2])] * 7
        segments = polydis.segments_from_beats(rows)
        self.assertEqual([len(s) for s in segments], [8, 8])
        self.assertEqual(segments[1][-1], polydis.chord_row(7, [7, 11, 2]))

    def test_lane_rows_fill_gaps(self):
        lane = [{"startBeat": 2, "endBeat": 4, "root": 0, "pitchClasses": [0, 4, 7]},
                {"startBeat": 6, "endBeat": 8, "root": 5, "pitchClasses": [5, 9, 0]}]
        rows = polydis.beat_rows_from_lane(lane, 0, 8)
        self.assertEqual(rows[0], rows[2])  # leading gap takes the first chord
        self.assertEqual(rows[4], rows[3])  # gaps keep the previous chord
        self.assertEqual(rows[6][5], 1.0)
        with self.assertRaises(ValueError):
            polydis.beat_rows_from_lane([], 0, 8)

    def test_texture_roll(self):
        roll = polydis.texture_from_notes([{"pitch": 60, "start": 4.0, "length": 1.0},
                                           {"pitch": 64, "start": 11.75, "length": 4.0},
                                           {"pitch": 67, "start": 12.0, "length": 1.0}], 4.0)
        self.assertEqual(roll[0][60], 4.0)
        self.assertEqual(roll[31][64], 1.0)  # cut at the two-bar edge
        self.assertEqual(sum(1 for row in roll for value in row if value), 2)

    def test_to_notes(self):
        notes = polydis.to_notes([[[0, 60, 4], [30, 62, 8]], [[0, 64, 2]]], 10)
        self.assertEqual([(n["pitch"], n["startBeat"]) for n in notes], [(60, 0.0), (62, 7.5), (64, 8.0)])
        self.assertLessEqual(notes[1]["startBeat"] + notes[1]["lengthBeats"], 10)


class TomiTests(unittest.TestCase):
    def test_overrides_use_one_worker_call(self):
        plan, _ = tomi.parse(sample_plan())
        key = tomi_build.Key(9, "minor")
        calls = []

        def fake_run(segments, textures):
            calls.append((len(segments), textures))
            return [[[0, 45, 8], [0, 69, 8], [8, 72, 8]] for _ in segments]
        overrides = tomi_build.polydis_overrides(plan, key, fake_run, polydis.chord_row, polydis.segments_from_beats,
                                                 polydis.to_notes)
        self.assertEqual(len(calls), 1)
        self.assertEqual(calls[0], (2, [{"example": 2}]))  # one 4-bar Normal chord clip -> block-chord texture
        self.assertEqual(sorted(overrides), ["clip_chords"])
        self.assertTrue(all(n["pitch"] >= 48 for n in overrides["clip_chords"]))  # bass register left to the bass track
        compiled = tomi_build.compile_plan(plan, tomi_build.BuildContext(bpm=120, key=key, midi_override=overrides))
        intro = next(s for s in compiled["steps"] if s["method"] == "pattern.save")
        self.assertIn(69, {n["pitch"] for lane in intro["params"]["lanes"] for n in lane["notes"]})

    def test_beat_rows_follow_roots(self):
        clip = tomi.MidiClip("c", "Chord", 4, "Plain", None, (1, 6, 4, 5))
        rows = tomi_build.polydis_beat_rows(clip, tomi_build.Key(0, "major"))
        self.assertEqual([rows[b][0] for b in (0, 4, 8, 12)], [0, 9, 5, 7])


@unittest.skipUnless(polydis.status()["available"], "Poly-Dis environment not set up")
class LiveWorkerTests(unittest.TestCase):
    def test_keeps_chords(self):
        rows = [polydis.chord_row(5, [5, 8, 0])] * 8 + [polydis.chord_row(1, [1, 5, 8])] * 8
        segments = polydis.segments_from_beats(rows)
        out = polydis.run([{"chords": s, "texture": 0} for s in segments], [{"example": 1}])
        notes = polydis.to_notes(out, 16)
        self.assertGreater(len(notes), 20)
        tones = sum(1 for n in notes if n["pitch"] % 12 in ({5, 8, 0} if n["startBeat"] < 8 else {1, 5, 8}))
        self.assertGreater(tones / len(notes), 0.75)
        self.assertEqual(out, polydis.run([{"chords": s, "texture": 0} for s in segments], [{"example": 1}]))


if __name__ == "__main__":
    unittest.main()
