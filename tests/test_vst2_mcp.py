"""MCP VST2 contract checks without creating audio devices or host processes."""
import asyncio
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'ai'))
import mcp_server as server


class Vst2Tools(unittest.TestCase):
    def call(self, name, **params):
        return asyncio.run(server.mcp.call_tool(name, params))[1]

    def test_dll_scans_as_single_plugin(self):
        with patch.object(server, '_mutate', return_value={'revision': 1, 'result': {'jobId': 'j'}}) as mutate:
            self.assertEqual(self.call('scan_plugins', path='C:/VST/OTT_x64.DLL')['job_id'], 'j')
            mutate.assert_called_once_with('plugins.scan', {'path': 'C:/VST/OTT_x64.DLL'})

    def test_vst2_identity_and_default_mode_are_visible(self):
        plugin = dict(id='VST-OTT-1', name='OTT', manufacturer='Xfer Records', instrument=False,
                      format='VST2', architecture=64, defaultIsolationMode='per_instance')
        with patch.object(server, '_read', return_value=[plugin]):
            row = self.call('list_available_plugins')['plugins'][0]
            self.assertEqual(row['format'], 'VST2')
            self.assertEqual(row['architecture'], 64)
            self.assertEqual(row['defaultIsolationMode'], 'per_instance')

    def test_omitting_mode_preserves_native_format_default(self):
        with patch.object(server, '_mutate', return_value={'revision': 1, 'result': {}}) as mutate:
            self.call('add_plugin', track_id='t1', plugin_id='VST-OTT-1')
            mutate.assert_called_once_with('plugin.load', {'trackId': 't1', 'pluginId': 'VST-OTT-1'})

    def test_scan_settings_tools(self):
        with patch.object(server, '_read', return_value={'paths': ['C:/VST']}):
            self.assertEqual(self.call('get_plugin_scan_paths'), {'paths': ['C:/VST']})
        with patch.object(server, '_mutate', return_value={'revision': 1, 'result': {}}) as mutate:
            self.call('set_plugin_scan_paths', paths=[])
            mutate.assert_called_once_with('plugins.settings_set', {'paths': []})

    def test_format_override_and_persistent_preference(self):
        with patch.object(server, '_read', return_value=[]) as read:
            self.call('list_available_plugins', show_all_formats=True)
            read.assert_called_once_with('plugins.list', {'showAllFormats': True})
        with patch.object(server, '_mutate', return_value={'revision': 1, 'result': {}}) as mutate:
            self.call('set_plugin_scan_paths', show_all_formats=True)
            mutate.assert_called_once_with('plugins.settings_set', {'showAllFormats': True})

    def test_native_conversion_command(self):
        with patch.object(server, '_mutate', return_value={'revision': 1, 'result': {'format': 'VST2'}}) as mutate:
            self.call('convert_plugin_to_native_vst2', instance_id='p1')
            mutate.assert_called_once_with('plugin.convert_to_vst2', {'instanceId': 'p1'})


if __name__ == '__main__':
    unittest.main()
