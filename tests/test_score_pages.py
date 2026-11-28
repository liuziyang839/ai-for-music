"""Native score storage and independent MusicXML/PDF acceptance checks."""
from __future__ import annotations

import argparse
import base64
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from test_v3 import ROOT, native_host


EXPECTED_DEFAULT = {"layout": {}, "tracks": {}, "order": []}


def storage(exe):
    workspace = None
    with native_host(exe, inputs=True) as host:
        workspace = host.workspace
        before = host.read()
        assert host.read("score.get") == EXPECTED_DEFAULT
        assert before["score"] == EXPECTED_DEFAULT
        host.edit("track.add", {"name": "Clarinet", "kind": "instrument"})
        host.edit("track.add", {"name": "Violin", "kind": "instrument"})
        cl, vn = [track["id"] for track in host.read()["tracks"][-2:]]
        patch = {"title": "Wind & strings", "paper": "letter", "barsPerSystem": 5,
                 "marginsMm": {"top": 10, "left": 16, "right": 16, "bottom": 14}}
        host.edit("score.set_layout", {"patch": patch})
        host.edit("score.set_track", {"trackId": cl, "patch": {
            "instrument": "clarinet-bb", "included": True,
            "group": "Winds", "partLayout": {"paper": "a4", "pitch": "written"},
        }})
        host.edit("score.reorder", {"trackIds": [vn, cl]})
        configured = host.read("score.get")
        assert configured["layout"] == patch and configured["order"] == [vn, cl]
        assert host.read()["score"] == configured
        assert host.read()["project"]["dirty"]
        assert host.read()["undo"] == "score.reorder"
        host.edit("edit.undo")
        assert host.read("score.get")["order"] == []
        host.edit("edit.redo")
        assert host.read("score.get") == configured
        host.edit("score.set_track", {"trackId": cl, "patch": {"partLayout": {"paper": None, "title": "Part"}}})
        assert host.read("score.get")["tracks"][cl]["partLayout"] == {"pitch": "written", "title": "Part"}
        host.edit("edit.undo")
        assert host.read("score.get") == configured
        for method, params in [
            ("score.set_layout", {"patch": {"paper": "a4", "staffSizeMm": 200}}),
            ("score.set_track", {"trackId": cl, "patch": {"instrument": "imaginary"}}),
            ("score.set_track", {"trackId": cl, "patch": {"drumMap": {"36": {"head": "x", "position": 80}}}}),
            ("score.reorder", {"trackIds": [vn, vn]}),
        ]:
            state = host.read()
            reply = host.client.request(method, params, expected_revision=state["revision"])
            assert not reply["ok"], reply
            assert host.read("score.get") == configured
        manifest = host.edit("project.save")["path"]
        assert not host.read()["project"]["dirty"]
        host.edit("project.open", {"path": manifest})
        assert host.read("score.get") == configured
        assert host.read()["score"] == configured

        directory = Path(host.read()["projectPath"])
        if directory.suffix:
            directory = directory.parent
        fixture_pdf = b"%PDF-1.4\nscore export test\n"
        pdf = {"suggestedName": "Score", "extension": "pdf", "base64": base64.b64encode(fixture_pdf).decode()}
        text = {"suggestedName": "Part", "extension": "musicxml", "text": "<score>\u4e50\u8c31</score>"}
        state = host.read()
        assert host.edit("file.save_binary", pdf) == {"cancelled": True}
        assert host.edit("file.save_score_batch", {"files": [pdf]}) == {"cancelled": True}
        target = directory / "test"
        exported = Path(host.edit("file.save_binary", {**pdf, "testPath": str(target)})["path"])
        assert exported.suffix == ".pdf" and exported.read_bytes() == fixture_pdf
        (directory / "Score.pdf").write_bytes(b"existing")
        batch = host.edit("file.save_score_batch", {"files": [pdf, pdf, text], "testPath": str(directory)})
        paths = [Path(p) for p in batch["paths"]]
        assert [p.name for p in paths] == ["Score (2).pdf", "Score (3).pdf", "Part.musicxml"]
        assert paths[0].read_bytes() == paths[1].read_bytes() == fixture_pdf
        assert paths[2].read_text(encoding="utf8") == text["text"]
        assert (directory / "Score.pdf").read_bytes() == b"existing"
        bad = host.client.request("file.save_score_batch", {"files": [text, {**pdf, "base64": "!!!!"}], "testPath": str(directory)})
        assert not bad["ok"] and not (directory / "Part (2).musicxml").exists()
        assert not host.client.request("file.save_binary", {**pdf, "testPath": str(ROOT / "escaped.pdf")})["ok"]
        after = host.read()
        for field in ("undo", "redo", "revision"):
            assert after[field] == state[field]
    if workspace:
        shutil.rmtree(workspace)
    print("score native: settings, atomic validation, undo/redo, save/reopen, binary and collision handling passed")


def percussion_notes(bars, instruments, divisions):
    """Join the XML instrument IDs to the events that music21 imports as Unpitched."""
    midi, displayed = [], []
    start = 0
    for bar in bars:
        cursor = previous = duration = 0
        for event in bar:
            if event.tag == "backup":
                cursor -= int(event.findtext("duration"))
                continue
            if event.tag != "note":
                continue
            ticks = int(event.findtext("duration"))
            if event.find("chord") is None:
                previous = cursor
                cursor += ticks
            duration = max(duration, cursor)
            pitch = event.find("unpitched")
            if pitch is not None:
                onset, length = (start + previous) / divisions, ticks / divisions
                midi.append([instruments[event.find("instrument").get("id")], onset, length])
                displayed.append([pitch.findtext("display-step") + pitch.findtext("display-octave"), onset, length])
        start += duration
    return midi, displayed


