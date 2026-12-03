"""Melody skeleton adapter tests. Run from ai/: python -m unittest test_melody_skeleton -v"""
from __future__ import annotations

from pathlib import Path
import site
import unittest

site.addsitedir(str(Path(__file__).resolve().parents[1] / ".tools" / "python"))

try:
    from . import melody_skeleton as skeleton
except ImportError:
    import melody_skeleton as skeleton  # type: ignore

C, F, G, AM = (0, [0, 4, 7]), (5, [5, 9, 0]), (7, [7, 11, 2]), (9, [9, 0, 4])


def chord(start, end, root_pcs):
    root, pcs = root_pcs
    return {"startBeat": start, "endBeat": end, "root": root, "pitchClasses": pcs, "bass": None}


def melody():
    # Four bars of eighth notes with passing tones over C | Am | F | G.
    pitches = [72, 74, 76, 74, 72, 71, 72, 74, 69, 71, 72, 74, 76, 74, 72, 71,
               69, 71, 72, 74, 77, 76, 74, 72, 71, 72, 74, 76, 74, 72, 71, 67]
    return [{"pitch": p, "start": 8 + i * 0.5, "length": 0.45} for i, p in enumerate(pitches)]


CHORDS = [chord(8, 12, C), chord(12, 16, AM), chord(16, 20, F), chord(20, 24, G)]


class SkeletonTests(unittest.TestCase):
    def test_reduces_and_keeps_grid(self):
        result = skeleton.reduce_clip(melody(), CHORDS, [], 8, 24, 4)
        notes = result["skeleton"]
        self.assertEqual((result["start_beat"], result["end_beat"], result["bars"]), (8, 24, 4))
        self.assertTrue(4 <= len(notes) < 32, len(notes))
        self.assertTrue(all(n["start"] == int(n["start"]) for n in notes), "skeleton notes start on beats")
        self.assertTrue(all(8 <= n["start"] and n["start"] + n["length"] <= 24 for n in notes))
        source = {n["pitch"] for n in melody()}
        self.assertTrue({n["pitch"] for n in notes} <= source)
        self.assertEqual(result, skeleton.reduce_clip(melody(), CHORDS, [], 8, 24, 4))

    def test_mostly_chord_tones(self):
        notes = skeleton.reduce_clip(melody(), CHORDS, [], 8, 24, 4)["skeleton"]
        tones = sum(1 for n in notes for c in CHORDS if c["startBeat"] <= n["start"] < c["endBeat"] and n["pitch"] % 12 in c["pitchClasses"])
        self.assertGreaterEqual(tones / len(notes), 0.6)  # the algorithm also keeps stepwise (linear) motion

    def test_monophonic_top_voice(self):
        notes = [{"pitch": 60, "start": 0, "length": 2}, {"pitch": 64, "start": 0, "length": 1}, {"pitch": 62, "start": 1, "length": 1}]
        self.assertEqual(skeleton.monophonic(notes), [(0.0, 64, 1.0), (1.0, 62, 1.0)])

    def test_chord_gaps_and_beats(self):
        rows = skeleton.chord_matrix([chord(1, 3, C), chord(5, 8, G)], 0, 8)
        self.assertEqual([(r[0], r[1], r[-1]) for r in rows.tolist()], [(0, 0, 5), (5, 7, 3)])
        with self.assertRaises(skeleton.SkeletonError):
            skeleton.chord_matrix([], 0, 8)

    def test_phrases_from_markers(self):
        markers = [{"startBeat": 0, "name": "Intro"}, {"startBeat": 8, "name": "Verse"}]
        self.assertEqual(skeleton.phrase_labels(markers, 0, 6, 4, 4),
                         [{"name": "Intro", "type": "I", "lgth": 2, "start": 0}, {"name": "Verse", "type": "V", "lgth": 4, "start": 2}])
        self.assertEqual([p["lgth"] for p in skeleton.phrase_labels([], 0, 10, 4, 4)], [4, 4, 2])

    def test_rejects_other_meters(self):
        with self.assertRaises(skeleton.SkeletonError):
            skeleton.reduce_clip(melody(), CHORDS, [], 8, 24, 5)


if __name__ == "__main__":
    unittest.main()
