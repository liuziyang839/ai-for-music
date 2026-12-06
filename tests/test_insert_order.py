"""Insert effects land after the instrument, also once a track has an input (and so an input-monitor anchor ahead of
its instrument). Projects saved by builds that put effects ahead of the anchor are repaired when they open."""
from __future__ import annotations

import argparse
import re
from pathlib import Path

from test_v3 import ROOT, native_host


def chain(host, track):
    return [(p["name"], p["type"]) for p in next(t for t in host.read()["tracks"] if t["id"] == track)["plugins"]]


def main(exe: Path) -> None:
    with native_host(exe, inputs=True) as host:
        host.edit("project.create", {"name": "Insert order", "unsaved": "discard"})
        track = host.edit("track.add", {"kind": "instrument", "name": "Synth", "instrument": False})["trackId"]
        host.edit("plugin.builtin", {"trackId": track, "type": "4osc"})
        midi_in = next(d["id"] for d in host.read()["inputs"] if d["type"] == "midi")
        host.edit("track.input", {"trackId": track, "inputId": midi_in})
        host.edit("plugin.builtin", {"trackId": track, "type": "reverb"})
        host.edit("plugin.builtin", {"trackId": track, "type": "delay"})
        types = [kind for _, kind in chain(host, track)]
        assert types == ["instrument", "effect", "effect"], chain(host, track)
        names = [name for name, _ in chain(host, track)]
        print("insert after instrument:", names)

        # Rewrite the saved edit the way older builds left it: both effects ahead of the input-monitor anchor.
        host.edit("project.save", {})
        project = Path(host.read()["project"]["path"])
        edit_file = project.parent / "session.tracktionedit"
        text = edit_file.read_text(encoding="utf-8")
        plugins = list(re.finditer(r'<PLUGIN\b[^>]*?type="(reverb|delay)"[^>]*?(?:/>|>.*?</PLUGIN>)', text, re.S))
        assert len(plugins) == 2, [m.group(1) for m in plugins]
        moved = "".join(m.group(0) for m in plugins)
        for m in reversed(plugins):
            text = text[:m.start()] + text[m.end():]
        anchor = re.search(r'<PLUGIN\b[^>]*?type="afm_input_monitor"', text)
        assert anchor, "no input-monitor anchor in the saved edit"
        text = text[:anchor.start()] + moved + text[anchor.start():]
        edit_file.write_text(text, encoding="utf-8")

        host.edit("project.open", {"path": str(project), "unsaved": "discard"})
        reopened = next(t for t in host.read()["tracks"] if t["name"] == "Synth")
        repaired = [(p["name"], p["type"]) for p in reopened["plugins"]]
        assert [kind for _, kind in repaired] == ["instrument", "effect", "effect"], repaired
        assert [name for name, _ in repaired] == names, (repaired, names)
        print("repaired on open:", [name for name, _ in repaired])
    print("insert order: ok")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "build/AIForMusic_artefacts/Release/AIForMusic.exe")
    main(parser.parse_args().exe)
