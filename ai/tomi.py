"""TOMI composition plans: schema, checker and transformation semantics.

TOMI (He, Xia & Wang, "TOMI: Transforming and Organizing Music Ideas for
Multi-Track Compositions with Full-Song Structure", ISMIR 2025) describes a song
as Sections, Tracks, Clips and Transformations joined by composition links
"section->transformation->clip->track". This module is an independent
implementation of that format for this host; it shares no code with the
authors' repository.

`validate(doc)` returns a structured report that an AI client can act on.
`expand_actions` and `audible_segments` implement the action-sequence rules
used when a plan is turned into a project.
"""
from __future__ import annotations

import json
from dataclasses import dataclass, field
from typing import Any

SECTION_TYPES = ("Intro", "Verse", "PreChorus", "Chorus", "Bridge", "Outro")
TRACK_TYPES = ("Midi", "Audio")
MIDI_TYPES = ("Composite", "Chord", "Bass", "Melody", "Arp")
GROOVE_SPEEDS = ("Plain", "Normal", "Fast", "Rapid")
AUDIO_TYPES = (
    "Keys", "AcousticGuitar", "ElectricGuitar", "MutedGuitar", "BassGuitar", "String", "Horn", "Kick", "Snare", "Clap",
    "Snap", "ClosedHihat", "OpenHihat", "Rides", "Percussion", "Breakbeat", "Drummer", "Foley", "Cymbal", "DrumFill",
    "BuildUp", "DrumTop", "DrumFull", "Texture", "Bass", "Bass808", "Melody", "Vocal", "Arp", "Noise", "SweepUp",
    "SweepDown", "Riser", "ReversedSynth", "ReversedVocal", "ReversedGuitar", "ReverseCymbal", "Stab", "Impact",
    "Ambiance", "SubDrop", "ReverseSynth",
)
TRANSFORM_TYPES = ("general_transform", "drum_transform", "fx_transform")
TOP_KEYS = ("Structure", "Sections", "Tracks", "Clips", "Transformations", "Links")
STEPS_PER_BAR = 16
MAX_SECTION_BARS = 256
MAX_CLIP_BARS = 64
MAX_ERRORS = 200

ONE_SHOT_AUDIO = {"Kick", "Snare", "Clap", "Snap", "ClosedHihat", "OpenHihat", "Rides", "Percussion", "Cymbal", "Foley",
                  "Impact", "Stab", "SubDrop"}
FX_AUDIO = {"SweepUp", "SweepDown", "Riser", "ReverseCymbal", "Impact", "SubDrop", "BuildUp", "DrumFill",
            "ReversedSynth", "ReversedVocal", "ReversedGuitar", "ReverseSynth", "Noise"}


def _close(value: str, options: tuple[str, ...]) -> str | None:
    lowered = value.casefold().replace("_", "").replace("-", "").replace(" ", "")
    for option in options:
        if option.casefold() == lowered:
            return option
    return None


@dataclass
class Report:
    errors: list[dict[str, Any]] = field(default_factory=list)
    warnings: list[dict[str, Any]] = field(default_factory=list)

    def error(self, path: str, code: str, message: str, hint: str | None = None) -> None:
        if len(self.errors) < MAX_ERRORS:
            item = {"path": path, "code": code, "message": message}
            if hint:
                item["hint"] = hint
            self.errors.append(item)

    def warn(self, path: str, code: str, message: str) -> None:
        if len(self.warnings) < MAX_ERRORS:
            self.warnings.append({"path": path, "code": code, "message": message})


@dataclass(frozen=True)
class Section:
    name: str
    type: str
    bars: int


@dataclass(frozen=True)
class Track:
    name: str
    type: str


@dataclass(frozen=True)
class MidiClip:
    name: str
    midi_type: str
    bars: int
    groove: str
    dependent: str | None
    roots: tuple[int, ...] | None


@dataclass(frozen=True)
class AudioClip:
    name: str
    audio_type: str
    keywords: tuple[str, ...]
    loop: bool
    reverse: bool


