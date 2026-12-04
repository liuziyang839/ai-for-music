"""Piano transcription with Music-JEPA (Z. Wang, K. Fang, Y. LeCun, "Music-JEPA: Learning a World Model of
Sound from Action", 2026; code MIT, github.com/ZZWaang/music-jepa) by amortized action inference:
inverse model -> action DAE -> action decoder, all on the frozen Music-JEPA encoders.

Runs in a separate PyTorch environment, never inside the MCP server. One JSON request on stdin:
  {"code": repo dir, "checkpoints": dir with music_jepa/..., "audio": path, "midi": output path,
   "bpm": project tempo for the MIDI file, "device": "cuda"|"cpu" (optional)}
One JSON reply on stdout with note/pedal statistics.

Audio features follow the official data: 16 kHz mono, log-mel (n_fft 2048, hop 160 = 100 frames/s, 229 Slaney
bands 0-8000 Hz, power 2, dB relative to the track maximum, 80 dB floor), fed as raw dB like the official loader.
The model works on 4-second windows (previous + current 2 s); each step infers the current 2 s of
actions from the two states and the previous action latent, starting from silence.
"""
from __future__ import annotations

import json
from pathlib import Path
import sys
import time

FRAMES = 200            # frames per state (2 s at 100 frames/s)
FPS = 100
SR = 16000


def log_mel(path: str):
    import librosa
    import numpy as np
    import soundfile as sf
    audio, rate = sf.read(path, dtype="float32", always_2d=True)
    mono = audio.mean(axis=1)
    if rate != SR:
        mono = librosa.resample(mono, orig_sr=rate, target_sr=SR)
    spec = librosa.feature.melspectrogram(y=mono, sr=SR, n_fft=2048, hop_length=160, n_mels=229, fmin=0.0,
                                          fmax=8000.0, htk=False, power=2.0, center=True)
    db = librosa.power_to_db(spec, ref=np.max, top_db=80.0).astype(np.float32).T  # [T, 229]
    return db, len(mono) / SR


