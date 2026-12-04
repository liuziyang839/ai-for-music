"""Poly-Dis worker: keep each segment's chords, take the texture from a reference, decode piano notes.

Runs in the separate PyTorch environment (scripts/setup-polydis.ps1), never inside the MCP
server. Reads one JSON request on stdin and writes one JSON reply on stdout:

  request  {"weights": path, "segments": [{"chords": [[36 numbers] x 8], "texture": int}],
            "textures": [{"example": 1} | {"pr_mat": [[128 numbers] x 32]}]}
  reply    {"ok": true, "segments": [[[step, pitch, duration_steps], ...], ...], "seconds": float}

A segment is two 4/4 bars: 8 beats of chords (root one-hot, chroma, bass one-hot relative to
the root) and a 32 x 128 texture piano roll (duration in 16th steps at each onset).
"""
from __future__ import annotations

import json
from pathlib import Path
import sys
import time

HERE = Path(__file__).resolve().parent


def main() -> int:
    started = time.perf_counter()
    request = json.load(sys.stdin)
    import numpy as np
    import torch
    sys.path.insert(0, str(HERE))
    from poly_dis.model import PolyDisVAE

    torch.set_num_threads(max(1, min(4, torch.get_num_threads())))
    device = torch.device("cpu")
    model = PolyDisVAE.init_model(device=device)
    model.load_model(request["weights"])

    rolls = []
    for texture in request["textures"]:
        if "example" in texture:
            roll = np.load(HERE / "poly_dis" / "textures" / f"example{int(texture['example'])}.npz")["pr_mat"]
        else:
            roll = np.asarray(texture["pr_mat"], dtype=np.float32)
        if roll.shape != (32, 128):
            raise ValueError("A texture must be a 32 x 128 piano roll")
        rolls.append(roll.astype(np.float32))
    texture_codes = model.txt_encode(torch.from_numpy(np.stack(rolls)).float().to(device))

    segments = request["segments"]
    out: list[list[list[int]]] = []
    for first in range(0, len(segments), 128):
        batch = segments[first:first + 128]
        chords = torch.from_numpy(np.asarray([s["chords"] for s in batch], dtype=np.float32)).to(device)
        z_chd = model.chd_encode(chords)
        z_txt = texture_codes[[int(s["texture"]) for s in batch]]
        grids = model.pnotree_decode(z_chd, z_txt)
        for grid in grids:
            pr, _ = model.pnotree_decoder.grid_to_pr_and_notes(grid, bpm=120.0, start=0.0)
            steps, pitches = np.nonzero(pr)
            out.append([[int(t), int(p), int(pr[t, p])] for t, p in zip(steps, pitches)])
    json.dump({"ok": True, "segments": out, "seconds": round(time.perf_counter() - started, 3)}, sys.stdout)
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as error:  # report to the caller instead of a traceback on stdout
        json.dump({"ok": False, "error": f"{type(error).__name__}: {error}"}, sys.stdout)
        raise SystemExit(1)