@dataclass(frozen=True)
class Transform:
    name: str
    type: str
    actions: tuple[int, ...] | None = None
    is_faller: bool = False


@dataclass(frozen=True)
class Link:
    section: str
    transform: str
    clip: str
    track: str


@dataclass
class Plan:
    structure: list[str]
    sections: dict[str, Section]
    tracks: dict[str, Track]
    clips: dict[str, MidiClip | AudioClip]
    transforms: dict[str, Transform]
    links: list[Link]


def _is_int(value: Any) -> bool:
    return type(value) is int


def _string(report: Report, path: str, value: Any, what: str) -> str | None:
    if not isinstance(value, str) or not value.strip():
        report.error(path, "type", f"{what} must be a non-empty string")
        return None
    if len(value) > 100 or any(ch in value for ch in "\r\n\t") or "->" in value:
        report.error(path, "value", f"{what} must be one line, at most 100 characters, without '->'")
        return None
    return value


def _rows(report: Report, doc: dict[str, Any], key: str) -> list[Any]:
    value = doc.get(key)
    if not isinstance(value, list):
        report.error(key, "type", f"{key} must be a list")
        return []
    return value


def parse(doc: Any) -> tuple[Plan | None, Report]:
    """Check a TOMI plan and return the typed plan (None when there are errors)."""
    report = Report()
    if isinstance(doc, str):
        try:
            doc = json.loads(doc)
        except json.JSONDecodeError as error:
            report.error("", "json", f"Not valid JSON: {error}")
            return None, report
    if not isinstance(doc, dict):
        report.error("", "type", "The plan must be a JSON object with keys " + ", ".join(TOP_KEYS))
        return None, report
    for key in TOP_KEYS:
        if key not in doc:
            report.error(key, "missing", f"Missing key {key}")
    for key in doc:
        if key not in TOP_KEYS:
            report.warn(key, "unknown_key", f"Unknown key {key} is ignored")

    names: dict[str, str] = {}

    def claim(name: str, path: str, kind: str) -> bool:
        previous = names.get(name.casefold())
        if previous is not None:
            report.error(path, "duplicate_name", f"Name {name!r} is already used by a {previous}; all node names must be unique")
            return False
        names[name.casefold()] = kind
        return True

    sections: dict[str, Section] = {}
    for index, row in enumerate(_rows(report, doc, "Sections")):
        path = f"Sections[{index}]"
        if not isinstance(row, list) or len(row) != 3:
            report.error(path, "shape", "A section is [section_name, section_type, section_length]")
            continue
        name = _string(report, path + "[0]", row[0], "section_name")
        kind = row[1] if isinstance(row[1], str) and row[1] in SECTION_TYPES else None
        if kind is None:
            fixed = _close(row[1], SECTION_TYPES) if isinstance(row[1], str) else None
            report.error(path + "[1]", "enum", f"section_type must be one of {list(SECTION_TYPES)}",
                         f"Use {fixed!r}" if fixed else None)
        bars = row[2]
        if not _is_int(bars) or not 1 <= bars <= MAX_SECTION_BARS:
            report.error(path + "[2]", "range", f"section_length must be an integer number of bars from 1 to {MAX_SECTION_BARS}")
            bars = None
        if name and kind and bars and claim(name, path, "section"):
            sections[name] = Section(name, kind, bars)

    structure: list[str] = []
    for index, name in enumerate(_rows(report, doc, "Structure")):
        path = f"Structure[{index}]"
        if not isinstance(name, str):
            report.error(path, "type", "Structure entries are section names")
        elif name not in sections:
            report.error(path, "unknown_section", f"Section {name!r} is not defined in Sections")
        else:
            structure.append(name)
    if isinstance(doc.get("Structure"), list) and not doc["Structure"]:
        report.error("Structure", "empty", "Structure needs at least one section")
    if structure:
        if sections.get(structure[0]) and sections[structure[0]].type != "Intro":
            report.warn("Structure[0]", "intro_first", "TOMI songs normally start with an Intro section")
        if sections.get(structure[-1]) and sections[structure[-1]].type != "Outro":
            report.warn(f"Structure[{len(structure) - 1}]", "outro_last", "TOMI songs normally end with an Outro section")
    for name in sections:
        if name not in structure:
            report.warn("Sections", "unused_section", f"Section {name!r} never appears in Structure")

    tracks: dict[str, Track] = {}
    for index, row in enumerate(_rows(report, doc, "Tracks")):
        path = f"Tracks[{index}]"
        if not isinstance(row, list) or len(row) != 2:
            report.error(path, "shape", "A track is [track_name, track_type]")
            continue
        name = _string(report, path + "[0]", row[0], "track_name")
        kind = row[1] if row[1] in TRACK_TYPES else None
        if kind is None:
            fixed = _close(row[1], TRACK_TYPES) if isinstance(row[1], str) else None
            report.error(path + "[1]", "enum", "track_type must be 'Midi' or 'Audio'", f"Use {fixed!r}" if fixed else None)
        if name and kind and claim(name, path, "track"):
            tracks[name] = Track(name, kind)
    if len(tracks) > 128:
        report.error("Tracks", "range", "Use at most 128 tracks")

    clips: dict[str, MidiClip | AudioClip] = {}
    dependents: dict[str, tuple[str, str]] = {}
    for index, row in enumerate(_rows(report, doc, "Clips")):
        path = f"Clips[{index}]"
        if not isinstance(row, list) or len(row) < 2:
            report.error(path, "shape", "A clip is a list starting with [clip_name, clip_type, ...]")
            continue
        name = _string(report, path + "[0]", row[0], "clip_name")
        clip_type = row[1]
        if clip_type == "Midi":
            if len(row) != 7:
                report.error(path, "shape", "A MIDI clip is [clip_name, 'Midi', midi_type, midi_length, midi_groove_speed, dependent_midi, root_progression]")
                continue
            ok = True
            if row[2] not in MIDI_TYPES:
                fixed = _close(row[2], MIDI_TYPES) if isinstance(row[2], str) else None
                report.error(path + "[2]", "enum", f"midi_type must be one of {list(MIDI_TYPES)}", f"Use {fixed!r}" if fixed else None)
                ok = False
            if not _is_int(row[3]) or not 1 <= row[3] <= MAX_CLIP_BARS:
                report.error(path + "[3]", "range", f"midi_length must be an integer number of bars from 1 to {MAX_CLIP_BARS}")
                ok = False
            if row[4] not in GROOVE_SPEEDS:
                fixed = _close(row[4], GROOVE_SPEEDS) if isinstance(row[4], str) else None
                report.error(path + "[4]", "enum", f"midi_groove_speed must be one of {list(GROOVE_SPEEDS)}", f"Use {fixed!r}" if fixed else None)
                ok = False
            if row[5] is not None and not isinstance(row[5], str):
                report.error(path + "[5]", "type", "dependent_midi must be null or the name of a Chord MIDI clip")
                ok = False
            roots = row[6]
            if roots is not None:
                if (not isinstance(roots, list) or not roots or len(roots) > 64
                        or not all(_is_int(value) and 1 <= value <= 7 for value in roots)):
                    report.error(path + "[6]", "range", "root_progression must be null or a list of 1 to 64 scale degrees from 1 to 7")
                    ok = False
            if name and ok and claim(name, path, "clip"):
                clips[name] = MidiClip(name, row[2], row[3], row[4], row[5], tuple(roots) if roots else None)
                if row[5] is not None:
                    dependents[name] = (row[5], path + "[5]")
        elif clip_type == "Audio":
            if len(row) != 6:
                report.error(path, "shape", "An audio clip is [clip_name, 'Audio', audio_type, keywords, loop, reverse]")
                continue
            ok = True
            if row[2] not in AUDIO_TYPES:
                fixed = _close(row[2], AUDIO_TYPES) if isinstance(row[2], str) else None
                report.error(path + "[2]", "enum", "audio_type must be one of the TOMI audio types", f"Use {fixed!r}" if fixed else None)
                ok = False
            keywords = row[3]
            if (not isinstance(keywords, list) or len(keywords) > 12
                    or not all(isinstance(word, str) and 0 < len(word) <= 40 for word in keywords)):
                report.error(path + "[3]", "type", "keywords must be a list of at most 12 short strings")
                ok = False
            for position in (4, 5):
                if type(row[position]) is not bool:
                    report.error(f"{path}[{position}]", "type", ("loop" if position == 4 else "reverse") + " must be true or false")
                    ok = False
            if name and ok and claim(name, path, "clip"):
                clips[name] = AudioClip(name, row[2], tuple(keywords), row[4], row[5])
        else:
            fixed = _close(clip_type, TRACK_TYPES) if isinstance(clip_type, str) else None
            report.error(path + "[1]", "enum", "clip_type must be 'Midi' or 'Audio'", f"Use {fixed!r}" if fixed else None)
    for name, (target, path) in dependents.items():
        other = clips.get(target)
        if target == name:
            report.error(path, "self_dependency", "A clip cannot depend on itself")
        elif not isinstance(other, MidiClip):
            report.error(path, "unknown_clip", f"dependent_midi {target!r} is not a MIDI clip")
        elif other.dependent is not None:
            report.error(path, "chained_dependency", f"{target!r} itself depends on another clip; point to the Chord clip directly")
        elif other.midi_type not in ("Chord", "Composite"):
            report.warn(path, "dependent_type", f"dependent_midi normally names a Chord clip; {target!r} is {other.midi_type}")

    transforms: dict[str, Transform] = {}
    for index, row in enumerate(_rows(report, doc, "Transformations")):
        path = f"Transformations[{index}]"
        if not isinstance(row, list) or len(row) != 3:
            report.error(path, "shape", "A transformation is [transform_name, transform_type, parameter]")
            continue
        name = _string(report, path + "[0]", row[0], "transform_name")
        kind = row[1]
        value = row[2]
        transform = None
        if kind == "fx_transform":
            if type(value) is not bool:
                report.error(path + "[2]", "type", "fx_transform takes is_faller: true (attach to section start) or false (end at section end)")
            else:
                transform = Transform(name or "", kind, None, value)
        elif kind in ("general_transform", "drum_transform"):
            allowed = {0, 1, 2} if kind == "general_transform" else {0, 2}
            if value is None:
                transform = Transform(name or "", kind, None)
            elif not isinstance(value, list) or not all(_is_int(step) for step in value):
                report.error(path + "[2]", "type", "action_sequence must be null or a list of integers")
            elif len(value) < STEPS_PER_BAR or len(value) > MAX_SECTION_BARS * STEPS_PER_BAR:
                report.error(path + "[2]", "range", f"action_sequence needs {STEPS_PER_BAR} to {MAX_SECTION_BARS * STEPS_PER_BAR} steps (16 per bar)")
            elif any(step not in allowed for step in value):
                report.error(path + "[2]", "enum", f"{kind} steps may only be {sorted(allowed)}"
                             + (" (no sustain 1 in drum_transform)" if kind == "drum_transform" else ""))
            elif 2 not in value:
                report.error(path + "[2]", "no_onset", "action_sequence needs at least one onset (2)")
            else:
                first_onset = value.index(2)
                if kind == "general_transform" and 1 in value[:first_onset]:
                    report.warn(path + "[2]", "sustain_before_onset",
                                "Sustain before the first onset plays the clip muted until that onset (as on the TOMI demo page)")
                if len(value) % STEPS_PER_BAR:
                    report.warn(path + "[2]", "partial_bar", "action_sequence is not a whole number of bars")
                transform = Transform(name or "", kind, tuple(value))
        else:
            fixed = _close(kind, TRANSFORM_TYPES) if isinstance(kind, str) else None
            report.error(path + "[1]", "enum", f"transform_type must be one of {list(TRANSFORM_TYPES)}", f"Use {fixed!r}" if fixed else None)
        if name and transform and claim(name, path, "transformation"):
            transforms[name] = transform

    links: list[Link] = []
    seen_links: set[tuple[str, str, str, str]] = set()
    usage: dict[str, int] = {}
    for index, row in enumerate(_rows(report, doc, "Links")):
        path = f"Links[{index}]"
        if not isinstance(row, str):
            report.error(path, "type", "A link is a string 'section->transformation->clip->track'")
            continue
        parts = [part.strip() for part in row.split("->")]
        if len(parts) != 4:
            report.error(path, "shape", "A link has exactly four parts: section->transformation->clip->track")
            continue
        section, transform, clip, track = parts
        ok = True
        for value, table, what in ((section, sections, "section"), (transform, transforms, "transformation"),
                                   (clip, clips, "clip"), (track, tracks, "track")):
            if value not in table:
                kind = names.get(value.casefold())
                hint = f"{value!r} is a {kind}; the order is section->transformation->clip->track" if kind else None
                report.error(path, "unknown_" + what, f"Unknown {what} {value!r}", hint)
                ok = False
        if not ok:
            continue
        key = (section, transform, clip, track)
        if key in seen_links:
            report.warn(path, "duplicate_link", "Duplicate link is ignored")
            continue
        seen_links.add(key)
        clip_node, track_node, transform_node = clips[clip], tracks[track], transforms[transform]
        if isinstance(clip_node, MidiClip) != (track_node.type == "Midi"):
            report.error(path, "track_type", f"{'MIDI' if isinstance(clip_node, MidiClip) else 'Audio'} clip {clip!r} cannot go on {track_node.type} track {track!r}")
            continue
        if transform_node.type == "drum_transform" and isinstance(clip_node, AudioClip) and clip_node.loop:
            report.warn(path, "drum_loop", "drum_transform is meant for one-shot samples; this clip is a loop")
        if transform_node.type == "drum_transform" and isinstance(clip_node, MidiClip):
            report.warn(path, "drum_midi", "drum_transform on a MIDI clip retriggers the whole clip at each onset")
        if transform_node.type == "fx_transform" and isinstance(clip_node, AudioClip) and clip_node.audio_type not in FX_AUDIO:
            report.warn(path, "fx_type", f"fx_transform is meant for risers, fallers and fills; {clip!r} is {clip_node.audio_type}")
        links.append(Link(section, transform, clip, track))
        for name in key:
            usage[name] = usage.get(name, 0) + 1
    for name in sections:
        if 0 < usage.get(name, 0) < 3:
            report.warn("Links", "thin_section", f"Section {name!r} has fewer than 3 links")
        elif usage.get(name, 0) == 0 and name in structure:
            report.warn("Links", "empty_section", f"Section {name!r} has no links and will be silent")
    for table, what in ((tracks, "track"), (clips, "clip"), (transforms, "transformation")):
        for name in table:
            if not usage.get(name):
                report.warn("Links", "unused_" + what, f"{what.capitalize()} {name!r} is not used by any link")
    for name, (target, path) in dependents.items():
        if usage.get(name) and target in clips and not usage.get(target):
            report.warn(path, "dependent_unused", f"{name!r} follows {target!r}, which is not placed anywhere")

    if report.errors:
        return None, report
    return Plan(structure, sections, tracks, clips, transforms, links), report


