"""Validated public MCP inputs. Musical time is always quarter-note beats."""
from __future__ import annotations

import re
from pathlib import Path, PureWindowsPath
from typing import Annotated, Literal

from pydantic import AfterValidator, AliasChoices, BaseModel, ConfigDict, Field, field_validator, model_validator

Id = Annotated[str, Field(min_length=1, description="Native ID returned by a discovery tool.")]
AnalysisSensitivity = Annotated[float, Field(strict=True, ge=0, le=1, allow_inf_nan=False,
    description="Harmony transcription sensitivity, 0..1; .5 uses the tuned default. Higher retains weaker/shorter notes.")]
TrackId = Annotated[str, Field(min_length=1, description="Track ID from get_project.")]
MixTrackId = Annotated[str, Field(min_length=1, description="Track ID from get_project, or 'master'.")]
Name = Annotated[str, Field(min_length=1, max_length=128, description="Display name, 1..128 characters.")]
Color = Annotated[str, Field(pattern=r"^#[0-9a-fA-F]{6}$", description="Track color as #rrggbb.")]
Beat = Annotated[float, Field(ge=0, le=1_000_000, allow_inf_nan=False,
                              description="Absolute position in quarter-note beats, 0..1000000.")]
ClipLength = Annotated[float, Field(ge=0.0625, le=4096, allow_inf_nan=False,
                                    description="Clip duration in quarter-note beats, 0.0625..4096.")]
Gain = Annotated[float, Field(ge=-100, le=12, allow_inf_nan=False,
                              description="Gain in dB, -100..12; 0 is unity gain.")]
Pan = Annotated[float, Field(ge=-1, le=1, allow_inf_nan=False,
                             description="Stereo pan, -1 fully left, 0 center, +1 fully right.")]
Denominator = Annotated[Literal[1, 2, 4, 8, 16], Field(description="Time signature denominator: 1, 2, 4, 8 or 16.")]
BuiltinType = Literal["4osc", "eq", "reverb", "delay", "compressor", "chorus", "drum_rack",
                      "afm_limiter", "afm_gate", "afm_saturator", "afm_multiband", "afm_compressor", "afm_deesser", "afm_transient", "afm_imager", "afm_reverb",
                      "afm_delay", "afm_modulation", "afm_utility", "afm_dynamic_eq",
                      "afm_convolution", "afm_amp", "afm_tape", "afm_auto_filter", "afm_tremolo", "afm_lofi",
                      "afm_spectral_eq", "afm_lufs", "afm_spectrum", "afm_sampler", "afm_drum_machine", "afm_synth",
                      "afm_multisample", "afm_drumsynth", "afm_epiano", "afm_organ", "afm_physmod", "afm_granular"]
TrackKind = Literal["instrument", "audio", "group", "return"]
AnalysisMode = Literal["melody", "harmony", "drums"]


def _absolute_path(value: str) -> str:
    if "\x00" in value or not (Path(value).is_absolute() or PureWindowsPath(value).is_absolute()):
        raise ValueError("Use an absolute path on the machine running the native DAW")
    return value


HostPath = Annotated[str, Field(min_length=1, description="Absolute path on the native DAW machine."),
                     AfterValidator(_absolute_path)]


def parse_note_pitch(value: int | str) -> int:
    """Convert MIDI 0..127 or scientific pitch (C4 = 60) without clamping."""
    if type(value) is int:
        pitch = value
    elif isinstance(value, str):
        match = re.fullmatch(r"([A-Ga-g])([#b♯♭]?)(-?\d{1,2})", value.strip())
        if not match:
            raise ValueError("Pitch must be a MIDI integer or note name such as C4, F#3 or Bb2 (C4 = 60)")
        letter, accidental, octave = match.groups()
        semitone = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}[letter.upper()]
        pitch = (int(octave) + 1) * 12 + semitone + {"": 0, "#": 1, "♯": 1, "b": -1, "♭": -1}[accidental]
    else:
        raise ValueError("Pitch must be a MIDI integer or a note name (C4 = 60)")
    if not 0 <= pitch <= 127:
        raise ValueError("MIDI pitch must be in 0..127")
    return pitch


class InputModel(BaseModel):
    model_config = ConfigDict(extra="forbid")


ArticulationId = Annotated[int, Field(strict=True, ge=1, le=2147483647)]


class ArticulationSlot(InputModel):
    """One named MIDI switch. The first slot is the clip's default."""

    id: ArticulationId | None = None
    name: Annotated[str, Field(min_length=1, max_length=64)]
    kind: Literal["key", "cc", "program"]
    channel: Annotated[int, Field(strict=True, ge=0, le=16, description="0 follows the clip channel.")] = 0
    number: Annotated[int, Field(strict=True, ge=0, le=127, description="MIDI note, CC, or zero-based program number.")]
    value: Annotated[int, Field(strict=True, ge=0, le=127)] | None = None

    @model_validator(mode="after")
    def valid_output(self):
        if not self.name.strip():
            raise ValueError("Give the articulation a name")
        if self.kind == "key" and (self.value is None or self.value == 0):
            raise ValueError("A keyswitch requires a velocity of 1..127")
        if self.kind == "cc" and (self.number > 119 or self.value is None):
            raise ValueError("A CC switch requires a controller of 0..119 and a value")
        return self


ArticulationMap = Annotated[list[ArticulationSlot], Field(max_length=64)]


class AutomationPoint(InputModel):
    beat: Annotated[float, Field(strict=True, ge=0, allow_inf_nan=False,
                                description="Absolute position in quarter-note beats, 0 or greater.")]
    value: Annotated[float, Field(strict=True, ge=0, le=1, allow_inf_nan=False,
                                 description="Normalized value 0..1: Tracktion volume fader, pan 0.5 center, or plugin range.")]


AutomationPoints = Annotated[list[AutomationPoint], Field(max_length=10000, description=(
    "Whole automation curve, up to 10000 points. Empty removes it, keeping the current value. "
    "Beats are absolute quarter-note beats; the host sorts the points."
))]

PluginStateValue = Annotated[bool, Field(strict=True)] | Annotated[int, Field(strict=True)] | Annotated[
    float, Field(strict=True, allow_inf_nan=False)]
PluginStateProperties = Annotated[dict[Id, PluginStateValue], Field(description=(
    "Existing non-automatable properties from get_plugin_state. Values must have the discovered boolean, "
    "integer or numeric type. Internal, unknown and automatable property names are rejected atomically."
))]


NoteChance = Annotated[float, Field(strict=True, ge=0, le=1, allow_inf_nan=False)] | Annotated[int, Field(strict=True, ge=0, le=1)]
NoteVelocityRange = Annotated[int, Field(strict=True, ge=-127, le=127)]


class MidiNote(InputModel):
    pitch: Annotated[int, Field(strict=True, ge=0, le=127)] | Annotated[
        str, Field(pattern=r"^\s*[A-Ga-g][#b♯♭]?-?\d{1,2}\s*$")
    ] = Field(description="MIDI pitch 0..127, or note name such as C4/F#3/Bb2. C4 = MIDI 60.")
    start_beat: Annotated[float, Field(ge=0, le=4096, allow_inf_nan=False,
                                      description="Start relative to the clip in quarter-note beats, 0..4096.")]
    length_beats: Annotated[float, Field(ge=0.001, le=4096, allow_inf_nan=False,
                                        description="Duration in quarter-note beats, 0.001..4096; must fit inside the clip.")]
    velocity: Annotated[int, Field(strict=True, ge=1, le=127, description="MIDI velocity, integer 1..127.")] = 100
    chance: Annotated[NoteChance | None, Field(
        description="Optional per-note playback probability 0..1 (default 1.0 plays every cycle).")] = None
    velocity_range: Annotated[NoteVelocityRange | None, Field(
        description="Optional signed uniform velocity deviation -127..127 around velocity (default 0).")] = None

    @field_validator("pitch")
    @classmethod
    def resolve_pitch(cls, value: int | str) -> int:
        return parse_note_pitch(value)

    @field_validator("chance")
    @classmethod
    def normalize_chance(cls, value: float | int | None) -> float | None:
        return None if value is None else float(value)

    def native(self) -> dict:
        item = {"pitch": self.pitch, "startBeat": self.start_beat,
                "lengthBeats": self.length_beats, "velocity": self.velocity}
        if self.chance is not None and abs(float(self.chance) - 1.0) > 1e-9:
            item["chance"] = float(self.chance)
        if self.velocity_range not in (None, 0):
            item["velocityRange"] = self.velocity_range
        return item


Notes = Annotated[list[MidiNote], Field(max_length=10000, description=(
    "Up to 10000 MIDI notes. Positions are relative to the clip in quarter-note beats. "
    "All notes must fit; invalid notes are rejected without clamping."
))]


class Playback(InputModel):
    action: Literal["play", "stop"] = Field(description="Start or stop playback.")


class Seek(InputModel):
    action: Literal["seek"] = Field(description="Move the playhead.")
    beat: Beat


class Loop(InputModel):
    action: Literal["set_loop"] = Field(description="Change looping or its range; omitted fields keep their values.")
    enabled: Annotated[bool | None, Field(description="Enable or disable looping.")] = None
    start_beat: Beat | None = None
    end_beat: Beat | None = None

    @model_validator(mode="after")
    def validate_range(self) -> Loop:
        if all(value is None for value in (self.enabled, self.start_beat, self.end_beat)):
            raise ValueError("Set enabled, start_beat or end_beat")
        if self.start_beat is not None and self.end_beat is not None and self.end_beat <= self.start_beat:
            raise ValueError("end_beat must be greater than start_beat")
        return self


class Punch(InputModel):
    action: Literal["set_punch"] = Field(description="Configure automatic audio and MIDI punch recording. Enabling it turns off looping.")
    enabled: bool | None = None
    start_beat: Beat | None = None
    end_beat: Beat | None = None
    pre_roll_bars: Annotated[int, Field(strict=True, ge=0, le=8, description="Bars of playback before punch-in.")] | None = None
    post_roll_bars: Annotated[int, Field(strict=True, ge=0, le=8, description="Bars of playback after punch-out before transport stops.")] | None = None
    count_in: Annotated[bool, Field(description="Add metronome ticks during the pre-roll.")] | None = None
    midi_mode: Annotated[Literal["replace", "layer"], Field(description="Select MIDI punch takes in the marked range, or add a separate overlapping MIDI clip.")] | None = None

    @model_validator(mode="after")
    def validate_range(self) -> Punch:
        if not self.model_dump(exclude={"action"}, exclude_none=True):
            raise ValueError("Set a punch range, enable state, roll option or MIDI mode")
        if self.start_beat is not None and self.end_beat is not None and self.end_beat <= self.start_beat:
            raise ValueError("end_beat must be greater than start_beat")
        return self


