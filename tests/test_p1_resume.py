"""Do not turn a stale or failed P1 result into a carried-forward pass."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import run_p1_regressions as runner


class ResumeTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.report = Path(self.directory.name)/'prior.json'
        self.data = dict(executableSha256='same', cases={
            'first': dict(passed=True, status='passed', exitCode=0),
            'real': dict(passed=None, status='pending', exitCode=0, reason='ARA2 unavailable'),
            'failed': dict(passed=False, status='failed', exitCode=1)})
        self.suites = patch.object(runner, 'SUITES', [(name, [], None) for name in self.data['cases']])
        self.suites.start()
        self.addCleanup(self.suites.stop)

    def resume(self, start='failed', digest='same'):
        self.report.write_text(json.dumps(self.data), encoding='utf8')
        return runner.resume_prefix(self.report, start, digest)

    def test_reuses_only_accepted_prefix(self):
        result = self.resume()
        self.assertEqual(list(result), ['first', 'real'])
        self.assertTrue(result['first']['passed'])
        self.assertIsNone(result['real']['passed'])
        self.assertIn('carriedFrom', result['first'])

    def test_rejects_different_build(self):
        with self.assertRaisesRegex(ValueError, 'different executable'):
            self.resume(digest='changed')

    def test_rejects_missing_or_failed_prefix(self):
        del self.data['cases']['first']
        with self.assertRaisesRegex(ValueError, 'first'):
            self.resume()
        self.data['cases']['first'] = dict(passed=False, status='failed', exitCode=1)
        with self.assertRaisesRegex(ValueError, 'first'):
            self.resume()

    def test_rejects_invalid_pending_and_exit_code(self):
        del self.data['cases']['real']['reason']
        with self.assertRaisesRegex(ValueError, 'reason'):
            self.resume()
        self.data['cases']['real']['reason'] = 'ARA2 unavailable'
        self.data['cases']['real']['exitCode'] = 1
        with self.assertRaisesRegex(ValueError, 'real'):
            self.resume()


if __name__ == '__main__':
    unittest.main()
