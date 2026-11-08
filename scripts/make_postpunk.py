"""Build "Холодный город · 冷城" — a Russian post-punk song — through the app's command layer.

B minor, 140 BPM, 68 bars. Uses the user's plugins:
  drums  : built-in drum sampler with synthesised LinnDrum-style one-shots + step patterns
  bass   : synthesised picked-bass DI -> Neural DSP Archetype Cory Wong (D.I. console) -> chorus
  guitar : synthesised clean guitar DI -> Neural DSP Archetype Plini (clean) -> chorus
  lead   : Serum (saw + sub square, filter, chorus) -> Timeless 3
  pad    : FabFilter Twin 3
  return : FabFilter Pro-R 2;  master: Saturn 2 + Pro-L 2

    python scripts/make_postpunk.py
"""
from __future__ import annotations

import json, math, re, shutil, subprocess, sys, tempfile, time, uuid, wave
from pathlib import Path

import numpy as np
from scipy.signal import butter, lfilter, sosfilt

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "ai"))
from client import HostClient  # noqa: E402

TITLE = "Холодный город 冷城"
BPM = 140.0
SR = 48000
BEAT = 60.0 / BPM
BAR = 4 * BEAT
rng = np.random.default_rng(1987)

# ------------------------------------------------------------------ song form
# (name, first bar, bars, chord per bar)
VERSE = ["Bm", "Bm", "G", "G", "D", "D", "A", "A"]
CHORUS = ["Em", "G", "Bm", "A"] * 2
RIFF = ["Bm", "G", "D", "A"] * 2
BRIDGE = ["G", "A", "Bm", "Bm", "G", "A", "Bm", "Bm"]
FORM = [
    ("前奏", 1, RIFF), ("主歌 1", 9, VERSE + VERSE), ("副歌 1", 25, CHORUS),
    ("主歌 2", 33, VERSE), ("副歌 2", 41, CHORUS), ("桥段", 49, BRIDGE),
    ("副歌 3", 57, CHORUS), ("尾奏", 65, RIFF[:4]),
]
TOTAL_BARS = 68


def chords_from(first_bar, chords):
    return [(first_bar + i, c) for i, c in enumerate(chords)]

# ------------------------------------------------------------------ audio helpers

def env(n, decay):
    return np.exp(-np.arange(n) / SR / decay)


def hp(x, f, order=2):
    return sosfilt(butter(order, f, "highpass", fs=SR, output="sos"), x)


def lp(x, f, order=2):
    return sosfilt(butter(order, f, "lowpass", fs=SR, output="sos"), x)


def bp(x, lo, hi, order=2):
    return sosfilt(butter(order, [lo, hi], "bandpass", fs=SR, output="sos"), x)


def write_wav(path: Path, x: np.ndarray, peak=0.89):
    x = np.asarray(x, dtype=float)
    if x.ndim == 1:
        x = np.stack([x, x], axis=1)
    x = x / max(1e-9, np.max(np.abs(x))) * peak
    with wave.open(str(path), "wb") as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(SR)
        w.writeframes((np.clip(x, -1, 1) * 32767).astype("<i2").tobytes())


def midi_hz(n):
    return 440.0 * 2 ** ((n - 69) / 12)


def pluck(freq, seconds, brightness=0.5, decay=0.996, pick=0.003):
    """Karplus-Strong string with a short pick transient (vectorised via lfilter)."""
    n = int(seconds * SR)
    period = SR / freq
    N = int(period)
    frac = period - N
    burst = rng.uniform(-1, 1, N + 2)
    burst = lp(burst, 1200 + 9000 * brightness, 1)
    exc = np.zeros(n)
    exc[: len(burst)] = burst
    # y[n] = x[n] + g * ((1-frac) * y[n-N] + frac * y[n-N-1]) averaged (lowpass loop)
    a = np.zeros(N + 3)
    a[0] = 1.0
    a[N] -= decay * 0.5 * (1 - frac)
    a[N + 1] -= decay * 0.5
    a[N + 2] -= decay * 0.5 * frac
    y = lfilter([1.0], a, exc)
    click = hp(rng.standard_normal(int(pick * SR)), 2500) * np.linspace(1, 0, int(pick * SR)) * 0.25
    y[: len(click)] += click
    # gentle fade so notes end cleanly
    fade = int(0.012 * SR)
    y[-fade:] *= np.linspace(1, 0, fade)
    return y


