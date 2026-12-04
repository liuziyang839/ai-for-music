"""Turn a checked TOMI plan into one native batch.apply (one undo step).

Retrieval ranks library candidates instead of picking at random (the TOMI paper
samples randomly from matching rows). MIDI clips are generated here from the
clip features, and repeated sections become linked multi-track patterns, so
editing notes in one Verse1 updates every Verse1.
"""
from __future__ import annotations

import hashlib
import math
import re
from dataclasses import dataclass, field
from typing import Any, Callable

try:
    from .tomi import (AudioClip, FX_AUDIO, ONE_SHOT_AUDIO, MidiClip, Plan, STEPS_PER_BAR, audible_segments,
                       drum_hits, expand_actions)
except ImportError:  # running as a script from ai/
    from tomi import (AudioClip, FX_AUDIO, ONE_SHOT_AUDIO, MidiClip, Plan, STEPS_PER_BAR, audible_segments,  # type: ignore
                      drum_hits, expand_actions)

STEP_BEATS = 0.25  # 4/4: 16 steps per 4-beat bar
BAR_BEATS = 4.0
PITCH_CLASSES = {"c": 0, "c#": 1, "db": 1, "d": 2, "d#": 3, "eb": 3, "e": 4, "f": 5, "f#": 6, "gb": 6, "g": 7,
                 "g#": 8, "ab": 8, "a": 9, "a#": 10, "bb": 10, "b": 11, "b#": 0, "cb": 11, "e#": 5, "fb": 4}
PITCH_NAMES = ("C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B")
SCALES = {"major": (0, 2, 4, 5, 7, 9, 11), "minor": (0, 2, 3, 5, 7, 8, 10), "dorian": (0, 2, 3, 5, 7, 9, 10),
          "mixolydian": (0, 2, 4, 5, 7, 9, 10), "phrygian": (0, 1, 3, 5, 7, 8, 10), "lydian": (0, 2, 4, 6, 7, 9, 11)}
TONAL_AUDIO = {"Keys", "AcousticGuitar", "ElectricGuitar", "MutedGuitar", "BassGuitar", "String", "Horn", "Bass", "Bass808",
               "Melody", "Vocal", "Arp", "Stab", "Texture", "Ambiance", "ReversedSynth", "ReversedVocal", "ReversedGuitar",
               "ReverseSynth"}
CATEGORY_FOR_TYPE = {
    "Kick": ["kick"], "Snare": ["snare"], "Clap": ["clap"], "Snap": ["clap", "perc"], "ClosedHihat": ["hihat_closed"],
    "OpenHihat": ["hihat_open"], "Rides": ["ride"], "Cymbal": ["crash", "cymbal"], "Percussion": ["perc", "tom"],
    "DrumFill": ["fill", "loop_drum"], "Breakbeat": ["loop_drum"], "Drummer": ["loop_drum"], "DrumTop": ["loop_drum"],
    "DrumFull": ["loop_drum"], "BuildUp": ["fill", "fx", "loop_drum"], "Foley": ["perc", "fx", "other"],
    "Texture": ["loop_melodic", "synth", "fx"], "Ambiance": ["fx", "loop_melodic", "other"], "Noise": ["fx"],
    "Bass": ["bass", "loop_melodic"], "Bass808": ["808", "bass"], "BassGuitar": ["bass", "guitar"],
    "Keys": ["keys", "loop_melodic"], "AcousticGuitar": ["guitar", "loop_melodic"], "ElectricGuitar": ["guitar", "loop_melodic"],
    "MutedGuitar": ["guitar", "loop_melodic"], "String": ["strings", "loop_melodic"], "Horn": ["brass", "loop_melodic"],
    "Melody": ["synth", "loop_melodic"], "Arp": ["synth", "loop_melodic"], "Stab": ["synth", "brass", "loop_melodic"],
    "Vocal": ["vocal"], "ReversedVocal": ["vocal", "fx"], "ReversedGuitar": ["guitar", "fx"],
    "ReversedSynth": ["fx", "synth"], "ReverseSynth": ["fx", "synth"], "ReverseCymbal": ["fx", "crash", "cymbal"],
    "SweepUp": ["fx"], "SweepDown": ["fx"], "Riser": ["fx"], "Impact": ["fx"], "SubDrop": ["fx", "808"],
}
TYPE_WORDS = {
    "Kick": ["kick", "bd"], "Snare": ["snare", "sd"], "Clap": ["clap"], "Snap": ["snap"], "ClosedHihat": ["hat", "hh", "closed"],
    "OpenHihat": ["open", "oh"], "Rides": ["ride"], "Cymbal": ["crash", "cymbal"], "Percussion": ["perc", "shaker", "conga", "bongo", "tom"],
    "DrumFill": ["fill"], "Breakbeat": ["break"], "Drummer": ["drum"], "DrumTop": ["top"], "DrumFull": ["drum", "beat", "full"],
    "BuildUp": ["build", "snare roll", "roll"], "Foley": ["foley"], "Texture": ["texture", "pad", "drone", "atmos"],
    "Ambiance": ["ambience", "ambiance", "atmos"], "Noise": ["noise", "white"], "Bass": ["bass"], "Bass808": ["808"],
    "BassGuitar": ["bass"], "Keys": ["keys", "piano", "rhodes", "organ", "chord"], "AcousticGuitar": ["acoustic", "guitar"],
    "ElectricGuitar": ["guitar", "gtr"], "MutedGuitar": ["muted", "guitar"], "String": ["string", "violin", "cello"],
    "Horn": ["horn", "brass", "trumpet", "sax"], "Melody": ["lead", "melody", "pluck", "synth"], "Arp": ["arp"],
    "Stab": ["stab"], "Vocal": ["vocal", "vox", "chant"], "ReversedVocal": ["vocal", "vox", "rev"], "ReversedGuitar": ["guitar", "rev"],
    "ReversedSynth": ["rev", "reverse"], "ReverseSynth": ["rev", "reverse"], "ReverseCymbal": ["reverse", "cymbal", "crash"],
    "SweepUp": ["sweep", "up", "uplift"], "SweepDown": ["sweep", "down", "downlift"], "Riser": ["riser", "rise", "uplift"],
    "Impact": ["impact", "boom", "hit"], "SubDrop": ["sub", "drop"],
}
DRUM_NOTES = {"Kick": 36, "Snare": 38, "Clap": 39, "Snap": 40, "ClosedHihat": 42, "OpenHihat": 46, "Cymbal": 49, "Rides": 51,
              "Percussion": 54}
