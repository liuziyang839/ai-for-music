import asyncio
import unittest
from unittest.mock import patch

import mcp_server as server
from mcp.server.fastmcp.exceptions import ToolError


class MidiEditingTests(unittest.TestCase):
    def test_requested_tools_and_schema(self):
        tools = {t.name: t for t in asyncio.run(server.mcp.list_tools())}
        required = {'midi.quantize', 'midi.restore_timing', 'midi.groove_extract', 'midi.scale_quantize', 'project.key',
                    'midi.humanize', 'midi.legato', 'midi.velocity', 'midi.strum', 'clip.merge', 'clip.split', 'arp.set', 'arp.render'}
        self.assertTrue(required <= tools.keys())
        self.assertEqual(tools['quantize'].inputSchema['required'], ['clip_id', 'grid'])
        self.assertIn('note_indices', tools['midi.humanize'].inputSchema['properties'])

    def test_legacy_and_optional_quantize_payloads(self):
        with patch.object(server, '_mutate', return_value={'revision': 8, 'result': True}) as mutate:
            server.quantize('c', .25, .5)
            self.assertEqual(mutate.call_args.args, ('midi.quantize', {'clipId': 'c', 'grid': .25, 'strength': .5}))
            server.quantize('c', .25, swing=.66, ends='end', from_original=True, seed=17, note_indices=[1])
            self.assertEqual(mutate.call_args.args[1]['fromOriginal'], True)
            self.assertEqual(mutate.call_args.args[1]['noteIndices'], [1])
            self.assertEqual(mutate.call_args.args[1]['seed'], 17)

    def test_tools_dispatch_native_transactions(self):
        with patch.object(server, '_mutate', return_value={'revision': 9, 'result': {}}) as mutate:
            server.restore_midi_timing('c', [2])
            self.assertEqual(mutate.call_args.args, ('midi.restore_timing', {'clipId': 'c', 'noteIndices': [2]}))
            server.humanize_midi('c', time=12, length=8, seed=19)
            self.assertEqual(mutate.call_args.args[1]['seed'], 19)
            server.split_midi_clip('c', start_beat=1, end_beat=2)
            self.assertEqual(mutate.call_args.args, ('clip.split', {'clipId': 'c', 'startBeat': 1, 'endBeat': 2}))
            server.set_arpeggiator('t', enabled=True, mode='up_down', rate_type='triplet')
            self.assertEqual(mutate.call_args.args, ('arp.set', {'trackId': 't', 'enabled': True, 'mode': 'up_down', 'rateType': 'triplet'}))
            server.render_arpeggiator('t', ['c'])
            self.assertEqual(mutate.call_args.args, ('arp.render', {'trackId': 't', 'clipIds': ['c']}))

    def test_query_does_not_mutate(self):
        with patch.object(server, '_read', return_value={}) as read, patch.object(server, '_mutate') as mutate:
            server.project_key(clip_id='c')
            self.assertEqual(read.call_args.args, ('project.key', {'clipId': 'c'}))
            server.set_arpeggiator('t')
            self.assertEqual(read.call_args.args, ('arp.set', {'trackId': 't'}))
            mutate.assert_not_called()

    def test_invalid_schema_values_stop_before_host(self):
        invalid = [('midi.quantize', {'clip_id': 'c', 'grid': .25, 'swing': .9}),
                   ('midi.humanize', {'clip_id': 'c', 'seed': 1.5}),
                   ('arp.set', {'track_id': 't', 'octaves': 5}),
                   ('midi.velocity', {'clip_id': 'c', 'factor': -1})]
        with patch.object(server, '_mutate') as mutate:
            for name, params in invalid:
                with self.assertRaises(ToolError):
                    asyncio.run(server.mcp.call_tool(name, params))
            mutate.assert_not_called()


if __name__ == '__main__':
    unittest.main()