def main() -> int:
    started = time.perf_counter()
    request = json.load(sys.stdin)
    import numpy as np
    import torch
    import torch.nn.functional as F
    sys.path.insert(0, request["code"])
    from src.utils.config import load_config
    from src.jepa.models.music_jepa import SpJepaEmaLit
    from src.jepa.models.inverse_model import PrInversePredictorLit
    from src.jepa.models.action_dae import PrDaeLit
    from src.jepa.models.action_decoder import PianoRollVitDecoderTranscriptionLit

    device = torch.device(request.get("device") or ("cuda" if torch.cuda.is_available() else "cpu"))
    ck = Path(request["checkpoints"]) / "music_jepa"
    load = dict(map_location=device, weights_only=False)
    jepa = SpJepaEmaLit.load_from_checkpoint(str(ck / "model.ckpt"), cfg=load_config(str(ck / "config.yaml")), **load)
    state_enc, action_enc = jepa.model.state_student.eval(), jepa.model.action_student.eval()
    inverse = PrInversePredictorLit.load_from_checkpoint(
        str(ck / "bundle/inverse_model/model.ckpt"), cfg=load_config(str(ck / "bundle/inverse_model/config.yaml")),
        state_enc=state_enc, action_enc=action_enc, **load).model.eval()
    dae = PrDaeLit.load_from_checkpoint(
        str(ck / "bundle/action_dae/model.ckpt"), cfg=load_config(str(ck / "bundle/action_dae/config.yaml")),
        state_enc=state_enc, action_enc=action_enc, inv_pred=inverse, **load).model.eval()
    decoder = PianoRollVitDecoderTranscriptionLit.load_from_checkpoint(
        str(ck / "bundle/action_decoder/model.ckpt"), cfg=load_config(str(ck / "bundle/action_decoder/config.yaml")),
        low_level_enc=action_enc, **load).model.eval()
    for module in (state_enc, action_enc, inverse, dae, decoder):
        module.to(device)
    loaded = time.perf_counter()

    db, seconds = log_mel(request["audio"])
    feats = db                       # the official loader feeds raw dB (normalize_features=False)
    silence = np.full((1, db.shape[1]), -80.0, dtype=np.float32)
    steps = int(np.ceil(len(feats) / FRAMES))
    padded = np.concatenate([np.repeat(silence, FRAMES, 0), feats,
                             np.repeat(silence, steps * FRAMES - len(feats), 0)], 0)   # [FRAMES + steps*FRAMES, 229]

    notes, pedal = [], np.zeros(steps * FRAMES, dtype=np.float32)
    with torch.no_grad():
        empty = torch.zeros(1, 1, 2 * FRAMES, 88, device=device)
        a_full = action_enc(empty, pedal=torch.zeros(1, 1, 2 * FRAMES, device=device), mask=None, require_normalize_input=False)
        a_full = F.layer_norm(a_full, (a_full.size(-1),))
        a_prev = a_full[:, :a_full.size(1) // 2]
        for step in range(steps):
            window = torch.from_numpy(padded[step * FRAMES: step * FRAMES + 2 * FRAMES]).to(device)[None, None]
            s_full = state_enc(window, mask=None, require_normalize_input=False)
            s_full = F.layer_norm(s_full, (s_full.size(-1),))
            a_pred = inverse.predict(a_prev, s_full)
            a_curr = dae.predict(a_pred)
            if a_curr.dim() == 4:
                a_curr = a_curr.reshape(a_curr.size(0), -1, a_curr.size(-1))
            _, depth, matrices = decoder.decode_pr(a_curr)
            offset = step * FRAMES
            for pitch, on, off, vel in matrices[0].tolist():
                notes.append([int(pitch), offset + on, offset + off, int(vel)])
            pedal[offset: offset + FRAMES] = depth[0, 0, :FRAMES].float().cpu().numpy()
            a_prev = a_curr
    inferred = time.perf_counter()

    # Join notes split at the 2-second window edges (same pitch ends at the edge and restarts right after it).
    notes.sort(key=lambda n: (n[0], n[1]))
    joined: list[list[float]] = []
    for note in notes:
        last = joined[-1] if joined else None
        if (last and last[0] == note[0] and abs(last[2] - round(last[2] / FRAMES) * FRAMES) <= 1
                and 0 <= note[1] - last[2] <= 3 and round(note[1]) % FRAMES <= 3):
            last[2] = max(last[2], note[2])
        else:
            joined.append(list(note))
    # The Kong-style peak picking can fire twice on one attack: merge same-pitch onsets within 50 ms.
    merged: list[list[float]] = []
    for note in sorted(joined, key=lambda n: (n[0], n[1])):
        last = merged[-1] if merged else None
        if last and last[0] == note[0] and note[1] - last[1] <= 5:
            last[2], last[3] = max(last[2], note[2]), max(last[3], note[3])
        else:
            merged.append(list(note))
    total_frames = len(feats)
    duplicates = len(joined) - len(merged)
    joined = [n for n in merged if n[1] < total_frames]

    import mido
    bpm = float(request.get("bpm") or 120.0)
    tpb = 480
    to_tick = lambda frame: int(round(frame / FPS * bpm / 60 * tpb))  # noqa: E731
    events = []
    for pitch, on, off, vel in joined:
        events.append((to_tick(on), 1, mido.Message("note_on", note=pitch, velocity=max(1, min(127, vel)))))
        events.append((to_tick(max(off, on + 1)), 0, mido.Message("note_off", note=pitch, velocity=0)))
    last_value = -1
    for frame in range(0, total_frames, 2):           # sustain pedal as CC64 every 20 ms when it changes
        value = int(round(float(pedal[frame])))
        if abs(value - last_value) >= 4 or (value in (0, 127) and value != last_value):
            events.append((to_tick(frame), 2, mido.Message("control_change", control=64, value=max(0, min(127, value)))))
            last_value = value
    events.sort(key=lambda e: (e[0], e[1]))
    track = mido.MidiTrack([mido.MetaMessage("track_name", name="Music-JEPA transcription"),
                            mido.MetaMessage("set_tempo", tempo=mido.bpm2tempo(bpm))])
    previous = 0
    for tick, _, message in events:
        track.append(message.copy(time=tick - previous))
        previous = tick
    file = mido.MidiFile(type=0, ticks_per_beat=tpb)
    file.tracks.append(track)
    file.save(request["midi"])

    velocities = [n[3] for n in joined]
    json.dump({"ok": True, "midi": request["midi"], "device": str(device), "seconds_audio": round(seconds, 2),
               "notes": len(joined), "merged_duplicates": duplicates, "pitch_range": [min((n[0] for n in joined), default=0), max((n[0] for n in joined), default=0)],
               "velocity_range": [min(velocities, default=0), max(velocities, default=0)],
               "pedal_down_fraction": round(float((pedal[:total_frames] >= 64).mean()), 3),
               "load_seconds": round(loaded - started, 2), "infer_seconds": round(inferred - loaded, 2),
               "total_seconds": round(time.perf_counter() - started, 2)}, sys.stdout)
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as error:
        import traceback
        json.dump({"ok": False, "error": f"{type(error).__name__}: {error}", "trace": traceback.format_exc()[-2000:]}, sys.stdout)
        raise SystemExit(1)
