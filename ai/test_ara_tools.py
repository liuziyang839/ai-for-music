import asyncio
import unittest
from unittest.mock import patch
import mcp_server as server


class AraToolTests(unittest.TestCase):
    def test_catalog_and_schemas(self):
        tools = {tool.name: tool for tool in asyncio.run(server.mcp.list_tools())}
        self.assertTrue({"ara.plugins", "ara.get", "ara.enable", "ara.disable", "ara.editor"} <= tools.keys())
        self.assertTrue(tools["ara.plugins"].annotations.readOnlyHint)
        self.assertTrue(tools["ara.get"].annotations.readOnlyHint)
        self.assertFalse(tools["ara.enable"].annotations and tools["ara.enable"].annotations.readOnlyHint)
        self.assertEqual(tools["ara.editor"].inputSchema["properties"]["visible"]["type"], "boolean")

    def test_payloads(self):
        with patch.object(server, "_read", return_value={}) as read:
            server.list_ara_plugins()
            read.assert_called_with("ara.plugins", {})
            server.get_clip_ara("c")
            read.assert_called_with("ara.get", {"clipId": "c"})
        with patch.object(server, "_mutate", return_value={}) as mutate:
            server.enable_clip_ara("c", "p")
            mutate.assert_called_with("ara.enable", {"clipId": "c", "pluginId": "p"})
            server.disable_clip_ara("c")
            mutate.assert_called_with("ara.disable", {"clipId": "c"})
            server.show_clip_ara_editor("c", False)
            mutate.assert_called_with("ara.editor", {"clipId": "c", "visible": False})
        legacy = {"id": "p", "name": "Auto-Tune Pro", "manufacturer": "Antares", "category": "Pitch", "instrument": False,
                  "ara": True, "ara2": False, "araLowestApiGeneration": 2, "araHighestApiGeneration": 2}
        with patch.object(server, "_read", return_value=[legacy]):
            result = server.list_available_plugins()["plugins"][0]
            self.assertTrue(result["ara"])
            self.assertFalse(result["ara2"])
            self.assertEqual((result["araLowestApiGeneration"], result["araHighestApiGeneration"]), (2, 2))