class MidiCycle(InputModel):
    action: Literal["set_midi_cycle"] = Field(description="Set the project MIDI loop recording mode.")
    mode: Literal["takes", "overdub"] = Field(description="Keep each recorded pass separately, or layer previous passes live.")


class MidiTakeRange(InputModel):
    action: Literal["choose", "audition"]
    clip_id: Id
    take_id: Annotated[int, Field(strict=True, ge=1, description="Local ID returned by get_midi_takes.")]
    start_beat: Beat | None = None
    end_beat: Beat | None = None


class RenameMidiTake(InputModel):
    action: Literal["rename"]
    clip_id: Id
    take_id: Annotated[int, Field(strict=True, ge=1)]
    name: Name


class StopMidiTakeAudition(InputModel):
    action: Literal["stop_audition"]


MidiTakeCommand = Annotated[MidiTakeRange | RenameMidiTake | StopMidiTakeAudition, Field(discriminator="action")]

TrackVersionId = Annotated[str, Field(pattern=r"^(original|[0-9a-f]{32})$", description="Version ID from get_track_versions, scoped to a track.")]
TrackVersionName = Annotated[str, Field(min_length=1, max_length=80, pattern=r"^[^\r\n\t]+$")]


class TrackVersionTarget(InputModel):
    track_id: Annotated[TrackId, Field(serialization_alias="trackId")]
    version_id: Annotated[TrackVersionId, Field(serialization_alias="versionId")]


TrackVersionTargets = Annotated[list[TrackVersionTarget], Field(min_length=1, max_length=128)]


class CreateTrackVersions(InputModel):
    action: Literal["create"]
    track_ids: Annotated[list[TrackId], Field(min_length=1, max_length=128, serialization_alias="trackIds")]
    name: TrackVersionName
    source: Literal["copy", "empty"]


class SelectTrackVersions(InputModel):
    action: Literal["activate", "delete"]
    targets: TrackVersionTargets


class RenameTrackVersions(InputModel):
    action: Literal["rename"]
    targets: TrackVersionTargets
    name: TrackVersionName


class CopyTrackVersionClips(InputModel):
    action: Literal["copy_clips"]
    track_id: Annotated[TrackId, Field(serialization_alias="trackId")]
    version_id: Annotated[TrackVersionId, Field(serialization_alias="versionId")]
    clip_ids: Annotated[list[Id], Field(min_length=1, max_length=512, serialization_alias="clipIds")]


TrackVersionCommand = Annotated[CreateTrackVersions | SelectTrackVersions | RenameTrackVersions | CopyTrackVersionClips,
                                Field(discriminator="action")]

MacroValue = Annotated[float, Field(strict=True, ge=0, le=1, allow_inf_nan=False)]
MacroName = Annotated[str, Field(min_length=1, max_length=80, pattern=r"^[^\r\n\t]+$")]
MacroVariationId = Annotated[str, Field(pattern=r"^[0-9a-f]{32}$")]


class MacroMapping(InputModel):
    instance_id: Annotated[Id, Field(serialization_alias="instanceId")]
    parameter_id: Annotated[Id, Field(serialization_alias="parameterId")]
    from_value: Annotated[MacroValue, Field(serialization_alias="from")]
    to_value: Annotated[MacroValue, Field(serialization_alias="to")]
    curve: Literal["linear", "ease_in", "ease_out"] = "linear"


class ConfigureTrackMacro(InputModel):
    action: Literal["configure"]
    macro_id: Annotated[Id | None, Field(serialization_alias="macroId")] = None
    name: MacroName | None = None
    value: MacroValue | None = None
    mappings: Annotated[list[MacroMapping] | None, Field(max_length=32)] = None

    @model_validator(mode="after")
    def require_name_for_creation(self):
        if self.macro_id is None and self.name is None:
            raise ValueError("Provide a name for a new track macro")
        return self


class SetTrackMacro(InputModel):
    action: Literal["set"]
    macro_id: Annotated[Id, Field(serialization_alias="macroId")]
    value: MacroValue


class RemoveTrackMacro(InputModel):
    action: Literal["remove"]
    macro_id: Annotated[Id, Field(serialization_alias="macroId")]


class CaptureMacroVariation(InputModel):
    action: Literal["capture_variation"]
    name: MacroName
    variation_id: Annotated[MacroVariationId | None, Field(serialization_alias="variationId")] = None


class EditMacroVariation(InputModel):
    action: Literal["recall_variation", "delete_variation"]
    variation_id: Annotated[MacroVariationId, Field(serialization_alias="variationId")]


TrackMacroCommand = Annotated[ConfigureTrackMacro | SetTrackMacro | RemoveTrackMacro | CaptureMacroVariation | EditMacroVariation,
                              Field(discriminator="action")]

RackName = Annotated[str, Field(min_length=1, max_length=80, pattern=r"^[^\r\n\t]+$")]
RackIndex = Annotated[int, Field(strict=True, ge=0, le=128)]
RackGain = Annotated[float, Field(strict=True, ge=-100, le=6, allow_inf_nan=False)]
RackMidiValue = Annotated[int, Field(strict=True, ge=0, le=127)]
RackPitch = Annotated[RackMidiValue | str, AfterValidator(parse_note_pitch)]


class ParallelRackTarget(InputModel):
    rack_id: Annotated[Id, Field(serialization_alias="rackId")]


class ParallelBranchTarget(ParallelRackTarget):
    branch_id: Annotated[Id, Field(serialization_alias="branchId")]


class CreateParallelRack(InputModel):
    action: Literal["create"]
    kind: Literal["effect", "instrument"]
    name: RackName | None = None
    index: RackIndex | None = None
    instance_ids: Annotated[list[Id] | None, Field(min_length=1, max_length=16, serialization_alias="instanceIds")] = None


class RenameParallelRack(ParallelRackTarget):
    action: Literal["rename"]
    name: RackName


class RemoveParallelRack(ParallelRackTarget):
    action: Literal["remove"]


class AddParallelBranch(ParallelRackTarget):
    action: Literal["branch_add"]
    name: RackName | None = None
    muted: Annotated[bool, Field(strict=True)] | None = None


class MixParallelBranch(ParallelBranchTarget):
    action: Literal["branch_set"]
    name: RackName | None = None
    gain_db: Annotated[RackGain | None, Field(serialization_alias="gainDb")] = None
    pan: Pan | None = None
    muted: Annotated[bool, Field(strict=True)] | None = None
    solo: Annotated[bool, Field(strict=True)] | None = None

    @model_validator(mode="after")
    def require_change(self):
        if all(value is None for value in (self.name, self.gain_db, self.pan, self.muted, self.solo)):
            raise ValueError("Choose a branch setting to change")
        return self


class RemoveParallelBranch(ParallelBranchTarget):
    action: Literal["branch_remove"]


class MoveParallelDevice(ParallelBranchTarget):
    action: Literal["device_move"]
    instance_id: Annotated[Id, Field(serialization_alias="instanceId")]
    index: RackIndex | None = None


class RackRange(InputModel):
    low: RackMidiValue
    high: RackMidiValue
    fade_in: Annotated[RackMidiValue, Field(serialization_alias="fadeIn")] = 0
    fade_out: Annotated[RackMidiValue, Field(serialization_alias="fadeOut")] = 0

    @model_validator(mode="after")
    def validate_span(self):
        if self.high < self.low or self.fade_in + self.fade_out > self.high - self.low:
            raise ValueError("A zone must have ordered bounds and contain both fades")
        return self


class RackZoneSettings(InputModel):
    keys: RackRange | None = None
    velocity: RackRange | None = None
    selector: RackRange | None = None
    transpose: Annotated[int, Field(strict=True, ge=-48, le=48)] = 0

    @model_validator(mode="after")
    def validate_velocity(self):
        if self.velocity is not None and self.velocity.low < 1:
            raise ValueError("A velocity zone starts at 1 or higher")
        return self


class RackZoneEdit(InputModel):
    branch_id: Annotated[Id, Field(serialization_alias="branchId")]
    zone: RackZoneSettings


class SetRackZones(ParallelRackTarget):
    action: Literal["zones_set"]
    zones: Annotated[list[RackZoneEdit], Field(min_length=1, max_length=8)]


class SetRackSelector(ParallelRackTarget):
    action: Literal["selector_set"]
    position: RackMidiValue


TrackRackCommand = Annotated[CreateParallelRack | RenameParallelRack | RemoveParallelRack | AddParallelBranch
                            | MixParallelBranch | RemoveParallelBranch | MoveParallelDevice | SetRackZones
                            | SetRackSelector, Field(discriminator="action")]


TempoBpm = Annotated[float, Field(ge=20, le=300, allow_inf_nan=False,
                                 description="Tempo in quarter-note beats per minute, 20..300.")]
TempoTransition = Annotated[Literal["step", "linear"], Field(description="Hold this BPM or ramp to the following point.")]


class Tempo(InputModel):
    action: Literal["set_tempo"] = Field(description="Insert or update a tempo point. Omit beat to edit the opening tempo.")
    bpm: TempoBpm
    beat: Beat | None = None
    transition: TempoTransition | None = None
    end_bpm: Annotated[TempoBpm | None, Field(description="Independent end of a linear ramp. Pass null to follow the next point.")] = None
    from_beat: Annotated[Beat | None, Field(description="Existing point position when moving it to beat.")] = None

    @model_validator(mode="after")
    def validate_move(self) -> Tempo:
        if self.from_beat is not None and self.beat is None:
            raise ValueError("Supply a destination beat when moving a tempo point")
        if self.transition == "step" and self.end_bpm is not None:
            raise ValueError("end_bpm needs a linear transition")
        return self


class RemoveTempo(InputModel):
    action: Literal["remove_tempo_point"] = Field(description="Remove a tempo point after beat zero.")
    beat: Annotated[Beat, Field(gt=0)]


class TempoPoint(InputModel):
    beat: Beat
    bpm: TempoBpm
    transition: TempoTransition = "step"
    end_bpm: Annotated[TempoBpm | None, Field(description="BPM reached just before the following point.")] = None

    @model_validator(mode="after")
    def validate_transition(self) -> TempoPoint:
        if self.transition == "step" and self.end_bpm is not None:
            raise ValueError("end_bpm needs a linear transition")
        return self


