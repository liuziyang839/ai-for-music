import asyncio
import unittest
from unittest.mock import patch
import mcp_server as server


class PitchToolTests(unittest.TestCase):
    def test_catalog_and_annotations(self):
        tools = {tool.name: tool for tool in asyncio.run(server.mcp.list_tools())}
        names = {"pitch." + name for name in ["analyze", "get", "edit", "quantize", "split", "merge", "reset", "bounce", "render", "cancel"]}
        self.assertTrue(names <= tools.keys())
        self.assertTrue(tools["pitch.get"].annotations.readOnlyHint)
        self.assertFalse(tools["pitch.edit"].annotations and tools["pitch.edit"].annotations.readOnlyHint)
        self.assertEqual(tools["pitch.edit"].inputSchema["properties"]["transpose_cents"]["anyOf"][0]["maximum"], 2400)

    def test_complete_payloads(self):
        with patch.object(server, "_mutate", return_value={"jobId": "j"}) as mutate:
            server.analyze_vocal_pitch("c")
            mutate.assert_called_with("pitch.analyze", {"clipId": "c"})
            server.edit_vocal_pitch("c", ["b"], 200., .5, .25, 1.2, False, .1, .9)
            mutate.assert_called_with("pitch.edit", {"clipId": "c", "blobIds": ["b"], "transposeCents": 200.,
                "driftStrength": .5, "vibratoScale": .25, "formantSemitones": 1.2, "preserveFormants": False,
                "targetFirstSeconds": .1, "targetEndSeconds": .9})
            server.quantize_vocal_pitch("c", .5)
            mutate.assert_called_with("pitch.quantize", {"clipId": "c", "strength": .5})
            server.split_vocal_note("c", "b", .5)
            mutate.assert_called_with("pitch.split", {"clipId": "c", "blobId": "b", "sourceSeconds": .5})
            server.merge_vocal_notes("c", ["a", "b"])
            mutate.assert_called_with("pitch.merge", {"clipId": "c", "blobIds": ["a", "b"]})
            server.reset_vocal_pitch("c", ["b"])
            mutate.assert_called_with("pitch.reset", {"clipId": "c", "blobIds": ["b"]})
            server.bounce_vocal_pitch("c")
            mutate.assert_called_with("pitch.bounce", {"clipId": "c"})
            server.render_vocal_pitch("c")
            mutate.assert_called_with("pitch.render", {"clipId": "c"})
        with patch.object(server, "_read", return_value={}) as read:
            server.get_vocal_pitch("c")
            read.assert_called_with("pitch.get", {"clipId": "c"})
            server.cancel_vocal_pitch("j")
            read.assert_called_with("pitch.cancel", {"jobId": "j"})

    def test_empty_edit_rejected(self):
        with patch.object(server, "_mutate") as mutate:
            with self.assertRaises(ValueError): server.edit_vocal_pitch("c", ["b"])
            mutate.assert_not_called()
