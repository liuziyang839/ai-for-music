"""ILS (TOMI paper eqs. 1-4) on synthetic audio. Run from ai/: python -m unittest test_structure_metrics -v"""
from __future__ import annotations

from pathlib import Path
import site
import unittest

site.addsitedir(str(Path(__file__).resolve().parents[1] / ".tools" / "python"))
import numpy as np  # noqa: E402

try:
    from . import structure_metrics as metrics
except ImportError:
    import structure_metrics as metrics  # type: ignore

RATE, BAR = 16000, 1.0
LABELS = ["i"] * 2 + ["v"] * 4 + ["c"] * 4 + ["v"] * 4 + ["c"] * 4 + ["o"] * 2
BARS = [(i * BAR, (i + 1) * BAR) for i in range(len(LABELS))]


def section(seed: int, bars: int) -> np.ndarray:
    rng = np.random.default_rng(seed)
    return np.concatenate([rng.standard_normal(int(RATE * BAR)) * 0.1 for _ in range(bars)])


class IlsTests(unittest.TestCase):
    def test_exact_formula(self):
        similarity = np.array([[1.0, 0.9, 0.1, 0.2], [0.9, 1.0, 0.3, 0.0], [0.1, 0.3, 1.0, 0.8], [0.2, 0.0, 0.8, 1.0]])
        result = metrics.ils(similarity, ["a", "a", "b", "b"])
        same = np.array([0.9, 0.9, 0.8, 0.8])
        diff = np.array([0.1, 0.2, 0.3, 0.0, 0.1, 0.3, 0.2, 0.0])
        pooled = np.sqrt((3 * same.var(ddof=1) + 7 * diff.var(ddof=1)) / 10)
        self.assertAlmostEqual(result["ils"], (same.mean() - diff.mean()) / pooled, places=9)
        self.assertEqual((result["n_same"], result["n_diff"]), (4, 8))

    def test_repeated_sections_score_higher_than_noise(self):
        verse, chorus = section(1, 4), section(2, 4)
        structured = np.concatenate([section(3, 2), verse, chorus, verse, chorus, section(4, 2)])
        noise = np.random.default_rng(9).standard_normal(structured.size) * 0.1
        good = metrics.structure_consistency(structured, RATE, BARS, LABELS, include_matrix=False)
        bad = metrics.structure_consistency(noise, RATE, BARS, LABELS, include_matrix=False)
        self.assertGreater(good["ils_ms"]["ils"], bad["ils_ms"]["ils"] + 0.3)
        self.assertGreater(good["ils_wf"]["ils"], bad["ils_wf"]["ils"] + 0.3)

    def test_unlabelled_bars_are_ignored(self):
        labels = [None] + LABELS[1:]
        audio = np.concatenate([section(5, len(LABELS))])
        result = metrics.structure_consistency(audio, RATE, BARS, labels)
        self.assertEqual(len(result["matrix_mel"]), len(LABELS))

    def test_needs_repeats(self):
        with self.assertRaises(ValueError):
            metrics.ils(np.eye(3), ["a", "b", "c"])


if __name__ == "__main__":
    unittest.main()