class TempoMap(InputModel):
    action: Literal["set_tempo_map"] = Field(description="Replace the complete map in one undoable edit.")
    points: Annotated[list[TempoPoint], Field(min_length=1, max_length=512)]

    @model_validator(mode="after")
    def validate_points(self) -> TempoMap:
        beats = sorted(point.beat for point in self.points)
        if beats[0] != 0:
            raise ValueError("Include an opening tempo point at beat 0")
        if any(end - start < 1 / 960 - 1e-8 for start, end in zip(beats, beats[1:])):
            raise ValueError("Tempo points must be at least one MIDI tick apart")
        return self


TimelineSeconds = Annotated[float, Field(ge=0, allow_inf_nan=False, description="Position in elapsed seconds.")]


class WarpAnchor(InputModel):
    source_seconds: Annotated[float, Field(ge=0, allow_inf_nan=False, description="Seconds from the start of the original audio file.")]
    target_beat: Annotated[Beat, Field(description="Quarter-note beat measured from the warped position of source second zero.")]


class EnableWarp(InputModel):
    action: Literal["enable"]
    source_bpm: Annotated[float, Field(ge=10, le=600, allow_inf_nan=False,
        description="Known source BPM. Omit to keep the current clip start and length on the grid.")] | None = None


class SetWarpAnchors(InputModel):
    action: Literal["replace_anchors"]
    revision: Annotated[int, Field(strict=True, ge=0, description="Revision returned by get_audio_warp. Stale changes are rejected.")]
    anchors: Annotated[list[WarpAnchor], Field(min_length=2, max_length=4098)]

    @model_validator(mode="after")
    def ordered_anchors(self) -> SetWarpAnchors:
        if self.anchors[0].source_seconds != 0 or self.anchors[0].target_beat != 0:
            raise ValueError("The first Warp anchor must be at source 0, beat 0")
        for left, right in zip(self.anchors, self.anchors[1:]):
            if right.source_seconds <= left.source_seconds or right.target_beat - left.target_beat < 0.001 - 1e-7:
                raise ValueError("Warp anchors must advance in source time and target beats")
        return self


class DisableWarp(InputModel):
    action: Literal["disable"]


WarpCommand = Annotated[EnableWarp | SetWarpAnchors | DisableWarp, Field(discriminator="action")]


SourceSeconds = Annotated[float, Field(strict=True, ge=0, allow_inf_nan=False,
                                       description="Seconds from the beginning of the original audio file.")]

GrooveId = Annotated[str, Field(pattern=r"^[0-9a-f]{32}$", description="Template ID returned by get_grooves or save_groove.")]
GrooveName = Annotated[str, Field(min_length=1, max_length=100, pattern=r"^[^\r\n\t]+$")]
GrooveAmount = Annotated[float, Field(strict=True, ge=0, le=1, allow_inf_nan=False)]


class GrooveTiming(InputModel):
    timing: GrooveAmount = 1
    capture: Annotated[GrooveAmount, Field(description="Eligible distance to the base grid as a fraction of a half step.")] = 1
    phase: Annotated[Literal["clip", "bar"], Field(description="Start the repeating template at the clip start or the containing bar start.")] = "clip"


class GrooveTarget(InputModel):
    clip_id: Annotated[Id, Field(serialization_alias="clipId")]
    note_indices: Annotated[list[Annotated[int, Field(strict=True, ge=0, lt=10000)]] | None,
                            Field(min_length=1, max_length=10000, serialization_alias="noteIndices",
                                  description="Optional zero-based indices in get_clip_notes order.")] = None

    @field_validator("note_indices")
    @classmethod
    def distinct_indices(cls, indices: list[int] | None) -> list[int] | None:
        if indices is not None and len(set(indices)) != len(indices):
            raise ValueError("Use each MIDI note index once")
        return indices


class GrooveHit(InputModel):
    source_seconds: Annotated[SourceSeconds, Field(serialization_alias="sourceSeconds")]
    strength: Annotated[GrooveAmount | None, Field(description="Relative strength from get_audio_transients, or omit for timing only.")] = None


class GrooveAudio(InputModel):
    source_version: Annotated[str, Field(min_length=1, serialization_alias="sourceVersion")]
    hits: Annotated[list[GrooveHit], Field(min_length=1, max_length=512)]

    @model_validator(mode="after")
    def distinct_hits(self) -> GrooveAudio:
        if len({hit.source_seconds for hit in self.hits}) != len(self.hits):
            raise ValueError("Use each audio hit once")
        return self


class GrooveCapture(GrooveTarget):
    name: GrooveName
    grid: Annotated[float, Field(strict=True, ge=.03125, le=4, allow_inf_nan=False, description="Base grid in quarter-note beats.")]
    step_count: Annotated[int | None, Field(strict=True, ge=1, le=256, serialization_alias="stepCount")] = None
    audio: GrooveAudio | None = None

    @model_validator(mode="after")
    def capture_one_source(self) -> GrooveCapture:
        if self.audio is not None and self.note_indices is not None:
            raise ValueError("Use audio hits or MIDI note indices")
        return self


class MidiGroove(GrooveTiming):
    groove_id: Annotated[GrooveId, Field(serialization_alias="grooveId")]
    targets: Annotated[list[GrooveTarget], Field(min_length=1, max_length=32)]
    velocity: Annotated[GrooveAmount, Field(description="Amount of the template's relative accent to add to each target velocity.")] = 0

    @model_validator(mode="after")
    def distinct_targets(self) -> MidiGroove:
        if len({target.clip_id for target in self.targets}) != len(self.targets):
            raise ValueError("Use each groove target once")
        return self


class RenameGroove(InputModel):
    action: Literal["rename"]
    groove_id: Annotated[GrooveId, Field(serialization_alias="grooveId")]
    name: GrooveName


class RemoveGroove(InputModel):
    action: Literal["remove"]
    groove_id: Annotated[GrooveId, Field(serialization_alias="grooveId")]


GrooveCommand = Annotated[RenameGroove | RemoveGroove, Field(discriminator="action")]


class TransientPoints(InputModel):
    source_seconds: Annotated[list[SourceSeconds], Field(min_length=1, max_length=256, serialization_alias="sourceSeconds")]

    @field_validator("source_seconds")
    @classmethod
    def distinct_points(cls, points: list[float]) -> list[float]:
        if len(set(points)) != len(points):
            raise ValueError("Use each transient once")
        return points


class SliceTransients(TransientPoints):
    mode: Literal["slice"]


class SliceToPads(TransientPoints):
    mode: Literal["pads"]
    source_seconds: Annotated[list[SourceSeconds], Field(min_length=1, max_length=31, serialization_alias="sourceSeconds")]
    first_note: Annotated[int, Field(strict=True, ge=0, le=127, serialization_alias="firstNote",
                                    description="MIDI note of the first pad. The remaining pads use consecutive notes.")] = 36
    mute_source: Annotated[bool, Field(strict=True, serialization_alias="muteSource",
                                      description="Mute the original clip after the new drum track is ready.")] = True

    @model_validator(mode="after")
    def pad_range(self) -> SliceToPads:
        if self.first_note + len(self.source_seconds) > 127:
            raise ValueError("The pad range must end at MIDI note 127 or lower")
        return self


class QuantizeTransients(TransientPoints):
    mode: Literal["quantize"]
    grid: Annotated[float, Field(strict=True, ge=.03125, le=4, allow_inf_nan=False,
                                  description="Grid spacing in quarter-note beats. A sixteenth note is 0.25.")]
    strength: Annotated[float, Field(strict=True, ge=0, le=1, allow_inf_nan=False,
                                      description="Fraction of the grid correction. Zero adds anchors in place.")] = 1


class GrooveTransients(TransientPoints, GrooveTiming):
    mode: Literal["groove"]
    groove_id: Annotated[GrooveId, Field(serialization_alias="grooveId")]


TransientEdit = Annotated[SliceTransients | QuantizeTransients | SliceToPads | GrooveTransients, Field(discriminator="mode")]


class TimelinePositions(InputModel):
    beats: Annotated[list[Beat], Field(min_length=1, max_length=64)] | None = None
    seconds: Annotated[list[TimelineSeconds], Field(min_length=1, max_length=64)] | None = None

    @model_validator(mode="after")
    def validate_units(self) -> TimelinePositions:
        if (self.beats is None) == (self.seconds is None):
            raise ValueError("Choose beats or seconds")
        return self


class TimeSignature(InputModel):
    action: Literal["set_time_signature"] = Field(description="Insert or update a time signature. Omit beat to set the opening meter.")
    numerator: Annotated[int, Field(strict=True, ge=1, le=32, description="Time signature numerator, integer 1..32.")]
    denominator: Denominator
    beat: Beat | None = None
    from_beat: Annotated[Beat | None, Field(description="Existing change position when moving it to beat.")] = None

    @model_validator(mode="after")
    def validate_move(self) -> TimeSignature:
        if self.from_beat is not None and self.beat is None:
            raise ValueError("Supply a destination beat when moving a time signature")
        return self


class RemoveTimeSignature(InputModel):
    action: Literal["remove_time_signature"] = Field(description="Remove a time signature change after beat zero.")
    beat: Annotated[Beat, Field(gt=0)]


class Metronome(InputModel):
    action: Literal["set_metronome"] = Field(description="Control the metronome and its first-beat accent.")
    enabled: Annotated[bool | None, Field(description="True enables the metronome.")] = None
    accent_bars: Annotated[bool | None, Field(description="Emphasize the first beat of each bar.")] = None

    @model_validator(mode="after")
    def validate_settings(self) -> Metronome:
        if self.enabled is None and self.accent_bars is None:
            raise ValueError("Supply enabled or accent_bars")
        return self


TransportCommand = Annotated[Playback | Seek | Loop | Punch | MidiCycle | Tempo | RemoveTempo | TempoMap | TimeSignature | RemoveTimeSignature | Metronome,
                             Field(discriminator="action", description="One typed transport or musical-settings command.")]


MarkerId = Annotated[str, Field(pattern=r"^[0-9a-f]{32}$", description="Marker ID from get_project.")]
MarkerName = Annotated[str, Field(min_length=1, max_length=100, pattern=r"^[^\r\n\t]+$", description="One-line marker label.")]
ChainId = Annotated[str, Field(pattern=r"^[0-9a-f]{32}$", description="Playback order ID from get_project.")]


class ChainStep(InputModel):
    marker_id: MarkerId
    repeats: Annotated[int, Field(strict=True, ge=1, le=32)] = 1