def render_notes(notes, bars, string_fn, tail=1.5):
    """notes: (beat, pitch, length_beats, velocity 0..1)."""
    out = np.zeros(int((bars * BAR + tail) * SR))
    for beat, pitch, length, vel in notes:
        t = beat * BEAT + rng.normal(0, 0.003)        # human timing
        start = max(0, int(t * SR))
        s = string_fn(pitch, length * BEAT + 0.08) * vel
        end = min(len(out), start + len(s))
        out[start:end] += s[: end - start]
    return out


def guitar_string(pitch, seconds):
    f = midi_hz(pitch)
    body = pluck(f, max(0.25, seconds), brightness=0.75, decay=0.9975)
    # a touch of second string slightly detuned for jangle
    body += 0.35 * pluck(f * 2 ** (6 / 1200), max(0.25, seconds), brightness=0.8, decay=0.997)
    return hp(body, 90)


def bass_string(pitch, seconds):
    f = midi_hz(pitch)
    body = pluck(f, max(0.2, seconds), brightness=0.55, decay=0.9992, pick=0.004)
    body = np.tanh(body * 1.6)
    return lp(body, 3800, 2)

# ------------------------------------------------------------------ drum samples

def kick():
    n = int(0.42 * SR)
    t = np.arange(n) / SR
    f = 56 + 95 * np.exp(-t / 0.03)
    body = np.sin(2 * np.pi * np.cumsum(f) / SR) * env(n, 0.11)
    click = hp(rng.standard_normal(n), 3000) * env(n, 0.003) * 0.4
    return np.tanh((body + click) * 1.8)


def snare():
    """Linn-style snare with a baked-in gated room."""
    n = int(0.32 * SR)
    t = np.arange(n) / SR
    tone = (np.sin(2 * np.pi * 185 * t) + 0.5 * np.sin(2 * np.pi * 330 * t)) * env(n, 0.06)
    noise = bp(rng.standard_normal(n), 1500, 7500) * env(n, 0.09)
    hit = tone * 0.7 + noise
    room = bp(rng.standard_normal(n), 800, 6000) * 0.35
    gate = np.where(t < 0.22, 1.0, np.clip(1 - (t - 0.22) / 0.03, 0, 1))
    return np.tanh((hit + room * gate * (t > 0.008)) * 1.4)


def clap():
    n = int(0.3 * SR)
    noise = bp(rng.standard_normal(n), 900, 5000)
    e = np.zeros(n)
    for k, off in enumerate([0, 0.011, 0.022]):
        s = int(off * SR); e[s:] += env(n - s, 0.01 if k < 2 else 0.12)
    return noise * e


def hat(open_=False):
    n = int((0.38 if open_ else 0.06) * SR)
    t = np.arange(n) / SR
    metal = sum(np.sign(np.sin(2 * np.pi * f * t)) for f in (2950, 4170, 5320, 6600, 7950)) / 5
    x = hp(rng.standard_normal(n) * 0.6 + metal, 6800, 4)
    return x * env(n, 0.13 if open_ else 0.016)


def tom(pitch_hz):
    n = int(0.45 * SR)
    t = np.arange(n) / SR
    f = pitch_hz * (1 + 0.5 * np.exp(-t / 0.04))
    return np.sin(2 * np.pi * np.cumsum(f) / SR) * env(n, 0.2) + bp(rng.standard_normal(n), 300, 3000) * env(n, 0.02) * 0.3


def crash():
    n = int(2.2 * SR)
    t = np.arange(n) / SR
    metal = sum(np.sign(np.sin(2 * np.pi * f * t + rng.uniform(0, 6))) for f in (3300, 4710, 5880, 7020, 8450, 9300)) / 6
    return hp(rng.standard_normal(n) * 0.7 + metal * 0.5, 4200, 4) * env(n, 0.7)