def inspect_exports(output, xsd):
    from lxml import etree
    from music21 import converter, harmony, key, note, percussion
    from pypdf import PdfReader

    class LocalImports(etree.Resolver):
        def resolve(self, url, public_id, context):
            name = url.rsplit("/", 1)[-1]
            return self.resolve_filename(str(xsd / name), context) if name in ("xml.xsd", "xlink.xsd") else None

    parser = etree.XMLParser(no_network=True, resolve_entities=False)
    parser.resolvers.add(LocalImports())
    schema = etree.XMLSchema(etree.parse(str(xsd / "musicxml.xsd"), parser))
    manifest = json.loads((output / "manifest.json").read_text(encoding="utf8"))
    for row in manifest:
        name = row["filename"]
        location = output / (name + ".musicxml")
        xml = etree.parse(str(location))
        schema.assertValid(xml)
        source = converter.parse(str(location), forceSource=True)
        sounding = source.toSoundingPitch(inPlace=False).stripTies(inPlace=False)
        assert len(xml.findall("part")) == len(row["expected"])
        start = 0
        for part_no, expected in enumerate(row["expected"], 1):
            bars = xml.findall(f'part[@id="P{part_no}"]/measure')
            first = bars[0].find("attributes")
            clefs = {"G": "treble", "F": "bass", "C": "alto", "percussion": "percussion"}
            assert [clefs[c.findtext("sign")] for c in first.findall("clef")] == expected["clefs"]
            transpose = first.find("transpose")
            chromatic = int(transpose.findtext("chromatic")) + 12 * int(transpose.findtext("octave-change", "0")) if transpose is not None else 0
            assert chromatic == expected["transpose"], name
            if expected["instrument"] != "drums":
                assert int(first.findtext("key/fifths")) == expected["writtenFifths"], name
            drum_pitches = {
                x.get("id"): int(x.findtext("midi-unpitched")) - 1
                for x in xml.findall(f'part-list/score-part[@id="P{part_no}"]/midi-instrument')
            }
            imported = []
            for si in range(len(expected["clefs"])):
                part = sounding.parts[start + si]
                imported_source = source.parts[start + si]
                if expected["transpose"]:
                    assert imported_source.getInstrument().transposition.chromatic.semitones == expected["transpose"], name
                if expected["instrument"] != "drums":
                    key_offsets = [float(k.offset) for k in imported_source.flatten().getElementsByClass(key.KeySignature)]
                    assert key_offsets == expected["keyOffsets"], (name, key_offsets)
                for n in part.flatten().notes:
                    if isinstance(n, harmony.Harmony):
                        continue
                    offset, length = float(n.offset), float(n.quarterLength)
                    if isinstance(n, (percussion.PercussionChord, note.Unpitched)):
                        for item in n.notes if isinstance(n, percussion.PercussionChord) else [n]:
                            imported.append([item.displayName, offset, length])
                    else:
                        imported.extend([p.midi, offset, length] for p in n.pitches)
            start += len(expected["clefs"])
            if drum_pitches:
                # music21 currently ignores note-level <instrument> references.
                # Check its displayed pitches/durations and the source MIDI IDs independently.
                midi, displayed = percussion_notes(bars, drum_pitches, int(first.findtext("divisions")))
                assert sorted(imported) == sorted(displayed), (name, imported, displayed)
                imported = midi
            assert sorted(imported) == sorted(expected["notes"]), (name, imported, expected["notes"])
            if expected["voices"] > 1:
                from music21 import stream
                relevant = source.parts[start - len(expected["clefs"]):start]
                assert max(len(m.voices) for p in relevant for m in p.getElementsByClass(stream.Measure)) == expected["voices"], name
        assert start == len(sounding.parts)
        pdf = PdfReader(output / (name + ".pdf"), strict=True)
        assert len(pdf.pages) == row["pages"]
        for page in pdf.pages:
            assert abs(float(page.mediabox.width) - row["widthMm"] * 72 / 25.4) < .002
            assert abs(float(page.mediabox.height) - row["heightMm"] * 72 / 25.4) < .002
            ops = {operator for _, operator in page.get_contents().operations}
            assert b"c" in ops and b"f" in ops, (name, ops)
            assert b"Do" not in ops and b"BI" not in ops and "/XObject" not in page["/Resources"]
    print(f"score export: {len(manifest)} XSD, music21 round trips, vector PDF page counts and media boxes passed")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--xsd", type=Path, default=ROOT / ".runtime/score-pages/xsd")
    parser.add_argument("--artifacts", type=Path)
    parser.add_argument("--only", choices=("storage", "export"))
    args = parser.parse_args()
    if args.only != "export":
        storage(args.exe)
    if args.only == "storage":
        return
    with tempfile.TemporaryDirectory(prefix="score-validation-", dir=ROOT / ".runtime") as scratch:
        output = args.artifacts or Path(scratch)
        env = dict(os.environ, AFM_SCORE_EXPORT_FIXTURES=str(output.resolve()))
        subprocess.run(["node", "ui/tests/score-pages-export.mjs"], cwd=ROOT, env=env, check=True)
        inspect_exports(output, args.xsd.resolve())


if __name__ == "__main__":
    main()
