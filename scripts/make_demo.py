"""Build the bundled demo song "Neon Rain 霓虹雨" through the app's own command layer.

Everything is made from scratch: drums/FX are synthesised here with numpy and
imported as audio clips; the musical parts are MIDI clips played by the built-in
4OSC synth (so the demo works without any third-party plugins).

    python scripts/make_demo.py            # writes Examples/Neon Rain 霓虹雨
"""
from __future__ import annotations

import json
import math
import subprocess
import sys
import tempfile
import time
import uuid
import wave
from pathlib import Path

import numpy as np
from scipy.signal import butter, sosfilt

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "ai"))
from client import HostClient  # noqa: E402

TITLE = "Neon Rain 霓虹雨"
BPM = 118.0
SR = 48000
BEAT = 60.0 / BPM
BAR = 4 * BEAT
rng = np.random.default_rng(118)
VOL_SCALE = 20.0  # tracktion volScaleFactor

# ---------------------------------------------------------------- drum synthesis

def env(n, decay, curve=1.0):
    t = np.arange(n) / SR
    return np.exp(-t / decay) ** curve


def hp(x, f):
    return sosfilt(butter(4, f, "highpass", fs=SR, output="sos"), x)


def bp(x, lo, hi):
    return sosfilt(butter(2, [lo, hi], "bandpass", fs=SR, output="sos"), x)


def kick():
    n = int(0.55 * SR)
    t = np.arange(n) / SR
    freq = 46 + 110 * np.exp(-t / 0.045)
    phase = 2 * np.pi * np.cumsum(freq) / SR
    body = np.sin(phase) * env(n, 0.28)
    click = hp(rng.standard_normal(n), 2500) * env(n, 0.004) * 0.35
    return np.tanh(1.6 * (body + click)) * 0.95


def clap():
    n = int(0.45 * SR)
    noise = bp(rng.standard_normal(n), 900, 5200)
    e = np.zeros(n)
    for k, off in enumerate([0.0, 0.009, 0.019]):
        s = int(off * SR)
        e[s:] += env(n - s, 0.008 if k < 2 else 0.16) * (0.8 if k < 2 else 1.0)
    tone = np.sin(2 * np.pi * 205 * np.arange(n) / SR) * env(n, 0.05) * 0.25
    return np.tanh((noise * e + tone) * 1.4) * 0.8


def hat(open_=False):
    n = int((0.32 if open_ else 0.07) * SR)
    x = hp(rng.standard_normal(n), 7200)
    # a little metallic ring
    t = np.arange(n) / SR
    ring = sum(np.sign(np.sin(2 * np.pi * f * t)) for f in (3140, 4410, 5210, 6830)) * 0.06
    return (x + ring) * env(n, 0.11 if open_ else 0.018) * (0.5 if open_ else 0.55)


def crash():
    n = int(2.4 * SR)
    return hp(rng.standard_normal(n), 3800) * env(n, 0.75) * 0.42


def rim():
    n = int(0.08 * SR)
    t = np.arange(n) / SR
    return (np.sin(2 * np.pi * 1700 * t) + 0.5 * bp(rng.standard_normal(n), 2000, 6000)) * env(n, 0.012) * 0.5


SAMPLES = {"k": kick(), "c": clap(), "h": hat(), "o": hat(True), "x": crash(), "r": rim()}


def render(bars, events, tail=0.0):
    """events: (beat, sample key, gain). Swing pushes odd 16ths late."""
    out = np.zeros(int((bars * BAR + tail) * SR) + SR)
    for beat, key, gain in events:
        sixteenth = round(beat * 4)
        swing = 0.035 * BEAT if sixteenth % 2 == 1 and abs(beat * 4 - sixteenth) < 1e-6 else 0
        start = int((beat * BEAT + swing) * SR)
        s = SAMPLES[key] * gain
        end = min(len(out), start + len(s))
        out[start:end] += s[: end - start]
    return out[: int((bars * BAR + tail) * SR)]


def vel(base, spread=0.08):
    return base * (1 + rng.uniform(-spread, spread))


def drums_intro(bars=4):
    ev = []
    for b in range(bars):
        for e in range(8):
            ev.append((b * 4 + e * 0.5, "h", vel(0.35 if e % 2 else 0.5)))
        ev.append((b * 4 + 3, "r", vel(0.5)))
    return render(bars, ev)


