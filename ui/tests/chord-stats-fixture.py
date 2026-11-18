"""Small synthetic fixtures for the offline chord model builder."""
from collections import Counter
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location(
    "build_chord_stats", Path(__file__).resolve().parents[2] / "tools/chord-stats/build_chord_stats.py"
)
stats = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stats)


class StatsTests(unittest.TestCase):
    def test_notation(self):
        fixture = [
            ("Fs7", "chordonomicon", 6, "dominant7", None),
            ("A/Cs", "chordonomicon", 9, "major", 1),
            ("Amin", "chordonomicon", 9, "minor", None),
            ("Csus2", "chordonomicon", 0, "sus2", None),
            ("Fsus4", "chordonomicon", 5, "sus4", None),
            ("E-^7/G", "jht", 3, "major7", 7),
            ("D%7", "jht", 2, "half_diminished7", None),
            ("Fo7", "jht", 5, "diminished7", None),
            ("F07", "jazzstandards", 5, "diminished7", None),
            ("Dø", "jazzstandards", 2, "half_diminished7", None),
            ("D-7", "jazzstandards", 2, "minor7", None),
            ("CM7", "jazzstandards", 0, "major7", None),
            ("CMAJ7", "jazzstandards", 0, "major7", None),
            ("Dm7b5", "jazzstandards", 2, "half_diminished7", None),
            ("G7alt", "jazzstandards", 7, "dominant7", None),
            ("G13sus", "jazzstandards", 7, "sus4", None),
            ("G11", "jazzstandards", 7, "dominant9", None),
            ("G9", "jazzstandards", 7, "dominant9", None),
            ("Cm11", "jazzstandards", 0, "minor9", None),
            ("C6", "jazzstandards", 0, "sixth", None),
            ("C6/9/E", "jazzstandards", 0, "sixth", 4),
            ("Cadd9", "jazzstandards", 0, "add9", None),
            ("Cmaj7(Gm7)", "jazzstandards", 0, "major7", None),
        ]
        for symbol, source, root, quality, bass in fixture:
            with self.subTest(symbol=symbol):
                self.assertEqual(stats.parse_chord(symbol, source)[:3], (root, stats.QUALITY_ID[quality], bass))
        for symbol in ("<verse_1>", "NC", "Cunknown", "C/invalid"):
            self.assertIsNone(stats.parse_chord(symbol, "chordonomicon"))
        self.assertEqual(stats.parse_key("e-", "jht"), (3, "minor"))
        self.assertEqual(stats.parse_key("Eb", "jazzstandards"), (3, "major"))

    def test_sections_key_and_transposition(self):
        audit = Counter()
        first = list(stats.normalized_sections(
            ["<verse_1> C C/E Dm7 G7 C <chorus_1> F G7 C NC Am".split()],
            "chordonomicon", audit
        ))
        shifted = [[((root + 3) % 12, quality) for root, quality in section] for section in first]
        self.assertEqual([len(section) for section in first], [4, 3, 1])
        self.assertEqual((audit["parsed"], audit["slash"], audit["unknown"]), (9, 1, 0))
        self.assertEqual(stats.estimate_key(first), (0, "major"))
        self.assertEqual(stats.estimate_key(shifted), (3, "major"))
        self.assertEqual([[((root - 3) % 12, quality) for root, quality in section] for section in shifted], first)
        minor = list(stats.normalized_sections(["Am Dm E7 Am".split()], "chordonomicon", Counter()))
        self.assertEqual(stats.estimate_key(minor), (9, "minor"))

    def test_counts_and_pruning(self):
        counters = (Counter(), Counter(), Counter())
        for tokens in ([0, 4, 5, 6], [0, 4, 5, 6], [0, 4, 5, 7], [0, 4, 5, 8], [5, 7]):
            stats.add_transitions(counters, tokens)
        base = stats.RADIX
        self.assertEqual(counters[2][(4 * base + 5) * base + 6], 2)
        self.assertEqual(counters[1][(4 * base + 5) * base + 6], 2)
        self.assertEqual(counters[0][5 * base + 7], 2)
        self.assertEqual(sum(counters[0].values()), 13)
        self.assertEqual(stats.prune(counters[0], 2, 1, 1), {0: [4, 4]})
        self.assertEqual(stats.prune(counters[2], 2, 5, 2), {4 * base + 5: [6, 2]})

    def test_corpus_readers_and_reproducible_artifact(self):
        with tempfile.TemporaryDirectory(dir=Path(__file__).resolve().parents[2] / "ui/tests") as folder:
            root = Path(folder)
            for source in ("chordonomicon", "jazzstandards", "jht"):
                (root / source).mkdir()
            (root / "chordonomicon/chordonomicon_v2.csv").write_text(
                "main_genre,genres,rock_genre,chords\npop,'neo soul' 'soundtrack',,<verse_1> C Am Dm7 G7 C\n",
                encoding="utf-8"
            )
            (root / "jazzstandards/JazzStandards.json").write_text(json.dumps([{
                "Rhythm": "Bossa Nova",
                "Sections": [{
                    "MainSegment": {"Chords": "Cmaj7|Dm7,G7|Cmaj7|G7"},
                    "Endings": [{"Chords": "Am7|Dm7"}, {"Chords": "Cmaj7"}],
                }],
            }]), encoding="utf-8")
            (root / "jht/treebank.json").write_text(json.dumps([{
                "key": "d", "meter": {"numerator": 3, "denominator": 4}, "chords": ["E%7", "A7", "Dm"],
            }] * 3), encoding="utf-8")
            counters, samples, _, summary = stats.collect(root)
            for bucket in ("pop", "rnb", "film", "neosoul", "bossa"):
                self.assertEqual(samples[f"{bucket}:major", "songs"], 1, bucket)
            self.assertEqual(samples["waltz:minor", "songs"], 3)
            self.assertEqual(samples["bossa:major", "tokens"], 8)
            self.assertEqual(summary["jazzstandards"], (1, 1, 1))
            self.assertEqual(sum(counters["bossa:major"][0].values()), 6)
            output, report = root / "model.ts", root / "report.md"
            stats.build(root, output, report)
            first = output.read_bytes(), report.read_bytes()
            stats.build(root, output, report)
            self.assertEqual(first, (output.read_bytes(), report.read_bytes()))
            self.assertIn(b'"waltz:minor"', first[0])
            self.assertLess(len(first[0]), stats.REQUIRED_BYTES)


if __name__ == "__main__":
    unittest.main()