def validate(doc: Any) -> dict[str, Any]:
    plan, report = parse(doc)
    result: dict[str, Any] = {"ok": plan is not None, "errors": report.errors, "warnings": report.warnings}
    if plan is not None:
        bars = sum(plan.sections[name].bars for name in plan.structure)
        result["stats"] = {"sections": len(plan.sections), "structure_bars": bars, "tracks": len(plan.tracks),
                           "clips": len(plan.clips), "transformations": len(plan.transforms), "links": len(plan.links)}
    return result


# ---------------------------------------------------------------------------
# Transformation semantics (steps are 1/16 bar).

def expand_actions(actions: tuple[int, ...] | None, clip_steps: int, section_steps: int) -> list[int]:
    """Turn a general_transform action sequence into one value per section step.

    Follows the TOMI demo page: a sequence shorter than the clip is first looped to
    the clip length, turning the first onset of each repeated segment into a
    sustain; the result is then looped or cut to the section length. null plays
    the clip once from the start of the section.
    """
    if actions is None:
        return [2] + [1] * (section_steps - 1)
    sequence = list(actions)
    if len(sequence) < clip_steps:
        base = list(sequence)
        while len(sequence) < clip_steps:
            segment = list(base)
            if 2 in segment:
                first = segment.index(2)
                segment[first] = 1
            sequence.extend(segment)
        sequence = sequence[:clip_steps]
    out: list[int] = []
    while len(out) < section_steps:
        out.extend(sequence)
    return out[:section_steps]


