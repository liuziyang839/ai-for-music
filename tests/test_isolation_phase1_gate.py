"""Gate decision must reject short, missing, bypassed, or late evidence."""
import copy
import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('gate', ROOT / 'scripts/measure-isolation-gate.py')
gate = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gate)

def complete_rows():
    rows = []
    for tracks, depth in [(35, 3), (100, 1)]:
        for frames in [256, 512]:
            for remote in [False, True]:
                callbacks = 600 * 48000 // frames
                rows.append(dict(config=dict(tracks=tracks, depth=depth, frames=frames, remote=remote, seconds=600),
                    callbacks=callbacks, mmcssError=0, calls=callbacks*tracks*depth, silentBlocks=0,
                    missingInputCalls=0, missingAcOutputBlocks=0, droppedPeriods=0, totalFallbacks=0, processExits=0, children=tracks*depth if remote else 0,
                    p999Us=1000, periodUs=frames*1e6/48000, overruns=0))
    return rows

class GateDecision(unittest.TestCase):
    def test_complete_evidence(self):
        self.assertTrue(gate.evaluate(complete_rows())['passed'])
    def test_missing_configuration(self):
        self.assertFalse(gate.evaluate(complete_rows()[:-1])['passed'])
    def test_each_invalid_condition(self):
        for key, value in [('mmcssError',565), ('calls',0), ('silentBlocks',1),
                           ('missingInputCalls',1), ('missingAcOutputBlocks',1), ('droppedPeriods',1), ('totalFallbacks',1), ('processExits',1), ('children',0),
                           ('p999Us',3000), ('overruns',1)]:
            with self.subTest(key=key):
                rows=complete_rows(); rows[1][key]=value
                self.assertFalse(gate.evaluate(rows)['passed'])
    def test_short_measurement(self):
        rows=complete_rows(); rows[1]['config']['seconds']=5
        self.assertFalse(gate.evaluate(rows)['passed'])
    def test_equal_nonzero_overruns_allowed(self):
        rows=complete_rows(); rows[0]['overruns']=rows[1]['overruns']=2
        self.assertTrue(gate.evaluate(rows)['passed'])
    def test_latency_boundary_inclusive(self):
        rows=complete_rows(); rows[1]['p999Us']=rows[1]['periodUs']*.5
        self.assertTrue(gate.evaluate(rows)['passed'])

if __name__ == '__main__':
    unittest.main()