SECTION_COLORS = {"Intro": "#5a7fe0", "Verse": "#3fa9d8", "PreChorus": "#9b6ee0", "Chorus": "#e8913a", "Bridge": "#3fbf9a",
                  "Outro": "#8b8f99"}
ROLE_WORDS = {
    "Chord": ["piano", "pn", "keys", "pad", "pd", "string", "st", "chord", "ep", "rhodes", "organ", "suitcase"],
    "Composite": ["piano", "pn", "keys", "ep", "rhodes"],
    "Bass": ["bass", "bs", "808", "sub"],
    "Melody": ["lead", "ld", "pl", "pluck", "bell", "bl", "melody", "synth"],
    "Arp": ["arp", "pl", "pluck", "seq"],
}


class BuildError(RuntimeError):
    pass


def parse_key(text: str | None) -> tuple[int, str] | None:
    if not text:
        return None
    match = re.fullmatch(r"\s*([A-Ga-g])([#b]?)\s*(m|min|minor|maj|major|dorian|mixolydian|phrygian|lydian)?\s*", text)
    if not match:
        raise BuildError(f"Unrecognised key {text!r}; use for example 'A minor' or 'F# major'")
    root = PITCH_CLASSES[(match.group(1) + match.group(2)).lower()]
    mode = (match.group(3) or "major").lower()
    scale = {"m": "minor", "min": "minor", "maj": "major"}.get(mode, mode)
    return root, scale


def library_key(text: str | None) -> tuple[int, str] | None:
    if not text:
        return None
    try:
        root, scale = parse_key(text[:-1] + " minor" if text.endswith("m") and len(text) <= 3 else text)
    except (BuildError, KeyError):
        return None
    return root, scale


def _seed(*parts: Any) -> int:
    return int.from_bytes(hashlib.sha1("|".join(map(str, parts)).encode("utf-8")).digest()[:4], "little")


class Rng:
    """Small deterministic generator (xorshift) so plans render the same way every time."""

    def __init__(self, seed: int):
        self.state = (seed or 0x9E3779B9) & 0xFFFFFFFF

    def next(self) -> int:
        x = self.state
        x ^= (x << 13) & 0xFFFFFFFF
        x ^= x >> 17
        x ^= (x << 5) & 0xFFFFFFFF
        self.state = x & 0xFFFFFFFF
        return self.state

    def choice(self, items):
        return items[self.next() % len(items)]

    def chance(self, p: float) -> bool:
        return (self.next() % 10000) < p * 10000


# ---------------------------------------------------------------------------
# Harmony helpers