def audible_segments(steps: list[int], clip_steps: int) -> list[tuple[int, int, int]]:
    """Return (start_step, length_steps, clip_offset_steps) for the audible parts.

    2 starts the clip from its beginning (or unmutes it if it started muted),
    1 continues from the position reached since the last onset, 0 is silent.
    Sustain with no earlier onset runs the clip silently from that point, so a
    later onset reveals the matching part of the clip. The clip never wraps.
    """
    segments: list[tuple[int, int, int]] = []
    anchor: int | None = None  # step at which clip position 0 occurred
    muted = False
    current: list[int] | None = None  # [start, length, offset]

    def close() -> None:
        nonlocal current
        if current is not None and current[1] > 0:
            segments.append((current[0], current[1], current[2]))
        current = None

    for index, value in enumerate(steps):
        audible = False
        if value == 2:
            if anchor is not None and muted:
                muted = False  # unmute, keep the running position
            else:
                close()
                anchor = index
                muted = False
            audible = True
        elif value == 1:
            if anchor is None:
                anchor = index
                muted = True
            audible = not muted
        else:
            close()
            if anchor is not None and not muted:
                pass  # position keeps running; the next sustain resumes later in the clip
        position = index - anchor if anchor is not None else 0
        if audible and position < clip_steps:
            if current is None or current[0] + current[1] != index:
                close()
                current = [index, 0, position]
            current[1] += 1
        else:
            close()
    close()
    return segments


