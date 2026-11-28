"""Verify native CJK outlines and compare the same SVG and PDF pages without a UI."""
from __future__ import annotations

import argparse
from io import BytesIO
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from realtime_lock import RealtimeLock
from test_score_pages import inspect_exports
from test_v3 import ROOT, native_host


def check_native(host):
    before = host.read()
    letters = "中文漢字かなカナ한글Ａ（），𠀀"
    for weight in ("regular", "bold"):
        params = {"text": letters + "中" * 5000 + chr(0x10ffff), "weight": weight}
        face = host.read("font.outlines", params)
        assert face["units"] == 2048 and face["ascent"] > 0 > face["descent"]
        assert set(face["glyphs"]) == {str(ord(c)) for c in letters}, sorted(face["glyphs"])
        for glyph in face["glyphs"].values():
            advance, left, bottom, right, top, path = glyph
            assert advance > 0 and left < right and bottom < top, glyph
            assert path.startswith("M") and ("L" in path or "C" in path) and path.endswith("Z")
        assert host.read("font.outlines", params) == face  # Same cache keys and outlines.
    normal = host.read("font.outlines", {"text": "中", "family": "Microsoft YaHei UI"})
    bold = host.read("font.outlines", {"text": "中", "family": "Microsoft YaHei UI", "weight": "bold"})
    assert normal["glyphs"]["20013"][-1] != bold["glyphs"]["20013"][-1]
    assert host.read("font.outlines", {"text": "中", "family": "a family that is not installed"})["glyphs"] == {}
    space = host.read("font.outlines", {"text": " "})["glyphs"]["32"]
    assert space[0] > 0 and space[1:] == [None, None, None, None, ""]
    for bad in (
        {"text": "".join(map(chr, range(0x4000, 0x5001)))},
        {"text": "中", "family": 17},
        {"text": "中", "weight": "light"},
        {"text": ["中"]},
    ):
        assert not host.client.request("font.outlines", bad)["ok"], bad
    for key in ("revision", "undo", "redo"):
        assert before[key] == host.read()[key]

    host.edit("track.add", {"name": "江南笛声", "kind": "instrument"})
    track = host.read()["tracks"][-1]["id"]
    host.edit("score.set_layout", {"patch": {"instrumentNames": "track"}})
    host.edit("score.set_track", {"trackId": track, "patch": {
        "name": "江南笛", "abbreviation": "笛", "partLayout": {"instrumentNames": "en"},
    }})
    settings = host.read("score.get")
    assert settings["layout"]["instrumentNames"] == "track"
    assert settings["tracks"][track] == {
        "name": "江南笛", "abbreviation": "笛", "partLayout": {"instrumentNames": "en"},
    }
    host.edit("edit.undo")
    assert track not in host.read("score.get")["tracks"]
    host.edit("edit.redo")
    assert host.read("score.get") == settings
    manifest = host.edit("project.save")["path"]
    host.edit("project.open", {"path": manifest})
    assert host.read("score.get") == settings
    print("score Unicode native: CJK, astral scalar, missing glyph, weight, family, request limit and settings passed", flush=True)


def compare_pages(artifacts):
    import numpy as np
    from PIL import Image
    from pypdf import PdfReader
    from resvg_py import svg_to_bytes

    dpi = 432

    def gray(image):
        rgba = image.convert("RGBA")
        white = Image.new("RGBA", rgba.size, "white")
        white.alpha_composite(rgba)
        return np.asarray(white.convert("L"), dtype=np.float32)

    manifest = json.loads((artifacts / "manifest.json").read_text(encoding="utf8"))
    count = 0
    for row in manifest:
        stem = row["filename"]
        pdf_path = artifacts / (stem + ".pdf")
        pdf_pages = PdfReader(pdf_path).pages
        subprocess.run(["pdftoppm", "-r", str(dpi), "-thinlinemode", "shape", "-png", str(pdf_path),
                        str(artifacts / (stem + "-pdf"))], check=True)
        for page in range(1, row["pages"] + 1):
            digits = len(str(row["pages"]))
            pdf_file = artifacts / f"{stem}-pdf-{page:0{digits}d}.png"
            with Image.open(pdf_file) as pdf:
                pdf_gray = gray(pdf)
                width, height = pdf.size
            svg = (artifacts / f"{stem}-{page}.svg").read_text(encoding="utf8")
            # Poppler quantizes its raster canvas size separately from the page
            # scale. Drive resvg at the fractional physical size, then pad the
            # white outer edge instead of stretching a rounded pixel canvas.
            box = pdf_pages[page - 1].mediabox
            svg_w = float(box.width) * dpi / 72
            svg_h = float(box.height) * dpi / 72
            svg = svg.replace("<svg ", f'<svg width="{svg_w}" height="{svg_h}" preserveAspectRatio="none" ', 1)
            svg_file = artifacts / f"{stem}-svg-{page}.png"
            png = svg_to_bytes(svg_string=svg, background="white", skip_system_fonts=True)
            with Image.open(BytesIO(png)) as svg_image:
                assert abs(svg_image.width - width) <= 1 and abs(svg_image.height - height) <= 1
                padded = Image.new("RGB", (width, height), "white")
                padded.paste(svg_image.convert("RGB"))
                padded.save(svg_file)
                svg_gray = gray(padded)
            mae = float(np.abs(pdf_gray - svg_gray).mean())
            pdf_ink, svg_ink = pdf_gray < 160, svg_gray < 160
            dice = 2 * np.count_nonzero(pdf_ink & svg_ink) / (np.count_nonzero(pdf_ink) + np.count_nonzero(svg_ink))
            print(f"{stem} page {page}: mean absolute difference {mae:.4f}/255, ink Dice {dice:.5f}", flush=True)
            assert mae < 2.0 and dice > .88, (stem, page, mae, dice)
            count += 1
    print(f"score Unicode SVG/PDF raster comparison: {count} pages passed at {dpi} dpi", flush=True)


def execute(exe, artifacts, xsd, performance):
    workspace = None
    with native_host(exe, inputs=True) as host:
        workspace = host.workspace
        env = dict(os.environ, AFM_SCORE_FONT_ENDPOINT=str(host.client.endpoint),
                   AFM_SCORE_UNICODE_ARTIFACTS=str(artifacts))
        argv = ["node", "ui/tests/score-pages-unicode-native.mjs"]
        if performance:
            argv.append("--performance")
        subprocess.run(argv, cwd=ROOT, env=env, check=True)
        check_native(host)
    if workspace and workspace.resolve().parent == (ROOT / ".runtime").resolve():
        shutil.rmtree(workspace)
    inspect_exports(artifacts, xsd)
    compare_pages(artifacts)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--xsd", type=Path, default=ROOT / ".runtime/score-pages/xsd")
    parser.add_argument("--artifacts", type=Path)
    parser.add_argument("--performance", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="score-unicode-", dir=ROOT / ".runtime") as folder:
        artifacts = (args.artifacts or Path(folder)).resolve()
        if args.performance:
            with RealtimeLock(lane="score-pages") as lease:
                os.environ.update(lease.environment())
                execute(args.exe, artifacts, args.xsd.resolve(), True)
        else:
            execute(args.exe, artifacts, args.xsd.resolve(), False)


if __name__ == "__main__":
    main()