def drums_verse(bars=8):
    ev = []
    for b in range(bars):
        o = b * 4
        ev += [(o, "k", 1.0), (o + 2.5, "k", vel(0.85)), (o + 1, "c", vel(0.9)), (o + 3, "c", vel(0.95))]
        if b % 2 == 1:
            ev.append((o + 3.75, "k", vel(0.6)))
        for s in range(16):
            if s % 2 == 0:
                ev.append((o + s * 0.25, "h", vel(0.55 if s % 4 == 0 else 0.4)))
            elif rng.random() < 0.45:
                ev.append((o + s * 0.25, "h", vel(0.18)))
        if b == bars - 1:  # fill into the chorus
            ev += [(o + 3 + i * 0.25, "c", 0.35 + 0.15 * i) for i in range(4)]
    return render(bars, ev)


def drums_chorus(bars=8, tail=0.0, final=False):
    ev = [(0, "x", 0.9)]
    for b in range(bars):
        o = b * 4
        for q in range(4):
            ev.append((o + q, "k", 1.0 if q == 0 else vel(0.92)))
            ev.append((o + q + 0.5, "o", vel(0.42)))
        ev += [(o + 1, "c", vel(0.95)), (o + 3, "c", vel(1.0))]
        for s in range(16):
            if s % 2 == 1:
                ev.append((o + s * 0.25, "h", vel(0.3)))
        if b == bars - 1 and not final:
            ev += [(o + 3.5, "c", 0.5), (o + 3.75, "c", 0.65)]
    if final:
        ev += [(bars * 4, "k", 1.0), (bars * 4, "x", 1.0)]
    return render(bars, ev, tail)


def riser(bars=4):
    n = int(bars * BAR * SR)
    t = np.linspace(0, 1, n)
    x = rng.standard_normal(n)
    # sweep a band-pass upward by processing in blocks
    out = np.zeros(n)
    block = 2048
    for i in range(0, n, block):
        f = 300 * (40 ** t[i])
        out[i:i + block] = bp(x[i:i + block], f, min(f * 2.2, 20000))
    tone = np.sin(2 * np.pi * np.cumsum(110 * 2 ** (t * 3)) / SR) * 0.15
    return (out * 0.5 + tone) * (t ** 2) * 0.8


def write_wav(path: Path, mono: np.ndarray, gain: float, width=0.0):
    x = mono * gain
    left, right = x, x
    if width:
        d = np.concatenate([np.zeros(int(0.012 * SR)), x])[: len(x)] * width
        left, right = x + d * 0.3, x - d * 0.3
    stereo = np.stack([left, right], axis=1)
    data = (np.clip(stereo, -1, 1) * 32767).astype("<i2").tobytes()
    with wave.open(str(path), "wb") as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(SR); w.writeframes(data)

# ---------------------------------------------------------------- composition
# Key: A minor.  Progression per bar: Fmaj7 – G6 – Em7 – Am9 (IV – V – iii – i).

CHORDS = {
    "F": [53, 57, 60, 64], "G": [55, 59, 62, 64], "Em": [52, 55, 59, 62], "Am": [57, 60, 64, 67, 71],
}
ORDER = ["F", "G", "Em", "Am"]
ARP = {"F": [65, 69, 72, 76], "G": [67, 71, 74, 76], "Em": [64, 67, 71, 74], "Am": [69, 72, 76, 79]}
CHORD_ROOTS = {"F": 41, "G": 43, "Em": 40, "Am": 45}

def N(pitch, start, length, velocity=96):
    return {"pitch": int(pitch), "startBeat": float(start), "lengthBeats": float(length), "velocity": int(velocity)}


def pad_notes(bars, first_bar):
    out = []
    for b in range(bars):
        ch = ORDER[(first_bar + b) % 4]
        for i, p in enumerate(CHORDS[ch]):
            out.append(N(p, b * 4, 3.96, 72 - i * 3))
    return out