class SaveChain(InputModel):
    action: Literal["save"]
    name: MarkerName
    steps: Annotated[list[ChainStep], Field(min_length=1, max_length=64)]
    chain_id: ChainId | None = None
    revision: Annotated[int | None, Field(strict=True, ge=0, description="Use the revision read with the order when replacing it.")] = None

    @model_validator(mode="after")
    def validate_order(self) -> SaveChain:
        if sum(step.repeats for step in self.steps) > 256:
            raise ValueError("A playback order can have at most 256 occurrences")
        if self.chain_id is not None and self.revision is None:
            raise ValueError("Pass the revision from get_project or get_arrangement_chain to replace an existing order")
        return self


class RemoveChain(InputModel):
    action: Literal["remove"]
    chain_id: ChainId


ChainCommand = Annotated[SaveChain | RemoveChain, Field(discriminator="action")]


SceneId = Annotated[str, Field(pattern=r"^[0-9a-f]{32}$", description="Scene ID from get_scene_grid.")]
SceneName = Annotated[str, Field(min_length=1, max_length=100, pattern=r"^[^\r\n\t]+$")]
SceneQuantize = Literal["bar", "beat", "half", "immediate"]


class SaveScene(InputModel):
    action: Literal["save"]
    name: SceneName
    scene_id: SceneId | None = None
    color: Color | None = None
    stop_empty: Annotated[bool | None, Field(description="When the whole row launches, stop scene clips on its blank tracks.")] = None


class RemoveScene(InputModel):
    action: Literal["remove"]
    scene_id: SceneId


class MoveScene(InputModel):
    action: Literal["move"]
    scene_id: SceneId
    index: Annotated[int, Field(strict=True, ge=0, le=63, description="Zero-based scene row index.")]


class SetSceneCell(InputModel):
    action: Literal["cell"]
    scene_id: SceneId
    track_id: TrackId
    source_clip_id: Annotated[Id | None, Field(description="Copy an independent timeline or scene clip into this cell.")] = None
    midi_length_beats: Annotated[ClipLength | None, Field(description="Create an empty editable MIDI clip in the cell.")] = None
    clear: bool = False
    name: SceneName | None = None
    loop: bool | None = None

    @model_validator(mode="after")
    def validate_cell(self) -> SetSceneCell:
        sources = int(self.source_clip_id is not None) + int(self.midi_length_beats is not None) + int(self.clear)
        if sources > 1 or (self.clear and (self.name is not None or self.loop is not None)):
            raise ValueError("Choose one cell action: copy a clip, create empty MIDI, clear, or edit metadata")
        if not sources and self.name is None and self.loop is None:
            raise ValueError("Provide a clip source, length, name, loop mode or clear")
        return self


SceneCommand = Annotated[SaveScene | RemoveScene | MoveScene | SetSceneCell, Field(discriminator="action")]

FollowActionType = Literal["none", "stop", "again", "previous", "next", "first", "last", "any", "other", "jump"]
FollowQuantize = Literal["none", "bar", "beat", "half", "immediate"]
FollowSeed = Annotated[int, Field(strict=True, ge=0, le=4294967295, description="Unsigned 32-bit PRNG seed, 0..4294967295.")]
FollowChance = Annotated[float, Field(strict=True, ge=0, le=1, allow_inf_nan=False)] | Annotated[int, Field(strict=True, ge=0, le=1)]
FollowBeats = Annotated[float, Field(strict=True, ge=0.0625, le=4096, allow_inf_nan=False)] | Annotated[int, Field(strict=True, ge=1, le=4096)]
FollowLoops = Annotated[int, Field(strict=True, ge=1, le=1024, description="Number of follow-time cycles before evaluating A/B, 1..1024.")]
FollowBars = Annotated[int, Field(strict=True, ge=1, le=1024, description="Number of bars before evaluating scene follow actions, 1..1024.")]
JumpIndex = Annotated[int, Field(strict=True, ge=0, le=63, description="Zero-based target scene row index.")]


PitchClass = Annotated[
    Annotated[int, Field(strict=True, ge=0, le=11)] | Annotated[str, Field(pattern=r"^[A-Ga-g][#b♯♭]?$")],
    AfterValidator(lambda value: parse_note_pitch(value + "4") % 12 if isinstance(value, str) else value),
    Field(description="Pitch class 0–11 (C = 0), or a note name such as C, F# or Bb.")]
ChordQuality = Literal["major", "minor", "diminished", "augmented", "sus2", "sus4", "power", "sixth", "minor6",
                       "dominant7", "major7", "minor7", "half_diminished7", "diminished7", "minor_major7",
                       "add9", "dominant9", "major9", "minor9"]
HarmonyScale = Literal["off", "major", "minor", "harmonic_minor", "melodic_minor", "dorian", "phrygian",
                       "lydian", "mixolydian", "locrian", "major_pentatonic", "minor_pentatonic"]
HarmonyOctave = Annotated[int, Field(strict=True, ge=0, le=6, description="Scientific octave, C4 = MIDI 60.")]
MidiVelocity = Annotated[int, Field(strict=True, ge=1, le=127)]


class ChordVoicing(InputModel):
    root: PitchClass
    quality: ChordQuality
    inversion: Annotated[int, Field(strict=True, ge=0, le=4)] = 0
    bass: PitchClass | None = None


class HarmonyChordInput(ChordVoicing):
    id: Annotated[str, Field(pattern=r"^[0-9a-f]{32}$", description="Keep the existing chord ID when editing it.")] | None = None
    start_beat: Beat
    end_beat: Beat

    @model_validator(mode="after")
    def positive_range(self) -> HarmonyChordInput:
        if self.end_beat <= self.start_beat:
            raise ValueError("Chord end must follow its start")
        return self


class HarmonyKeyInput(InputModel):
    beat: Beat
    root: PitchClass = 0
    scale: HarmonyScale


class HarmonySettings(InputModel):
    style: Literal["chords", "bass", "arp"] | None = None
    octave: HarmonyOctave | None = None
    velocity: MidiVelocity | None = None
    step_beats: Annotated[float | None, Field(ge=0.0625, le=4, allow_inf_nan=False)] = None
    gate: Annotated[float | None, Field(ge=0.1, le=1, allow_inf_nan=False)] = None


class HarmonyPartInput(HarmonySettings):
    start_beat: Beat
    end_beat: Beat

    @model_validator(mode="after")
    def positive_range(self) -> HarmonyPartInput:
        if not 0.001 - 1e-8 <= self.end_beat - self.start_beat <= 4096 + 1e-8:
            raise ValueError("Harmony part length must be 0.001 to 4096 quarter-note beats")
        return self


DrumNote = Annotated[int, Field(strict=True, ge=0, le=127, description="MIDI note for a pad, such as 36 for kick or 42 for closed hi-hat.")]
DrumName = Annotated[str, Field(min_length=1, max_length=100, pattern=r"^[^\r\n\t]+$")]
DrumPatternId = Annotated[str, Field(pattern=r"^[0-9a-f]{32}$", description="Pattern ID returned by get_drum_patterns.")]
DrumStepCount = Annotated[int, Field(strict=True, ge=1, le=128)]


def _drum_step_beats(value: float, allow_legacy: bool = False) -> float:
    for denominator in (1, 2, 3, 4, 6, 8, 12, 16):
        if abs(value - 1 / denominator) < 1e-5:
            return 1 / denominator
    if allow_legacy:
        return value  # The host verifies this matches an existing legacy rate.
    raise ValueError("step_beats must be 1, 1/2, 1/3, 1/4, 1/6, 1/8, 1/12 or 1/16 quarter-note beats")


DrumStepBeats = Annotated[float, Field(ge=1/16 - 1e-5, le=1 + 1e-5, allow_inf_nan=False)]


class SetDrumPad(InputModel):
    action: Literal["set"]
    path: HostPath | None = None
    name: DrumName | None = None
    gain_db: Annotated[float | None, Field(ge=-60, le=12, allow_inf_nan=False, serialization_alias="gainDb")] = None
    pan: Pan | None = None
    tune: Annotated[float | None, Field(ge=-24, le=24, allow_inf_nan=False, description="Pitch shift in semitones.")] = None
    choke: Annotated[int | None, Field(strict=True, ge=0, le=16, description="Pads in the same group cut each other off. Zero disables choking.")] = None
    start_seconds: Annotated[float | None, Field(ge=0, le=30, allow_inf_nan=False, serialization_alias="startSeconds")] = None
    end_seconds: Annotated[float | None, Field(ge=0, le=30, allow_inf_nan=False, serialization_alias="endSeconds")] = None
    muted: Annotated[bool | None, Field(strict=True)] = None
    gated: Annotated[bool | None, Field(strict=True, description="Stop the sample at note-off when true.")] = None
    zone: RackZoneSettings | None = None
    root: DrumNote | None = None
    mode: Literal["classic", "one_shot"] | None = None
    slot: Annotated[int | None, Field(strict=True, ge=0, le=31)] = None

    @model_validator(mode="after")
    def ordered_trim(self) -> SetDrumPad:
        if self.start_seconds is not None and self.end_seconds is not None and self.end_seconds <= self.start_seconds:
            raise ValueError("Drum sample end must follow its start")
        return self


class RemoveDrumPad(InputModel):
    action: Literal["remove"]


DrumPadCommand = Annotated[SetDrumPad | RemoveDrumPad, Field(discriminator="action")]


class LoadSampler(InputModel):
    path: HostPath
    track_id: Annotated[TrackId | None, Field(serialization_alias="trackId")] = None
    instance_id: Annotated[Id | None, Field(serialization_alias="instanceId")] = None
    mode: Literal["classic", "one_shot", "slice"] = "classic"
    note: DrumNote | None = None
    root: DrumNote | None = None
    slot: Annotated[int | None, Field(strict=True, ge=0, le=31)] = None
    zone: RackZoneSettings | None = None
    replace_all: Annotated[bool, Field(strict=True, serialization_alias="replaceAll")] = False
    sensitivity: Annotated[float, Field(ge=0, le=1, allow_inf_nan=False)] = .5
    gap_ms: Annotated[float, Field(ge=1, le=1000, allow_inf_nan=False, serialization_alias="gapMs")] = 30

    @model_validator(mode="after")
    def one_destination(self):
        if self.track_id is not None and self.instance_id is not None:
            raise ValueError("Choose a track or an existing sampler instance")
        return self


