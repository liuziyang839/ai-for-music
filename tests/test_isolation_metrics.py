"""File replacement races must not fabricate zero recorded frames."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch

import test_isolation_phase1 as isolation
from test_v3 import Bridge


class RecordingMetricsTests(unittest.TestCase):
    def test_transient_file_errors_do_not_become_zero_frames(self):
        with tempfile.TemporaryDirectory() as directory:
            host = Bridge(None, Path(directory))
            for error in (PermissionError('replacement in progress'),
                          FileNotFoundError('replacement in progress'),
                          json.JSONDecodeError('incomplete read', '', 0)):
                with self.subTest(error=type(error).__name__), patch.object(
                        Path, 'read_text', side_effect=[error, '{"frames": 120000}']) as reader:
                    snapshot = isolation.recording_metrics(host)
                    self.assertGreater(snapshot.get('frames', 0), 48000 + 48000)
                    self.assertEqual(reader.call_count, 2)

    def test_readable_stalled_counter_is_returned_without_waiting(self):
        host = Mock()
        host.metrics.side_effect = [{'frames': 48000}, {'frames': 240000}]
        snapshot = isolation.recording_metrics(host)
        self.assertEqual(snapshot['frames'], 48000)
        host.metrics.assert_called_once()
        with self.assertRaises(AssertionError):
            assert snapshot['frames'] > 48000 + 48000

    def test_permanent_read_failure_is_bounded(self):
        host = Mock()
        host.metrics.return_value = {}
        with self.assertRaisesRegex(AssertionError, 'Recording metrics unavailable'):
            isolation.recording_metrics(host, timeout=.1)


if __name__ == '__main__':
    unittest.main()