PADS = {  # note: (name, generator, gain dB)
    36: ("底鼓", kick, -3.0), 38: ("军鼓", snare, -1.0), 39: ("拍手", clap, -6.0),
    42: ("闭镲", lambda: hat(False), -9.0), 46: ("开镲", lambda: hat(True), -11.0),
    45: ("低通鼓", lambda: tom(98), -3.0), 48: ("高通鼓", lambda: tom(147), -3.0), 49: ("吊镲", crash, -8.0),
}

# ------------------------------------------------------------------ drum patterns (16 steps per bar)

def bar_A(b, last=False):
    hits = []
    for s in (0, 6, 8): hits.append((36, b * 16 + s, 115 if s == 0 else 100))
    for s in (4, 12): hits.append((38, b * 16 + s, 112))
    for s in range(0, 16, 2): hits.append((42, b * 16 + s, 92 if s % 4 == 0 else 68))
    if last: hits += fill(b)
    return hits


def bar_B(b, last=False):
    hits = [(36, b * 16 + s, 118 if s == 0 else 104) for s in (0, 4, 8, 12)]
    hits += [(38, b * 16 + s, 116) for s in (4, 12)] + [(39, b * 16 + s, 80) for s in (4, 12)]
    hits += [(42, b * 16 + s, 78 if s % 2 == 0 else 52) for s in range(16) if s % 4 != 2]
    hits += [(46, b * 16 + s, 84) for s in (2, 6, 10, 14)]
    if last: hits += fill(b)
    return hits


def fill(b):
    base = b * 16
    keep = [(38, base + 12, 100), (38, base + 13, 80), (48, base + 14, 105), (45, base + 15, 110)]
    return keep


def strip_after(hits, step_from, notes=(42, 46, 38, 39)):
    return [h for h in hits if not (h[1] >= step_from and h[0] in notes)]


def make_lanes(hits):
    lanes = {}
    for note, step, vel in hits:
        lanes.setdefault(note, {})[step] = max(vel, lanes.get(note, {}).get(step, 0))
    return [{"note": n, "steps": [{"index": i, "velocity": v} for i, v in sorted(steps.items())]} for n, steps in sorted(lanes.items())]


def pattern_intro():
    hits = []
    for b in range(4):  # hats + kick pulse
        hits += [(36, b * 16, 100)] + [(42, b * 16 + s, 80 if s % 4 == 0 else 55) for s in range(0, 16, 2)]
    for b in range(4, 8):
        hits += bar_A(b, last=b == 7)
    return hits


def pattern_verse():
    hits = []
    for b in range(8):
        hits += bar_A(b, last=b == 7)
    return [h for h in hits if not (h[1] >= 7 * 16 + 12 and h[0] == 42)]


def pattern_chorus():
    hits = [(49, 0, 110)]
    for b in range(8):
        hits += bar_B(b, last=b == 7)
    return strip_after(hits, 7 * 16 + 12, notes=(42, 46, 39)) + [(38, 7 * 16 + 12, 100)]


def pattern_bridge():
    hits = []
    for b in range(4):
        hits += [(36, b * 16, 108), (36, b * 16 + 8, 96)] + [(42, b * 16 + s, 70) for s in (0, 4, 8, 12)]
    for b in range(4, 8):  # build: snare density ramps up
        step = 4 if b == 4 else 2 if b == 5 else 1
        for s in range(0, 16, step):
            hits.append((38, b * 16 + s, int(60 + 55 * ((b - 4) * 16 + s) / 63)))
        hits += [(36, b * 16 + s, 104) for s in (0, 4, 8, 12)]
    return hits


def pattern_outro():
    return [(49, 0, 115), (36, 0, 118)] + [(42, 16 * b, 60) for b in range(1, 4)]

