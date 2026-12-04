"""Music-JEPA transcription tests. Run from ai/: python -m unittest test_musicjepa -v
The live test needs scripts/setup-musicjepa.ps1 and the CC0 Goldberg Aria in .runtime/musicjepa/audio."""
from __future__ import annotations

from pathlib import Path
import site
import tempfile
import unittest

site.addsitedir(str(Path(__file__).resolve().parents[1] / ".tools" / "python"))

try:
    from . import musicjepa
except ImportError:
    import musicjepa  # type: ignore

ARIA = musicjepa.ROOT / ".runtime/musicjepa/audio/Goldberg_Aria_Ishizaka_CC0.flac"


class StatusTests(unittest.TestCase):
    def test_status_shape(self):
        info = musicjepa.status()
        self.assertIn("available", info)
        self.assertTrue(info["setup"].endswith("setup-musicjepa.ps1"))

    def test_missing_environment_is_reported(self):
        import os
        old = os.environ.get("AFM_MUSICJEPA_PYTHON")
        os.environ["AFM_MUSICJEPA_PYTHON"] = str(Path(tempfile.gettempdir()) / "no-such-python.exe")
        try:
            self.assertFalse(musicjepa.status()["available"])
            with self.assertRaises(RuntimeError):
                musicjepa.transcribe("x.wav", "x.mid", 120)
        finally:
            if old is None:
                os.environ.pop("AFM_MUSICJEPA_PYTHON")
            else:
                os.environ["AFM_MUSICJEPA_PYTHON"] = old


@unittest.skipUnless(musicjepa.status()["available"] and ARIA.exists(), "Music-JEPA environment or test audio missing")
class LiveTests(unittest.TestCase):
    def test_aria_opening(self):
        import mido
        import soundfile as sf
        info = sf.info(str(ARIA))
        audio, rate = sf.read(str(ARIA), frames=12 * info.samplerate, dtype="float32", always_2d=True)
        with tempfile.TemporaryDirectory(dir=musicjepa.ROOT / ".runtime") as folder:  # keep scratch files off C:
            clip = Path(folder) / "aria-12s.wav"
            sf.write(str(clip), audio[: 12 * rate], rate)
            midi = Path(folder) / "aria.mid"
            reply = musicjepa.transcribe(str(clip), str(midi), 120)
            self.assertGreater(reply["notes"], 15, reply)
            notes, on, tick = [], {}, 0
            for message in mido.MidiFile(str(midi)).tracks[0]:
                tick += message.time
                if message.type == "note_on" and message.velocity:
                    on[message.note] = tick
                    notes.append((tick, message.note, message.velocity))
            g_major = {7, 9, 11, 0, 2, 4, 6}
            self.assertGreaterEqual(sum(p % 12 in g_major for _, p, _ in notes) / len(notes), 0.85)
            self.assertEqual(min(notes)[1] % 12, 7)  # the Aria opens on G
            self.assertGreater(len({v for _, _, v in notes}), 5)  # velocities vary


if __name__ == "__main__":
    unittest.main()
