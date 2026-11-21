"""Mine repeated, transposition-independent piano accompaniment bars from the POP909 ZIP."""
from __future__ import annotations

import argparse
from bisect import bisect_right
from collections import defaultdict
from io import BytesIO
import json
import re
from statistics import median
from zipfile import ZipFile

import mido


# Harte chord intervals used to map pitches to an ordered chord tone.
INTERVALS = {
    "maj": (0, 4, 7), "min": (0, 3, 7), "dim": (0, 3, 6), "aug": (0, 4, 8),
    "7": (0, 4, 7, 10), "maj7": (0, 4, 7, 11), "min7": (0, 3, 7, 10),
    "sus2": (0, 2, 7), "sus4": (0, 5, 7), "6": (0, 4, 7, 9), "min6": (0, 3, 7, 9),
    "hdim7": (0, 3, 6, 10), "dim7": (0, 3, 6, 9),
}


def harmony(label):
    match = re.fullmatch(r"([A-G])([#b]?):?([^/(]*)(?:/([b#]?[1-7]))?", label)
    if not match:
        return None
    note, accidental, quality, inversion = match.groups()
    if quality not in INTERVALS and quality:
        return None
    root = ("C D EF G A B".index(note) + {"": 0, "#": 1, "b": -1}[accidental]) % 12
    intervals = INTERVALS[quality or "maj"]
    degree = "1234567"
    offset = 0
    if inversion:
        offset = (0, 2, 4, 5, 7, 9, 11)[degree.index(inversion[-1])]
        offset += {"b": -1, "#": 1, "": 0}[inversion[:-1]]
    return root, intervals, (root + offset) % 12


def piano_notes(data):
    midi = mido.MidiFile(file=BytesIO(data))
    piano = next((i for i, track in enumerate(midi.tracks) if track.name.upper() == "PIANO"), None)
    if piano is None:
        return []
    # Merge the PIANO track with tempo events from the other tracks, preserving delta ticks.
    tracks = [midi.tracks[piano]]
    for index, track in enumerate(midi.tracks):
        if index == piano:
            continue
        tempo_track = mido.MidiTrack()
        delta = 0
        for message in track:
            delta += message.time
            if message.type == "set_tempo":
                tempo_track.append(message.copy(time=delta))
                delta = 0
        tracks.append(tempo_track)
    elapsed, tempo = 0.0, 500_000
    active, result = {}, []
    for event in mido.merge_tracks(tracks):
        elapsed += mido.tick2second(event.time, midi.ticks_per_beat, tempo)
        if event.type == "set_tempo":
            tempo = event.tempo
        if event.type not in ("note_on", "note_off"):
            continue
        key = (event.channel, event.note)
        if key in active:
            start, velocity = active.pop(key)
            if elapsed > start:
                result.append((start, elapsed, event.note, velocity))
        if event.type == "note_on" and event.velocity:
            active[key] = elapsed, event.velocity
    return sorted(result)


def song_bars(notes, beats, chords):
    times = [float(row[0]) for row in beats]
    downbeats = [i for i, row in enumerate(beats) if float(row[2]) == 1]
    starts = [float(row[0]) for row in chords]
    harmonies = [harmony(row[2]) for row in chords]

    def beat(time):
        index = min(len(times) - 2, max(0, bisect_right(times, time) - 1))
        return index + (time - times[index]) / (times[index + 1] - times[index])

    onsets = defaultdict(list)
    for start, end, pitch, velocity in notes:
        chord = bisect_right(starts, start + .035) - 1
        if chord < 0 or not harmonies[chord]:
            continue
        # Quantize the attack and release to sixteenths. Clip notes at the labelled chord change.
        onset = round(beat(start) * 4)
        release = min(beat(end), beat(float(chords[chord][1])))
        length = max(1, round(release * 4) - onset)
        onsets[onset].append((pitch, velocity, length, harmonies[chord]))
    for start, stop in zip(downbeats, downbeats[1:]):
        if stop - start != 4 or times[stop] <= times[start]:
            continue
        tempo = 240 / (times[stop] - times[start])
        hits = []
        for step in range(16):
            group = sorted(onsets.get(4 * start + step, []), key=lambda row: row[0])
            if not group:
                continue
            pitch, velocity, length, (_, _, bass) = group[0]
            interval = (pitch - bass) % 12
            if pitch < 55 and interval in (0, 7):
                role = "fifth" if interval == 7 else "octave" if pitch >= 48 else "bass"
                hits.append((step, role, -1, min(16 - step, length), velocity))
                group = group[1:]
            upper = []
            for pitch, velocity, length, (root, intervals, _) in group:
                interval = (pitch - root) % 12
                if interval in intervals:
                    upper.append((intervals.index(interval), length, velocity))
            if len({tone for tone, _, _ in upper}) >= 3:
                hits.append((step, "chord", -1, min(16 - step, round(median(x[1] for x in upper))),
                             round(median(x[2] for x in upper))))
            elif upper:
                # A partial voicing keeps its highest harmonic voice as the arpeggio gesture.
                tone, length, velocity = upper[-1]
                hits.append((step, "tone", tone, min(16 - step, length), velocity))
        if 3 <= len(hits) <= 15 and hits[0][0] == 0 and any(h[1] in ("tone", "chord") for h in hits):
            yield tempo, hits


def mine(path):
    groups = defaultdict(lambda: defaultdict(dict))
    bars = 0
    songs = 0
    with ZipFile(path) as corpus:
        names = set(corpus.namelist())
        song_ids = sorted(name.split("/")[1] for name in names if re.fullmatch(r"POP909/(\d+)/\1.mid", name))
        for song in song_ids:
            prefix = f"POP909/{song}/"
            if prefix + "chord_midi.txt" not in names:
                continue
            notes = piano_notes(corpus.read(prefix + song + ".mid"))
            beats = [row.split() for row in corpus.read(prefix + "beat_midi.txt").decode().splitlines()]
            chords = [row.split() for row in corpus.read(prefix + "chord_midi.txt").decode().splitlines()]
            if not notes or len(beats) < 2 or not chords:
                continue
            songs += 1
            for tempo, hits in song_bars(notes, beats, chords):
                bars += 1
                fingerprint = tuple(hit[:3] for hit in hits)
                style = "ballad" if tempo < 95 else "pop_upbeat" if tempo >= 112 else "piano_song"
                group = groups[style][fingerprint]
                # One vote per song, so a repeated chorus cannot dominate the corpus.
                group.setdefault(song, [(length, velocity / max(h[4] for h in hits)) for _, _, _, length, velocity in hits])
    report = {}
    for style, table in groups.items():
        ranked = sorted(table.items(), key=lambda pair: (-len(pair[1]), pair[0]))
        selected = []
        for finger, observations in ranked:
            keys = {(at, "bass" if role == "octave" else role) for at, role, _ in finger}
            if len(observations) < 3 or any(
                len(keys & old) / len(keys | old) > .60 for old in selected
            ):
                continue
            selected.append(keys)
            samples = list(observations.values())
            hits = []
            for i, (at, role, tone) in enumerate(finger):
                length = median(sample[i][0] for sample in samples) / 4
                velocity = round(median(sample[i][1] for sample in samples), 2)
                hits.append([at / 4, length, role, velocity] + ([tone] if role == "tone" else []))
            report.setdefault(style, []).append({"songs": len(observations), "hits": hits})
            if len(selected) == 3:
                break
    return {"songs": songs, "bars": bars, "styles": report}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive")
    result = mine(parser.parse_args().archive)
    print(json.dumps(result, indent=2))
