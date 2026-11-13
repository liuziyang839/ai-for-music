"""Deterministic audio-observation regressions; no host or hardware is opened."""
import math
import unittest

from test_fader_live import failure_diagnostics, output_follow_times
from test_production_fader_clock import ProductionClockTests


def blocks_from_gain(gain, count=5):
    blocks = []
    for start in range(0, count*480, 480):
        samples = []
        for frame in range(start, start+480):
            samples.extend((.05, .05*gain(frame)))
        blocks.append((start, 0, 0, 1, *samples))
    return blocks


class RealtimeObservationTests(unittest.TestCase):
    def test_smoothing_crossing_between_block_rms_values(self):
        # The 15 ms VCA smoother crosses this real target after a coalesced
        # input burst, but neither adjacent 10 ms RMS average is within .3 dB.
        first = 10**(-21.517241379310345/20)
        last = 10**(-22.758620689655174/20)
        target = -22.344827586206897
        blocks = blocks_from_gain(lambda frame: first+(last-first)*min(frame/720, 1))
        rms_db = [10*math.log10(sum(v*v for v in b[5::2])/sum(v*v for v in b[4::2])) for b in blocks]
        self.assertTrue(all(abs(db-target) >= .3 for db in rms_db), rms_db)
        times = output_follow_times([{'db': target, 'frameBefore': 0, 'frameAfter': 0}], blocks)
        self.assertLess(times[0], 15)

    def test_40_ms_boundary_is_inclusive(self):
        blocks = blocks_from_gain(lambda frame: .5 if frame >= 1920 else 1)
        times = output_follow_times([{'db': 20*math.log10(.5), 'frameBefore': 0, 'frameAfter': 0}], blocks)
        self.assertEqual(times, [40])

    def test_after_40_ms_is_rejected(self):
        blocks = blocks_from_gain(lambda frame: .5 if frame >= 1921 else 1)
        with self.assertRaisesRegex(AssertionError, 'within 40 ms') as failure:
            output_follow_times([{'db': 20*math.log10(.5), 'frameBefore': 0, 'frameAfter': 0}], blocks)
        measured = failure_diagnostics(failure.exception)[1]
        self.assertEqual(measured['perUpdateFollowMs'], [1921/48])
        self.assertEqual(measured['perUpdateFollowSummaryMs']['max'], 1921/48)
        self.assertEqual(measured['failures'][0]['updateIndex'], 0)

    def test_silent_reference_cannot_match(self):
        blocks = [(0, 0, 0, 1, *([0.0]*960))]
        with self.assertRaisesRegex(AssertionError, 'within 40 ms') as failure:
            output_follow_times([{'db': -6, 'frameBefore': 0, 'frameAfter': 0}], blocks)
        measured = failure_diagnostics(failure.exception)[1]
        self.assertEqual(measured['perUpdateFollowMs'], [None])
        self.assertEqual(measured['unmatchedUpdates'], 1)


if __name__ == '__main__':
    unittest.main()
