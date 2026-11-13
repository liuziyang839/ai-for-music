"""Internal MIDI ports are allowed; any physical port must fail isolation."""
import unittest

from test_v3 import assert_hardware_midi_isolated


def isolated_devices():
    return dict(hardwareMidiAllowed=False, hardwareMidiInputs=0, hardwareMidiOutputs=0,
        virtualMidiInputs=2, virtualMidiOutputs=1,
        midiInputs=[dict(id='all_midi_in', kind='virtual', enabled=True),
                    dict(id='MIDI Input', kind='hosted', enabled=True)],
        midiOutputs=[dict(id='MIDI Output', kind='hosted', enabled=True)])


class MidiDeviceGuardTests(unittest.TestCase):
    def test_internal_ports_are_counted_separately(self):
        assert_hardware_midi_isolated(isolated_devices())

    def test_one_open_physical_port_fails_for_each_direction(self):
        for direction in ('Inputs', 'Outputs'):
            devices = isolated_devices()
            devices['hardwareMidi' + direction] = 1
            devices['midi' + direction].append(
                dict(id='physical:usb-midi', kind='physical', enabled=True, opened=True))
            with self.subTest(direction=direction), self.assertRaises(AssertionError):
                assert_hardware_midi_isolated(devices)

    def test_disabled_physical_device_also_fails(self):
        for direction in ('Inputs', 'Outputs'):
            devices = isolated_devices()
            devices['hardwareMidi' + direction] = 1
            devices['midi' + direction].append(
                dict(id='physical:usb-midi', kind='physical', enabled=False))
            with self.subTest(direction=direction), self.assertRaises(AssertionError):
                assert_hardware_midi_isolated(devices)

    def test_physical_port_with_an_internal_name_still_fails(self):
        for direction, name in (('Inputs', 'all_midi_in'), ('Outputs', 'MIDI Output')):
            devices = isolated_devices()
            devices['hardwareMidi' + direction] = 1
            devices['midi' + direction].append(dict(id=name, kind='physical', enabled=True))
            with self.subTest(direction=direction), self.assertRaises(AssertionError):
                assert_hardware_midi_isolated(devices)

    def test_hardware_policy_must_be_disabled(self):
        devices = isolated_devices()
        devices['hardwareMidiAllowed'] = True
        with self.assertRaises(AssertionError):
            assert_hardware_midi_isolated(devices)

    def test_missing_counters_are_not_treated_as_zero(self):
        for key in ('hardwareMidiInputs', 'hardwareMidiOutputs'):
            devices = isolated_devices()
            del devices[key]
            with self.subTest(key=key), self.assertRaises(KeyError):
                assert_hardware_midi_isolated(devices)

    def test_missing_policy_is_not_treated_as_disabled(self):
        devices = isolated_devices()
        del devices['hardwareMidiAllowed']
        with self.assertRaises(AssertionError):
            assert_hardware_midi_isolated(devices)


if __name__ == '__main__':
    unittest.main()