class DrumStepInput(InputModel):
    index: Annotated[int, Field(strict=True, ge=0, le=2047, description="Zero-based step at this lane's own step rate.")]
    velocity: MidiVelocity = 100
    repeats: Annotated[int, Field(strict=True, ge=1, le=8)] = 1
    offset: Annotated[float, Field(ge=-0.25, le=0.25, allow_inf_nan=False, description="Advance or delay as a fraction of one step.")] = 0
    gate: Annotated[float, Field(ge=0.1, le=1, allow_inf_nan=False)] = 0.8
    probability: Annotated[float | None, Field(ge=0, le=1, allow_inf_nan=False)] = None


class DrumLaneInput(InputModel):
    note: DrumNote
    cycle: Annotated[int, Field(strict=True, ge=0, le=2048, description="Repeat length in this lane's own steps. Zero spans the pattern duration.")] = 0
    step_beats: Annotated[DrumStepBeats | None, Field(serialization_alias="stepBeats",
        description="Quarter-note beats per lane step. Omit to inherit the pattern rate. Allowed values are 1, 1/2, 1/3, 1/4, 1/6, 1/8, 1/12 and 1/16.")] = None
    steps: Annotated[list[DrumStepInput], Field(max_length=2048)]

    @model_validator(mode="after")
    def unique_steps(self) -> DrumLaneInput:
        if len({step.index for step in self.steps}) != len(self.steps):
            raise ValueError("Step indices must be unique within a drum lane")
        if self.cycle and any(step.index >= self.cycle for step in self.steps):
            raise ValueError("Steps must be inside the lane's cycle")
        return self


class DrumPatternDraft(InputModel):
    seed: Annotated[int | None, Field(strict=True, ge=0, le=2147483647)] = None
    pattern_id: Annotated[DrumPatternId | None, Field(serialization_alias="patternId")] = None
    name: DrumName | None = None
    step_count: Annotated[DrumStepCount | None, Field(serialization_alias="stepCount")] = None
    step_beats: Annotated[DrumStepBeats | None, Field(serialization_alias="stepBeats",
        description="Default quarter-note beats per step. Allowed values are 1, 1/2, 1/3, 1/4, 1/6, 1/8, 1/12 and 1/16.")] = None
    swing: Annotated[float | None, Field(ge=0, le=0.4, allow_inf_nan=False, description="Delay each odd-indexed step by this fraction of a step.")] = None
    lanes: Annotated[list[DrumLaneInput] | None, Field(max_length=32)] = None

    @model_validator(mode="after")
    def validate_draft(self) -> DrumPatternDraft:
        if self.pattern_id is None and self.name is None:
            raise ValueError("Provide a name for a new drum pattern")
        if self.step_beats is not None:
            self.step_beats = _drum_step_beats(self.step_beats, allow_legacy=self.pattern_id is not None)
        if self.lanes is not None:
            if len({lane.note for lane in self.lanes}) != len(self.lanes):
                raise ValueError("Drum lane notes must be unique")
            pattern_count, pattern_rate = self.step_count, self.step_beats
            if self.pattern_id is None:
                pattern_count, pattern_rate = pattern_count or 16, pattern_rate or .25
            for lane in self.lanes:
                count = pattern_count
                if lane.step_beats is not None:
                    lane.step_beats = _drum_step_beats(lane.step_beats, allow_legacy=self.pattern_id is not None)
                    if pattern_count is None or pattern_rate is None:
                        continue
                    count = max(1, int(pattern_count * pattern_rate / lane.step_beats + .5 + 1e-12))
                if count is not None and (lane.cycle > count or any(step.index >= count for step in lane.steps)):
                    raise ValueError("Drum lanes and steps must fit the pattern at the lane's step rate")
        return self


class SaveDrumPattern(DrumPatternDraft):
    action: Literal["save"]


class CloneDrumPattern(InputModel):
    action: Literal["clone"]
    pattern_id: Annotated[DrumPatternId, Field(serialization_alias="patternId")]
    name: DrumName | None = None
    clip_id: Annotated[Id | None, Field(serialization_alias="clipId", description="Optional linked placement to switch to the independent clone.")] = None


class RemoveDrumPattern(InputModel):
    action: Literal["remove"]
    pattern_id: Annotated[DrumPatternId, Field(serialization_alias="patternId")]


class DetachDrumPattern(InputModel):
    action: Literal["detach"]
    clip_id: Annotated[Id, Field(serialization_alias="clipId")]


DrumPatternCommand = Annotated[SaveDrumPattern | CloneDrumPattern | RemoveDrumPattern | DetachDrumPattern, Field(discriminator="action")]


class PlaceDrumTimeline(InputModel):
    kind: Literal["timeline"]
    start_beat: Annotated[Beat, Field(serialization_alias="startBeat")]


class PlaceDrumScene(InputModel):
    kind: Literal["scene"]
    scene_id: Annotated[SceneId, Field(serialization_alias="sceneId")]
    loop: Annotated[bool, Field(strict=True)] = True


DrumPlacement = Annotated[PlaceDrumTimeline | PlaceDrumScene, Field(discriminator="kind")]


class CreateMarker(InputModel):
    action: Literal["create"]
    name: MarkerName
    start_beat: Beat
    end_beat: Annotated[Beat | None, Field(description="Omit for a point marker. Supply an end to mark a range.")] = None
    color: Color | None = None


class UpdateMarker(InputModel):
    action: Literal["update"]
    marker_id: MarkerId
    name: MarkerName | None = None
    start_beat: Beat | None = None
    end_beat: Annotated[Beat | None, Field(description="Omit to keep the end. Pass null to turn a range into a point.")] = None
    color: Color | None = None

    @model_validator(mode="after")
    def validate_change(self) -> UpdateMarker:
        if self.name is None and self.start_beat is None and self.color is None and "end_beat" not in self.model_fields_set:
            raise ValueError("Supply a new name, start_beat, end_beat or color")
        return self


class RemoveMarker(InputModel):
    action: Literal["remove"]
    marker_id: MarkerId


MarkerCommand = Annotated[CreateMarker | UpdateMarker | RemoveMarker, Field(discriminator="action")]


class RemovePlugin(InputModel):
    action: Literal["remove"] = Field(description="Remove a plugin instance from its chain.")


class EnablePlugin(InputModel):
    action: Literal["set_enabled"] = Field(description="Enable a plugin or bypass it.")
    enabled: Annotated[bool, Field(description="True enables processing; false bypasses the plugin.")]


class OpenPluginEditor(InputModel):
    action: Literal["open_editor"] = Field(description="Open the native plugin editor (generic editor for built-ins).")


PluginCommand = Annotated[RemovePlugin | EnablePlugin | OpenPluginEditor,
                          Field(discriminator="action", description="One typed plugin control command.")]


class SidechainSourceInput(InputModel):
    track_id: Annotated[str, Field(min_length=1, description="Source track whose signal keys the effect.")]
    gain_db: Annotated[float, Field(ge=-48, le=12, allow_inf_nan=False,
                                    description="Detector gain for this source in dB (does not change the mix).")] = 0
    pre_fader: Annotated[bool, Field(description="Tap before the source track's fader (true) or after it (false).")] = False


class ParameterValue(InputModel):
    parameter_id: Annotated[str, Field(min_length=1, description="Parameter ID from get_plugin_parameters.")]
    normalized: Annotated[float | None, Field(ge=0, le=1, allow_inf_nan=False,
                                              description="Normalized plugin value, 0..1 (not dB or Hz).")] = None
    value: Annotated[float | None, Field(allow_inf_nan=False,
                                         description="Value in the parameter's own unit (dB, ms, Hz, %, s; a choice index for "
                                                     "choice parameters). Only for parameters that report minimum/maximum "
                                                     "(AI for Music built-ins). Supply exactly one of normalized, value or choice.")] = None
    choice: Annotated[str | None, Field(min_length=1, max_length=64,
                                        description="Option label of a choice parameter, exactly as listed in its choices "
                                                    "(e.g. '梯形低通', '滤波1 截止', 'LFO1').")] = None

    @model_validator(mode="after")
    def _one_value(self):
        if sum(item is not None for item in (self.normalized, self.value, self.choice)) != 1:
            raise ValueError("Supply exactly one of normalized, value or choice")
        return self


PlayerKind = Literal["drummer", "bass", "keyboard"]
PlayerStyle = Literal["pop", "rock", "rnb", "lofi", "electronic", "jazz", "funk", "bossa"]
PlayerTexture = Literal["block", "arpeggio", "syncopated"]
PlayerUnit = Annotated[float, Field(strict=True, ge=0, le=1, allow_inf_nan=False)]
PlayerSwing = Annotated[float, Field(strict=True, ge=0.5, le=0.75, allow_inf_nan=False)]
PlayerSeed = Annotated[int, Field(strict=True, ge=0, le=4294967295)]
PlayerPitch = Annotated[RackMidiValue | str, AfterValidator(parse_note_pitch)]
PlayerStartBeat = Annotated[float, Field(strict=True, ge=0, le=1_000_000, allow_inf_nan=False,
                                         description="Clip start in quarter-note beats, 0..1000000.")]
PlayerLengthBeats = Annotated[float, Field(strict=True, ge=0.0625, le=4096, allow_inf_nan=False,
                                           description="Player clip duration in quarter-note beats, 0.0625..4096.")]
PlayerReferenceId = Annotated[str, Field(strict=True, max_length=128,
                                         description="Reference track or groove ID; empty string clears the reference.")]
PlayerStrictBool = Annotated[bool, Field(strict=True)]


class PlayerPieces(InputModel):
    """Enabled drum pieces for a drummer player clip."""

    model_config = ConfigDict(extra="forbid", populate_by_name=True)

    kick: PlayerStrictBool | None = None
    snare: PlayerStrictBool | None = None
    closed_hat: Annotated[PlayerStrictBool | None, Field(
        validation_alias=AliasChoices("closed_hat", "closedHat"), serialization_alias="closedHat")] = None
    open_hat: Annotated[PlayerStrictBool | None, Field(
        validation_alias=AliasChoices("open_hat", "openHat"), serialization_alias="openHat")] = None
    toms: PlayerStrictBool | None = None
    crash: PlayerStrictBool | None = None
    percussion: PlayerStrictBool | None = None
    clap: PlayerStrictBool | None = None

    @model_validator(mode="after")
    def require_piece(self) -> PlayerPieces:
        if not self.model_dump(exclude_none=True):
            raise ValueError("Choose at least one drum piece flag")
        return self


