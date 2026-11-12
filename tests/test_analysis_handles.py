"""Resource-gate controls, including a real native handle lifetime."""
import ctypes
import sys
import unittest

from windows_handles import ProcessHandles, sustained_handles_stable


class HandleGateTests(unittest.TestCase):
    def test_requires_fifty_cycles_and_twenty_unchanged_observations(self):
        self.assertFalse(sustained_handles_stable([100] * 49))
        self.assertTrue(sustained_handles_stable([100] * 50))
        self.assertFalse(sustained_handles_stable(list(range(100, 150))))
        self.assertTrue(sustained_handles_stable([100] * 30 + [102] * 20))
        self.assertFalse(sustained_handles_stable([100] * 49 + [101]))

    @unittest.skipUnless(sys.platform == 'win32', 'Windows handle table')
    def test_names_and_types_distinguish_an_event_from_a_file(self):
        # The test owns these handles and closes every one, including on failure.
        import os
        import tempfile
        from pathlib import Path
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.CreateEventW.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_wchar_p]
        kernel.CreateEventW.restype = ctypes.c_void_p
        kernel.CloseHandle.argtypes = [ctypes.c_void_p]
        event = kernel.CreateEventW(None, False, False, 'Local\\AFM-handle-gate-control')
        self.assertTrue(event)
        try:
            with tempfile.TemporaryFile(dir=Path(__file__).resolve().parents[1]/'.runtime') as file:
                file.write(b'owned handle control'); file.flush()
                with ProcessHandles(os.getpid()) as handles:
                    rows = handles.snapshot()['handles']
                    matching = [row for row in rows if row['handle'] == event]
                    self.assertEqual(matching[0]['type'], 'Event')
                    self.assertIn('AFM-handle-gate-control', matching[0]['name'])
                    self.assertTrue(any(row['type'] == 'File' and row.get('fileType') == 1 for row in rows))
        finally:
            kernel.CloseHandle(event)


if __name__ == '__main__':
    unittest.main()