@dataclass(frozen=True)
class Key:
    root: int
    scale: str

    @property
    def steps(self) -> tuple[int, ...]:
        return SCALES.get(self.scale, SCALES["major"])

    def degree_pc(self, degree: int, offset: int = 0) -> int:
        steps = self.steps
        index = degree - 1 + offset
        return (self.root + steps[index % 7] + 12 * (index // 7)) % 12

    def triad(self, degree: int) -> tuple[int, int, int]:
        return self.degree_pc(degree), self.degree_pc(degree, 2), self.degree_pc(degree, 4)

    def quality(self, degree: int) -> str:
        root, third, fifth = self.triad(degree)
        a, b = (third - root) % 12, (fifth - root) % 12
        if a == 4 and b == 7:
            return "major"
        if a == 3 and b == 7:
            return "minor"
        if a == 3 and b == 6:
            return "diminished"
        return "augmented"

    def scale_pitches(self, low: int, high: int) -> list[int]:
        allowed = {(self.root + step) % 12 for step in self.steps}
        return [pitch for pitch in range(low, high + 1) if pitch % 12 in allowed]


def default_roots(key: Key) -> tuple[int, ...]:
    return (1, 6, 3, 7) if key.scale in ("minor", "dorian", "phrygian") else (1, 5, 6, 4)


def degree_timeline(roots: tuple[int, ...] | None, bars: int, key: Key) -> list[tuple[int, int, int]]:
    """(start_step, end_step, degree) spans across a clip of `bars` bars."""
    roots = roots or default_roots(key)
    total = bars * STEPS_PER_BAR
    spans = []
    for index, degree in enumerate(roots):
        start = round(index * total / len(roots))
        end = round((index + 1) * total / len(roots))
        if end > start:
            spans.append((start, end, degree))
    return spans


def _place(pcs: tuple[int, ...], low: int, high: int, previous: list[int] | None) -> list[int]:
    """Close-position voicing of the pitch classes nearest the previous voicing (or the range centre)."""
    centre = sum(previous) / len(previous) if previous else (low + high) / 2
    best, best_cost = None, None
    for inversion in range(len(pcs)):
        order = pcs[inversion:] + pcs[:inversion]
        for octave in range(low // 12 - 1, high // 12 + 1):
            voicing, pitch = [], octave * 12 + order[0]
            for pc in order:
                while pitch % 12 != pc:
                    pitch += 1
                voicing.append(pitch)
                pitch += 1
            if voicing[0] < low or voicing[-1] > high:
                continue
            cost = (sum(abs(a - b) for a, b in zip(sorted(previous), voicing)) if previous and len(previous) == len(voicing)
                    else abs(sum(voicing) / len(voicing) - centre) * len(voicing))
            if best_cost is None or cost < best_cost:
                best, best_cost = voicing, cost
    return best or [low + pc for pc in pcs]


CHORD_RHYTHMS = {
    "Plain": [[(0, 16)]],
    "Normal": [[(0, 6), (6, 4), (10, 6)], [(0, 8), (8, 8)], [(0, 3), (3, 5), (8, 3), (11, 5)]],
    "Fast": [[(i, 1.5) for i in range(0, 16, 2)], [(2, 1.5), (6, 1.5), (10, 1.5), (14, 1.5)], [(0, 1.5), (3, 1.5), (6, 2), (10, 1.5), (12, 3)]],
    "Rapid": [[(i, 0.8) for i in range(16)]],
}
BASS_RHYTHMS = {
    "Plain": [[(0, 16)]],
    "Normal": [[(0, 4), (6, 2), (8, 4), (14, 2)], [(0, 6), (6, 2), (8, 8)], [(0, 3), (3, 3), (6, 2), (8, 3), (11, 3), (14, 2)]],
    "Fast": [[(i, 1.6) for i in range(0, 16, 2)], [(0, 1.6), (2, 1.6), (3, 0.8), (6, 1.6), (8, 1.6), (10, 1.6), (11, 0.8), (14, 1.6)]],
    "Rapid": [[(i, 0.9) for i in range(16)]],
}


def _note(pitch: int, step: float, length_steps: float, velocity: int) -> dict[str, Any]:
    return {"pitch": int(pitch), "startBeat": round(step * STEP_BEATS, 6),
            "lengthBeats": round(max(0.05, length_steps * STEP_BEATS), 6), "velocity": int(max(1, min(127, velocity)))}


def _rhythmic(spans, bars: int, template, make_notes) -> list[dict[str, Any]]:
    notes = []
    for bar in range(bars):
        for onset, length in template:
            step = bar * STEPS_PER_BAR + onset
            for start, end, degree in spans:
                if start <= step < end:
                    notes.extend(make_notes(degree, step, min(length, end - step), onset))
                    break
    return notes


def generate_midi(clip: MidiClip, key: Key, dependent: MidiClip | None = None) -> list[dict[str, Any]]:
    """Notes (clip-relative beats) for a TOMI MIDI clip."""
    rng = Rng(_seed(clip.name, clip.midi_type, clip.bars, clip.groove, clip.roots))
    bars, total = clip.bars, clip.bars * STEPS_PER_BAR
    if clip.midi_type == "Bass":
        source = dependent if dependent is not None else clip
        source_spans = degree_timeline(source.roots, source.bars, key)
        source_total = source.bars * STEPS_PER_BAR
        spans = []
        for offset in range(0, total, source_total):
            spans += [(offset + a, min(total, offset + b), d) for a, b, d in source_spans if offset + a < total]
        template = rng.choice(BASS_RHYTHMS[clip.groove])

        def bass_notes(degree, step, length, onset):
            pc = key.degree_pc(degree)
            pitch = 36 + pc if pc >= 4 else 48 + pc
            if clip.groove == "Fast" and onset % 4 == 2 and rng.chance(0.35):
                pitch += 12
            return [_note(pitch, step, length * 0.95, 104 if onset % 8 == 0 else 92)]
        return _rhythmic(spans, bars, template, bass_notes)

    spans = degree_timeline(clip.roots, bars, key)
    if clip.midi_type in ("Chord", "Composite"):
        template = rng.choice(CHORD_RHYTHMS[clip.groove])
        voicings: dict[int, list[int]] = {}
        previous: list[int] | None = None
        for start, _, degree in spans:
            if start not in voicings:
                previous = _place(key.triad(degree), 55, 76, previous)
                voicings[start] = previous

        def chord_notes(degree, step, length, onset):
            span_start = max(a for a, b, d in spans if a <= step)
            velocity = 92 if onset in (0, 8) else 80
            out = [_note(p, step, length * 0.96, velocity) for p in voicings[span_start]]
            if clip.midi_type == "Composite" and (onset == 0 or step == span_start):
                pc = key.degree_pc(degree)
                out.append(_note(36 + pc if pc >= 4 else 48 + pc, step, min(length, 8) * 0.95, 96))
            return out
        return _rhythmic(spans, bars, template, chord_notes)

    if clip.midi_type == "Arp":
        rate = {"Plain": 4, "Normal": 2, "Fast": 1, "Rapid": 1}[clip.groove]
        span_oct = 2 if clip.groove == "Rapid" else 1
        notes, previous = [], None
        pattern = rng.choice(["up", "updown", "up"])
        for start, end, degree in spans:
            base = _place(key.triad(degree), 60, 76, previous)
            previous = base
            pool = base + [p + 12 for p in base][: (3 if span_oct == 2 else 1)]
            order = pool + pool[-2:0:-1] if pattern == "updown" and len(pool) > 2 else pool
            for index, step in enumerate(range(start, end, rate)):
                notes.append(_note(order[index % len(order)], step, rate * 0.85, 96 if step % 4 == 0 else 82))
        return notes

    # Melody: a two-bar motif, answered and varied across the clip.
    density = {"Plain": 0.25, "Normal": 0.45, "Fast": 0.65, "Rapid": 0.85}[clip.groove]
    grid = {"Plain": 4, "Normal": 2, "Fast": 2, "Rapid": 1}[clip.groove]
    motif_steps = min(total, 2 * STEPS_PER_BAR)
    onsets = [0] + [s for s in range(grid, motif_steps, grid) if (s % 8 == 0 and rng.chance(min(1, density + 0.3)))
                    or rng.chance(density)]
    onsets = sorted(set(onsets))
    pitches = key.scale_pitches(64, 84)
    notes = []
    current = min(pitches, key=lambda p: abs(p - 72))
    for phrase_start in range(0, total, motif_steps):
        phrase_index = phrase_start // motif_steps
        last_phrase = phrase_start + motif_steps >= total
        for index, onset in enumerate(onsets):
            step = phrase_start + onset
            if step >= total:
                break
            nxt = onsets[index + 1] if index + 1 < len(onsets) else motif_steps
            length = min(nxt - onset, total - step)
            if phrase_index % 2 == 1 and index == len(onsets) - 1:
                length = min(motif_steps - onset, total - step)
            degree = next((d for a, b, d in spans if a <= step < b), 1)
            chord = set(key.triad(degree))
            if onset % 8 == 0:
                candidates = [p for p in pitches if p % 12 in chord]
                current = min(candidates, key=lambda p: (abs(p - current), p))
            else:
                index_now = pitches.index(current) if current in pitches else 0
                move = rng.choice([-2, -1, -1, 1, 1, 2]) if phrase_index % 2 == 0 else rng.choice([-1, 1, 1, -2])
                current = pitches[max(0, min(len(pitches) - 1, index_now + move))]
            if last_phrase and index == len(onsets) - 1:
                tonic = [p for p in pitches if p % 12 == key.root]
                current = min(tonic, key=lambda p: abs(p - current))
                length = total - step
            notes.append(_note(current, step, max(1, length) * 0.9, 100 if onset % 8 == 0 else 88))
    return notes


# ---------------------------------------------------------------------------
# Retrieval

@dataclass
class SampleChoice:
    item: dict[str, Any]
    score: float
    reasons: list[str]
    transpose: int = 0

    @property
    def path(self) -> str:
        return self.item["path"]


def _words(text: str) -> set[str]:
    spaced = re.sub(r"([a-z])([A-Z])", r"\1 \2", text)
    return {word for word in re.split(r"[^a-z0-9]+", spaced.lower()) if word}


def transpose_to(sample_key: tuple[int, str] | None, key: Key) -> int:
    if sample_key is None:
        return 0
    root, scale = sample_key
    target = key.root
    minor_song = key.scale in ("minor", "dorian", "phrygian")
    minor_sample = scale in ("minor", "dorian", "phrygian")
    if minor_song != minor_sample:  # map to the relative key
        target = (key.root + (3 if minor_song else 9)) % 12
    shift = (target - root) % 12
    return shift - 12 if shift > 6 else shift


def score_sample(clip: AudioClip, item: dict[str, Any], bpm: float, key: Key, used: set[str],
                 preferred_pack: str | None = None) -> tuple[float, list[str], int]:
    words = _words(item.get("filename", "")) | _words(item.get("pack", "")) | _words(item.get("folder", ""))
    path_words = _words(item.get("path", ""))
    score, reasons = 0.0, []
    categories = categories_for(clip)
    if item.get("category") in categories:
        score += 3 - 0.5 * categories.index(item["category"])
        reasons.append(f"category {item['category']}")
    type_hits = [word for word in TYPE_WORDS.get(clip.audio_type, []) if word in words or word in path_words]
    if type_hits:
        score += 2
        reasons.append("type word " + type_hits[0])
    keyword_hits = [kw for kw in clip.keywords if any(part in path_words for part in _words(kw))]
    if keyword_hits:
        score += min(3.0, 1.5 * len(keyword_hits))
        reasons.append("keywords " + ", ".join(keyword_hits[:3]))
    if words & {"preview", "demo", "artwork", "mixdown"}:
        score -= 6
    reverse_words = {"rev", "reverse", "reversed"}
    if clip.reverse and words & reverse_words:
        score += 1
    sample_bpm = item.get("bpm")
    if clip.loop:
        if item.get("kind") != "loop":
            score -= 4
        if sample_bpm:
            delta = abs(sample_bpm - bpm)
            if delta <= 20:
                score += 2.5 * (1 - delta / 20)
                reasons.append(f"{sample_bpm:g} BPM")
            elif abs(sample_bpm * 2 - bpm) <= 10 or abs(sample_bpm / 2 - bpm) <= 10:
                score += 0.5
            else:
                score -= 3
            beats = item.get("durationSeconds", 0) * sample_bpm / 60
            bars = beats / BAR_BEATS
            if bars >= 0.95 and abs(bars - round(bars)) < 0.03 and round(bars) in (1, 2, 4, 8, 16):
                score += 1
            elif bars > 16.5:
                score -= 2
        else:
            score -= 1.5
    else:
        if item.get("kind") == "loop":
            score -= 3 if clip.audio_type in ONE_SHOT_AUDIO else 1
        duration = item.get("durationSeconds", 0)
        if clip.audio_type in ONE_SHOT_AUDIO and duration > 2.5:
            score -= 1
        if clip.audio_type in FX_AUDIO and duration < 1.0:
            score -= 1
    transpose = 0
    if clip.audio_type in TONAL_AUDIO:
        sample_key = library_key(item.get("key"))
        if sample_key is None:
            score -= 0.5 if clip.loop else 0
        else:
            transpose = transpose_to(sample_key, key)
            score += 2 - 0.3 * abs(transpose)
            reasons.append(f"key {item['key']} ({transpose:+d} st)")
    if item.get("path") in used:
        score -= 3
    if preferred_pack and item.get("pack", "").casefold() == preferred_pack.casefold():
        score += 1
    if item.get("favorite"):
        score += 0.5
    return score, reasons, transpose


DRUM_AUDIO = {"Kick", "Snare", "Clap", "Snap", "ClosedHihat", "OpenHihat", "Rides", "Percussion", "Cymbal", "Foley"}


def categories_for(clip: AudioClip) -> list[str]:
    categories = list(CATEGORY_FOR_TYPE.get(clip.audio_type, []))
    if clip.loop and clip.audio_type in DRUM_AUDIO and "loop_drum" not in categories:
        categories.insert(1, "loop_drum")
    if clip.loop and clip.audio_type in TONAL_AUDIO and "loop_melodic" not in categories:
        categories.append("loop_melodic")
    return categories


def choose_samples(plan: Plan, search: Callable[[dict[str, Any]], list[dict[str, Any]]], bpm: float, key: Key,
                   seed: int = 0) -> tuple[dict[str, SampleChoice], list[str]]:
    used: set[str] = set()
    chosen: dict[str, SampleChoice] = {}
    missing: list[str] = []
    drum_pack: str | None = None
    placed = {link.clip for link in plan.links}
    order = sorted((clip for clip in plan.clips.values() if isinstance(clip, AudioClip) and clip.name in placed),
                   key=lambda clip: (clip.audio_type != "Kick", clip.audio_type not in ONE_SHOT_AUDIO, clip.name))
    for clip in order:
        kind = "loop" if clip.loop else "oneshot"
        queries: list[dict[str, Any]] = []
        for category in categories_for(clip):
            params: dict[str, Any] = {"category": category, "kind": kind, "limit": 400}
            if clip.loop:
                params.update(bpmMin=max(1, bpm - 20), bpmMax=bpm + 20)
            queries.append(params)
        for word in list(clip.keywords)[:3] + TYPE_WORDS.get(clip.audio_type, [])[:2]:
            for token in _words(word):
                if len(token) >= 3:
                    queries.append({"query": token, "kind": kind, "limit": 200})
        candidates: dict[str, dict[str, Any]] = {}
        for params in queries:
            for item in search(params):
                candidates.setdefault(item["path"], item)
        if not candidates:  # fall back to any kind and tempo
            for category in categories_for(clip):
                for item in search({"category": category, "limit": 200}):
                    candidates.setdefault(item["path"], item)
        best = None
        for item in candidates.values():
            score, reasons, transpose = score_sample(clip, item, bpm, key, used,
                                                     drum_pack if clip.audio_type in ONE_SHOT_AUDIO else None)
            tiebreak = _seed(seed, clip.name, item["path"]) / 2**32 * 0.01
            if best is None or score + tiebreak > best[0]:
                best = (score + tiebreak, item, reasons, transpose)
        if best is None or best[0] < 1.0:
            missing.append(clip.name)
            continue
        chosen[clip.name] = SampleChoice(best[1], round(best[0], 3), best[2], best[3])
        used.add(best[1]["path"])
        if clip.audio_type == "Kick" and drum_pack is None:
            drum_pack = best[1].get("pack")
    return chosen, missing


def choose_presets(plan: Plan, presets: list[dict[str, Any]]) -> dict[str, dict[str, Any]]:
    """Pick an instrument preset per MIDI track from the track name and the roles of its clips."""
    roles: dict[str, list[str]] = {}
    for link in plan.links:
        clip = plan.clips[link.clip]
        if isinstance(clip, MidiClip):
            roles.setdefault(link.track, []).append(clip.midi_type)
    usable = [preset for preset in presets
              if any(device.get("instrument") for device in preset.get("devices", []))
              and not preset.get("missing_devices") and not preset.get("missingDevices")
              and preset.get("kind") in ("device", "track")]
    usage: dict[str, int] = {}
    chosen: dict[str, dict[str, Any]] = {}
    for track_name in plan.tracks:
        if track_name not in roles:
            continue
        role = max(set(roles[track_name]), key=roles[track_name].count)
        track_words = _words(track_name.replace("track_", ""))
        best, best_score = None, 0.0
        for preset in usable:
            name = preset["name"]
            words = _words(name)
            score = 0.0
            score += 3 * len(track_words & words - {"track"})
            score += 2 * len(set(ROLE_WORDS[role]) & words)
            if name.casefold().startswith(("test", "qa ")) or "init" in words:
                score -= 2
            if preset.get("favorite"):
                score += 1
            score -= 1.5 * usage.get(preset["id"], 0)
            if score > best_score:
                best, best_score = preset, score
        if best is not None and best_score >= 2:
            chosen[track_name] = best
            usage[best["id"]] = usage.get(best["id"], 0) + 1
    return chosen


# ---------------------------------------------------------------------------
# Compilation

POLYDIS_TYPES = ("Chord", "Composite")


def polydis_texture_for(clip: MidiClip, choice: str) -> str:
    """Texture reference for a clip: an explicit choice, or by groove speed (sparse block chords vs flowing 16ths)."""
    if choice != "auto":
        return choice
    return "example2" if clip.groove in ("Plain", "Normal") else "example1"


def polydis_beat_rows(clip: MidiClip, key: Key) -> list[tuple[int, tuple[int, int, int]]]:
    """(root pitch class, triad) per beat of the clip, from its root progression in the song key."""
    spans = degree_timeline(clip.roots, clip.bars, key)
    rows = []
    for beat in range(clip.bars * 4):
        step = beat * 4
        degree = next((d for a, b, d in spans if a <= step < b), spans[-1][2])
        rows.append((key.degree_pc(degree), key.triad(degree)))
    return rows


def polydis_overrides(plan: Plan, key: Key, run, chord_row, segments_from_beats, to_notes,
                      texture: str = "auto", texture_roll: list[list[float]] | None = None) -> dict[str, list[dict[str, Any]]]:
    """Generate Chord/Composite clips with Poly-Dis in one worker call. `run`, `chord_row`, ... come from ai/polydis.py."""
    placed = {link.clip for link in plan.links}
    clips = [c for c in plan.clips.values() if isinstance(c, MidiClip) and c.midi_type in POLYDIS_TYPES and c.name in placed]
    if not clips:
        return {}
    names = ["custom"] if texture_roll is not None else []
    jobs, order = [], []
    for clip in clips:
        reference = "custom" if texture_roll is not None else polydis_texture_for(clip, texture)
        if reference not in names:
            names.append(reference)
        rows = [chord_row(root, triad) for root, triad in polydis_beat_rows(clip, key)]
        for segment in segments_from_beats(rows):
            jobs.append({"chords": segment, "texture": names.index(reference)})
        order.append((clip, len(segments_from_beats(rows))))
    textures = [{"pr_mat": texture_roll} if name == "custom" else {"example": int(name[-1])} for name in names]
    results = run(jobs, textures)
    overrides, cursor = {}, 0
    for clip, count in order:
        notes = to_notes(results[cursor:cursor + count], clip.bars * 4)
        cursor += count
        if clip.midi_type == "Chord":  # leave the low register to the bass track
            notes = [n for n in notes if n["pitch"] >= 48] or notes
        overrides[clip.name] = notes
    return overrides


@dataclass
class BuildContext:
    bpm: float
    key: Key
    start_beat: float = 0.0
    samples: dict[str, SampleChoice] = field(default_factory=dict)
    presets: dict[str, dict[str, Any]] = field(default_factory=dict)
    set_tempo: bool = False
    write_chords: bool = True
    write_key: bool = True
    midi_override: dict[str, list[dict[str, Any]]] = field(default_factory=dict)


class Steps:
    def __init__(self):
        self.items: list[dict[str, Any]] = []

    def add(self, method: str, params: dict[str, Any]) -> int:
        self.items.append({"method": method, "params": params})
        return len(self.items) - 1


def ref(index: int, path: str) -> str:
    return f"$ref:{index}.{path}"


def display_name(name: str, prefix: str) -> str:
    text = name[len(prefix):] if name.lower().startswith(prefix) else name
    return text.replace("_", " ").strip()[:100] or name[:100]


def track_mode(plan: Plan, track: str) -> str:
    if plan.tracks[track].type == "Midi":
        return "midi"
    links = [link for link in plan.links if link.track == track]
    if links and all(plan.transforms[link.transform].type == "drum_transform"
                     and isinstance(plan.clips[link.clip], AudioClip) and not plan.clips[link.clip].loop for link in links):
        return "drums"
    return "audio"


def sample_beats(choice: SampleChoice, clip: AudioClip, bpm: float) -> tuple[float, float | None]:
    """Length in project beats and the source BPM to warp to (None keeps the original speed)."""
    seconds = float(choice.item.get("durationSeconds") or 0.0)
    source_bpm = choice.item.get("bpm")
    if clip.loop and source_bpm:
        beats = seconds * source_bpm / 60
        bars = beats / BAR_BEATS
        if abs(bars - round(bars)) < 0.03 and round(bars) >= 1:
            beats = round(bars) * BAR_BEATS
        return beats, float(source_bpm)
    return seconds * bpm / 60, None


def compile_plan(plan: Plan, ctx: BuildContext) -> dict[str, Any]:
    steps = Steps()
    key, bpm = ctx.key, ctx.bpm
    warnings: list[str] = []

    if ctx.set_tempo:
        steps.add("tempo.set", {"beat": 0, "bpm": bpm})

    # Section occurrences.
    occurrences: list[tuple[str, float]] = []
    cursor = ctx.start_beat
    for name in plan.structure:
        occurrences.append((name, cursor))
        cursor += plan.sections[name].bars * BAR_BEATS
    song_end = cursor

    # Harmony lane from the first chord-like MIDI clip of each section.
    chords = []
    for name, start in occurrences:
        section = plan.sections[name]
        link = next((link for link in plan.links if link.section == name and isinstance(plan.clips[link.clip], MidiClip)
                     and plan.clips[link.clip].midi_type in ("Chord", "Composite")), None)
        if link is None:
            continue
        clip = plan.clips[link.clip]
        clip_steps = clip.bars * STEPS_PER_BAR
        for offset in range(0, section.bars * STEPS_PER_BAR, clip_steps):
            for a, b, degree in degree_timeline(clip.roots, clip.bars, key):
                if offset + a >= section.bars * STEPS_PER_BAR:
                    break
                end = min(offset + b, section.bars * STEPS_PER_BAR)
                chords.append({"startBeat": start + (offset + a) * STEP_BEATS, "endBeat": start + end * STEP_BEATS,
                               "root": key.degree_pc(degree), "quality": key.quality(degree)})
    harmony: dict[str, Any] = {}
    if ctx.write_chords and chords:
        merged = []
        for chord in chords:
            if merged and merged[-1]["root"] == chord["root"] and merged[-1]["quality"] == chord["quality"] \
                    and abs(merged[-1]["endBeat"] - chord["startBeat"]) < 1e-6:
                merged[-1]["endBeat"] = chord["endBeat"]
            else:
                merged.append(dict(chord))
        harmony["chords"] = merged[:512]
    if ctx.write_key:
        harmony["keys"] = [{"beat": ctx.start_beat, "root": key.root, "scale": key.scale}]
    if harmony:
        steps.add("harmony.replace", harmony)

    # Tracks.
    track_steps: dict[str, int] = {}
    modes: dict[str, str] = {}
    pad_notes: dict[tuple[str, str], int] = {}
    preset_report = {}
    for index, (name, track) in enumerate(plan.tracks.items()):
        mode = modes[name] = track_mode(plan, name)
        label = display_name(name, "track_")
        if mode == "midi":
            preset = ctx.presets.get(name)
            index_step = steps.add("track.add", {"name": label, "kind": "instrument", "instrument": preset is None})
            if preset is not None:
                steps.add("preset.apply", {"presetId": preset["id"], "trackId": ref(index_step, "trackId")})
                preset_report[name] = preset["name"]
            else:
                preset_report[name] = "4OSC (default)"
        elif mode == "drums":
            index_step = steps.add("track.add", {"name": label, "kind": "instrument", "instrument": False})
            steps.add("plugin.builtin", {"trackId": ref(index_step, "trackId"), "type": "afm_drum_machine"})
            used_notes: set[int] = set()
            for link in plan.links:
                if link.track != name or (name, link.clip) in pad_notes:
                    continue
                clip = plan.clips[link.clip]
                choice = ctx.samples.get(link.clip)
                if choice is None:
                    continue
                note = DRUM_NOTES.get(clip.audio_type, 60)
                for candidate in [note, 56, 45, 47, 50, 37, 41, 43] + list(range(60, 92)):
                    if candidate not in used_notes:
                        note = candidate
                        break
                used_notes.add(note)
                pad_notes[(name, link.clip)] = note
                steps.add("drum.pad_set", {"trackId": ref(index_step, "trackId"), "note": note, "path": choice.path,
                                           "name": display_name(link.clip, "clip_")})
            preset_report[name] = "AI for Music drum machine"
        else:
            index_step = steps.add("track.add", {"name": label, "kind": "audio"})
        track_steps[name] = index_step

    # Markers for every occurrence.
    for name, start in occurrences:
        section = plan.sections[name]
        steps.add("marker.set", {"name": name, "startBeat": start, "endBeat": start + section.bars * BAR_BEATS,
                                 "color": SECTION_COLORS[section.type]})

    midi_notes = {}
    for name, clip in plan.clips.items():
        if isinstance(clip, MidiClip):
            dependent = plan.clips.get(clip.dependent) if clip.dependent else None
            midi_notes[name] = ctx.midi_override.get(name) or generate_midi(clip, key, dependent if isinstance(dependent, MidiClip) else None)

    templates: dict[tuple[str, str], tuple[int, float]] = {}  # (clip, track) -> (step index, template offset beats)
    skipped: set[str] = set()
    placements_total = 0
    for section_name in dict.fromkeys(plan.structure):
        section = plan.sections[section_name]
        total = section.bars * STEPS_PER_BAR
        lanes: dict[str, list[dict[str, Any]]] = {}
        audio: list[tuple[str, str, float, float, float]] = []  # track, clip, start, length, offset (beats)
        for link in (link for link in plan.links if link.section == section_name):
            clip, transform = plan.clips[link.clip], plan.transforms[link.transform]
            if isinstance(clip, MidiClip):
                clip_steps = clip.bars * STEPS_PER_BAR
            else:
                choice = ctx.samples.get(link.clip)
                if choice is None:
                    skipped.add(link.clip)
                    continue
                clip_steps = max(1, round(sample_beats(choice, clip, bpm)[0] / STEP_BEATS))
            if transform.type == "general_transform":
                segments = audible_segments(expand_actions(transform.actions, clip_steps, total), clip_steps)
            elif transform.type == "drum_transform":
                segments = [(hit, min(clip_steps, total - hit), 0) for hit in drum_hits(transform.actions, total)]
            elif transform.is_faller:
                segments = [(0, min(clip_steps, total), 0)]
            else:
                start = total - clip_steps
                segments = [(max(0, start), min(clip_steps, total), max(0, -start))]
            if modes[link.track] == "drums":
                note = pad_notes.get((link.track, link.clip))
                if note is None:
                    continue
                lane = lanes.setdefault(link.track, [])
                for start, _, _ in segments:
                    lane.append(_note(note, start, 1, 112 if start % 16 == 0 else 100 if start % 4 == 0 else 88))
            elif isinstance(clip, MidiClip):
                lane = lanes.setdefault(link.track, [])
                for start, length, offset in segments:
                    lo, hi = offset * STEP_BEATS, (offset + length) * STEP_BEATS
                    for note in midi_notes[link.clip]:
                        if lo - 1e-9 <= note["startBeat"] < hi - 1e-9:
                            begin = start * STEP_BEATS + note["startBeat"] - lo
                            end = min(begin + note["lengthBeats"], (start + length) * STEP_BEATS)
                            lane.append({**note, "startBeat": round(begin, 6), "lengthBeats": round(max(0.01, end - begin), 6)})
            else:
                for start, length, offset in segments:
                    audio.append((link.track, link.clip, start * STEP_BEATS, length * STEP_BEATS, offset * STEP_BEATS))
        section_starts = [start for name, start in occurrences if name == section_name]
        lanes = {track: notes for track, notes in lanes.items() if notes}
        if lanes:
            lane_rows = []
            for track, notes in lanes.items():
                notes.sort(key=lambda n: (n["startBeat"], n["pitch"]))
                lane_rows.append({"trackId": ref(track_steps[track], "trackId"), "notes": notes[:10000]})
            pattern = steps.add("pattern.save", {"name": section_name[:100], "lengthBeats": section.bars * BAR_BEATS,
                                                 "color": SECTION_COLORS[section.type], "lanes": lane_rows})
            for start in section_starts:
                steps.add("pattern.place", {"patternId": ref(pattern, "id"), "startBeat": start})
        for section_start in section_starts:
            for track, clip_name, start, length, offset in audio:
                clip = plan.clips[clip_name]
                choice = ctx.samples[clip_name]
                at = section_start + start
                template = templates.get((clip_name, track))
                if template is None:
                    shift = max(0.0, offset - at)
                    _, source_bpm = sample_beats(choice, clip, bpm)
                    timing = {"timing": "warp", "sourceBpm": source_bpm} if source_bpm else {"timing": "original"}
                    imported = steps.add("audio.import", {"trackId": ref(track_steps[track], "trackId"), "path": choice.path,
                                                          "startBeat": at - offset + shift, **timing})
                    settings: dict[str, Any] = {}
                    if choice.transpose and clip.audio_type in TONAL_AUDIO:
                        settings["transpose"] = choice.transpose
                    if clip.reverse:
                        settings["reversed"] = True
                    if settings:
                        steps.add("clip.audio_set", {"clipId": ref(imported, "clipId"), **settings})
                    steps.add("clip.rename", {"clipId": ref(imported, "clipId"), "name": display_name(clip_name, "clip_")})
                    steps.add("clip.resize", {"clipId": ref(imported, "clipId"), "startBeat": at + shift, "lengthBeats": length})
                    if shift:
                        steps.add("clip.move", {"clipId": ref(imported, "clipId"), "startBeat": at})
                    templates[(clip_name, track)] = (imported, offset)
                else:
                    source, template_offset = template
                    position = at - offset + template_offset
                    shift = max(0.0, -position)
                    copy = steps.add("clip.duplicate", {"clipId": ref(source, "clipId"), "startBeat": position + shift})
                    steps.add("clip.resize", {"clipId": ref(copy, "clipId"), "startBeat": at + shift, "lengthBeats": length})
                    if shift:
                        steps.add("clip.move", {"clipId": ref(copy, "clipId"), "startBeat": at})
                placements_total += 1
    for clip_name in sorted(skipped):
        warnings.append(f"No library sample matched {clip_name}; its links were skipped")
    return {
        "steps": steps.items,
        "track_steps": track_steps,
        "warnings": warnings,
        "summary": {"start_beat": ctx.start_beat, "end_beat": song_end, "bars": round((song_end - ctx.start_beat) / BAR_BEATS),
                    "tracks": len(plan.tracks), "audio_placements": placements_total,
                    "patterns": len({name for name in plan.structure}), "chords": len(harmony.get("chords", [])),
                    "instruments": preset_report},
    }