# ------------------------------------------------------------------ musical parts
PAD_VOICING = {"Bm": [59, 62, 66], "G": [59, 62, 67], "D": [57, 62, 66], "A": [57, 61, 64], "Em": [59, 64, 67]}
BASS_ROOT = {"Bm": 47, "G": 43, "D": 38 + 12, "A": 45, "Em": 40 + 12}
MINOR = {"Bm", "Em"}
RIFF_NOTES = {
    "Bm": [71, 78, 74, 78, 71, 78, 74, 78], "G": [71, 79, 74, 79, 71, 79, 74, 79],
    "D": [69, 78, 74, 78, 69, 78, 74, 78], "A": [69, 76, 73, 76, 69, 76, 73, 76],
    "Em": [71, 79, 76, 79, 71, 79, 76, 79],
}
VERSE_LEAD = [  # (bar, beat, pitch, len) over Bm Bm G G D D A A
    (0, 0, 59, 1), (0, 1, 59, .5), (0, 1.5, 61, .5), (0, 2, 62, 1), (0, 3, 61, 1), (1, 0, 59, 3),
    (2, 0, 59, 1), (2, 1, 59, .5), (2, 1.5, 61, .5), (2, 2, 62, 1), (2, 3, 64, 1), (3, 0, 62, 3),
    (4, 0, 66, 1), (4, 1, 64, .5), (4, 1.5, 62, .5), (4, 2, 64, 1), (4, 3, 62, 1), (5, 0, 61, 1), (5, 1, 62, 2),
    (6, 0, 61, 1), (6, 1, 61, .5), (6, 1.5, 59, .5), (6, 2, 57, 1), (6, 3, 61, 1), (7, 0, 59, 3),
]
CHORUS_LEAD = [  # over Em G Bm A Em G Bm A
    (0, 0, 71, 1), (0, 1, 71, .5), (0, 1.5, 69, .5), (0, 2, 67, 1), (0, 3, 64, 1),
    (1, 0, 74, 2), (1, 2, 71, 1), (1, 3, 67, 1),
    (2, 0, 66, 1.5), (2, 1.5, 67, .5), (2, 2, 69, 1), (2, 3, 71, 1),
    (3, 0, 69, 2), (3, 2, 64, 2),
    (4, 0, 71, 1), (4, 1, 71, .5), (4, 1.5, 69, .5), (4, 2, 67, 1), (4, 3, 71, 1),
    (5, 0, 74, 1.5), (5, 1.5, 76, .5), (5, 2, 74, 1), (5, 3, 71, 1),
    (6, 0, 74, 2), (6, 2, 73, 1), (6, 3, 71, 1),
    (7, 0, 73, 2), (7, 2, 69, 2),
]


def N(pitch, start, length, vel):
    return {"pitch": int(pitch), "startBeat": round(float(start), 4), "lengthBeats": round(float(length), 4), "velocity": int(vel)}


def lead_notes(melody, octave=0, last_long=False):
    out = [N(p + 12 * octave, b * 4 + beat, ln * 0.96, 96 if beat == 0 else 84 + int(rng.integers(-6, 6))) for b, beat, p, ln in melody]
    if last_long:  # let the final note ring to the end of the 8-bar clip
        out[-1]["lengthBeats"] = round(32.0 - out[-1]["startBeat"], 4)
    return out


def pad_notes(chords):
    out = []
    for i, c in enumerate(chords):
        for k, p in enumerate(PAD_VOICING[c]):
            out.append(N(p, i * 4, 3.98, 70 - k * 4))
    return out


def bass_part(chords, style):
    notes = []
    for i, c in enumerate(chords):
        r = BASS_ROOT[c]
        o = i * 4
        if style == "verse":
            seq = [r, r, r + 12, r, r + 7, r, r + 12, r + (10 if c in MINOR else 7)]
        elif style == "chorus":
            seq = [r] * 6 + [r + 12, r + 7]
        else:  # bridge: long notes
            notes.append((o, r, 1.9, 0.95)); notes.append((o + 2, r, 1.9, 0.85)); continue
        for k, p in enumerate(seq):
            notes.append((o + k * 0.5, p, 0.45, 1.0 if k % 2 == 0 else 0.82))
    return notes


