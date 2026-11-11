import asyncio
import unittest
from unittest.mock import patch
import mcp_server as server
from pydantic import ValidationError
from midi_models import MidiSource, MidiTarget, MidiMappingInput, MidiMappingPatch


class MidiToolTests(unittest.TestCase):
    def test_requested_catalog_and_no_test_injection(self):
        tools = {t.name: t for t in asyncio.run(server.mcp.list_tools())}
        for name in ('list', 'create', 'update', 'delete', 'learn', 'set_enabled'):
            tool = tools['midi_map.'+name]
            self.assertEqual(bool(getattr(tool.annotations, 'readOnlyHint', False)), name == 'list')
            self.assertEqual(tool.inputSchema['type'], 'object')
        self.assertFalse(any(name.startswith('test.midi.') for name in tools))

    def test_high_resolution_and_target_identity_validation(self):
        for payload in ({'type': 'cc14', 'number': 32}, {'type': 'cc', 'number': 128},
                        {'channel': 0}, {'type': 'nrpn', 'number': 16384}, {'type': 'pitch', 'encoding': 'offset_64'}):
            with self.assertRaises(ValidationError): MidiSource(**payload)
        for payload in ({'method': 'focus.send', 'params': {'index': 2}},
                        {'method': 'plugin.parameter_set', 'params': {'instanceId': 'p'}},
                        {'method': 'track.gain', 'params': {}}, {'method': 'transport.seek', 'params': {}}):
            with self.assertRaises(ValidationError): MidiTarget(**payload)
        self.assertEqual(MidiSource(type='nrpn', number=16382).number, 16382)
        MidiTarget(method='focus.macro', params={'index': 0})
        MidiTarget(method='bank.gain', params={'index': 7})
        with self.assertRaises(ValidationError): MidiTarget(method='bank.gain', params={'index': 8})

    def test_native_schema_uses_aliases_and_preserves_update_scope(self):
        mapping = MidiMappingInput(source={'number': 7}, target={'method': 'plugin.parameter_set',
            'params': {'instanceId': 'p', 'parameterId': 'gain'}}, timeoutMs=700)
        with patch.object(server, '_mutate', return_value={'ok': True}) as mutate:
            server.create_midi_map(mapping)
            method, payload = mutate.call_args.args
            self.assertEqual(method, 'midi_map.create')
            self.assertEqual(payload['target']['params'], {'instanceId': 'p', 'parameterId': 'gain'})
            self.assertEqual(payload['timeoutMs'], 700)
            self.assertEqual(payload['takeover'], 'pickup')
            server.update_midi_map('map', MidiMappingPatch(forward=True))
            self.assertEqual(mutate.call_args.args, ('midi_map.update', {'id': 'map', 'forward': True}))

    def test_learning_requires_target_and_can_cancel(self):
        with self.assertRaises(ValueError): server.learn_midi_map()
        with patch.object(server, '_send', return_value={'ok': True, 'result': True}) as send:
            server.learn_midi_map(cancel=True)
            self.assertEqual(send.call_args.args, ('midi_map.learn', {'cancel': True}))


if __name__ == '__main__':
    unittest.main()
