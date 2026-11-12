"""Independent counterexamples for rapid-note acceptance scoring."""
import unittest

from test_analysis import POLYPHONY_PROGRESSIONS
from polyphony_short_corpus import rapid_metrics, short_notes, short_polyphony_cases, RHYTHMS


def event(pitch, start, length=.10):
    return dict(pitch=pitch, startSeconds=start, endSeconds=start + length)


class RapidMetricsTest(unittest.TestCase):
    def test_wrong_pitch_does_not_match(self):
        row = rapid_metrics([event(60, 0)], [event(61, 0)])
        self.assertEqual((row['f1'], row['shortRecall']), (0, 0))

    def test_one_prediction_cannot_match_two_attacks(self):
        row = rapid_metrics([event(60, .10), event(60, .14)], [event(60, .12)])
        self.assertEqual((row['truePositives'], row['shortRecall']), (1, .5))

    def test_matching_recovers_assignment_greedy_order_misses(self):
        row = rapid_metrics([event(60, .10), event(60, .05)], [event(60, .075), event(60, .14)])
        self.assertEqual((row['truePositives'], row['f1']), (2, 1))

    def test_short_recall_is_not_overall_recall(self):
        row = rapid_metrics([event(60, 0), event(62, 1, .5)], [event(62, 1, .5)])
        self.assertEqual((row['recall'], row['shortRecall'], row['shortReferenceCount']), (.5, 0, 1))

    def test_out_of_tolerance_and_extra_are_counted(self):
        row = rapid_metrics([event(60, 0)], [event(60, .051), event(72, 0)])
        self.assertEqual((row['truePositives'], len(row['extra']), len(row['shortMissing'])), (0, 2, 1))

    def test_split_coverage_and_independence(self):
        tuning, holdout = (short_polyphony_cases(s) for s in ('tuning', 'holdout'))
        self.assertEqual({s['rhythm'] for s in tuning}, set(RHYTHMS))
        self.assertEqual({s['rhythm'] for s in holdout}, set(RHYTHMS))
        self.assertFalse({s['seed'] for s in tuning} & {s['seed'] for s in holdout})
        self.assertFalse({s['progression'] for s in tuning} & {s['progression'] for s in holdout})
        for spec in tuning + holdout:
            notes, end = short_notes(spec, POLYPHONY_PROGRESSIONS[spec['progression']])
            self.assertTrue(any(n['lengthBeats'] * .5 <= .15 for n in notes))
            self.assertTrue(all(n['startBeat'] + n['lengthBeats'] < end for n in notes))


if __name__ == '__main__':
    unittest.main()