def riff_part(chords, softer=False):
    notes = []
    for i, c in enumerate(chords):
        for k, p in enumerate(RIFF_NOTES[c]):
            vel = (0.95 if k % 2 == 0 else 0.75) * (0.7 if softer else 1.0)
            notes.append((i * 4 + k * 0.5, p, 0.9, vel))
    return notes

# ------------------------------------------------------------------ app driver

class App:
    def __init__(self, workspace: Path):
        settings = workspace / "settings"
        self.proc = subprocess.Popen([str(ROOT / "app" / "AIForMusic.exe"), "--workspace", str(workspace), "--headless", "--settings-dir", str(settings)])
        for _ in range(300):
            try:
                self.host = HostClient(workspace / ".runtime" / "session.json"); self.host.call("session.get"); break
            except Exception:
                time.sleep(0.1)
        else:
            raise RuntimeError("app did not start")
        self.params: dict[str, list] = {}

    def s(self):
        return self.host.call("session.get")["result"]

    def do(self, method, params=None):
        r = self.host.request(method, params or {}, expected_revision=self.s()["revision"], request_id=str(uuid.uuid4()))
        if not r.get("ok"):
            raise RuntimeError(f"{method}: {r.get('error')}")
        return r.get("result")

    def read(self, method, params=None):
        r = self.host.request(method, params or {})
        if not r.get("ok"):
            raise RuntimeError(f"{method}: {r.get('error')}")
        return r.get("result")

    def wait_ready(self, inst, timeout=40):
        for _ in range(int(timeout / 0.2)):
            for t in self.s()["tracks"] + [{"plugins": self.s()["master"]["plugins"]}]:
                for p in t["plugins"]:
                    if p["id"] == inst and (p["ready"] or p["error"]):
                        if p["error"]: raise RuntimeError(p["error"])
                        return
            time.sleep(0.2)
        raise RuntimeError("plugin not ready")

    # --- parameters by display name / display value
    def _param(self, inst, name):
        if inst not in self.params:
            self.params[inst] = self.read("plugin.parameters", {"instanceId": inst})
        for p in self.params[inst]:
            if p["name"] == name:
                return p
        raise KeyError(f"{name} not found")

    def _set(self, inst, pid, norm):
        return self.do("plugin.parameter_set", {"instanceId": inst, "parameterId": pid, "normalized": float(min(1, max(0, norm)))})

    def set(self, inst, name, value):
        """value: str -> pick the enum option whose text starts with it; number -> match the displayed number."""
        p = self._param(inst, name)
        if isinstance(value, str):
            want = value.lower()
            for i in range(0, 201):
                r = self._set(inst, p["id"], i / 200)
                if r["text"].strip().lower().startswith(want):
                    return r["text"]
            raise ValueError(f"{name}: option {value} not found")
        lo, hi, best = 0.0, 1.0, None
        def num(text):
            # Plugins switch display units (ms <-> sec, Hz <-> kHz); compare in seconds / Hz.
            t = text.strip()
            if "INF" in t.upper(): return -1e9 if "-" in t else 1e9
            m = re.search(r"-?\d+(\.\d+)?", t.replace(",", ""))
            v = float(m.group(0)) if m else 0.0
            if t.endswith("ms") or " ms" in t: return v / 1000
            if "kHz" in t: return v * 1000
            return v
        v_lo, v_hi = num(self._set(inst, p["id"], 0.0)["text"]), num(self._set(inst, p["id"], 1.0)["text"])
        increasing = v_hi >= v_lo
        for _ in range(22):
            mid = (lo + hi) / 2
            v = num(self._set(inst, p["id"], mid)["text"])
            best = mid
            if (v < value) == increasing: lo = mid
            else: hi = mid
        text = self._set(inst, p["id"], best)["text"]
        if abs(num(text) - value) > max(0.02 * abs(value), 1e-3):
            # Stepped parameters (octaves, voice counts) can fall between steps: take the closest option.
            cands = [(abs(num(self._set(inst, p["id"], i / 100)["text"]) - value), i / 100) for i in range(101)]
            text = self._set(inst, p["id"], min(cands)[1])["text"]
        return text

    def set_norm(self, inst, name, normalized):
        return self._set(inst, self._param(inst, name)["id"], normalized)["text"]

    def close(self):
        self.proc.terminate()
        try: self.proc.wait(10)
        except subprocess.TimeoutExpired: self.proc.kill()