def drum_hits(actions: tuple[int, ...] | None, section_steps: int) -> list[int]:
    """Steps at which a drum_transform retriggers its one-shot."""
    if actions is None:
        return [0]
    sequence = list(actions)
    out: list[int] = []
    while len(out) < section_steps:
        out.extend(sequence)
    return [index for index, value in enumerate(out[:section_steps]) if value == 2]


SCHEMA_GUIDE = """TOMI plan (JSON object). 4/4 only; 1 bar = 16 steps.
Structure: list of section names in play order; a repeated name means identical content (e.g. Verse1 twice).
Sections: [name, type, bars], type in Intro|Verse|PreChorus|Chorus|Bridge|Outro.
Tracks: [name, "Midi"|"Audio"]; names usually start with track_.
Clips (names usually start with clip_):
  MIDI  [name, "Midi", Composite|Chord|Bass|Melody|Arp, bars, Plain|Normal|Fast|Rapid, dependent_chord_clip|null, [scale degrees 1-7]|null]
  Audio [name, "Audio", audio_type, [keywords], loop(bool), reverse(bool)]
  audio_type: """ + ", ".join(AUDIO_TYPES) + """
Transformations (names usually start with transform_):
  [name, "general_transform", null | action list of 0 rest / 1 sustain / 2 onset]
  [name, "drum_transform", null | list of 0/2]  (retrigger a one-shot at each 2)
  [name, "fx_transform", is_faller]  (true: starts at section start; false: ends at section end)
Links: "section->transformation->clip->track"; MIDI clips only on Midi tracks, audio clips only on Audio tracks.
All node names must be unique across node types. Put drums, fx and textures in Audio clips; give bass clips
dependent_midi pointing at a Chord clip. A general_transform sequence shorter than its clip is looped to the clip
length (first onset of each repeat becomes sustain), then looped or cut to the section length; null plays the clip
once from the section start."""