MixGoal = Literal["balanced", "vocal_focus", "bright", "warm", "punchy", "wide"]
MixTrackRole = Literal[
    "auto", "vocal", "kick", "bass", "snare", "drums",
    "keys", "guitar", "pad", "synth", "fx", "bus",
]
MixAuditionMode = Literal["before", "after", "reference", "off"]
MixCeilingDbTp = Annotated[float, Field(strict=True, ge=-6.0, le=-0.1, allow_inf_nan=False,
                                        description="True-peak limiter ceiling in dBTP, -6.0..-0.1.")]
MixTargetLoudnessLufs = Annotated[float, Field(strict=True, ge=-30.0, le=-5.0, allow_inf_nan=False,
                                               description="Optional target integrated loudness in LUFS, -30.0..-5.0.")]


def _non_blank_pattern_name(value: str) -> str:
    trimmed = value.strip()
    if not trimmed:
        raise ValueError("Use a single-line pattern name of 1 to 80 characters")
    return trimmed


MultiPatternId = Annotated[str, Field(pattern=r"^[0-9a-f]{32}$",
                                      description="Multi-track pattern ID from get_project or pattern.get.")]
PatternInstanceId = Annotated[str, Field(pattern=r"^[0-9a-f]{32}$",
                                         description="Pattern placement instance ID from Clip.pattern_instance_id or pattern.place.")]
PatternName = Annotated[str, Field(strict=True, min_length=1, max_length=80, pattern=r"^[^\r\n\t]+$",
                                   description="One-line pattern name, 1..80 characters."),
                        AfterValidator(_non_blank_pattern_name)]
PatternLengthBeats = Annotated[float, Field(strict=True, ge=0.0625, le=4096, allow_inf_nan=False,
                                            description="Pattern duration in quarter-note beats, 0.0625..4096 (default 16 = 4 bars in 4/4).")]
PatternBeat = Annotated[float, Field(strict=True, ge=0, le=1_000_000, allow_inf_nan=False,
                                     description="Timeline position in quarter-note beats, 0..1000000.")]
PatternEndBeat = Annotated[float, Field(strict=True, ge=0.001, le=1_004_096, allow_inf_nan=False,
                                        description="Timeline end position in quarter-note beats.")]


class PatternLaneInput(InputModel):
    """One instrument-track lane inside a multi-track pattern."""

    model_config = ConfigDict(extra="forbid", populate_by_name=True)

    track_id: Annotated[TrackId, Field(
        validation_alias=AliasChoices("track_id", "trackId"), serialization_alias="trackId")]
    notes: Notes = Field(default_factory=list)
    midi_channel: Annotated[int | None, Field(
        strict=True, ge=1, le=16,
        validation_alias=AliasChoices("midi_channel", "midiChannel"), serialization_alias="midiChannel")] = None

    def native(self) -> dict:
        payload: dict = {
            "trackId": self.track_id,
            "notes": [note.native() for note in self.notes],
        }
        if self.midi_channel is not None:
            payload["midiChannel"] = self.midi_channel
        return payload


def _non_blank_cue_name(value: str) -> str:
    trimmed = value.strip()
    if not trimmed:
        raise ValueError("Cue name must be 1 to 100 characters on one line")
    return trimmed


def _valid_cue_output_channels(channels: list[int]) -> list[int]:
    left, right = channels
    if left == right:
        raise ValueError("Cue output channels must be two distinct positive channel numbers")
    if left <= 2 or right <= 2:
        raise ValueError("Cue output cannot use main output channels 1/2")
    return channels


CueId = Annotated[str, Field(strict=True, min_length=1, max_length=128, pattern=r"^[^\r\n\t]+$",
                             description="Cue ID from cue.get or get_project.")]
CueName = Annotated[str, Field(strict=True, min_length=1, max_length=100, pattern=r"^[^\r\n\t]+$",
                               description="One-line cue mix name, 1..100 characters."),
                    AfterValidator(_non_blank_cue_name)]
CueGainDb = Annotated[float, Field(strict=True, ge=-100.0, le=12.0, allow_inf_nan=False,
                                   description="Gain in dB, -100..12.")]
CueOutputChannels = Annotated[
    list[Annotated[int, Field(strict=True, ge=1, le=256)]],
    Field(min_length=2, max_length=2, description="1-based stereo output channel pair [left, right], excluding 1/2."),
    AfterValidator(_valid_cue_output_channels),
]
MetronomeTargetMode = Literal["main", "cues", "both"]


LogicalMode = Literal["select", "transform", "delete", "copy"]
LogicalConditionProperty = Literal[
    "pitch", "pitchClass", "velocity", "length", "position", "beatPosition",
    "barBeat", "chance", "muted", "inScale", "chordRank", "chordSize", "index",
]
LogicalConditionOp = Literal["eq", "ne", "lt", "le", "gt", "ge", "inside", "outside", "in", "every"]
LogicalActionProperty = Literal["pitch", "velocity", "length", "position", "chance", "muted"]
LogicalActionOp = Literal["set", "add", "mirror", "random", "toScale", "multiply", "compress", "limit", "toggle"]


def _non_blank_logical_preset_name(value: str) -> str:
    trimmed = value.strip()
    if not trimmed or len(trimmed) > 60:
        raise ValueError("Preset name must be 1 to 60 characters on one line")
    return trimmed


LogicalPresetName = Annotated[
    str,
    Field(strict=True, min_length=1, max_length=60, pattern=r"^[^\r\n\t]+$",
          description="One-line logical editor preset name, 1..60 characters."),
    AfterValidator(_non_blank_logical_preset_name),
]


class LogicalTarget(InputModel):
    """One MIDI clip target (and optional 0-based visible noteIndices) for midi_logical."""

    model_config = ConfigDict(extra="forbid", populate_by_name=True)

    clip_id: Annotated[Id, Field(
        validation_alias=AliasChoices("clip_id", "clipId"), serialization_alias="clipId")]
    note_indices: Annotated[
        list[Annotated[int, Field(strict=True, ge=0, le=199999)]] | None,
        Field(min_length=1, max_length=200000,
              validation_alias=AliasChoices("note_indices", "noteIndices"), serialization_alias="noteIndices"),
    ] = None

    @model_validator(mode="after")
    def unique_indices(self) -> LogicalTarget:
        if self.note_indices is not None and len(set(self.note_indices)) != len(self.note_indices):
            raise ValueError("Use each note index once")
        return self

    def native(self) -> dict:
        payload: dict = {"clipId": self.clip_id}
        if self.note_indices is not None:
            payload["noteIndices"] = self.note_indices
        return payload


class LogicalCondition(InputModel):
    """One structured filter condition in midi_logical (combined via AND)."""

    model_config = ConfigDict(extra="forbid", populate_by_name=True)

    property: LogicalConditionProperty
    op: LogicalConditionOp
    value: Annotated[bool | int | float | None, Field(allow_inf_nan=False)] = None
    value2: Annotated[int | float | None, Field(allow_inf_nan=False)] = None
    values: Annotated[list[Annotated[int, Field(strict=True, ge=0, le=127)]] | None, Field(min_length=1, max_length=128)] = None
    not_: Annotated[PlayerStrictBool | None, Field(
        validation_alias=AliasChoices("not", "not_"), serialization_alias="not")] = None
    grid: Annotated[float | None, Field(ge=0.001, le=4096.0, allow_inf_nan=False)] = None
    tolerance: Annotated[float | None, Field(ge=0.0, le=4.0, allow_inf_nan=False)] = None

    def native(self) -> dict:
        out: dict = {"property": self.property, "op": self.op}
        if self.value is not None:
            out["value"] = self.value
        if self.value2 is not None:
            out["value2"] = self.value2
        if self.values is not None:
            out["values"] = self.values
        if self.not_ is not None:
            out["not"] = self.not_
        if self.grid is not None:
            out["grid"] = float(self.grid)
        if self.tolerance is not None:
            out["tolerance"] = float(self.tolerance)
        return out


class LogicalAction(InputModel):
    """One structured note transformation action in midi_logical."""

    model_config = ConfigDict(extra="forbid", populate_by_name=True)

    property: LogicalActionProperty
    op: LogicalActionOp
    value: Annotated[bool | int | float | None, Field(allow_inf_nan=False)] = None
    value2: Annotated[int | float | None, Field(allow_inf_nan=False)] = None

    def native(self) -> dict:
        out: dict = {"property": self.property, "op": self.op}
        if self.value is not None:
            out["value"] = self.value
        if self.value2 is not None:
            out["value2"] = self.value2
        return out


def _require_strict_int(val: object, low: int, high: int, label: str) -> int:
    if isinstance(val, bool) or not isinstance(val, (int, float)) or float(val) != int(val):
        raise ValueError(f'{label} must be an integer')
    iv = int(val)
    if iv < low or iv > high:
        raise ValueError(f'{label} out of range ({low}..{high})')
    return iv


def _require_strict_num(val: object, low: float, high: float, label: str) -> float:
    if isinstance(val, bool) or not isinstance(val, (int, float)):
        raise ValueError(f'{label} must be a number')
    fv = float(val)
    if fv < low or fv > high:
        raise ValueError(f'{label} out of range ({low}..{high})')
    return fv