# ------------------------------------------------------------------ main

def main():
    dest = ROOT / "Examples" / TITLE
    tmp = Path(tempfile.mkdtemp(prefix="afm-postpunk-"))
    audio = tmp / "audio"; audio.mkdir()
    ws = tmp / "ws"; (ws / ".runtime").mkdir(parents=True)
    shutil.copy(ROOT / ".runtime" / "plugins.xml", ws / ".runtime" / "plugins.xml")

    print("synthesising drum one-shots and DI tracks …")
    for note, (name, gen, _) in PADS.items():
        write_wav(audio / f"pad-{note}.wav", gen(), peak=0.95)
    sections = {name: (bar, chords) for name, bar, chords in FORM}
    guitar_takes = {  # section -> (start bar, notes, bars)
        "前奏": (5, riff_part(RIFF[:4]), 4),
        "主歌 1b": (17, riff_part(VERSE, softer=True), 8),
        "副歌 1": (25, riff_part(CHORUS), 8),
        "主歌 2": (33, riff_part(VERSE, softer=True), 8),
        "副歌 2": (41, riff_part(CHORUS), 8),
        "副歌 3": (57, riff_part(CHORUS), 8),
        "尾奏": (65, riff_part(RIFF[:4]), 4),
    }
    bass_takes = {
        "前奏": (1, bass_part(RIFF, "verse"), 8),
        "主歌 1": (9, bass_part(VERSE + VERSE, "verse"), 16),
        "副歌 1": (25, bass_part(CHORUS, "chorus"), 8),
        "主歌 2": (33, bass_part(VERSE, "verse"), 8),
        "副歌 2": (41, bass_part(CHORUS, "chorus"), 8),
        "桥段": (49, bass_part(BRIDGE, "bridge"), 8),
        "副歌 3": (57, bass_part(CHORUS, "chorus"), 8),
    }
    files = []
    for kind, takes, fn in (("guitar", guitar_takes, guitar_string), ("bass", bass_takes, bass_string)):
        for name, (bar, notes, bars) in takes.items():
            path = audio / f"{kind}-{bar:02d}.wav"
            write_wav(path, render_notes(notes, bars, fn, tail=2.0 if name == "尾奏" else 0.6), peak=0.8)
            files.append((kind, name, bar, path))

    app = App(ws)
    log = {}
    try:
        app.do("project.new")
        app.do("tempo.set", {"bpm": BPM})
        plugins = {p["name"]: p for p in app.read("plugins.list")}

        def track(name, kind, color, gain, pan=0.0):
            tid = app.do("track.add", {"name": name, "kind": kind, "color": color, "instrument": False})["trackId"]
            app.do("track.gain", {"trackId": tid, "db": gain})
            if pan: app.do("track.pan", {"trackId": tid, "pan": pan})
            return tid

        def vst(tid, name):
            inst = app.do("plugin.load", {"trackId": tid, "pluginId": plugins[name]["id"]})["instanceId"]
            app.wait_ready(inst)
            return inst

        # ---- tracks
        drums = app.do("plugin.builtin", {"type": "drum_rack", "newTrack": True, "name": "鼓机"})["trackId"]
        app.do("track.color", {"trackId": drums, "color": "#f2555a"}); app.do("track.gain", {"trackId": drums, "db": -6.5})
        bass = track("贝斯", "audio", "#5c7cfa", 1.0)
        gtr = track("吉他", "audio", "#36c9a0", 0.0, pan=0.22)
        lead = track("主旋律 · Serum", "instrument", "#f5c542", 2.0, pan=-0.08)
        pad = track("铺底 · Twin 3", "instrument", "#a275f5", -3.0)
        verb = app.do("track.add", {"name": "混响 · Pro-R 2", "kind": "return", "color": "#9aa3ad"})["trackId"]

        # ---- drum sampler pads
        for note, (name, _, gain) in PADS.items():
            app.do("drum.pad_set", {"trackId": drums, "note": note, "path": str(audio / f"pad-{note}.wav"), "name": name, "gainDb": gain,
                                     **({"choke": 1} if note in (42, 46) else {})})

        # ---- drum patterns + placement
        pats = {}
        for key, name, hits, bars in (("intro", "前奏", pattern_intro(), 8), ("verse", "主歌", pattern_verse(), 8),
                                      ("chorus", "副歌", pattern_chorus(), 8), ("bridge", "桥段", pattern_bridge(), 8),
                                      ("outro", "尾奏", pattern_outro(), 4)):
            pats[key] = app.do("drum.pattern_save", {"name": name, "stepCount": bars * 16, "stepBeats": 0.25, "swing": 0.0,
                                                     "lanes": make_lanes(hits)})["id"]
        for key, bar in (("intro", 1), ("verse", 9), ("verse", 17), ("chorus", 25), ("verse", 33), ("chorus", 41),
                         ("bridge", 49), ("chorus", 57), ("outro", 65)):
            app.do("drum.pattern_place", {"patternId": pats[key], "trackId": drums, "startBeat": (bar - 1) * 4.0})

        # ---- audio DI
        for kind, name, bar, path in files:
            tid = gtr if kind == "guitar" else bass
            cid = app.do("audio.import", {"trackId": tid, "path": str(path), "startBeat": (bar - 1) * 4.0})["clipId"]
            app.do("clip.rename", {"clipId": cid, "name": name})

        # ---- MIDI parts
        def clip(tid, name, bar, bars, notes):
            app.do("midi.add", {"trackId": tid, "name": name, "startBeat": (bar - 1) * 4.0, "lengthBeats": bars * 4.0, "notes": notes})
        clip(lead, "主歌 1", 9, 16, lead_notes(VERSE_LEAD) + [dict(n, startBeat=n["startBeat"] + 32) for n in lead_notes(VERSE_LEAD)])
        clip(lead, "副歌 1", 25, 8, lead_notes(CHORUS_LEAD))
        clip(lead, "主歌 2", 33, 8, lead_notes(VERSE_LEAD))
        clip(lead, "副歌 2", 41, 8, lead_notes(CHORUS_LEAD))
        clip(lead, "副歌 3", 57, 8, lead_notes(CHORUS_LEAD, last_long=True))
        for name, bar, chords in FORM:
            if name in ("前奏",):
                clip(pad, name, 5, 4, pad_notes(chords[:4]))
            elif name != "尾奏":
                clip(pad, name, bar, len(chords), pad_notes(chords))
            else:
                clip(pad, name, bar, 4, pad_notes(chords))

        # ---- sound design
        log["bass"] = {}
        cw = vst(bass, "Archetype Cory Wong")
        for k, v in (("Amp Type", "D.I."), ("The Fourth Position Compressor Active", "Active"),
                     ("The Fourth Position Compressor Compression", 0.55), ("D.I. Funk Console Tube Saturation", 0.6),
                     ("D.I. Funk Console Lows Gain", 2.0), ("D.I. Funk Console Highs Gain", 1.5), ("Cab Active", "Inactive")):
            log["bass"][k] = app.set(cw, k, v)
        app.do("plugin.builtin", {"trackId": bass, "type": "chorus"})

        log["guitar"] = {}
        pl = vst(gtr, "Archetype Plini")
        for k, v in (("Amp Type", "Clean"), ("Compressor Active", "Active"), ("Clean Gain", 0.35), ("Clean Bright", "On"),
                     ("Clean Treble", 0.62), ("Delay Active", "Active"), ("Delay Sync Note", "1/8D"), ("Delay Dry/Wet", 0.22),
                     ("Delay Feedback", 0.3), ("Reverb Active", "Active"), ("Reverb Dry/Wet", 0.28), ("Reverb Time", 3500)):
            try: log["guitar"][k] = app.set(pl, k, v)
            except Exception as e: log["guitar"][k] = f"skip: {e}"
        app.do("plugin.builtin", {"trackId": gtr, "type": "chorus"})

        log["lead"] = {}
        sr = vst(lead, "Serum")  # FabFilter One renders silence on this machine (unlicensed), so Serum plays the lead
        for k, v in (("A Unison", 2), ("A UniDet", 0.12), ("Osc B On", "on"), ("B Octave", -1), ("B Vol", 55),
                     ("Filter On", "on"), ("Fil Cutoff", 2200), ("Fil Reso", 18),
                     ("Env1 Sus", -5), ("Cho Enable", "on"), ("Cho_Wet", 35), ("MasterVol", 80)):
            try: log["lead"][k] = app.set(sr, k, v)
            except Exception as e: log["lead"][k] = f"skip: {e}"
        # Serum prints sub-second times in ms without a unit and longer ones in seconds, so set these by position
        for k, n in (("Env1 Atk", 0.17), ("Env1 Dec", 0.45), ("Env1 Rel", 0.385)):
            log["lead"][k] = app.set_norm(sr, k, n)
        tl = vst(lead, "Timeless 3")
        for k, v in (("Mix", 22), ("Feedback", 38)):
            try: log["lead"][f"Timeless {k}"] = app.set(tl, k, v)
            except Exception as e: log["lead"][f"Timeless {k}"] = f"skip: {e}"

        log["pad"] = {}
        tw = vst(pad, "Twin 3")
        for k, v in (("Filter 1 Freq", 1300), ("Osc 1 Detune", -0.12), ("Osc 2 Detune", 0.14), ("Unison Voices", 3),
                     ("Chorus Amount", 45), ("Reverb Amount", 30), ("Delay Amount", 8)):
            try: log["pad"][k] = app.set(tw, k, v)
            except Exception as e: log["pad"][k] = f"skip: {e}"

        rv = vst(verb, "Pro-R 2")
        log["reverb"] = {k: app.set(rv, k, v) for k, v in (("Mix", 100), ("Space", 2.8), ("Brightness", -10), ("Predelay", 0.018))}
        for tid, db in ((gtr, -12.0), (lead, -9.0), (pad, -14.0), (drums, -20.0)):
            app.do("routing.send_set", {"trackId": tid, "returnId": verb, "db": db})

        # ---- master
        sat = app.do("plugin.load", {"trackId": "master", "pluginId": plugins["Saturn 2"]["id"]})["instanceId"]; app.wait_ready(sat)
        log["master"] = {"Saturn Drive": app.set(sat, "Band 1 Drive", 12), "Saturn Style": app.set(sat, "Band 1 Style", "Warm Tape")}
        lim = app.do("plugin.load", {"trackId": "master", "pluginId": plugins["Pro-L 2"]["id"]})["instanceId"]; app.wait_ready(lim)
        log["master"]["Pro-L Gain"] = app.set(lim, "Gain", 7.0)
        log["master"]["Pro-L Out"] = app.set(lim, "Output Level", -1.0)
        app.do("track.gain", {"trackId": "master", "db": 0.0})  # Tracktion's default master fader sits at -3 dB

        # ---- markers / loop on the first chorus, back to start
        app.do("transport.loop", {"enabled": False, "startBeat": 96.0, "endBeat": 128.0})
        app.do("transport.seek", {"beat": 0.0})

        if dest.exists(): shutil.rmtree(dest)
        dest.mkdir(parents=True)
        app.do("project.save_as", {"path": str(dest)})
        app.do("project.save")

        seconds = TOTAL_BARS * BAR + 3
        job = app.do("render.start", {"seconds": seconds, "startBeat": 0.0, "endBeat": TOTAL_BARS * 4.0 + 6})["jobId"]
        for _ in range(3000):
            j = app.read("jobs.get", {"jobId": job})
            if not j["running"]: break
            time.sleep(0.2)
        log["render"] = j["result"]
    finally:
        app.close()
    (dest / "make_log.json").write_text(json.dumps(log, ensure_ascii=False, indent=1), encoding="utf-8")
    print(json.dumps(log.get("render"), ensure_ascii=False))
    print("written to", dest)


if __name__ == "__main__":
    main()
