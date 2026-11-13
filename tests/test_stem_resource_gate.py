"""The approved lifecycle gate rejects short samples and sustained resource growth."""
import copy
import unittest

from stem_performance_gate import resource_lifecycle_gate


def cycles(handles):
    resources = dict(handles=218, gpuCountersAvailable=True, gpuLocalBytes=0, gpuNonlocalBytes=0)
    return [dict(cycle=i + 1, before=copy.deepcopy(resources),
        beforeDestruction=copy.deepcopy(resources), released=dict(resources, handles=value),
        execution=dict(provider='CPUExecutionProvider', fallbackReason='E_OUTOFMEMORY 0x8007000E'))
        for i, value in enumerate(handles)]


class ResourceGateTest(unittest.TestCase):
    def test_short_sample_is_insufficient(self):
        with self.assertRaisesRegex(AssertionError, '50 consecutive'):
            resource_lifecycle_gate(cycles([218, 217, 218]))

    def test_last_twenty_can_fluctuate_without_growth(self):
        result = resource_lifecycle_gate(cycles([218, 217] * 25))
        self.assertTrue(result['noSustainedHandleGrowth'])
        self.assertFalse(result['last20Constant'])

    def test_sustained_growth_fails(self):
        with self.assertRaisesRegex(AssertionError, 'Sustained handle growth'):
            resource_lifecycle_gate(cycles(range(218, 268)))

    def test_last_twenty_constant_is_also_accepted(self):
        result = resource_lifecycle_gate(cycles([218] * 30 + [219] * 20))
        self.assertTrue(result['last20Constant'])

    def test_gpu_must_return_to_initial_at_both_points(self):
        for point in ['beforeDestruction', 'released']:
            for key in ['gpuLocalBytes', 'gpuNonlocalBytes']:
                data = cycles([218] * 50)
                data[35][point][key] = 4096
                with self.subTest(point=point, key=key), self.assertRaises(AssertionError):
                    resource_lifecycle_gate(data)

    def test_cycles_must_be_consecutive(self):
        data = cycles([218] * 50)
        data[40]['cycle'] = 40
        with self.assertRaisesRegex(AssertionError, 'Nonconsecutive'):
            resource_lifecycle_gate(data)


if __name__ == '__main__':
    unittest.main()