def bass_notes(bars, first_bar, busy=False):
    out = []
    for b in range(bars):
        r = CHORD_ROOTS[ORDER[(first_bar + b) % 4]]
        o = b * 4
        out += [N(r, o, 1.2, 108), N(r, o + 1.75, 0.25, 84), N(r, o + 2.5, 0.75, 100), N(r + 12, o + 3.5, 0.4, 92)]
        if busy and b % 2 == 1:
            out.append(N(r + 7, o + 3.0, 0.25, 80))
    return out


def arp_notes(bars, first_bar, density=1.0):
    pattern = [0, 2, 1, 3, 2, 0, 3, 1]
    out = []
    for b in range(bars):
        tones = ARP[ORDER[(first_bar + b) % 4]]
        for s in range(16):
            if density < 1 and s % 2 == 1:
                continue
            p = tones[pattern[s % 8]] + (12 if s in (6, 14) else 0)
            out.append(N(p, b * 4 + s * 0.25, 0.22, 92 if s % 4 == 0 else 70))
    return out


# (bar, beat, pitch, length) for an 8-bar chorus melody over F G Em Am F G Em Am
MELODY = [
    (0, 0, 76, 1.5), (0, 1.5, 74, 0.5), (0, 2, 72, 1), (0, 3, 69, 1),
    (1, 0, 71, 1), (1, 1, 74, 1), (1, 2, 79, 1.5), (1, 3.5, 76, 0.5),
    (2, 0, 76, 2), (2, 2, 74, 0.5), (2, 2.5, 71, 1.5),
    (3, 0, 72, 1), (3, 1, 71, 0.5), (3, 1.5, 69, 2.5),
    (4, 0, 76, 1.5), (4, 1.5, 77, 0.5), (4, 2, 76, 1), (4, 3, 72, 1),
    (5, 0, 74, 1), (5, 1, 71, 1), (5, 2, 74, 1), (5, 3, 79, 1),
    (6, 0, 79, 1.5), (6, 1.5, 76, 0.5), (6, 2, 74, 1), (6, 3, 71, 1),
    (7, 0, 69, 3.5),
]
BREAK_MELODY = [(0, 0, 76, 3), (1, 0, 74, 3), (2, 0, 71, 2), (2, 2, 67, 2), (3, 0, 69, 4)]


def melody(src, last_long=False):
    out = [N(p, bar * 4 + beat, length, 100 if beat == 0 else 88) for bar, beat, p, length in src]
    if last_long:
        out[-1]["lengthBeats"] = 4.0
    return out

# ---------------------------------------------------------------- sound design (4OSC)

SAW, SQUARE, TRI, SINE, SAW_DOWN = 3, 5, 2, 1, 4

def norm(v, lo, hi, skew=1.0):
    return max(0.0, min(1.0, ((v - lo) / (hi - lo)) ** skew))

TIME = lambda s: norm(s, 0.001, 60.0, 0.2)       # amp/filter env times
PCT = lambda p: norm(p, 0, 100)
DB = lambda d: norm(d, -100, 0, 4)
FREQ = lambda note: norm(note, 0, 135.076232)    # filter cutoff as MIDI note number


def fader(db):
    """Tracktion volume fader position (what volume automation stores)."""
    return math.exp((db - 6.0) / VOL_SCALE) if db > -100 else 0.0

