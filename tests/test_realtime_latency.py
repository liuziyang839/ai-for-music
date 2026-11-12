"""Exact boundaries and completeness of the internal realtime gate."""
import unittest
from unittest.mock import patch
from realtime_latency import compare, observations, absolute_gate


class RealtimeLatencyTest(unittest.TestCase):
    def test_absolute_gain_boundaries(self):
        absolute_gate([11]*20, 48000, 480)
        with self.assertRaises(AssertionError):
            absolute_gate([11.000001]*20, 48000, 480)
        absolute_gate([1]*18+[20]*2, 48000, 480)
        with self.assertRaises(AssertionError):
            absolute_gate([1]*18+[20.000001]*2, 48000, 480)
        result = absolute_gate([1]*20, 96000, 128)
        self.assertAlmostEqual(result['medianLimitMs'], 128/96+1)
        self.assertAlmostEqual(result['p95LimitMs'], 256/96)

    def test_output_failure_retains_independent_internal_measurement(self):
        from test_realtime_comparison import paired_fader_case, failure_diagnostics
        internal = {'internalLatencyMs': [1, 2, 3], 'internalCapture': {'updates': []}}
        with patch('test_realtime_comparison.realtime_case', side_effect=AssertionError(
                'Output exceeded 40 ms', {'followDelayMs': 50, 'workspace': 'output-host'})), \
                patch('test_fader_internal.collect_case', return_value=internal) as collect:
            with self.assertRaises(AssertionError) as caught:
                paired_fader_case('same-executable')
        collect.assert_called_once_with('same-executable', 'fader')
        detail = failure_diagnostics(caught.exception)[1]
        self.assertEqual(detail['followDelayMs'], 50)
        self.assertEqual(detail['internalLatencyMs'], [1, 2, 3])
        self.assertIn('Output exceeded 40 ms', detail['outputGateError'])

    def test_delayed_metrics_publication_keeps_callback_time(self):
        from test_fader_live import callback_clock_anchor
        data = dict(audioClockFrequency=1000, audioClockTicks=80000, audioClockFrame=480)
        anchor_time, anchor_frame = callback_clock_anchor(data, 3)
        # A file delivered 120 ms late must still refer to callback time 83.0.
        self.assertEqual((anchor_time, anchor_frame), (83, 480))
        input_time = 83.130
        application_frame = 480 + round((83.145 - 83) * 48000)
        request_frame = anchor_frame + round((input_time - anchor_time) * 48000)
        self.assertAlmostEqual((application_frame-request_frame)/48, 15)
        old_request_frame = anchor_frame + round((input_time - 83.120) * 48000)
        self.assertGreater((application_frame-old_request_frame)/48, 40)

    def test_unchanged_thresholds(self):
        compare([2] * 19 + [4], [1] * 20)
        with self.assertRaises(AssertionError):
            compare([2.000001] * 20, [1] * 20)
        compare([1] * 18 + [3] * 2, [1] * 20)
        with self.assertRaises(AssertionError):
            compare([1] * 18 + [3.000001] * 2, [1] * 20)

    def capture(self):
        return dict(clock='juce::Time::getHighResolutionTicks', ticksPerSecond=1000000, dropped=0,
                    updates=[dict(sequence=1, source='midi', status='applied', value=-12,
                                  ingressTicks=1000, appliedTicks=2000, latencyMs=1,
                                  deviceBlockFrame=480, sampleOffset=0, renderSamples=128)])

    def test_exact_observation(self):
        self.assertEqual(observations(self.capture(), 'midi', [-12]), [1])

    def test_reject_incomplete_or_superseded(self):
        for status in ('pending', 'publishing', 'applying', 'superseded'):
            capture = self.capture()
            capture['updates'][0]['status'] = status
            with self.assertRaises(AssertionError):
                observations(capture, 'midi', [-12])
        for mutation in ('drop', 'missing', 'duplicate', 'wrong_value', 'wrong_clock', 'negative'):
            capture = self.capture()
            if mutation == 'drop': capture['dropped'] = 1
            if mutation == 'missing': capture['updates'] = []
            if mutation == 'duplicate': capture['updates'] *= 2
            if mutation == 'wrong_value': capture['updates'][0]['value'] = -10
            if mutation == 'wrong_clock': capture['clock'] = 'python'
            if mutation == 'negative': capture['updates'][0]['appliedTicks'] = 999
            with self.assertRaises(AssertionError):
                observations(capture, 'midi', [-12])


if __name__ == '__main__':
    unittest.main()
