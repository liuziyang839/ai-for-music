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

    def test_tag_boundaries_and_overlap(self):
        self.assertEqual(stats.chordonomicon_buckets("", "'baroque pop' 'dream pop' 'classic city pop'"),
                         ["city_pop", "shoegaze"])
        self.assertEqual(stats.chordonomicon_buckets("rock", "'art rock' 'progressive rock'", "art rock"),
                         ["art_rock", "rock"])
        self.assertEqual(stats.chordonomicon_buckets("", "'indie game soundtrack' 'smooth jazz'"),
                         ["game", "jazz", "smooth_jazz"])

    def test_supplement_readers(self):
        with tempfile.TemporaryDirectory(dir=Path(__file__).resolve().parents[2] / "ui/tests") as folder:
            root = Path(folder)
            song = root / "001"
            song.mkdir()
            (song / "key_audio.txt").write_text("0 8 C:maj\n8 10 A:min\n", encoding="utf-8")
            (song / "chord_audio.txt").write_text(
                "0 2 C:maj\n2 4 G:maj/3\n4 8 A:min7\n8 9 A:min\n9 10 E:maj\n", encoding="utf-8"
            )
            self.assertEqual(list(stats.pop909(root)), [
                (("ballad",), (0, "major"), [["Cmaj", "Gmaj/B", "Amin7"], ["Amin", "Emaj"]]),
            ])
            self.assertEqual(stats.pop909_symbol("A:min/b3"), "Amin/C")
            (root / "movement.harmonies.tsv").write_text(
                "mc\tglobalkey\tlocalkey\tchord\tchord_type\troot\tbass_note\n"
                "1\tF\tI\tI\tM\t0\t0\n2\tF\tV\tV7\tMm7\t1\t1\n"
                "3\tF\tV\tI6\tM\t0\t4\n4\tF\tV\t@none\t\t\t\n", encoding="utf-8"
            )
            self.assertEqual(list(stats.dcml(root, "classicism")), [
                (("classicism",), (5, "major"), [["F", "G7", "C/E", "N"]]),
            ])
            self.assertEqual(stats.dcml_local_root((0, "major"), "V/ii"), 9)

    def test_jams_uses_one_reference_and_preserves_boundaries(self):
        def annotation(namespace, *values):
            return {"namespace": namespace, "data": [
                {"time": time, "duration": duration, "value": value} for time, duration, value in values
            ]}

        document = {"annotations": [
            annotation("chord_harte", (0, 1, "C:maj7(9)"), (1, 1, "G:7/3"),
                       (2, 1, "N"), (3, 1, "Eb:(3,5,7,9)"), (4, 1, "C:min")),
            annotation("chord_harte", (0, 5, "C:min")),
            annotation("key_mode", (0, 5, "C:majoror")),
            annotation("key_mode", (0, 3, "C:major"), (3, 2, "C:minor")),
            annotation("segment_open", (2, 3, "B")),
        ]}
        key, raw = stats.jams_sections(document)
        self.assertEqual(key, (0, "major"))
        self.assertEqual(raw, [["Cmaj9", "G7/B"], ["N"], ["Ebmaj9", "Cmin"]])
        self.assertEqual([len(section) for section in stats.normalized_sections(raw, "choco", Counter())],
                         [2, 2])

    def test_roman_key_accidental_inversions_and_applied_chords(self):
        cases = {
            "C major:ii65": "Dm7/F", "C major:V43/ii": "A7/E", "F minor:V7": "C7",
            "Bb:IV64": "Eb/Bb", "C major:♭VII": "Bb", "C major:iiø65": "Dm7b5/F",
            "C major:vii°7": "Bdim7", "a:III": "C", "N": "N", "C:Ger65": "?",
        }
        for roman, chord in cases.items():
            with self.subTest(roman=roman):
                self.assertEqual(stats.roman_symbol(roman), chord)

    def test_title_and_credit_deduplication(self):
        index = stats.SongIndex()

        def song(title, *credits):
            return stats.Track(("jazz",), None, [["Dm7", "G7", "C"]], title, credits)

        index.add(song("L’été d'Esperança", "Pérez, Ana"), "original")
        self.assertEqual(index.find(song("L'ete d'Esperanca (Live)", "Ana Perez")), "original")
        self.assertEqual(index.find(song("L'ete d'Esperaca", ["Ana Perez"])), "original")
        self.assertIsNone(index.find(song("L'ete d'Esperanca", "Another artist")))
        self.assertIsNone(index.find(song("L'ete d'Esperanca")))
        index.add(song("Piano Sonata No. 13", "Mozart"), "original")
        self.assertIsNone(index.find(song("Piano Sonata No. 14", "Mozart")))

    def test_bcmh_harm_spine_keeps_local_key_and_fermata(self):
        track = stats.bcmh_track(
            "!!!COM:\tBach, Johann Sebastian\n!!!OTL@@DE:\tEin Choral\n"
            "**harm\t**kern\n*C:\t*C:\nI\t4c\nV7;\t4g;\n"
            "=2\t=2\ng:V(64)\t4d\nV7\t4d\n"
        )
        self.assertEqual(track[:4], (("classical", "baroque"), (0, "major"),
                                    [["C", "G7"], ["Gm/D", "D7"]], "Ein Choral"))

    def test_sheet_sage_interval_sets(self):
        event = {"root_pitch_class": 0, "root_position_intervals": [4, 3, 4, 3], "inversion": 1}
        self.assertEqual(stats.sheetsage_symbol(event), "Cmaj9/E")
        self.assertEqual(stats.sheetsage_symbol({**event, "root_position_intervals": None}), "N")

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
            output, report = root / "models", root / "report.md"
            stats.build(root, output, report)
            first = {p.name: p.read_bytes() for p in output.glob("*.ts")}, report.read_bytes()
            stats.build(root, output, report)
            self.assertEqual(first, ({p.name: p.read_bytes() for p in output.glob("*.ts")}, report.read_bytes()))
            self.assertIn(b'"waltz:minor"', first[0]["chordStats.jazz.ts"])
            self.assertNotIn(b'"waltz:minor"', first[0]["chordStats.world.ts"])
            self.assertIn(b'"waltz": false', first[0]["chordStats.coverage.ts"])
            self.assertTrue(all(len(data) < stats.REQUIRED_BYTES for data in first[0].values()))
            self.assertLess(sum(map(len, first[0].values())), stats.TOTAL_BYTES)


if __name__ == "__main__":
    unittest.main()