SOUNDS = {
    "pad": {
        "state": {"waveShape1": SAW, "voices1": 4, "waveShape2": TRI, "filterType": 1, "chorusOn": True, "reverbOn": True},
        "params": {"detune1": norm(0.14, 0, 0.5), "spread1": norm(70, -100, 100), "tune2": norm(12, -36, 36), "level2": DB(-14),
                   "filterFreq": FREQ(86), "filterResonance": PCT(12), "filterAmount": norm(0.25, -1, 1), "filterAttack": norm(1.2, 0, 60, 0.2),
                   "ampAttack": TIME(0.9), "ampDecay": TIME(1.2), "ampSustain": PCT(80), "ampRelease": TIME(1.8),
                   "reverbSize": 0.85, "reverbMix": 0.32, "chorusMix": 0.4, "masterLevel": DB(-6)},
    },
    "bass": {
        "state": {"waveShape1": SQUARE, "waveShape2": SINE, "filterType": 1, "voiceMode": 1, "distortionOn": True},
        "params": {"tune2": norm(-12, -36, 36), "level2": DB(-4), "pulseWidth1": norm(0.42, 0.01, 0.99),
                   "filterFreq": FREQ(58), "filterResonance": PCT(22), "filterAmount": norm(0.45, -1, 1),
                   "filterDecay": norm(0.22, 0, 60, 0.2), "filterSustain": PCT(25),
                   "ampAttack": TIME(0.003), "ampDecay": TIME(0.35), "ampSustain": PCT(75), "ampRelease": TIME(0.07),
                   "legato": norm(25, 0, 500), "distortion": 0.18, "masterLevel": DB(-4)},
    },
    "arp": {
        "state": {"waveShape1": SAW_DOWN, "waveShape2": SQUARE, "filterType": 1, "delayOn": True, "reverbOn": True},
        "params": {"tune2": norm(12, -36, 36), "level2": DB(-16), "filterFreq": FREQ(66), "filterResonance": PCT(30),
                   "filterAmount": norm(0.6, -1, 1), "filterDecay": norm(0.16, 0, 60, 0.2), "filterSustain": PCT(0),
                   "ampAttack": TIME(0.001), "ampDecay": TIME(0.32), "ampSustain": PCT(0), "ampRelease": TIME(0.22),
                   "delayMix": 0.28, "delayFeedback": norm(-9, -100, 0, 4), "reverbMix": 0.22, "reverbSize": 0.6, "masterLevel": DB(-8)},
    },
    "lead": {
        "state": {"waveShape1": SAW, "voices1": 2, "waveShape2": SQUARE, "filterType": 1, "voiceMode": 1, "delayOn": True, "reverbOn": True, "chorusOn": True},
        "params": {"detune1": norm(0.07, 0, 0.5), "level2": DB(-12), "filterFreq": FREQ(96), "filterResonance": PCT(14),
                   "ampAttack": TIME(0.015), "ampDecay": TIME(0.5), "ampSustain": PCT(78), "ampRelease": TIME(0.35),
                   "legato": norm(70, 0, 500), "delayMix": 0.2, "delayFeedback": norm(-12, -100, 0, 4),
                   "reverbMix": 0.3, "reverbSize": 0.75, "chorusMix": 0.3, "masterLevel": DB(-7)},
    },
}

# ---------------------------------------------------------------- driving the app

class App:
    def __init__(self, workspace: Path):
        exe = ROOT / "app" / "AIForMusic.exe"
        self.proc = subprocess.Popen([str(exe), "--workspace", str(workspace), "--headless",
                                      "--settings-dir", str(workspace / ".runtime/settings")])
        endpoint = workspace / ".runtime" / "session.json"
        for _ in range(200):
            if self.proc.poll() is not None:
                raise RuntimeError(f"Demo host exited with code {self.proc.returncode}")
            if endpoint.exists():
                try:
                    self.host = HostClient(endpoint)
                    self.host.call("session.get")
                    break
                except Exception:
                    pass
            time.sleep(0.1)
        else:
            self.close()
            raise RuntimeError("app did not start")
        self.warnings: list[str] = []

    def rev(self):
        return self.host.call("session.get")["result"]["revision"]

    def do(self, method, params=None, optional=False):
        r = self.host.request(method, params or {}, expected_revision=self.rev(), request_id=str(uuid.uuid4()))
        if not r.get("ok"):
            msg = f"{method}: {r.get('error')}"
            if optional:
                self.warnings.append(msg)
                return None
            raise RuntimeError(msg)
        return r.get("result")

    def read(self, method, params=None):
        r = self.host.request(method, params or {})
        if not r.get("ok"):
            raise RuntimeError(f"{method}: {r.get('error')}")
        return r.get("result")

    def close(self):
        if self.proc.poll() is not None:
            return
        self.proc.terminate()
        try:
            self.proc.wait(10)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait(10)


def main():
    dest = (ROOT / "Examples" / TITLE).resolve()
    runtime = (ROOT / ".runtime").resolve()
    if not dest.is_relative_to(ROOT) or not runtime.is_relative_to(ROOT):
        raise RuntimeError("Demo paths must stay inside the workspace")
    if dest.exists():
        raise FileExistsError(f"A demo already exists at {dest}")
    runtime.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="afm-demo-", dir=runtime) as tmp:
        generate_demo(Path(tmp), dest)


