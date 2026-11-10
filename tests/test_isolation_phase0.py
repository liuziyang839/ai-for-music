"""Validate measured phase 0 artifacts, not a mock of the transport."""
import hashlib
import itertools
import json
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / '.runtime/isolation-phase0.json'

class IsolationMeasurements(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data = json.loads(DATA.read_text(encoding='utf-8'))

    def test_complete_matrix_and_uncensored_sample_counts(self):
        rows = self.data['matrix']
        expected = set(itertools.product([64, 128, 256, 512], [1, 16, 64],
                       ['per_instance', 'grouped', 'chain8'], [0, 5, 20], [0, 1], [False, True]))
        actual = set()
        self.assertEqual(len(rows), 432)
        for row in rows:
            self.assertNotIn('error', row)
            c = row['config']
            actual.add(tuple(c[k] for k in ('frames', 'instances', 'organization', 'spin_us', 'load', 'stress')))
            self.assertGreaterEqual(c['audio_seconds'], 30)
            blocks = (int(c['audio_seconds'] * 48000) + c['frames'] - 1) // c['frames']
            endpoints = (c['instances'] + 7) // 8 if c['organization'] == 'chain8' else c['instances']
            self.assertEqual(row['blocks'], blocks)
            self.assertEqual(row['roundtrip']['count'], blocks * endpoints)
            self.assertEqual(row['graph']['count'], blocks)
            self.assertEqual(row['watchdog_failures'], 0)
            self.assertEqual(set(row['parent_mmcss_errors']), {0})
            self.assertEqual(set(row['child_mmcss_errors']), {0})
            self.assertEqual(len(row['each_child_cpu_one_core_percent']), row['processes'])
            self.assertEqual(row['burners_still_running_at_end'], 4 if c['stress'] else 0)
            for kind in ('roundtrip', 'graph'):
                v = row[kind]
                self.assertEqual(sum(n for _, n in v['histogram_floor_us']), v['count'])
                self.assertLessEqual(v['median_us'], v['p99_us'])
                self.assertLessEqual(v['p99_us'], v['p999_us'])
                self.assertLessEqual(v['p999_us'], v['max_us'])
                self.assertLessEqual(v['over50'], v['over20'])
        self.assertEqual(actual, expected)

    def test_build_identity(self):
        exe = ROOT / 'build/AFMIsolationProbe_artefacts/Release/AFMIsolationProbe.exe'
        self.assertEqual(hashlib.sha256(exe.read_bytes()).hexdigest(), self.data['exe_sha256'])

    def test_fault_quarantine_and_next_block_exit(self):
        rows = self.data['faults']
        self.assertEqual(len(rows), 24)
        self.assertEqual({(r['frames'], r['policy'], r['fault']) for r in rows},
                         set(itertools.product([64, 128, 256, 512], ['spin5_timer', 'bounded_spin'], [1, 2, 3])))
        for row in rows:
            self.assertTrue(row['quarantined'])
            self.assertTrue(row['exited_next_block'])
            self.assertEqual(row['mmcss_error'], 0)
            self.assertFalse(row['calls'][-1]['ok'])
            self.assertLess(row['onset_to_detection_us'], 2 * row['budget_us'] + 2000)

    def test_real_plugins_control_and_audio(self):
        self.assertEqual(len(self.data['plugins']), 2)
        for row in self.data['plugins']:
            self.assertNotIn('error', row)
            self.assertGreater(row['state_bytes'], 100)
            self.assertEqual(row['state_bytes'], row['state_restore_bytes'])
            self.assertAlmostEqual(row['parent_readback'], .37, places=5)
            self.assertAlmostEqual(row['child_readback'], .61, places=5)
            self.assertGreater(row['child_change']['callback_count'], row['parent_write']['callback_count'])
            self.assertAlmostEqual(row['restored_parameter'], row['original_parameter'], places=6)
            self.assertGreater(len(row['metadata']['parameters']), 10)
            self.assertGreater(len(row['metadata']['buses']), 0)
            self.assertFalse(row['watchdog'])
            self.assertEqual(row['parent_mmcss_error'], 0)
            self.assertEqual(row['child_mmcss_error'], 0)
            compare = row.get('deterministic_validation', row)
            self.assertEqual(compare['samples'], 384 * 256 * 2)
            self.assertEqual(compare['unequal_samples'], 0)
            self.assertEqual(compare['max_abs_difference'], 0)
            self.assertEqual(compare['direct_vs_direct_unequal_samples'], 0)
            self.assertGreater(compare['remote_rms'], .001)
            self.assertGreater(compare['output_minus_input_rms'], .001)
        serum = self.data['plugins'][1]
        self.assertGreater(serum['unequal_samples'], 0)
        self.assertGreater(serum['direct_vs_direct_unequal_samples'], 0)

    def test_owned_window_observation(self):
        observations = self.data['window_experiments']
        self.assertGreaterEqual(len(observations), 1)
        w = observations[-1]['result']
        self.assertTrue(w['opened']['owner_matches'])
        self.assertEqual(w['opened']['set_owner_error'], 0)
        self.assertTrue(w['above_owner'])
        self.assertTrue(w['owner_iconic_after_minimize'])
        self.assertFalse(w['while_owner_minimized']['visible'])
        self.assertTrue(w['after_restore']['visible'])
        self.assertTrue(w['focus']['focus_in_editor'])
        self.assertGreaterEqual(w['focus']['key_messages'], 2)
        self.assertTrue(w['editor_closed'])

if __name__ == '__main__':
    unittest.main()