def validate_logical_rule(
    mode: LogicalMode,
    conditions: list[LogicalCondition],
    actions: list[LogicalAction],
) -> None:
    if len(conditions) > 12:
        raise ValueError("Supply at most 12 conditions")
    for idx, c in enumerate(conditions, start=1):
        prefix = f"Condition {idx}: "
        prop, op = c.property, c.op
        is_bool = prop in ("muted", "inScale")
        is_set = prop in ("pitch", "pitchClass")
        is_idx = prop == "index"
        if is_bool and op != "eq":
            raise ValueError(f'{prefix}op "{op}" is not valid for {prop}')
        if op == "in" and not is_set:
            raise ValueError(f'{prefix}op "in" is not valid for {prop}')
        if op == "every" and not is_idx:
            raise ValueError(f'{prefix}op "every" is not valid for {prop}')
        if prop == "beatPosition":
            if c.grid is None:
                raise ValueError(f'{prefix}missing number "grid"')
        elif c.grid is not None:
            raise ValueError(f'{prefix}"grid" is only valid for beatPosition')
        if prop not in ("chordRank", "chordSize") and c.tolerance is not None:
            raise ValueError(f'{prefix}"tolerance" is only valid for chordRank and chordSize')
        if op == "in":
            if c.value is not None or c.value2 is not None:
                raise ValueError(f'{prefix}op "in" uses "values", not "value" or "value2"')
            if not c.values:
                raise ValueError(f'{prefix}op "in" requires a "values" array')
            if prop == "pitchClass":
                if len(c.values) > 12 or any(v < 0 or v > 11 for v in c.values):
                    raise ValueError(f'{prefix}pitchClass values must be in 0..11')
            continue
        if c.values is not None:
            raise ValueError(f'{prefix}"values" is only valid for op "in"')
        if op == "every":
            n = _require_strict_int(c.value, 1, 1024, f'{prefix}"value"')
            if c.value2 is not None:
                _require_strict_int(c.value2, 0, n - 1, f'{prefix}"value2"')
            continue
        if is_bool:
            if c.value2 is not None:
                raise ValueError(f'{prefix}"value2" is not valid for {prop}')
            if not isinstance(c.value, bool):
                raise ValueError(f'{prefix}"value" must be boolean')
            continue
        two = op in ("inside", "outside")
        if not two and c.value2 is not None:
            raise ValueError(f'{prefix}"value2" is only valid for inside, outside, or every')

        def _scalar(v: object, key_name: str) -> float:
            if prop == "pitch":
                return float(_require_strict_int(v, 0, 127, f'{prefix}"{key_name}"'))
            if prop == "pitchClass":
                return float(_require_strict_int(v, 0, 11, f'{prefix}"{key_name}"'))
            if prop == "velocity":
                return float(_require_strict_int(v, 0, 127, f'{prefix}"{key_name}"'))
            if prop == "chordRank":
                return float(_require_strict_int(v, -128, 127, f'{prefix}"{key_name}"'))
            if prop == "chordSize":
                return float(_require_strict_int(v, 1, 128, f'{prefix}"{key_name}"'))
            if prop == "index":
                return float(_require_strict_int(v, 0, 200000, f'{prefix}"{key_name}"'))
            if prop == "length":
                return _require_strict_num(v, 0.0, 4096.0, f'{prefix}"{key_name}"')
            if prop == "position":
                return _require_strict_num(v, 0.0, 1000000.0, f'{prefix}"{key_name}"')
            if prop == "beatPosition":
                assert c.grid is not None
                return _require_strict_num(v, 0.0, c.grid, f'{prefix}"{key_name}"')
            if prop == "barBeat":
                return _require_strict_num(v, 0.0, 128.0, f'{prefix}"{key_name}"')
            return _require_strict_num(v, 0.0, 1.0, f'{prefix}"{key_name}"')

        v1 = _scalar(c.value, "value")
        if two:
            v2 = _scalar(c.value2, "value2")
            if prop == "chordRank":
                if (v1 >= 0) == (v2 >= 0):
                    if v1 > v2:
                        raise ValueError(f"{prefix}value must be <= value2")
                elif not (v1 >= 0 and v2 < 0):
                    raise ValueError(f"{prefix}value must be <= value2")
            elif v1 > v2:
                raise ValueError(f"{prefix}value must be <= value2")

    if mode in ("select", "delete"):
        if actions:
            raise ValueError("actions must be empty in select or delete mode")
        return
    if not actions or len(actions) > 16:
        raise ValueError("transform and copy modes require 1..16 actions")

    for idx, a in enumerate(actions, start=1):
        prefix = f"Action {idx}: "
        prop, op = a.property, a.op
        if prop == "pitch":
            if op == "set":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for pitch set')
                _require_strict_int(a.value, 0, 127, f'{prefix}"value"')
            elif op == "add":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for pitch add')
                _require_strict_int(a.value, -127, 127, f'{prefix}"value"')
            elif op == "mirror":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for pitch mirror')
                _require_strict_num(a.value, 0.0, 127.0, f'{prefix}"value"')
            elif op == "random":
                v1 = _require_strict_int(a.value, -127, 127, f'{prefix}"value"')
                v2 = _require_strict_int(a.value2, -127, 127, f'{prefix}"value2"')
                if v1 > v2:
                    raise ValueError(f"{prefix}value must be <= value2")
            elif op == "toScale":
                if a.value is not None or a.value2 is not None:
                    raise ValueError(f"{prefix}pitch toScale does not accept value or value2")
            else:
                raise ValueError(f'{prefix}op "{op}" is not valid for pitch')
        elif prop == "velocity":
            if op == "set":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for velocity set')
                _require_strict_int(a.value, 1, 127, f'{prefix}"value"')
            elif op == "add":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for velocity add')
                _require_strict_num(a.value, -127.0, 127.0, f'{prefix}"value"')
            elif op == "multiply":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for velocity multiply')
                _require_strict_num(a.value, 0.0, 1000.0, f'{prefix}"value"')
            elif op == "compress":
                _require_strict_num(a.value, 1.0, 127.0, f'{prefix}"value"')
                _require_strict_num(a.value2, 0.0, 10.0, f'{prefix}"value2"')
            elif op == "limit":
                v1 = _require_strict_int(a.value, 1, 127, f'{prefix}"value"')
                v2 = _require_strict_int(a.value2, 1, 127, f'{prefix}"value2"')
                if v1 > v2:
                    raise ValueError(f"{prefix}value must be <= value2")
            elif op == "random":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for velocity random')
                _require_strict_num(a.value, 0.0, 127.0, f'{prefix}"value"')
            else:
                raise ValueError(f'{prefix}op "{op}" is not valid for velocity')
        elif prop == "length":
            if op == "set":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for length set')
                _require_strict_num(a.value, 0.001, 4096.0, f'{prefix}"value"')
            elif op == "add":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for length add')
                _require_strict_num(a.value, -4096.0, 4096.0, f'{prefix}"value"')
            elif op == "multiply":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for length multiply')
                _require_strict_num(a.value, 0.1, 1000.0, f'{prefix}"{op}"')
            elif op == "limit":
                v1 = _require_strict_num(a.value, 0.001, 4096.0, f'{prefix}"value"')
                v2 = _require_strict_num(a.value2, 0.001, 4096.0, f'{prefix}"value2"')
                if v1 > v2:
                    raise ValueError(f"{prefix}value must be <= value2")
            elif op == "random":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for length random')
                _require_strict_num(a.value, 0.0, 3840.0, f'{prefix}"value"')
            else:
                raise ValueError(f'{prefix}op "{op}" is not valid for length')
        elif prop == "position":
            if op == "add":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for position add')
                _require_strict_num(a.value, -4096.0, 4096.0, f'{prefix}"value"')
            elif op == "random":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for position random')
                _require_strict_num(a.value, 0.0, 3840.0, f'{prefix}"value"')
            elif op == "multiply":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for position multiply')
                _require_strict_num(a.value, 0.0, 1000.0, f'{prefix}"value"')
            else:
                raise ValueError(f'{prefix}op "{op}" is not valid for position')
        elif prop == "chance":
            if op == "set":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for chance set')
                _require_strict_num(a.value, 0.0, 1.0, f'{prefix}"value"')
            elif op == "add":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for chance add')
                _require_strict_num(a.value, -1.0, 1.0, f'{prefix}"value"')
            else:
                raise ValueError(f'{prefix}op "{op}" is not valid for chance')
        elif prop == "muted":
            if op == "set":
                if a.value2 is not None:
                    raise ValueError(f'{prefix}"value2" is not valid for muted set')
                if not isinstance(a.value, bool):
                    raise ValueError(f'{prefix}"value" must be boolean')
            elif op == "toggle":
                if a.value is not None or a.value2 is not None:
                    raise ValueError(f"{prefix}muted toggle does not accept value or value2")
            else:
                raise ValueError(f'{prefix}op "{op}" is not valid for muted')


class LogicalPresetBody(InputModel):
    """Preset definition for midi_logical_preset_save."""

    model_config = ConfigDict(extra="forbid", populate_by_name=True)

    name: LogicalPresetName | None = None
    mode: LogicalMode
    conditions: Annotated[list[LogicalCondition], Field(max_length=12)] = Field(default_factory=list)
    actions: Annotated[list[LogicalAction], Field(max_length=16)] = Field(default_factory=list)
    description: Annotated[str | None, Field(strict=True, max_length=200, pattern=r"^[^\r\n\t]*$")] = None

    @model_validator(mode="after")
    def check_rule(self) -> LogicalPresetBody:
        validate_logical_rule(self.mode, self.conditions, self.actions)
        return self

    def native(self) -> dict:
        out: dict = {
            "mode": self.mode,
            "conditions": [c.native() for c in self.conditions],
            "actions": [a.native() for a in self.actions],
        }
        if self.description is not None and self.description.strip():
            out["description"] = self.description.strip()
        return out


ModulatorType = Literal["lfo", "envelope", "step"]
LfoShape = Literal["sine", "triangle", "saw_up", "saw_down", "square", "sample_hold", "smooth_random"]
LfoSyncMode = Literal["tempo", "free"]
LfoRetriggerMode = Literal["transport", "note"]
ModulatorName = Annotated[str, Field(strict=True, min_length=1, max_length=80, pattern=r"^[^\r\n\t]+$")]
ModulatorUnit = (
    Annotated[float, Field(strict=True, ge=0, le=1, allow_inf_nan=False)]
    | Annotated[int, Field(strict=True, ge=0, le=1)]
)
ModulatorDepth = (
    Annotated[float, Field(strict=True, ge=-1, le=1, allow_inf_nan=False)]
    | Annotated[int, Field(strict=True, ge=-1, le=1)]
)
ModulatorRate = (
    Annotated[float, Field(strict=True, ge=0.01, le=64, allow_inf_nan=False)]
    | Annotated[int, Field(strict=True, ge=1, le=64)]
)
ModulatorAttackMs = (
    Annotated[float, Field(strict=True, ge=0.1, le=500, allow_inf_nan=False)]
    | Annotated[int, Field(strict=True, ge=1, le=500)]
)
ModulatorReleaseMs = (
    Annotated[float, Field(strict=True, ge=5, le=5000, allow_inf_nan=False)]
    | Annotated[int, Field(strict=True, ge=5, le=5000)]
)
ModulatorGainDb = (
    Annotated[float, Field(strict=True, ge=-24, le=24, allow_inf_nan=False)]
    | Annotated[int, Field(strict=True, ge=-24, le=24)]
)
ModulatorStepBeats = (
    Annotated[float, Field(strict=True, ge=0.0625, le=4, allow_inf_nan=False)]
    | Annotated[int, Field(strict=True, ge=1, le=4)]
)