def generate_demo(tmp: Path, dest: Path):
    staged_project = tmp / "demo"
    audio = tmp / "audio"; audio.mkdir()

    print("synthesising drums and FX …")
    stems = {
        "drums-intro.wav": drums_intro(4),
        "drums-verse.wav": drums_verse(8),
        "drums-chorus.wav": drums_chorus(8),
        "drums-chorus2.wav": drums_chorus(8, tail=BAR, final=True),
        "riser.wav": riser(4),
    }
    # One shared gain for all drum stems keeps the sections' relative levels.
    drum_peak = max(np.max(np.abs(d)) for n, d in stems.items() if n.startswith("drums"))
    for name, data in stems.items():
        gain = 10 ** (-2 / 20) / drum_peak if name.startswith("drums") else 10 ** (-6 / 20) / np.max(np.abs(data))
        write_wav(audio / name, data, gain, width=0.6 if name == "riser.wav" else 0.0)

    app = App(tmp / "ws")
    try:
        app.do("project.new")
        app.do("tempo.set", {"bpm": BPM})
        app.do("timesig.set", {"numerator": 4, "denominator": 4}, optional=True)

        def track(name, kind, color, gain, pan=0.0):
            tid = app.do("track.add", {"name": name, "kind": kind, "color": color, "instrument": False})["trackId"]
            app.do("track.gain", {"trackId": tid, "db": gain})
            if pan:
                app.do("track.pan", {"trackId": tid, "pan": pan}, optional=True)
            return tid

        def synth(tid, sound):
            inst = app.do("plugin.builtin", {"trackId": tid, "type": "4osc"})["instanceId"]
            spec = SOUNDS[sound]
            app.do("plugin.state_set", {"instanceId": inst, "properties": spec["state"]}, optional=True)
            known = {p["id"] for p in app.read("plugin.parameters", {"instanceId": inst})}
            for pid, value in spec["params"].items():
                if pid in known:
                    app.do("plugin.parameter_set", {"instanceId": inst, "parameterId": pid, "normalized": float(value)})
                else:
                    app.warnings.append(f"{sound}: no parameter {pid}")
            return inst

        def clip(tid, name, bar, bars, notes):
            return app.do("midi.add", {"trackId": tid, "name": name, "startBeat": (bar - 1) * 4.0, "lengthBeats": bars * 4.0, "notes": notes})["clipId"]

        # --- tracks (top to bottom)
        drums = track("鼓组", "audio", "#ff8a3d", -5.0)
        bass = track("贝斯", "instrument", "#5c7cfa", -7.0)
        pad = track("和弦铺底", "instrument", "#a275f5", -10.0)
        arp = track("琶音", "instrument", "#36c9a0", -13.0, pan=0.18)
        lead = track("主旋律", "instrument", "#f5c542", -8.5, pan=-0.06)
        fx = track("氛围 FX", "audio", "#3fb2ef", -12.0)

        for tid, sound in ((bass, "bass"), (pad, "pad"), (arp, "arp"), (lead, "lead")):
            synth(tid, sound)
        app.do("plugin.builtin", {"trackId": drums, "type": "compressor"}, optional=True)
        app.do("plugin.builtin", {"trackId": "master", "type": "eq"}, optional=True)

        # --- audio
        for name, bar in (("drums-intro.wav", 1), ("drums-verse.wav", 5), ("drums-chorus.wav", 13), ("drums-chorus2.wav", 25)):
            app.do("audio.import", {"trackId": drums, "path": str(audio / name), "startBeat": (bar - 1) * 4.0})
        app.do("audio.import", {"trackId": fx, "path": str(audio / "riser.wav"), "startBeat": 20 * 4.0})

        # --- MIDI parts: intro 1-4, verse 5-12, chorus 13-20, break 21-24, chorus 25-32
        clip(pad, "前奏", 1, 4, pad_notes(4, 0))
        clip(pad, "主歌", 5, 8, pad_notes(8, 0))
        clip(pad, "副歌", 13, 8, pad_notes(8, 0))
        clip(pad, "间奏", 21, 4, pad_notes(4, 0))
        clip(pad, "副歌 2", 25, 8, pad_notes(8, 0))
        clip(bass, "主歌", 5, 8, bass_notes(8, 0))
        clip(bass, "副歌", 13, 8, bass_notes(8, 0, busy=True))
        clip(bass, "副歌 2", 25, 8, bass_notes(8, 0, busy=True))
        clip(arp, "前奏", 1, 4, arp_notes(4, 0, density=0.5))
        clip(arp, "主歌", 5, 8, arp_notes(8, 0))
        clip(arp, "间奏", 21, 4, arp_notes(4, 0))
        clip(arp, "副歌 2", 25, 8, arp_notes(8, 0, density=0.5))
        clip(lead, "副歌", 13, 8, melody(MELODY))
        clip(lead, "间奏", 21, 4, melody(BREAK_MELODY))
        clip(lead, "副歌 2", 25, 8, melody(MELODY, last_long=True))

        # --- automation: intro filter opens, break filter dips, ending fades out
        pad_inst = next(p["id"] for t in app.read("session.get")["tracks"] if t["id"] == pad for p in t["plugins"])
        arp_inst = next(p["id"] for t in app.read("session.get")["tracks"] if t["id"] == arp for p in t["plugins"])
        app.do("automation.set", {"trackId": arp, "param": f"{arp_inst}:filterFreq",
                                  "points": [{"beat": 0, "value": FREQ(48)}, {"beat": 16, "value": FREQ(66)}, {"beat": 80, "value": FREQ(66)},
                                             {"beat": 96, "value": FREQ(84)}, {"beat": 100, "value": FREQ(66)}]}, optional=True)
        app.do("automation.set", {"trackId": pad, "param": f"{pad_inst}:filterFreq",
                                  "points": [{"beat": 0, "value": FREQ(60)}, {"beat": 16, "value": FREQ(86)}, {"beat": 80, "value": FREQ(86)},
                                             {"beat": 88, "value": FREQ(70)}, {"beat": 96, "value": FREQ(90)}]}, optional=True)
        # Volume automation overrides the fader, so start the fade from each track's own level.
        for tid, gain in ((pad, -10.0), (lead, -8.5), (arp, -13.0), (bass, -7.0)):
            app.do("automation.set", {"trackId": tid, "param": "volume",
                                      "points": [{"beat": 0, "value": fader(gain)}, {"beat": 120, "value": fader(gain)}, {"beat": 128, "value": 0.0}]}, optional=True)

        app.do("transport.loop", {"enabled": False, "startBeat": 48.0, "endBeat": 80.0}, optional=True)
        app.do("transport.seek", {"beat": 0.0})

        # Save and render the project before making it available in Examples.
        app.do("project.save_as", {"path": str(staged_project)})
        app.do("project.save")

        job = app.do("render.start", {"startBeat": 0.0, "endBeat": 132.0})["jobId"]
        for _ in range(900):
            j = app.read("jobs.get", {"jobId": job})
            if not j["running"]:
                break
            time.sleep(0.2)
        else:
            raise TimeoutError("Demo rendering did not finish")
        result = j["result"]
        if not result.get("ok"):
            raise RuntimeError(f"Demo render failed: {result.get('error', result)}")
        if result["rms"] <= 0.0001 or result["peak"] >= 0.99999:
            raise RuntimeError(f"Demo audio is silent or clipped: {result}")
    finally:
        app.close()

    rendered_file = Path(result["path"]).resolve()
    export_folder = staged_project.resolve() / "Exports"
    if rendered_file.parent != export_folder or not rendered_file.is_file():
        raise RuntimeError(f"Demo render file is missing: {rendered_file}")
    rendered_file.rename(export_folder / "Neon Rain.wav")
    if not staged_project.resolve().is_relative_to(ROOT) or not dest.resolve().is_relative_to(ROOT):
        raise RuntimeError("Demo paths must stay inside the workspace")
    dest.parent.mkdir(parents=True, exist_ok=True)
    staged_project.rename(dest)
    result["path"] = str(dest / "Exports" / "Neon Rain.wav")
    print("render:", json.dumps(result, ensure_ascii=False))
    for w in app.warnings:
        print("warning:", w)
    print("demo written to", dest)


if __name__ == "__main__":
    main()
