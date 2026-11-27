import asyncio
import unittest
from unittest.mock import patch
import mcp_server as server


class StemToolTests(unittest.TestCase):
    def test_catalog_and_constraints(self):
        tools = {t.name: t for t in asyncio.run(server.mcp.list_tools())}
        self.assertTrue({'stems.separate', 'stems.status', 'stems.cancel',
                         'stems.models_status', 'stems.model_download'} <= tools.keys())
        schema = tools['stems.separate'].inputSchema['properties']
        self.assertEqual(schema['mode']['anyOf'][0]['enum'], ['four', 'vocals', 'instrumental'])
        self.assertEqual(schema['tier']['anyOf'][0]['enum'], ['fast', 'quality', 'vocals'])
        self.assertEqual(schema['quality']['enum'], ['fast', 'high'])
        self.assertEqual(schema['quality']['default'], 'fast')
        self.assertEqual(schema['lossless']['default'], True)
        self.assertFalse(tools['stems.separate'].annotations and tools['stems.separate'].annotations.readOnlyHint)
        self.assertTrue(tools['stems.status'].annotations.readOnlyHint)
        self.assertTrue(tools['stems.models_status'].annotations.readOnlyHint)
        self.assertFalse(tools['stems.model_download'].annotations
                         and tools['stems.model_download'].annotations.readOnlyHint)

    def test_start_is_revisioned_and_options_are_preserved(self):
        with patch.object(server, '_mutate', return_value={'jobId': 'j'}) as mutate:
            self.assertEqual(server.separate_audio_stems('c'), {'jobId': 'j'})
            mutate.assert_called_with('stems.separate', {'clipId': 'c', 'mode': 'four', 'quality': 'fast', 'lossless': True})
            server.separate_audio_stems('c', 'vocals', 'high', False)
            mutate.assert_called_with('stems.separate', {'clipId': 'c', 'mode': 'vocals', 'quality': 'high', 'lossless': False})
            server.separate_audio_stems('c', tier='vocals')
            mutate.assert_called_with('stems.separate', {'clipId': 'c', 'tier': 'vocals',
                                                        'quality': 'fast', 'lossless': True})

    def test_model_commands_do_not_use_edit_revisions(self):
        with patch.object(server, '_read', return_value={}) as read:
            server.get_stem_models()
            read.assert_called_once_with('stems.models_status', {})
            server.download_stem_model('kim-mel-roformer')
            read.assert_called_with('stems.model_download', {'id': 'kim-mel-roformer'})

    def test_poll_and_cancel_target_only_one_job(self):
        with patch.object(server, '_read', return_value={}) as read:
            server.get_stem_separation('j')
            read.assert_called_with('stems.status', {'jobId': 'j'})
            server.cancel_stem_separation('j')
            read.assert_called_with('stems.cancel', {'jobId': 'j'})

    def test_native_boolean_cancel_satisfies_mcp_output_schema(self):
        with patch.object(server, '_read', return_value=True):
            result = asyncio.run(server.mcp.call_tool('stems.cancel', {'job_id': 'j'}))[1]
            self.assertEqual(result, {'job_id': 'j', 'cancelled': True})
