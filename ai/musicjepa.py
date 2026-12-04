"""Music-JEPA piano transcription for the host (Z. Wang, K. Fang, Y. LeCun, "Music-JEPA: Learning a World Model of
Sound from Action", 2026). No PyTorch here: this runs ai/musicjepa_worker.py in the separate environment that
scripts/setup-musicjepa.ps1 prepares under .runtime (override with AFM_MUSICJEPA_PYTHON, AFM_MUSICJEPA_CODE,
AFM_MUSICJEPA_CHECKPOINTS).
"""
from __future__ import annotations

import json
import os
from pathlib import Path
import subprocess
from typing import Any

ROOT = Path(__file__).resolve().parents[1]


def paths() -> dict[str, Path]:
    runtime = ROOT / ".runtime"
    return {"python": Path(os.environ.get("AFM_MUSICJEPA_PYTHON") or runtime / "torch-cuda/Scripts/python.exe"),
            "code": Path(os.environ.get("AFM_MUSICJEPA_CODE") or runtime / "musicjepa/code"),
            "checkpoints": Path(os.environ.get("AFM_MUSICJEPA_CHECKPOINTS") or runtime / "musicjepa/checkpoints")}


def status() -> dict[str, Any]:
    p = paths()
    ready = p["python"].is_file() and (p["code"] / "src").is_dir() and \
        (p["checkpoints"] / "music_jepa/bundle/action_decoder/model.ckpt").is_file()
    return {"available": ready, **{k: str(v) for k, v in p.items()},
            "setup": "powershell -ExecutionPolicy Bypass -File scripts/setup-musicjepa.ps1"}


def transcribe(audio: str, midi: str, bpm: float, timeout: float = 1800.0) -> dict[str, Any]:
    info = status()
    if not info["available"]:
        raise RuntimeError(f"Music-JEPA is not set up; run {info['setup']}")
    request = json.dumps({"code": info["code"], "checkpoints": info["checkpoints"], "audio": audio, "midi": midi, "bpm": bpm})
    process = subprocess.run([info["python"], str(Path(__file__).with_name("musicjepa_worker.py"))], input=request,
                             capture_output=True, text=True, timeout=timeout,
                             creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    reply_line = next((line for line in reversed(process.stdout.splitlines()) if line.startswith('{"ok"')), "")
    try:
        reply = json.loads(reply_line[reply_line.index("{"):]) if reply_line else {}
    except ValueError:
        reply = {}
    if not reply.get("ok"):
        raise RuntimeError(f"Music-JEPA worker failed: {reply.get('error') or process.stderr[-800:]}")
    return reply
