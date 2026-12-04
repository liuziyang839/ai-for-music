"""Tests for performance_align: beat level, meter/downbeat and onset lag from a synthetic 3/4 performance."""
from __future__ import annotations

import random
import unittest

import performance_align as A


def performance(lag: float = 0.05, beats_per_bar: int = 3, bars: int = 40, period: float = 0.6, seed: int = 1):
    """Tracked beats (exact) and transcribed notes: a bass note on each downbeat, 16th-note melody, onsets late by lag."""
    rng = random.Random(seed)
    beats = [i * period for i in range(beats_per_bar * bars)]
    notes = []
    for i, b in enumerate(beats):
        if i % beats_per_bar == 0:
            notes.append((b + lag + rng.uniform(-0.01, 0.01), 43, 100))
        for k in range(4):
            notes.append((b + k * period / 4 + lag + rng.uniform(-0.01, 0.01), 72 + k, 70))
    return beats, notes


class PerformanceAlignTest(unittest.TestCase):
    def test_tempo_level(self):
        self.assertEqual(A.tempo_level([i * 0.3 for i in range(20)]), "half")       # 200 BPM: eighths counted
        self.assertEqual(A.tempo_level([i * 0.6 for i in range(20)]), "detected")
        self.assertEqual(A.tempo_level([i * 1.6 for i in range(20)]), "double")

    def test_onset_lag_is_recovered(self):
        beats, notes = performance(lag=0.05)
        self.assertAlmostEqual(A.onset_offset(beats, notes), 0.05, delta=0.01)
        beats, notes = performance(lag=-0.03)
        self.assertAlmostEqual(A.onset_offset(beats, notes), -0.03, delta=0.01)

    def test_meter_needs_lag_correction(self):
        beats, notes = performance(lag=0.09)
        lag = A.onset_offset(beats, notes)
        count, phase, _ = A.meter_and_phase([b + lag for b in beats], notes)
        self.assertEqual((count, phase), (3, 0))

    def test_half_level_keeps_the_accented_parity(self):
        beats, notes = performance(lag=0.0)
        eighths = sorted(beats + [b + 0.3 for b in beats])
        self.assertEqual(A.apply_level(eighths, "half", notes)[:3], beats[:3])


if __name__ == "__main__":
    unittest.main()