class ModulatorTarget(InputModel):
    """One modulation assignment targeting either a device parameter or a track macro on the same track."""

    model_config = ConfigDict(extra="forbid", populate_by_name=True)

    instance_id: Annotated[Id | None, Field(
        validation_alias=AliasChoices("instance_id", "instanceId"),
        serialization_alias="instanceId",
        description="Device instance ID on this track (provide with parameter_id; mutually exclusive with macro_id).",
    )] = None
    parameter_id: Annotated[Id | None, Field(
        validation_alias=AliasChoices("parameter_id", "parameterId"),
        serialization_alias="parameterId",
        description="Automatable parameter ID from get_plugin_parameters (provide with instance_id).",
    )] = None
    macro_id: Annotated[Id | None, Field(
        validation_alias=AliasChoices("macro_id", "macroId"),
        serialization_alias="macroId",
        description="Track macro ID from get_track_macros (mutually exclusive with instance_id/parameter_id).",
    )] = None
    depth: Annotated[ModulatorDepth, Field(
        description="Signed modulation depth in -1..1 (negative inverts modulation).",
    )]

    @model_validator(mode="after")
    def validate_target_kind(self) -> ModulatorTarget:
        has_device = self.instance_id is not None or self.parameter_id is not None
        has_macro = self.macro_id is not None
        if has_device == has_macro:
            raise ValueError("Each modulator target must specify either {instance_id, parameter_id, depth} or {macro_id, depth}")
        if has_device and (self.instance_id is None or self.parameter_id is None):
            raise ValueError("Both instance_id and parameter_id are required when targeting a device parameter")
        return self

    def key(self) -> str:
        if self.macro_id is not None:
            return f"macro:{self.macro_id}"
        return f"dev:{self.instance_id}:{self.parameter_id}"

    def native(self) -> dict:
        if self.macro_id is not None:
            return {"macroId": self.macro_id, "depth": float(self.depth)}
        return {"instanceId": self.instance_id, "parameterId": self.parameter_id, "depth": float(self.depth)}


class ModulatorSettings(InputModel):
    """Partial type-specific settings patch for modulator_configure."""

    model_config = ConfigDict(extra="forbid", populate_by_name=True)

    bipolar: Annotated[PlayerStrictBool | None, Field(
        description="True outputs -1..1 around base value; False outputs 0..1 unipolar.",
    )] = None
    # LFO settings
    shape: Annotated[LfoShape | None, Field(
        description="LFO waveform: sine, triangle, saw_up, saw_down, square, sample_hold, or smooth_random.",
    )] = None
    sync: Annotated[LfoSyncMode | None, Field(
        description="LFO rate mode: 'tempo' (quarter-note beats per cycle, locked to song beat) or 'free' (Hz).",
    )] = None
    rate: Annotated[ModulatorRate | None, Field(
        description="LFO rate: 0.0625..64 beats/cycle when sync='tempo'; 0.01..40 Hz when sync='free'.",
    )] = None
    phase: Annotated[ModulatorUnit | None, Field(
        description="LFO phase offset in 0..1.",
    )] = None
    retrigger: Annotated[LfoRetriggerMode | None, Field(
        description="LFO phase reset mode: 'transport' or 'note' (reset to phase on each track MIDI note-on).",
    )] = None
    smooth: Annotated[ModulatorUnit | None, Field(
        description="LFO smoothing in 0..1 (used by sample_hold and smooth_random).",
    )] = None
    # Envelope follower settings
    source: Annotated[str | None, Field(
        strict=True, max_length=128,
        description="Envelope audio source: '' for current track (post-device, pre-fader), or another audio trackId for sidechain.",
    )] = None
    attack_ms: Annotated[ModulatorAttackMs | None, Field(
        validation_alias=AliasChoices("attack_ms", "attackMs"),
        serialization_alias="attackMs",
        description="Envelope attack time in milliseconds, 0.1..500 (default 10).",
    )] = None
    release_ms: Annotated[ModulatorReleaseMs | None, Field(
        validation_alias=AliasChoices("release_ms", "releaseMs"),
        serialization_alias="releaseMs",
        description="Envelope release time in milliseconds, 5..5000 (default 150).",
    )] = None
    gain_db: Annotated[ModulatorGainDb | None, Field(
        validation_alias=AliasChoices("gain_db", "gainDb"),
        serialization_alias="gainDb",
        description="Envelope input detector gain in dB, -24..24 (default 0).",
    )] = None
    # Step sequencer settings
    steps: Annotated[list[ModulatorUnit] | None, Field(
        min_length=1, max_length=32,
        description="Step values array of 1..32 numbers each in 0..1.",
    )] = None
    step_beats: Annotated[ModulatorStepBeats | None, Field(
        validation_alias=AliasChoices("step_beats", "stepBeats"),
        serialization_alias="stepBeats",
        description="Duration of one step in quarter-note beats, 0.0625..4 (default 0.25).",
    )] = None
    glide: Annotated[ModulatorUnit | None, Field(
        description="Step linear glide fraction at the end of each step, 0..1 (default 0).",
    )] = None

    @model_validator(mode="after")
    def validate_sync_rate(self) -> ModulatorSettings:
        if self.rate is not None and self.sync == "tempo" and not (0.0625 <= float(self.rate) <= 64.0):
            raise ValueError("LFO tempo rate must be between 0.0625 and 64 beats")
        if self.rate is not None and self.sync == "free" and not (0.01 <= float(self.rate) <= 40.0):
            raise ValueError("LFO free rate must be between 0.01 and 40 Hz")
        return self

    def validate_for_type(self, mod_type: ModulatorType | None, *, creating: bool) -> None:
        if mod_type is None:
            return
        lfo_fields = ("shape", "sync", "rate", "phase", "retrigger", "smooth")
        env_fields = ("source", "attack_ms", "release_ms", "gain_db")
        step_fields = ("steps", "step_beats", "glide")
        if mod_type == "lfo":
            for f in (*env_fields, *step_fields):
                if getattr(self, f) is not None:
                    raise ValueError(f"Setting '{f}' is not valid for lfo modulator")
            effective_sync = self.sync or ("tempo" if creating else None)
            if self.rate is not None and effective_sync == "tempo" and not (0.0625 <= float(self.rate) <= 64.0):
                raise ValueError("LFO tempo rate must be between 0.0625 and 64 beats")
            if self.rate is not None and effective_sync == "free" and not (0.01 <= float(self.rate) <= 40.0):
                raise ValueError("LFO free rate must be between 0.01 and 40 Hz")
        elif mod_type == "envelope":
            for f in (*lfo_fields, *step_fields):
                if getattr(self, f) is not None:
                    raise ValueError(f"Setting '{f}' is not valid for envelope modulator")
        elif mod_type == "step":
            for f in (*lfo_fields, *env_fields):
                if getattr(self, f) is not None:
                    raise ValueError(f"Setting '{f}' is not valid for step modulator")

    def native(self) -> dict:
        out: dict = {}
        if self.bipolar is not None:
            out["bipolar"] = self.bipolar
        if self.shape is not None:
            out["shape"] = self.shape
        if self.sync is not None:
            out["sync"] = self.sync
        if self.rate is not None:
            out["rate"] = float(self.rate)
        if self.phase is not None:
            out["phase"] = float(self.phase)
        if self.retrigger is not None:
            out["retrigger"] = self.retrigger
        if self.smooth is not None:
            out["smooth"] = float(self.smooth)
        if self.source is not None:
            out["source"] = self.source
        if self.attack_ms is not None:
            out["attackMs"] = float(self.attack_ms)
        if self.release_ms is not None:
            out["releaseMs"] = float(self.release_ms)
        if self.gain_db is not None:
            out["gainDb"] = float(self.gain_db)
        if self.steps is not None:
            out["steps"] = [float(v) for v in self.steps]
        if self.step_beats is not None:
            out["stepBeats"] = float(self.step_beats)
        if self.glide is not None:
            out["glide"] = float(self.glide)
        return out


_CHORD_TONE_COUNTS: dict[str, int] = {
    "power": 2,
    "major": 3, "minor": 3, "diminished": 3, "augmented": 3, "sus2": 3, "sus4": 3,
    "sixth": 4, "minor6": 4, "dominant7": 4, "major7": 4, "minor7": 4,
    "half_diminished7": 4, "diminished7": 4, "minor_major7": 4, "add9": 4,
    "dominant9": 5, "major9": 5, "minor9": 5,
}

ChordPadSpread = Literal["close", "open"]
ChordPadSuggestScale = Literal["major", "minor"]
ChordPadSuggestStyle = Literal["triads", "sevenths"]
ChordPadTriggerNote = Annotated[int, Field(strict=True, ge=0, le=127, description="First MIDI trigger note, 0..127 (default 36 = C1).")]
ChordPadOctave = Annotated[int, Field(strict=True, ge=1, le=7, description="Voicing octave, 1..7 (default 4 = C4).")]
ChordPadStrumMs = Annotated[int, Field(strict=True, ge=0, le=200, description="Low-to-high strum interval in milliseconds, 0..200 (default 0 = simultaneous).")]
ChordPadIndex = Annotated[int, Field(strict=True, ge=0, le=15, description="Zero-based pad index, 0..(pad_count - 1).")]


class ChordPadInput(InputModel):
    """One chord pad specification in chordpads_set."""

    model_config = ConfigDict(extra="forbid", populate_by_name=True)

    root: Annotated[PitchClass, Field(description="Root pitch class 0..11 (C=0) or note name such as C, F#, Bb.")]
    quality: Annotated[ChordQuality, Field(description=(
        "Harmony chord quality: major, minor, diminished, augmented, sus2, sus4, power, "
        "sixth, minor6, dominant7, major7, minor7, half_diminished7, diminished7, minor_major7, "
        "add9, dominant9, major9, or minor9."
    ))]
    inversion: Annotated[int, Field(strict=True, ge=0, le=4, description="Chord inversion 0..(tone_count - 1).")] = 0
    bass: Annotated[PitchClass | None, Field(description="Optional slash bass pitch class 0..11 (or null to follow the chord).")] = None
    symbol: Annotated[str | None, Field(description="Optional read-only symbol from chordpads_get or chordpads_suggest (ignored on input).")] = None

    @model_validator(mode="after")
    def validate_inversion_for_quality(self) -> ChordPadInput:
        max_inv = _CHORD_TONE_COUNTS.get(self.quality, 3) - 1
        if self.inversion < 0 or self.inversion > max_inv:
            raise ValueError(f"Pad inversion must be an integer between 0 and {max_inv}")
        return self

    def native(self) -> dict:
        return {
            "root": int(self.root),
            "quality": self.quality,
            "inversion": int(self.inversion),
            "bass": int(self.bass) if self.bass is not None else None,
        }
