"""Exercise Windows file sharing during publication of measurement checkpoints."""
import importlib.util
import json
import os
from pathlib import Path
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('measure_isolation', ROOT / 'scripts/measure-isolation.py')
measurement = importlib.util.module_from_spec(spec)
spec.loader.exec_module(measurement)

class CheckpointPublication(unittest.TestCase):
    @unittest.skipUnless(os.name == 'nt', 'Windows DELETE sharing regression')
    def test_retry_while_a_reader_holds_the_previous_checkpoint(self):
        with tempfile.NamedTemporaryFile(dir=ROOT / 'build', suffix='.json', delete=False) as f:
            path = Path(f.name)
            f.write(b'{"generation":1}')
        done = threading.Event()
        errors = []
        def publish():
            try:
                measurement.write(path, {'generation': 2})
            except Exception as e:
                errors.append(e)
            finally:
                done.set()
        try:
            with path.open('rb') as reader:
                worker = threading.Thread(target=publish)
                worker.start()
                self.assertFalse(done.wait(.15), 'reader should keep the old checkpoint locked')
                self.assertEqual(json.load(reader), {'generation': 1})
            worker.join(6)
            self.assertTrue(done.is_set())
            self.assertEqual(errors, [])
            self.assertEqual(json.loads(path.read_text()), {'generation': 2})
        finally:
            path.unlink(missing_ok=True)
            path.with_suffix('.tmp').unlink(missing_ok=True)

if __name__ == '__main__':
    unittest.main()
