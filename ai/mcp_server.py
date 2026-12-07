"""Typed MCP tools for the native DAW. Run with: python ai/mcp_server.py."""
from __future__ import annotations

import asyncio
import inspect
import json
import math
import site
import threading
import time
import uuid
from collections.abc import Callable
from functools import wraps
from pathlib import Path, PureWindowsPath
from typing import Annotated, Any, Literal

local_dependencies = Path(__file__).resolve().parents[1] / ".tools" / "python"
if local_dependencies.is_dir():
    site.addsitedir(str(local_dependencies))

from mcp.server.fastmcp import FastMCP
from mcp.types import ToolAnnotations
from pydantic import AliasChoices, Field

if __package__:
    from .client import HostClient
    from .midi_models import MidiMappingInput, MidiMappingPatch, MidiTarget, MidiOptions
    from .tool_models import (ArticulationMap, AutomationPoints, Beat, BuiltinType, ChainCommand, ChainId, ClipLength, Color,
                              CueGainDb, CueId, CueName, CueOutputChannels, EnablePlugin,
                              FollowActionType, FollowBars, FollowBeats, FollowChance, FollowLoops, FollowQuantize, FollowSeed,
                              Gain, HostPath, Id, AnalysisSensitivity, JumpIndex, LogicalAction, LogicalCondition, LogicalMode,
                              LogicalPresetBody, LogicalPresetName, LogicalTarget, MarkerCommand, MarkerId, MetronomeTargetMode,
                              MixAuditionMode, MixCeilingDbTp, MixGoal,
                              MixTargetLoudnessLufs, MixTrackId, MixTrackRole, Name, NoteChance, Notes, NoteVelocityRange, Pan, ParameterValue, SidechainSourceInput,
                              PluginCommand, PluginStateProperties, SceneCommand, SceneId, SceneQuantize, TimelinePositions, TrackId, TrackKind,
                              TransportCommand, WarpCommand, ChordQuality, ChordVoicing, HarmonyChordInput, HarmonyKeyInput, HarmonyPartInput,
                              HarmonySettings, HarmonyOctave, MidiVelocity, PitchClass, DrumNote, DrumPadCommand, DrumPatternCommand,
                              DrumPatternDraft, DrumPatternId, DrumPlacement, GrooveCapture, GrooveCommand, GrooveId,
                              MidiGroove, MidiTakeCommand, MultiPatternId, ParallelBranchTarget, PatternBeat, PatternEndBeat,
                              PatternInstanceId, PatternLaneInput, PatternLengthBeats, PatternName, PlayerKind, PlayerLengthBeats,
                              PlayerPieces, PlayerPitch, PlayerReferenceId, PlayerSeed, PlayerStartBeat, PlayerStrictBool,
                              PlayerStyle, PlayerSwing, PlayerTexture, PlayerUnit, RackMidiValue, RackPitch, SourceSeconds,
                              TrackMacroCommand, TrackRackCommand, TrackVersionCommand, TrackVersionId, TransientEdit, LoadSampler,
                              ModulatorName, ModulatorSettings, ModulatorTarget, ModulatorType,
                              ChordPadIndex, ChordPadInput, ChordPadOctave, ChordPadSpread, ChordPadStrumMs,
                              ChordPadSuggestScale, ChordPadSuggestStyle, ChordPadTriggerNote,
                              parse_note_pitch, validate_logical_rule)
else:
    from client import HostClient
    from midi_models import MidiMappingInput, MidiMappingPatch, MidiTarget, MidiOptions
    from tool_models import (ArticulationMap, AutomationPoints, Beat, BuiltinType, ChainCommand, ChainId, ClipLength, Color,
                             CueGainDb, CueId, CueName, CueOutputChannels, EnablePlugin,
                             FollowActionType, FollowBars, FollowBeats, FollowChance, FollowLoops, FollowQuantize, FollowSeed,
                             Gain, HostPath, Id, AnalysisSensitivity, JumpIndex, LogicalAction, LogicalCondition, LogicalMode,
                             LogicalPresetBody, LogicalPresetName, LogicalTarget, MarkerCommand, MarkerId, MetronomeTargetMode,
                             MixAuditionMode, MixCeilingDbTp, MixGoal,
                             MixTargetLoudnessLufs, MixTrackId, MixTrackRole, Name, NoteChance, Notes, NoteVelocityRange, Pan, ParameterValue, SidechainSourceInput,
                             PluginCommand, PluginStateProperties, SceneCommand, SceneId, SceneQuantize, TimelinePositions, TrackId, TrackKind,
                             TransportCommand, WarpCommand, ChordQuality, ChordVoicing, HarmonyChordInput, HarmonyKeyInput, HarmonyPartInput,
                             HarmonySettings, HarmonyOctave, MidiVelocity, PitchClass, DrumNote, DrumPadCommand, DrumPatternCommand,
                             DrumPatternDraft, DrumPatternId, DrumPlacement, GrooveCapture, GrooveCommand, GrooveId,
                             MidiGroove, MidiTakeCommand, MultiPatternId, ParallelBranchTarget, PatternBeat, PatternEndBeat,
                             PatternInstanceId, PatternLaneInput, PatternLengthBeats, PatternName, PlayerKind, PlayerLengthBeats,
                             PlayerPieces, PlayerPitch, PlayerReferenceId, PlayerSeed, PlayerStartBeat, PlayerStrictBool,
                             PlayerStyle, PlayerTexture, PlayerSwing, PlayerUnit, RackMidiValue, RackPitch, SourceSeconds,
                             TrackMacroCommand, TrackRackCommand, TrackVersionCommand, TrackVersionId, TransientEdit, LoadSampler,
                             ModulatorName, ModulatorSettings, ModulatorTarget, ModulatorType,
                             ChordPadIndex, ChordPadInput, ChordPadOctave, ChordPadSpread, ChordPadStrumMs,
                             ChordPadSuggestScale, ChordPadSuggestStyle, ChordPadTriggerNote,
                             parse_note_pitch, validate_logical_rule)

mcp = FastMCP(
    "AI for Music",
    instructions=(
        "Musical positions and durations use quarter-note beats. Warp source positions are in audio-file seconds. "
        "Discover IDs with get_project, get_clip_notes, list_available_plugins and "
        "get_plugin_parameters. Use get_scene_grid for scenes, get_harmony for the chord track, get_drum_patterns for shared rhythm, "
        "pattern.get for cross-track multi-channel patterns, get_grooves for captured timing and accents, preview_midi_recall for recent unrecorded MIDI input, "
        "get_track_versions for alternate arrangements, get_track_macros for linked plugin controls, "
        "and get_track_articulations for named instrument switches. "
        "Revisions and request IDs are managed internally. "
        "transport groups playback and musical settings; control_plugin groups "
        "remove, enable and editor operations; edit_history provides undo/redo."
    ),
)
host = HostClient()
READ_ONLY = ToolAnnotations(readOnlyHint=True, openWorldHint=False)
_mutation_lock = threading.RLock()
JOB_TIMEOUT_SECONDS = 300.0
JOB_POLL_SECONDS = 0.5
MidiChannel = Annotated[int, Field(strict=True, ge=1, le=16)]
InstrumentBusIndex = Annotated[int, Field(strict=True, gt=0, description="Additional bus index from get_project.")]
TailSeconds = Annotated[float, Field(strict=True, ge=0, le=30, allow_inf_nan=False)]
TakeId = Annotated[int, Field(strict=True, ge=1, le=1024, description="Take ID from get_audio_takes, scoped to its clip.")]
PresetId = Annotated[str, Field(pattern=r"^[0-9a-f]{32}$", description="Preset ID from list_sound_presets.")]
PresetName = Annotated[str, Field(min_length=1, max_length=100, pattern=r"^[^\r\n\t]+$", description="One-line preset name.")]
PresetKind = Literal["device", "effects", "track"]
AudioDeviceName = Annotated[str, Field(strict=True, min_length=1, max_length=1024)]
AudioInputName = Annotated[str, Field(strict=True, max_length=1024, description="Device name; empty string disables audio capture.")]
AudioSampleRate = Annotated[float, Field(strict=True, ge=8000, le=768000, allow_inf_nan=False)]
AudioBufferSize = Annotated[int, Field(strict=True, ge=1, le=1048576)]
ToneSeconds = Annotated[float, Field(strict=True, ge=0.2, le=3, allow_inf_nan=False)]
ToneFrequency = Annotated[float, Field(strict=True, ge=20, le=20000, allow_inf_nan=False)]


def _tool(*, annotations: ToolAnnotations | None = None, name: str | None = None):
    """Keep synchronous TCP I/O off the MCP event loop, preserving typed signatures."""
    def register(function):
        if inspect.iscoroutinefunction(function):
            registered = function
        else:
            @wraps(function)
            async def registered(*args, **kwargs):
                return await asyncio.to_thread(function, *args, **kwargs)
        mcp.add_tool(registered, annotations=annotations, name=name)
        return function
    return register


def _send(method: str, params: dict[str, Any], *, revision: int | None = None) -> dict[str, Any]:
    """Retry uncertain wire outcomes once with exactly the same envelope identity."""
    request_id = str(uuid.uuid4())
    for attempt in range(2):
        try:
            return host.request(method, params, expected_revision=revision, request_id=request_id)
        except (OSError, EOFError, json.JSONDecodeError, UnicodeDecodeError) as error:
            if attempt:
                guidance = "Inspect get_project before repeating the tool; the request may have been applied. " if revision is not None else ""
                raise ConnectionError(f"{method}: transport failed twice (request_id={request_id}). {guidance}{error}") from error
    raise AssertionError("unreachable")


def _check(response: dict[str, Any], method: str) -> dict[str, Any]:
    if not response.get("ok"):
        raise RuntimeError(f"{method}: {response.get('error', 'Native host request failed')}")
    return response


def _read(method: str, params: dict[str, Any] | None = None) -> Any:
    return _check(_send(method, params or {}), method)["result"]


def _snapshot() -> tuple[dict[str, Any], int]:
    response = _check(_send("session.get", {}), "session.get")
    state = response["result"]
    revision = response.get("revision", state.get("revision"))
    if type(revision) is not int:
        raise RuntimeError("session.get did not return an integer revision")
    return state, revision


def _mutate(method: str, params: dict[str, Any] | Callable[[dict[str, Any]], dict[str, Any]]) -> dict[str, Any]:
    """New revision/UUID per logical attempt; rebuild state-dependent edits on conflict."""
    with _mutation_lock:
        for conflict_attempt in range(2):
            state, revision = _snapshot()
            payload = params(state) if callable(params) else params
            response = _send(method, payload, revision=revision)
            if response.get("ok"):
                return response
            if conflict_attempt == 0 and "project changed" in str(response.get("error", "")).casefold():
                continue
            return _check(response, method)
    raise AssertionError("unreachable")


def _steps(steps: list[tuple[str, dict[str, Any]]]) -> dict[str, Any]:
    """The bridge has no batch transaction: apply validated steps in order."""
    with _mutation_lock:
        for index, (method, params) in enumerate(steps):
            try:
                response = _mutate(method, params)
            except Exception as error:
                if index:
                    completed = ", ".join(name for name, _ in steps[:index])
                    raise RuntimeError(f"Partial update: {index}/{len(steps)} changes completed ({completed}); {error}") from error
                raise
    return response


def _result(response: dict[str, Any], summary: str, **details: Any) -> dict[str, Any]:
    result = {"revision": response["revision"], "summary": summary}
    native = response.get("result")
    if isinstance(native, dict):
        for source, target in (("trackId", "track_id"), ("clipId", "clip_id"), ("clipIds", "clip_ids"),
                               ("instanceId", "instance_id"), ("sendId", "send_id"), ("folderId", "folder_id"), ("vcaId", "vca_id"), ("jobId", "job_id"), ("path", "path")):
            if source in native:
                result[target] = native[source]
    result.update(details)
    return result


def _clip(state: dict[str, Any], clip_id: str, *, midi: bool = False) -> dict[str, Any]:
    clips = [clip for track in state.get("tracks", []) for clip in track.get("clips", [])]
    if midi:
        clips.extend(cell["clip"] for row in state.get("scenes", []) for cell in row["cells"])
    for clip in clips:
        if clip["id"] == clip_id:
            if midi and clip.get("type") != "midi":
                raise ValueError(f"Clip {clip_id} is not a MIDI clip")
            return clip
    raise ValueError(f"Clip not found: {clip_id}")


def _validate_notes(notes: list[dict[str, Any]], length: float) -> None:
    if len(notes) > 10000:
        raise ValueError("A clip may contain at most 10000 notes")
    if any(note["startBeat"] + note["lengthBeats"] > length + 1e-9 for note in notes):
        raise ValueError("Note extends beyond the clip length in quarter-note beats")


def _plugin_summary(plugin: dict[str, Any]) -> dict[str, Any]:
    result = {key: plugin[key] for key in ("id", "name", "manufacturer", "type", "builtin", "enabled", "ready", "isolation") if key in plugin}
    if "hasEditor" in plugin:
        result["has_editor"] = plugin["hasEditor"]
    if plugin.get("sidechainChannels") or plugin.get("sidechainSourceId"):
        result["sidechain_channels"] = plugin.get("sidechainChannels", 0)
        result["sidechain_source_track_id"] = plugin.get("sidechainSourceId")
    if plugin.get("outputBuses"):
        result["output_buses"] = [_output_bus(bus) for bus in plugin["outputBuses"]]
    if "branches" in plugin:
        result["branch_count"] = len(plugin["branches"])
    if plugin.get("error"):
        result["error"] = plugin["error"]
    return result


def _output_bus(bus: dict[str, Any]) -> dict[str, Any]:
    return {"index": bus["index"], "name": bus["name"], "channels": bus["channels"],
            "enabled": bus["enabled"], "track_id": bus.get("trackId")}


def _job_summary(job: dict[str, Any]) -> dict[str, Any]:
    """Keep scan status useful without returning worker XML/plugin inventories."""
    summary = {"job_id": job["jobId"], "kind": job["kind"], "running": job["running"]}
    result = job.get("result")
    if isinstance(result, dict):
        summary["result"] = {key: result[key] for key in ("ok", "path", "added", "error", "completed", "total", "cancelled") if key in result}
        if isinstance(result.get("failed"), list):
            summary["result"].update(failed_count=len(result["failed"]), failures=result["failed"][:10])
        if job["kind"] == "track_render":
            for native, key in (("operation", "operation"), ("trackId", "track_id"), ("trackName", "track_name"), ("clipId", "clip_id")):
                if native in result:
                    summary["result"][key] = result[native]
    return summary


def _take_summary(stack: dict[str, Any]) -> dict[str, Any]:
    def segment(item):
        return {"take_id": item["takeId"], "start_beat": item["startBeat"], "end_beat": item["endBeat"]}
    return {"crossfade_ms": stack["crossfadeMs"],
            "takes": [{**segment(take), "name": take["name"], "file": take["file"], "missing": take["missing"]}
                      for take in stack["takes"]],
            "sections": [segment(section) for section in stack["sections"]]}


def _clip_summary(clip: dict[str, Any]) -> dict[str, Any]:
    item = {"id": clip["id"], "type": clip["type"], "name": clip["name"],
            "start_beat": clip["startBeat"], "length_beats": clip["lengthBeats"], "mute": clip.get("muted", False)}
    if curve := clip.get("smartTempo"):
        item["smart_tempo"] = {"beat_count": len(curve["beats"]), "downbeat_index": curve["downbeatIndex"],
                               "confidence": curve["confidence"]}
    if clip["type"] == "midi":
        item["note_count"] = len(clip.get("notes", []))
        item["midi_channel"] = clip.get("midiChannel", 1)
        if clip.get("seed", 0):
            item["seed"] = clip["seed"]
        if part := clip.get("harmonyPart"):
            item["harmony_part"] = _harmony_part(part)
        if player := clip.get("player"):
            item["player"] = {"kind": player["kind"], "style": player["style"],
                              "complexity": player["complexity"], "energy": player["energy"]}
        if pattern_id := clip.get("drumPatternId"):
            item["drum_pattern_id"] = pattern_id
        if multi_pattern_id := clip.get("patternId"):
            item["pattern_id"] = multi_pattern_id
        if pattern_instance_id := clip.get("patternInstanceId"):
            item["pattern_instance_id"] = pattern_instance_id
        if stack := clip.get("midiTakeStack"):
            item["midi_take_count"] = len(stack["takes"])
        if lane := clip.get("articulations"):
            item["articulation_change_count"] = len(lane["changes"])
    else:
        item.update({"file": clip.get("file"), "offset_beats": clip.get("offsetBeats", 0),
                     "gain_db": clip.get("gainDb", 0), "fade_in_ms": clip.get("fadeInMs", 0),
                     "fade_out_ms": clip.get("fadeOutMs", 0), "fade_in_curve": clip.get("fadeInCurve", "linear"),
                     "fade_out_curve": clip.get("fadeOutCurve", "linear")})
        for field, name in (("fadeInEndBeat", "fade_in_end_beat"), ("fadeOutStartBeat", "fade_out_start_beat")):
            if field in clip:
                item[name] = clip[field]
        if stack := clip.get("takeStack"):
            item["take_stack"] = {"count": len(stack["takes"]), "crossfade_ms": stack["crossfadeMs"]}
        if warp := clip.get("warp"):
            item["warp"] = {"anchor_count": warp["anchorCount"]}
    return item


@_tool(annotations=READ_ONLY)
def get_recovery_status() -> dict[str, Any]:
    """Read crash detection, pending version choice, autosave settings, path, write state and errors."""
    return _read("recovery.status")


@_tool(annotations=ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False))
def set_autosave(enabled: bool | None = None,
                 interval_seconds: Annotated[float, Field(strict=True, ge=1, le=3600, allow_inf_nan=False)] | None = None) -> dict[str, Any]:
    """Configure automatic recovery snapshots (default 120 seconds), outside project undo."""
    params = {key: value for key, value in {"enabled": enabled, "intervalSeconds": interval_seconds}.items() if value is not None}
    if not params:
        raise ValueError("Supply an autosave setting")
    return _read("autosave.set", params)


@_tool()
def choose_recovery_version(version: Literal["autosave", "saved"]) -> dict[str, Any]:
    """Resolve a pending crash recovery choice. Both files survive until explicit save or normal close."""
    return _mutate("recovery.choose", {"version": version})["result"]


@_tool(annotations=READ_ONLY)
def get_audio_devices() -> dict[str, Any]:
    """List all native audio backends and input/output names, current setup, latency, system default and virtual-output detection. Does not change the project."""
    return _read("audio.devices")


@_tool(annotations=ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False))
def set_audio_device(device_type: AudioDeviceName | None = None, output: AudioDeviceName | None = None,
                     input: AudioInputName | None = None, sample_rate: AudioSampleRate | None = None,
                     buffer_size: AudioBufferSize | None = None) -> dict[str, Any]:
    """Select a backend/output/input by names from get_audio_devices, or change sample rate/buffer size. Saves engine preferences outside project undo; restores the working device on failure."""
    params = {key: value for key, value in {"type": device_type, "output": output, "input": input,
              "sampleRate": sample_rate, "bufferSize": buffer_size}.items() if value is not None}
    if not params:
        raise ValueError("Supply at least one audio device setting")
    return _read("audio.set", params)


@_tool(annotations=ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False))
def play_test_tone(seconds: ToneSeconds = 1.0, frequency: ToneFrequency = 440.0) -> dict[str, Any]:
    """Play a soft -18 dBFS sine with fades through the current audio output, independent of project playback. Returns once playback is started; does not affect revision or undo."""
    return _read("audio.test_tone", {"seconds": seconds, "frequency": frequency})


@_tool(annotations=READ_ONLY)
def get_project() -> dict[str, Any]:
    """Compact project overview: mix, clip ranges (no notes), plugin chains and recent jobs. All times are quarter-note beats."""
    state, revision = _snapshot()
    tracks = []
    for track in state.get("tracks", []):
        clips = []
        for clip in track.get("clips", []):
            clips.append(_clip_summary(clip))
        output = track.get("instrumentOutput")
        frozen = track.get("frozen")
        drum_rack = track.get("drumRack")
        versions = track.get("trackVersions")
        tracks.append({"id": track["id"], "name": track["name"], "kind": track["kind"],
                       "color": track["color"], "gain_db": track["gainDb"], "pan": track["pan"],
                       "mute": track["muted"], "solo": track["solo"], "clips": clips,
                       "armed": track.get("armed", False), "input": track.get("input"),
                       "output_id": track.get("outputId", "master"),
                       "vca_controllers": track.get("vcaControllers", []),
                       "vca_members": track.get("vcaMembers", []),
                       "effective_gain_db": track.get("effectiveGainDb", track["gainDb"]),
                       "vca_gain_limited": track.get("vcaGainLimited", False),
                       "folder_id":track.get("folderId"), "folder_depth":track.get("folderDepth",0),
                       **({"folder_type":track.get("folderType"),"folder_collapsed":track.get("folderCollapsed"),"folder_children":track.get("folderChildren",[])} if track['kind']=='folder' else {}),
                       "can_freeze": track.get("canFreeze", False),
                       "frozen": {"mode": frozen["mode"], "source_clips": frozen["sourceClips"],
                                  "source_plugins": frozen["sourcePlugins"], "missing_audio": frozen["missingAudio"]} if frozen else None,
                       "instrument_output": {"source_track_id": output["trackId"], "bus_index": output["busIndex"],
                                             "enabled": output["enabled"]} if output else None,
                       "sends": [{"id": send["id"], "return_id": send["returnId"], "gain_db": send["db"],
                                  "pre_fader": send["preFader"], "enabled": send["enabled"]}
                                 for send in track.get("sends", [])],
                       "automation": track.get("automation", []),
                       **({"drum_rack": {"instance_id": drum_rack["instanceId"], "pad_count": len(drum_rack["pads"])}}
                          if drum_rack else {}),
                       **({"track_versions": versions} if versions else {}),
                       **({"macro_count": track["macroCount"]} if "macroCount" in track else {}),
                       **({"articulation_count": len(track["articulationMap"])} if "articulationMap" in track else {}),
                       **({"polarity_inverted": True} if track.get("polarityInverted") else {}),
                       **({"enabled": False} if track.get("enabled") is False else {}),
                       "plugins": [_plugin_summary(plugin) for plugin in track.get("plugins", [])]})
    master = state.get("master", {})
    loop = state["loop"]
    punch = state.get("punch")
    meter = state.get("meter")
    return {"revision": revision, "name": state["projectName"], "path": state["projectPath"],
            "audio_device": state.get("audioDevice", ""), "audio_device_type": state.get("audioDeviceType", ""),
            "audio_output_is_virtual": state.get("audioOutputIsVirtual", False),
            "bpm": state["bpm"], "current_bpm": state.get("currentBpm", state["bpm"]),
            "tempo_map": [{("end_bpm" if key == "endBpm" else key): value for key, value in point.items()}
                          for point in state.get("tempoMap", [])], "time_signature": state["timeSig"],
            "time_signatures": state.get("timeSignatureMap", []),
            "current_meter": {"bar": meter["bar"], "beat_in_bar": meter["beatInBar"], "bar_start_beat": meter["barStartBeat"],
                              "numerator": meter["numerator"], "denominator": meter["denominator"]} if meter else None,
            "markers": [_marker_summary(marker) for marker in state.get("markers", [])],
            "arrangement_chains": [_chain_summary(chain) for chain in state.get("chains", [])],
            "chain_playback": _chain_playback(state.get("chainPlayback")),
            "scenes": [_scene_summary(row) for row in state.get("scenes", [])],
            **({"scene_follow_seed": state["sceneFollowSeed"]} if "sceneFollowSeed" in state else {}),
            "harmony": _harmony_map(state.get("harmony", {"chords": [], "keys": []})),
            "drum_patterns": [_drum_pattern(pattern) for pattern in state.get("drumPatterns", [])],
            "patterns": [_multi_pattern(pattern) for pattern in state.get("patterns", [])],
            "grooves": [_groove_template(groove) for groove in state.get("grooves", [])],
            "loop": {"enabled": loop["enabled"], "start_beat": loop["startBeat"], "end_beat": loop["endBeat"]},
            "midi_cycle_mode": state.get("midiCycleMode", "overdub"),
            "punch": {"enabled": punch["enabled"], "start_beat": punch["startBeat"], "end_beat": punch["endBeat"],
                      "pre_roll_bars": punch["preRollBars"], "post_roll_bars": punch["postRollBars"],
                      "count_in": punch["countIn"], "midi_mode": punch.get("midiMode", "replace"), "phase": punch["phase"]} if punch else None,
            "metronome": state["metronome"], "metronome_accent": state.get("metronomeAccent", False),
            **({"metronome_target": state["metronomeTarget"]} if state.get("metronomeTarget") not in (None, "both") else {}),
            **({"cues": [_cue_summary(cue) for cue in state["cues"]]} if state.get("cues") else {}),
            **({"cue_listen": state["cueListen"]} if state.get("cueListen") else {}),
            "playing": state["playing"], "recording": state.get("recording", False),
            "inputs": state.get("inputs", []), "position_beat": state["positionBeats"], "position_seconds": state.get("positionSeconds", 0),
            "length_beats": state["lengthBeats"], "can_undo": state["canUndo"], "can_redo": state["canRedo"],
            "master": {"gain_db": master.get("gainDb"), "pan": master.get("pan"),
                       **({"polarity_inverted": True} if master.get("polarityInverted") else {}),
                       "plugins": [_plugin_summary(plugin) for plugin in master.get("plugins", [])]},
            **({"mix_audition": state["mixAudition"]} if state.get("mixAudition") else {}),
            "tracks": tracks, "jobs": [_job_summary(job) for job in state.get("jobs", [])]}


@_tool(annotations=READ_ONLY)
def get_clip_notes(clip_id: Id) -> dict[str, Any]:
    """Read one MIDI clip's notes and PRNG seed. Pitches are MIDI numbers; note starts are relative quarter-note beats (C4 = 60)."""
    state, revision = _snapshot()
    clip = _clip(state, clip_id, midi=True)
    notes = [{
        "pitch": note["pitch"], "start_beat": note["startBeat"],
        "length_beats": note["lengthBeats"], "velocity": note["velocity"],
        **({"chance": note["chance"]} if "chance" in note else {}),
        **({"velocity_range": note["velocityRange"]} if "velocityRange" in note else {}),
    } for note in clip.get("notes", [])]
    return {"revision": revision, "clip_id": clip_id, "length_beats": clip["lengthBeats"],
            "midi_channel": clip.get("midiChannel", 1), "seed": clip.get("seed", 0),
            **({"pattern_id": clip["patternId"]} if "patternId" in clip else {}),
            **({"pattern_instance_id": clip["patternInstanceId"]} if "patternInstanceId" in clip else {}),
            "notes": notes}


@_tool()
def transport(command: TransportCommand) -> dict[str, Any]:
    """Control playback, loops, punch, tempo, meter and click. Set or remove individual tempo points, or replace the entire tempo map in one edit. Positions use quarter-note beats."""
    action = command.action
    methods = {"play": "transport.play", "stop": "transport.stop", "seek": "transport.seek",
               "set_loop": "transport.loop", "set_tempo": "tempo.set", "remove_tempo_point": "tempo.remove",
               "set_tempo_map": "tempo.replace", "set_time_signature": "timesig.set",
               "remove_time_signature": "timesig.remove", "set_metronome": "transport.metronome", "set_punch": "transport.punch",
               "set_midi_cycle": "transport.midi_cycle"}
    fields = command.model_dump(exclude={"action"}, exclude_none=True)
    if action == "set_tempo" and "end_bpm" in command.model_fields_set:
        fields["end_bpm"] = command.end_bpm
    aliases = {"start_beat": "startBeat", "end_beat": "endBeat", "pre_roll_bars": "preRollBars",
               "post_roll_bars": "postRollBars", "count_in": "countIn", "from_beat": "fromBeat", "accent_bars": "accentBars",
               "end_bpm": "endBpm", "midi_mode": "midiMode"}
    params = {aliases.get(key, key): value for key, value in fields.items()}
    if action == "set_tempo_map":
        params["points"] = [{aliases.get(key, key): value for key, value in point.items()} for point in fields["points"]]

    def prepare(state: dict[str, Any]) -> dict[str, Any]:
        if action == "set_loop":
            loop = state["loop"]
            start = params.get("startBeat", loop["startBeat"])
            end = params.get("endBeat", loop["endBeat"])
            if ("startBeat" in params or "endBeat" in params or params.get("enabled")) and end <= start:
                raise ValueError("Loop end_beat must be greater than start_beat")
        return params

    return _result(_mutate(methods[action], prepare), f"Transport: {action}.", **fields)


@_tool(annotations=READ_ONLY)
def convert_timeline(positions: TimelinePositions) -> dict[str, Any]:
    """Convert positions using the current project's tempo map. Send beats or seconds. Each result contains beat, seconds and BPM."""
    return {"positions": _read("tempo.convert", positions.model_dump(exclude_none=True))}


def _marker_summary(marker: dict[str, Any]) -> dict[str, Any]:
    return {"id": marker["id"], "name": marker["name"], "start_beat": marker["startBeat"],
            "end_beat": marker["endBeat"], "color": marker["color"]}


@_tool()
def arrange_section(
    marker_id: MarkerId,
    operation: Annotated[Literal["move", "copy"], Field(description="Move and close the original gap, or insert an independent copy.")],
    before_beat: Annotated[Beat, Field(description="Insert before this quarter-note beat in the original arrangement.")],
    preview: Annotated[bool, Field(description="True reports the exact target and affected content without editing.")] = False,
    preview_revision: Annotated[int | None, Field(ge=0, strict=True, description="When applying a reviewed preview, pass its revision.")] = None,
) -> dict[str, Any]:
    """Rearrange a range marker with the audio, MIDI, automation, tempo and meter on all tracks. The apply operation is one undoable edit."""
    params = {"markerId": marker_id, "operation": operation, "beforeBeat": before_beat}
    if preview:
        if preview_revision is not None:
            raise ValueError("Use preview_revision when applying the section edit")
        response = _check(_send("section.preview", params), "section.preview")
    else:
        with _mutation_lock:
            _, revision = _snapshot()
            if preview_revision is not None and preview_revision != revision:
                raise ValueError("Project changed; preview the section edit again")
            response = _check(_send("section.apply", params, revision=revision), "section.apply")
    plan = response["result"]
    details = {key: plan[field] for key, field in (
        ("start_beat", "startBeat"), ("end_beat", "endBeat"), ("bar", "bar"),
        ("affected_clips", "affectedClips"), ("new_clips", "newClips"), ("split_clips", "splitClips"),
        ("automation_lanes", "automationLanes"), ("added_markers", "addedMarkers"),
    )}
    if not preview:
        details["marker"] = _marker_summary(plan["marker"])
    return _result(response, "Previewed the section edit." if preview else f"Section {operation} applied.",
                   preview=preview, operation=operation, **details)


def _chain_summary(chain: dict[str, Any]) -> dict[str, Any]:
    return {"chain_id": chain["id"], "name": chain["name"],
            "steps": [{"marker_id": step["markerId"], "repeats": step["repeats"]} for step in chain["steps"]]}


def _chain_playback(state: dict[str, Any] | None) -> dict[str, Any] | None:
    if not state:
        return None
    return {"chain_id": state["chainId"], "name": state["name"], "occurrence": state["occurrence"],
            "marker_id": state["markerId"], "position_seconds": state["positionSeconds"],
            "position_beat": state["positionBeat"], "seconds": state["seconds"]}


def _chain_plan(plan: dict[str, Any]) -> dict[str, Any]:
    return {"chain_id": plan["chainId"], "name": plan["name"], "length_beats": plan["endBeat"], "seconds": plan["seconds"],
            "clip_count": plan["clipCount"], "automation_lanes": plan["automationLanes"], "marker_count": plan["markerCount"],
            "occurrences": [{"marker_id": entry["markerId"], "name": entry["name"], "step": entry["step"], "repeat": entry["repeat"],
                             "source_start_beat": entry["sourceStartBeat"], "source_end_beat": entry["sourceEndBeat"],
                             "start_beat": entry["startBeat"], "end_beat": entry["endBeat"],
                             "start_seconds": entry["startSeconds"], "end_seconds": entry["endSeconds"]}
                            for entry in plan["occurrences"]]}


@_tool(annotations=READ_ONLY)
def get_arrangement_chain(chain_id: ChainId) -> dict[str, Any]:
    """Validate a saved playback order and return its expanded occurrences, beats and elapsed time. The occurrence index is zero-based."""
    response = _check(_send("chain.preview", {"chainId": chain_id}), "chain.preview")
    return {"revision": response["revision"], **_chain_plan(response["result"])}


@_tool()
def edit_arrangement_chain(command: ChainCommand) -> dict[str, Any]:
    """Save a named alternate playback order using existing range markers, replace its ordered steps, or remove it. Changes are undoable."""
    if command.action == "remove":
        response = _mutate("chain.remove", {"chainId": command.chain_id})
        return _result(response, "Removed playback order.", chain_id=command.chain_id)
    fields: dict[str, Any] = {"name": command.name, "steps": [
        {"markerId": step.marker_id, "repeats": step.repeats} for step in command.steps]}
    if command.chain_id is not None:
        fields["chainId"] = command.chain_id
    if command.revision is not None:
        with _mutation_lock:
            response = _check(_send("chain.save", fields, revision=command.revision), "chain.save")
    else:
        response = _mutate("chain.save", fields)
    return _result(response, "Saved playback order.", **_chain_summary(response["result"]))


@_tool()
def audition_arrangement_chain(
    action: Literal["play", "stop"],
    chain_id: ChainId | None = None,
    occurrence: Annotated[int | None, Field(strict=True, ge=0, le=255, description="Zero-based occurrence from get_arrangement_chain.")] = None,
) -> dict[str, Any]:
    """Audition the playback order through the live mix, starting at an occurrence, or stop audition. The source arrangement and cursor are preserved."""
    if action == "stop":
        if chain_id is not None or occurrence is not None:
            raise ValueError("Stop applies to the active audition")
        return _result(_mutate("chain.stop", {}), "Stopped playback order audition.")
    if chain_id is None:
        raise ValueError("Supply a chain_id to audition")
    params = {"chainId": chain_id, **({"occurrence": occurrence} if occurrence is not None else {})}
    response = _mutate("chain.play", params)
    return _result(response, "Auditioning playback order.", playback=_chain_playback(response["result"]))


@_tool()
def save_arrangement_project(chain_id: ChainId, path: HostPath | None = None) -> dict[str, Any]:
    """Save a playback order as a new, editable project folder with its audio assets. Choose an empty folder or omit path to use Projects. The current project stays open."""
    params = {"chainId": chain_id, **({"path": path} if path is not None else {})}
    response = _mutate("chain.flatten", params)
    return _result(response, "Saved a separate arrangement project.", plan=_chain_plan(response["result"]["plan"]))


def _follow_summary(follow: dict[str, Any]) -> dict[str, Any]:
    names = {"actionA": "action_a", "actionB": "action_b", "chanceA": "chance_a", "chanceB": "chance_b",
             "followBeats": "follow_beats", "jumpIndexA": "jump_index_a", "jumpIndexB": "jump_index_b"}
    return {names.get(key, key): value for key, value in follow.items()}


def _scene_summary(row: dict[str, Any]) -> dict[str, Any]:
    cells = [{"track_id": cell["trackId"], "loop": cell["loop"], "clip": _clip_summary(cell["clip"]),
              **({"follow": _follow_summary(cell["follow"])} if "follow" in cell else {})}
             for cell in row["cells"]]
    return {"id": row["id"], "name": row["name"], "color": row["color"], "stop_empty": row["stopEmpty"],
            **({"follow": _follow_summary(row["follow"])} if "follow" in row else {}),
            "cells": cells}


def _scene_capture(capture: dict[str, Any] | None) -> dict[str, Any] | None:
    return {"state": capture["state"], "start_beat": capture["startBeat"], "length_beats": capture["lengthBeats"],
            "clip_count": capture["clipCount"], "error": capture["error"]} if capture else None


@_tool(annotations=READ_ONLY)
def get_scene_grid() -> dict[str, Any]:
    """Read scene and cell clip IDs, loop modes, follow actions, project follow seed, live phase, queued launches/stops, and pending capture. Use get_clip_notes for cell MIDI."""
    response = _check(_send("scene.get", {}), "scene.get")
    result = response["result"]
    playback = result["playback"]
    return {"revision": response["revision"], "scenes": [_scene_summary(row) for row in result["scenes"]],
            "follow_seed": result.get("followSeed", 0),
            "active_scene_id": playback.get("activeSceneId"),
            "overridden_track_ids": playback["overrides"], "capture": _scene_capture(playback["capture"]),
            "playing_cells": {clip_id: {"playing": state["playing"], "queued": state["queued"], "phase_beat": state["phaseBeat"]}
                              for clip_id, state in playback["cells"].items()}}


@_tool()
def edit_scene_grid(command: SceneCommand,
                    revision: Annotated[int | None, Field(strict=True, ge=0, description="Use get_scene_grid's revision to apply against that exact grid.")] = None) -> dict[str, Any]:
    """Create, name, reorder and remove scene rows, or copy, create, clear and configure their cells. Edit cell notes with write_notes."""
    method = "scene.cell_set" if command.action == "cell" else "scene." + command.action
    names = {"scene_id": "sceneId", "track_id": "trackId", "stop_empty": "stopEmpty",
             "source_clip_id": "clipId", "midi_length_beats": "lengthBeats"}
    params = {names.get(key, key): value for key, value in command.model_dump(exclude_none=True).items()
              if key not in {"action", "clear"}}
    if command.action == "cell" and command.clear:
        params["clipId"] = None
    if revision is None:
        response = _mutate(method, params)
    else:
        with _mutation_lock:
            response = _check(_send(method, params, revision=revision), method)
    result = response["result"]
    return _result(response, "Updated scene grid.", **({"scene_id": result["sceneId"]}
                   if isinstance(result, dict) and "sceneId" in result else {}))


@_tool()
def trigger_scene(action: Literal["launch", "stop", "return"], scene_id: SceneId | None = None,
                  track_id: TrackId | None = None, quantize: SceneQuantize | None = None) -> dict[str, Any]:
    """Launch a row or one track's cell, stop scene clips on selected/all tracks, or restore arrangement playback immediately."""
    if (action == "launch" and scene_id is None) or (action != "launch" and scene_id is not None):
        raise ValueError("Supply scene_id for launch only")
    if action == "return" and quantize is not None:
        raise ValueError("Return to arrangement is immediate")
    params = {key: value for key, value in (("sceneId", scene_id), ("trackId", track_id), ("quantize", quantize))
              if value is not None}
    response = _mutate("scene." + action, params)
    result = response["result"]
    return _result(response, "Updated live scene playback.", **({"scheduled_beat": result["beat"], "clip_count": result["clipCount"]}
                   if isinstance(result, dict) else {}))


@_tool()
def capture_scene_performance(action: Literal["begin", "end", "write", "discard"],
                              start_beat: Beat | None = None) -> dict[str, Any]:
    """Capture actual scene playback, then write independent audio and MIDI clips to a clear timeline range while stopped. Default write appends at a bar boundary."""
    if start_beat is not None and action != "write":
        raise ValueError("Supply start_beat only when writing the capture")
    params = {"startBeat": start_beat} if start_beat is not None else {}
    response = _mutate("scene.capture_" + action, params)
    result = response["result"]
    details = {"capture": _scene_capture(result)} if action in ("begin", "end") else {}
    if action == "write":
        details["start_beat"] = result["startBeat"]
    return _result(response, "Updated scene capture.", **details)


@_tool(name="scene.follow_set")
def set_scene_follow(
    scene_id: SceneId,
    track_id: Annotated[TrackId | None, Field(description="Track ID for cell follow actions, or omit to configure row-level scene follow actions.")] = None,
    enabled: PlayerStrictBool | None = None,
    action: Annotated[FollowActionType | None, Field(description="Shorthand for action_a.")] = None,
    action_a: FollowActionType | None = None,
    action_b: FollowActionType | None = None,
    chance_a: Annotated[FollowChance | None, Field(description="Probability of action_a in 0..1; action_b receives 1 - chance_a.")] = None,
    linked: Annotated[PlayerStrictBool | None, Field(description="Cell mode: true tracks the cell clip length; false uses custom follow_beats.")] = None,
    follow_beats: Annotated[FollowBeats | None, Field(description="Cell mode: custom cycle duration in quarter-note beats, 0.0625..4096.")] = None,
    loops: Annotated[FollowLoops | None, Field(description="Cell mode: number of follow cycles before evaluating A/B, 1..1024.")] = None,
    bars: Annotated[FollowBars | None, Field(description="Scene mode: number of bars before evaluating scene follow actions, 1..1024.")] = None,
    jump_index: Annotated[JumpIndex | None, Field(description="Shorthand zero-based scene row index for jump_index_a.")] = None,
    jump_scene_id: Annotated[SceneId | None, Field(description="Shorthand target scene ID for jump_scene_id_a.")] = None,
    jump_index_a: JumpIndex | None = None,
    jump_scene_id_a: SceneId | None = None,
    jump_index_b: JumpIndex | None = None,
    jump_scene_id_b: SceneId | None = None,
    quantize: Annotated[FollowQuantize | None, Field(description="Optional transition quantization: none/immediate (exact follow boundary), beat, half or bar.")] = None,
    revision: Annotated[int | None, Field(strict=True, ge=0, description="Optional revision from get_scene_grid.")] = None,
) -> dict[str, Any]:
    """Configure Ableton-style A/B follow actions on one scene cell (with track_id) or an entire scene row (omit track_id). Safe during live playback; takes effect on the next transition."""
    if action is not None and action_a is not None:
        raise ValueError("Specify action or action_a, not both")
    if sum(v is not None for v in (jump_index, jump_scene_id, jump_index_a, jump_scene_id_a)) > 1:
        raise ValueError("Specify at most one jump target for action A")
    if jump_index_b is not None and jump_scene_id_b is not None:
        raise ValueError("Specify jump_index_b or jump_scene_id_b, not both")
    if track_id is not None:
        if bars is not None:
            raise ValueError("Cell follow actions use follow_beats and loops, not bars")
    elif any(v is not None for v in (linked, follow_beats, loops)):
        raise ValueError("Scene follow actions use bars, not linked, follow_beats or loops")
    primary_action = action_a if action_a is not None else action
    if enabled is True and primary_action == "none" and (action_b is None or action_b == "none"):
        raise ValueError("Choose a non-none action when enabling follow actions")
    params: dict[str, Any] = {"sceneId": scene_id}
    if track_id is not None:
        params["trackId"] = track_id
    for key, value in (
        ("enabled", enabled), ("action", action), ("actionA", action_a), ("actionB", action_b),
        ("chanceA", None if chance_a is None else float(chance_a)),
        ("linked", linked), ("followBeats", None if follow_beats is None else float(follow_beats)),
        ("loops", loops), ("bars", bars), ("jumpIndex", jump_index), ("jumpSceneId", jump_scene_id),
        ("jumpIndexA", jump_index_a), ("jumpSceneIdA", jump_scene_id_a),
        ("jumpIndexB", jump_index_b), ("jumpSceneIdB", jump_scene_id_b), ("quantize", quantize),
    ):
        if value is not None:
            params[key] = value
    non_target_keys = set(params) - {"sceneId", "trackId"}
    if not non_target_keys:
        raise ValueError("Supply at least one follow action setting")
    response = _mutate_at_revision("scene.follow_set", params, revision)
    native = response.get("result")
    details: dict[str, Any] = {"scene_id": scene_id}
    if track_id is not None:
        details["track_id"] = track_id
    if isinstance(native, dict):
        details["follow"] = _follow_summary(native)
    return _result(response, "Updated scene cell follow actions." if track_id is not None else "Updated scene follow actions.", **details)


@_tool(name="scene.follow_seed")
def set_scene_follow_seed(
    seed: FollowSeed | None = None,
    reroll: Annotated[PlayerStrictBool | None, Field(description="True generates a fresh non-zero uint32 seed. Omit both arguments to re-roll.")] = None,
) -> dict[str, Any]:
    """Set an explicit uint32 project follow-action PRNG seed or re-roll a new deterministic variation. Safe during live playback."""
    if seed is not None and reroll is True:
        raise ValueError("Specify an explicit seed or reroll=True, not both")
    if seed is None and reroll is False:
        raise ValueError("Supply a seed or reroll=True")
    params: dict[str, Any] = {}
    if seed is not None:
        params["seed"] = seed
    if reroll is not None:
        params["reroll"] = reroll
    response = _mutate("scene.follow_seed", params)
    native = response.get("result")
    out_seed = native["seed"] if isinstance(native, dict) and "seed" in native else seed
    return _result(response, "Updated project follow-action seed.", seed=out_seed)


HarmonyRevision = Annotated[int, Field(strict=True, ge=0, description="Revision from get_harmony or preview_harmony_part.")]
_HARMONY_WIRE_NAMES = {"start_beat": "startBeat", "end_beat": "endBeat", "step_beats": "stepBeats"}


def _harmony_fields(model) -> dict[str, Any]:
    return {_HARMONY_WIRE_NAMES.get(key, key): value for key, value in model.model_dump(exclude_none=True).items()}


def _mutate_at_revision(method: str, params: dict[str, Any], revision: int | None) -> dict[str, Any]:
    if revision is None:
        return _mutate(method, params)
    with _mutation_lock:
        return _check(_send(method, params, revision=revision), method)


def _harmony_part(part: dict[str, Any]) -> dict[str, Any]:
    return {("step_beats" if key == "stepBeats" else key): value for key, value in part.items()}


def _harmony_map(harmony: dict[str, Any]) -> dict[str, Any]:
    return {
        "chords": [{"id": chord["id"], "symbol": chord["symbol"], "start_beat": chord["startBeat"], "end_beat": chord["endBeat"],
                    "root": chord["root"], "quality": chord["quality"], "inversion": chord["inversion"], "bass": chord.get("bass"),
                    "pitch_classes": chord["pitchClasses"]} for chord in harmony.get("chords", [])],
        "keys": [{"beat": key["beat"], "root": key["root"], "scale": key["scale"], "pitch_classes": key["pitchClasses"]}
                 for key in harmony.get("keys", [])],
    }


@_tool(annotations=READ_ONLY)
def get_harmony() -> dict[str, Any]:
    """Read the global chord and key lanes, supported chord qualities, scales and revision. Times use quarter-note beats."""
    response = _check(_send("harmony.get", {}), "harmony.get")
    result = response["result"]
    return {"revision": response["revision"], **_harmony_map(result), "scales": result["scales"],
            "qualities": [{"id": item["id"], "suffix": item["suffix"], "tone_count": item["toneCount"]} for item in result["qualities"]]}


@_tool()
def edit_harmony(revision: HarmonyRevision,
                 chords: Annotated[list[HarmonyChordInput] | None, Field(max_length=512)] = None,
                 keys: Annotated[list[HarmonyKeyInput] | None, Field(max_length=512)] = None) -> dict[str, Any]:
    """Replace either harmony lane while stopped. Omit a lane to keep it or pass an empty list to clear it. Linked parts update in the same undo transaction."""
    if chords is None and keys is None:
        raise ValueError("Supply chords or keys")
    params = {}
    if chords is not None:
        params["chords"] = [_harmony_fields(chord) for chord in chords]
    if keys is not None:
        params["keys"] = [_harmony_fields(key) for key in keys]
    response = _mutate_at_revision("harmony.replace", params, revision)
    return _result(response, "Updated harmony lanes.", **_harmony_map(response["result"]))


@_tool(annotations=READ_ONLY)
def preview_harmony_part(part: HarmonyPartInput) -> dict[str, Any]:
    """Calculate clip-relative pitches and rhythms for sustained chords, bass or ascending arpeggio. Returns the revision for applying that preview."""
    response = _check(_send("harmony.preview", _harmony_fields(part)), "harmony.preview")
    result = response["result"]
    return {"revision": response["revision"], "start_beat": result["startBeat"], "end_beat": result["endBeat"],
            "part": _harmony_part(result["part"]), "notes": [
                {"pitch": note["pitch"], "start_beat": note["startBeat"], "length_beats": note["lengthBeats"],
                 "velocity": note["velocity"]} for note in result["notes"]]}


@_tool()
def generate_harmony_part(track_id: TrackId, part: HarmonyPartInput, linked: bool = True,
                          name: Name | None = None, midi_channel: MidiChannel = 1,
                          revision: HarmonyRevision | None = None) -> dict[str, Any]:
    """Create MIDI on an empty range of an existing instrument track. Linked parts update when the chord lane changes."""
    params = {**_harmony_fields(part), "trackId": track_id, "linked": linked, "midiChannel": midi_channel}
    if name is not None:
        params["name"] = name
    response = _mutate_at_revision("harmony.generate", params, revision)
    return _result(response, "Created harmony part.", note_count=response["result"]["noteCount"], linked=response["result"]["linked"])


@_tool()
def edit_harmony_part(clip_id: Id, action: Literal["configure", "detach"],
                      settings: HarmonySettings | None = None, revision: HarmonyRevision | None = None) -> dict[str, Any]:
    """Regenerate a linked MIDI part with changed settings or detach it to retain its current notes for manual editing."""
    if action == "detach":
        if settings is not None:
            raise ValueError("Detach keeps the current notes and takes no settings")
        return _result(_mutate_at_revision("harmony.detach", {"clipId": clip_id}, revision), "Detached harmony part.", clip_id=clip_id)
    fields = _harmony_fields(settings) if settings is not None else {}
    if not fields:
        raise ValueError("Provide at least one harmony part setting")
    response = _mutate_at_revision("harmony.part_set", {"clipId": clip_id, **fields}, revision)
    return _result(response, "Regenerated harmony part.", note_count=response["result"]["noteCount"])


@_tool()
def audition_chord(track_id: TrackId, chord: ChordVoicing, octave: HarmonyOctave = 4,
                   velocity: MidiVelocity = 92) -> dict[str, Any]:
    """Briefly audition a chord through an instrument track's current plugins while stopped. Returns MIDI pitches."""
    response = _mutate("harmony.audition", {"trackId": track_id, **_harmony_fields(chord), "octave": octave, "velocity": velocity})
    return _result(response, "Auditioned chord.", pitches=response["result"]["pitches"])


@_tool()
def stamp_chord(clip_id: Id, start_beat: Beat, length_beats: Annotated[float, Field(ge=0.001, le=4096, allow_inf_nan=False)],
                pitch: Annotated[int, Field(strict=True, ge=0, le=127, description="MIDI root for explicit chords, or octave reference for the chord lane.")],
                quality: ChordQuality | None = None, inversion: Annotated[int, Field(strict=True, ge=0, le=4)] = 0,
                bass: PitchClass | None = None, velocity: MidiVelocity = 100) -> dict[str, Any]:
    """Add a chord at a clip-local beat without replacing existing MIDI. Omit quality to use the global chord at that song position."""
    if quality is None and (inversion != 0 or bass is not None):
        raise ValueError("Inversion and bass overrides require an explicit chord quality")
    params = {"clipId": clip_id, "startBeat": start_beat, "lengthBeats": length_beats, "pitch": pitch, "velocity": velocity}
    if quality is not None:
        params.update({"quality": quality, "inversion": inversion, **({"bass": bass} if bass is not None else {})})
    response = _mutate("harmony.stamp", params)
    return _result(response, "Stamped chord.", note_count=response["result"]["noteCount"])


DrumRevision = Annotated[int, Field(strict=True, ge=0, description="Apply against this exact project revision, such as the revision from the preview.")]


def _drum_rack(rack: dict[str, Any]) -> dict[str, Any]:
    keys = {"gainDb": "gain_db", "startSeconds": "start_seconds", "endSeconds": "end_seconds",
            "detectedRoot": "detected_root", "detectedFrequency": "detected_frequency", "sampleRate": "sample_rate"}
    return {"instance_id": rack["instanceId"],
            **({"type": rack["type"], "version": rack["version"], "source_file": rack.get("sourceFile", "")} if "version" in rack else {}),
            "pads": [{keys.get(key, key): value for key, value in pad.items()} for pad in rack["pads"]]}


def _drum_pattern(pattern: dict[str, Any]) -> dict[str, Any]:
    keys = {"stepCount": "step_count", "stepBeats": "step_beats", "lengthBeats": "length_beats"}
    result = {keys.get(key, key): value for key, value in pattern.items()}
    if "lanes" in result:
        result["lanes"] = [{keys.get(key, key): value for key, value in lane.items()} for lane in result["lanes"]]
    return result


@_tool(annotations=READ_ONLY)
def get_drum_rack(track_id: TrackId) -> dict[str, Any]:
    """Read the drum rack's MIDI pad map, sample paths and trim, choke, tuning, gain and pan settings."""
    response = _check(_send("drum.rack_get", {"trackId": track_id}), "drum.rack_get")
    return {"revision": response["revision"], **_drum_rack(response["result"])}


@_tool(annotations=READ_ONLY)
def get_sampler(instance_id: Id) -> dict[str, Any]:
    """Read sampler or drum-machine assets, detected roots, waveform peaks, slots and key/velocity zones. Read automatable controls with get_plugin_parameters."""
    response = _check(_send("sampler.get", {"instanceId": instance_id}), "sampler.get")
    return {"revision": response["revision"], **_drum_rack(response["result"])}


@_tool()
def load_sampler(source: LoadSampler, revision: DrumRevision | None = None) -> dict[str, Any]:
    """Copy audio into project Assets and load classic, one-shot or transient-slice mode. Omit the destination to create an instrument track. Slice mode uses the existing transient detector and SlicePads asset writer."""
    params = source.model_dump(by_alias=True, exclude_none=True)
    if source.mode == "slice":
        deadline = time.monotonic() + 30
        while True:
            preview = _check(_send("sampler.slice_preview", params), "sampler.slice_preview")["result"]
            if preview["status"] == "ready":
                break
            if time.monotonic() >= deadline:
                raise TimeoutError("Sampler transient analysis timed out")
            time.sleep(.075)
    response = _mutate_at_revision("sampler.load", params, revision)
    result = response["result"]
    return _result(response, "Loaded sampler assets.", track_id=result["trackId"], **_drum_rack(result["sampler"]))


@_tool(annotations=READ_ONLY)
def list_builtin_drum_kits() -> dict[str, Any]:
    """List program-synthesized 808-style and 909-style factory kits."""
    response = _check(_send("drum.kit_list", {}), "drum.kit_list")
    return {"kits": response["result"]}


@_tool()
def load_builtin_drum_kit(track_id: TrackId, kit: Literal[808, 909], revision: DrumRevision | None = None) -> dict[str, Any]:
    """Generate a deterministic factory kit and replace the drum machine's pads in one undo transaction."""
    response = _mutate_at_revision("drum.kit_load", {"trackId": track_id, "kit": kit}, revision)
    return _result(response, "Loaded synthesized drum kit.", **_drum_rack(response["result"]))


@_tool()
def activate_drum_outputs(track_id: TrackId, revision: DrumRevision | None = None) -> dict[str, Any]:
    """Assign loaded pads to their individual stereo buses and create mixer channels through the existing managed-rack routing."""
    response = _mutate_at_revision("drum.outputs_activate", {"trackId": track_id}, revision)
    result = response["result"]
    buses = [{"index": row["index"], "name": row["name"], "channels": row["channels"], "enabled": row["enabled"],
              "track_id": row["trackId"]} for row in result["outputBuses"]]
    return _result(response, "Activated pad output channels.", instance_id=result["instanceId"], output_buses=buses)


@_tool()
def set_drum_pad_send(track_id: TrackId, note: DrumNote, return_track_id: TrackId,
                      db: Annotated[float, Field(ge=-100, le=6, allow_inf_nan=False)], revision: DrumRevision | None = None) -> dict[str, Any]:
    """Activate individual pad outputs and send one pad to an existing return. Its mixer send retains automation and MIDI Learn."""
    response = _mutate_at_revision("drum.pad_send_set", {"trackId": track_id, "note": note, "returnId": return_track_id, "db": db}, revision)
    return _result(response, "Updated drum-pad send.", **response["result"])


@_tool()
def edit_drum_pad(track_id: TrackId, note: DrumNote, command: DrumPadCommand, revision: DrumRevision | None = None) -> dict[str, Any]:
    """Load a local one-shot sample into a pad, change pad settings, or remove it. Use add_plugin with drum_rack to create a rack."""
    fields = command.model_dump(by_alias=True, exclude={"action"}, exclude_none=True)
    if command.action == "set" and not fields:
        raise ValueError("Provide a sample path or pad settings")
    method = "drum.pad_set" if command.action == "set" else "drum.pad_remove"
    response = _mutate_at_revision(method, {"trackId": track_id, "note": note, **fields}, revision)
    return _result(response, "Updated drum rack.", **_drum_rack(response["result"]))


@_tool()
def audition_drum_pad(track_id: TrackId, note: DrumNote, velocity: MidiVelocity = 100) -> dict[str, Any]:
    """Play a loaded pad through the track's device chain while stopped. This audition preserves undo history."""
    response = _mutate("drum.pad_audition", {"trackId": track_id, "note": note, "velocity": velocity})
    return _result(response, "Auditioned drum pad.", note=response["result"]["note"])


@_tool(annotations=READ_ONLY)
def get_drum_patterns(pattern_id: DrumPatternId | None = None) -> dict[str, Any]:
    """List shared patterns and placement counts. Pass an ID for lanes, their actual step_beats and step_count, and individual steps. Lane cycle and indices use that lane's own steps."""
    params = {"patternId": pattern_id} if pattern_id is not None else {}
    response = _check(_send("drum.pattern_get", params), "drum.pattern_get")
    result = response["result"]
    return {"revision": response["revision"], **({"pattern": _drum_pattern(result)} if pattern_id is not None
                                                else {"patterns": [_drum_pattern(pattern) for pattern in result]})}


@_tool(annotations=READ_ONLY)
def preview_drum_pattern(pattern: DrumPatternDraft) -> dict[str, Any]:
    """Compile a proposed pattern without editing it. Each lane may override step_beats. Its step_count is max(1, round(length_beats / step_beats)), with halves rounded up. Swing, offsets, cycles and repeats use each lane's own steps. Notes use relative quarter-note beats."""
    response = _check(_send("drum.pattern_preview", pattern.model_dump(by_alias=True, exclude_none=True)), "drum.pattern_preview")
    result = response["result"]
    return {"revision": response["revision"], "pattern": _drum_pattern(result["pattern"]), "notes": [
        {"pitch": note["pitch"], "start_beat": note["startBeat"], "length_beats": note["lengthBeats"],
         "velocity": note["velocity"]} for note in result["notes"]]}


@_tool()
def edit_drum_pattern(command: DrumPatternCommand, revision: DrumRevision | None = None) -> dict[str, Any]:
    """Save a draft and update linked MIDI, clone it, detach one clip, or remove an unused pattern. Save, clone and detach work during playback and are rejected during recording. Consecutive saves to one pattern with gaps up to 300 ms form one undo step. Other mutations end the group. A clone can replace one placement. Removal requires stopped transport."""
    method = "drum.pattern_" + command.action
    params = command.model_dump(by_alias=True, exclude={"action"}, exclude_none=True)
    response = _mutate_at_revision(method, params, revision)
    details = {"pattern": _drum_pattern(response["result"])} if command.action in ("save", "clone") else {}
    return _result(response, "Updated drum pattern.", **details)


@_tool()
def place_drum_pattern(pattern_id: DrumPatternId, track_id: TrackId, destination: DrumPlacement,
                       linked: bool = True, midi_channel: MidiChannel = 1, revision: DrumRevision | None = None) -> dict[str, Any]:
    """Place a shared or independent MIDI pattern in a vacant timeline interval or scene cell on an instrument track, including during playback. Recording must be stopped."""
    params = {"patternId": pattern_id, "trackId": track_id, "linked": linked, "midiChannel": midi_channel,
              **destination.model_dump(by_alias=True, exclude={"kind"})}
    response = _mutate_at_revision("drum.pattern_place", params, revision)
    return _result(response, "Placed drum pattern.", pattern_id=pattern_id, linked=response["result"]["linked"],
                   note_count=response["result"]["noteCount"])


def _warp_summary(response: dict[str, Any]) -> dict[str, Any]:
    warp = response["result"]
    return {
        "revision": response["revision"], "clip_id": warp["clipId"], "enabled": warp["enabled"],
        "available": warp["available"], "reason": warp["reason"],
        "source_duration": warp["sourceDuration"], "source_start": warp["sourceStart"], "source_end": warp["sourceEnd"],
        "start_beat": warp["startBeat"], "length_beats": warp["lengthBeats"], "offset_beats": warp["offsetBeats"],
        "anchors": [{"source_seconds": anchor["sourceSeconds"], "target_beat": anchor["targetBeat"]} for anchor in warp["anchors"]],
    }


@_tool(annotations=READ_ONLY)
def get_audio_warp(
    clip_id: Id,
    waveform_points: Annotated[int | None, Field(strict=True, ge=16, le=1024,
        description="Include this many original waveform bins, each a pair of minimum/maximum amplitudes.")] = None,
) -> dict[str, Any]:
    """Read an audio clip's Warp map, editable status and visible source range. Convert a target anchor to project beat as start_beat - offset_beats + target_beat. Source positions are in seconds from the start of the original file."""
    params = {"clipId": clip_id}
    result = _warp_summary(_check(_send("warp.get", params), "warp.get"))
    if waveform_points is not None and result["available"]:
        waveform = _check(_send("audio.peaks", {**params, "view": "source", "points": waveform_points}), "audio.peaks")
        if waveform["revision"] != result["revision"]:
            raise ValueError("Project changed while reading Warp; read it again")
        result["source_waveform"] = {"seconds_per_bin": result["source_duration"] / waveform_points,
                                     "min_max": waveform["result"]["peaks"]}
    return result


@_tool()
def edit_audio_warp(clip_id: Id, command: WarpCommand) -> dict[str, Any]:
    """Enable, disable, or replace the pitch-preserving Warp anchors of one audio clip. To replace anchors, read get_audio_warp and pass its revision. Include the fixed (0 seconds, 0 beats) start and the original file's end in the anchor list. The visible portion of the source is preserved."""
    params: dict[str, Any] = {"clipId": clip_id}
    if command.action == "replace_anchors":
        params["anchors"] = [{"sourceSeconds": a.source_seconds, "targetBeat": a.target_beat} for a in command.anchors]
        with _mutation_lock:
            response = _check(_send("warp.set", params, revision=command.revision), "warp.set")
    else:
        if command.action == "enable" and command.source_bpm is not None:
            params["sourceBpm"] = command.source_bpm
        response = _mutate(f"warp.{command.action}", params)
    return _warp_summary(response)


TransientSourceVersion = Annotated[str, Field(min_length=1, description="Source version returned by get_audio_transients or preview_transient_edit.")]
TransientRevision = Annotated[int, Field(strict=True, ge=0, description="Revision returned by preview_transient_edit.")]
GrooveRevision = Annotated[int, Field(strict=True, ge=0, description="Revision returned by the groove preview.")]


def _groove_template(native: dict[str, Any]) -> dict[str, Any]:
    result = {"id": native["id"], "name": native["name"], "source_type": native["sourceType"],
              "grid": native["grid"], "step_count": native["stepCount"], "filled": native["filled"]}
    if "cells" in native:
        result["cells"] = [{"index": cell["index"], "offset_beats": cell["offset"], "reference_velocity": cell["velocity"]}
                           for cell in native["cells"]]
    return result


@_tool(annotations=READ_ONLY)
def get_grooves(groove_id: GrooveId | None = None) -> dict[str, Any]:
    """List project groove templates, or read the timing offsets and reference velocities of one template."""
    method = "groove.get"
    response = _check(_send(method, {"grooveId": groove_id} if groove_id else {}), method)
    native = response["result"]
    return {"revision": response["revision"], **({"groove": _groove_template(native)} if groove_id
            else {"grooves": [_groove_template(item) for item in native]})}


@_tool(annotations=READ_ONLY)
def preview_groove_capture(source: GrooveCapture) -> dict[str, Any]:
    """Preview a repeating groove from visible MIDI notes or audio hits from get_audio_transients. The cycle starts at the source clip start."""
    method = "groove.capture_preview"
    response = _check(_send(method, source.model_dump(by_alias=True, exclude_none=True)), method)
    return {"revision": response["revision"], "groove": _groove_template(response["result"])}


@_tool()
def save_groove(source: GrooveCapture, revision: GrooveRevision) -> dict[str, Any]:
    """Save a reviewed groove to the project. Reuse the same source and the revision from preview_groove_capture."""
    response = _mutate_at_revision("groove.capture", source.model_dump(by_alias=True, exclude_none=True), revision)
    return {"revision": response["revision"], "groove": _groove_template(response["result"])}


@_tool()
def edit_groove(command: GrooveCommand, revision: GrooveRevision | None = None) -> dict[str, Any]:
    """Rename or remove a saved groove. Clips that already used the template keep their committed edits."""
    response = _mutate_at_revision("groove." + command.action,
                                   command.model_dump(by_alias=True, exclude={"action"}), revision)
    return _result(response, "Updated project groove template.", groove_id=command.groove_id)


def _midi_groove_plan(response: dict[str, Any]) -> dict[str, Any]:
    native = response["result"]
    names = {"beforeBeat": "before_beat", "targetBeat": "target_beat", "lengthBeats": "length_beats",
             "beforeVelocity": "before_velocity", "clipId": "clip_id"}
    clips = [{**{names.get(k, k): v for k, v in clip.items() if k != "positions"},
              "positions": [{names.get(k, k): v for k, v in note.items()} for note in clip["positions"]]}
             for clip in native["clips"]]
    return {"revision": response["revision"], "groove_id": native["grooveId"], "can_apply": native["canApply"],
            "changed": native["changed"], "clips": clips}


@_tool(annotations=READ_ONLY)
def preview_midi_groove(command: MidiGroove) -> dict[str, Any]:
    """Preview timing and velocity changes for up to 32 MIDI clips. Omit note_indices to target all visible note onsets."""
    method = "groove.midi_preview"
    return _midi_groove_plan(_check(_send(method, command.model_dump(by_alias=True, exclude_none=True)), method))


@_tool()
def apply_midi_groove(command: MidiGroove, revision: GrooveRevision) -> dict[str, Any]:
    """Apply the reviewed changes in one undoable edit. Use the command and revision from preview_midi_groove."""
    return _midi_groove_plan(_mutate_at_revision("groove.midi_apply", command.model_dump(by_alias=True, exclude_none=True), revision))


@_tool(annotations=READ_ONLY)
def get_audio_transients(clip_id: Id,
                         sensitivity: Annotated[float, Field(strict=True, ge=0, le=1, allow_inf_nan=False)] = .6,
                         minimum_gap_ms: Annotated[float, Field(strict=True, ge=12, le=500, allow_inf_nan=False)] = 50,
                         start_seconds: SourceSeconds | None = None, end_seconds: SourceSeconds | None = None) -> dict[str, Any]:
    """Detect attack positions in the visible source audio. The optional source range may cover up to 600 seconds. Results report source seconds, current timeline beats and relative attack strength."""
    if start_seconds is not None and end_seconds is not None and not 0 < end_seconds - start_seconds <= 600:
        raise ValueError("Choose a source range of up to 600 seconds")
    params = {"clipId": clip_id, "sensitivity": sensitivity, "minimumGapMs": minimum_gap_ms}
    if start_seconds is not None:
        params["startSeconds"] = start_seconds
    if end_seconds is not None:
        params["endSeconds"] = end_seconds
    method = "audio.transients"
    deadline = time.monotonic() + 25.0
    while True:
        response = _check(_send(method, params), method)
        analysis = response["result"]
        if analysis["status"] == "ready" or time.monotonic() >= deadline:
            break
        time.sleep(.17)
    result = {"revision": response["revision"], "clip_id": clip_id, "status": analysis["status"],
              "source_version": analysis["sourceVersion"], "start_seconds": analysis["startSeconds"], "end_seconds": analysis["endSeconds"]}
    if analysis["status"] == "ready":
        result.update(markers=[{"source_seconds": hit["sourceSeconds"], "beat": hit["beat"], "strength": hit["strength"],
                                "editable": hit["editable"]} for hit in analysis["markers"]], limited=analysis["limited"])
    elif "progress" in analysis:
        result["progress"] = analysis["progress"]
    return result


def _transient_plan(response: dict[str, Any]) -> dict[str, Any]:
    native = response["result"]
    result = {"revision": response["revision"], "source_version": native["sourceVersion"], "mode": native["mode"],
              "can_apply": native["canApply"], "positions": [
                  {"source_seconds": item["sourceSeconds"], "before_beat": item["beforeBeat"],
                   "target_beat": item["targetBeat"], "status": item["status"]} for item in native["positions"]]}
    if native["mode"] == "slice":
        result["slice_count"] = native["sliceCount"]
        if "clipIds" in native:
            result["clip_ids"] = native["clipIds"]
    elif native["mode"] == "pads":
        result.update(slice_count=native["sliceCount"], sample_rate=native["sampleRate"], mute_source=native["muteSource"],
                      pads=[{"note": pad["note"], "start_beat": pad["startBeat"], "end_beat": pad["endBeat"],
                             "frames": pad["frames"]} for pad in native["pads"]])
        if "jobId" in native:
            result["job_id"] = native["jobId"]
    else:
        result.update(added=native["added"], moved=native["moved"], conflicts=native["conflicts"],
                      anchors=[{"source_seconds": a["sourceSeconds"], "target_beat": a["targetBeat"]} for a in native["anchors"]])
        if native["mode"] == "groove":
            result["groove_id"] = native["grooveId"]
    return result


@_tool(annotations=READ_ONLY)
def preview_transient_edit(clip_id: Id, command: TransientEdit, source_version: TransientSourceVersion | None = None) -> dict[str, Any]:
    """Preview timeline cuts, grid or groove alignment, or a drum rack with one MIDI note per slice. Use get_grooves for groove mode. Pads entries give the MIDI note, beats, and sample frames."""
    method = "audio.transient_preview"
    params = {"clipId": clip_id, **command.model_dump(by_alias=True)}
    if source_version is not None:
        params["sourceVersion"] = source_version
    return _transient_plan(_check(_send(method, params), method))


@_tool()
def apply_transient_edit(clip_id: Id, command: TransientEdit, revision: TransientRevision, source_version: TransientSourceVersion) -> dict[str, Any]:
    """Apply a reviewed transient plan as one undoable edit. Reuse the preview command, revision and source version. Pads mode requires stopped playback and returns a job_id to poll with get_track_render."""
    params = {"clipId": clip_id, "sourceVersion": source_version, **command.model_dump(by_alias=True)}
    return _transient_plan(_mutate_at_revision("audio.transient_apply", params, revision))


@_tool()
def edit_marker(command: MarkerCommand) -> dict[str, Any]:
    """Create, update or remove a project locator. A range marker has both start and end. Read all markers from get_project."""
    aliases = {"marker_id": "markerId", "start_beat": "startBeat", "end_beat": "endBeat"}
    args = command.model_dump(exclude={"action"}, exclude_unset=True)
    params = {aliases.get(key, key): value for key, value in args.items() if value is not None or key == "end_beat"}
    if command.action == "remove":
        return _result(_mutate("marker.remove", params), "Removed the marker.", marker_id=command.marker_id)
    response = _mutate("marker.set", params)
    return _result(response, "Saved the marker.", marker=_marker_summary(response["result"]))


@_tool()
def navigate_marker(action: Literal["jump", "loop"], marker_id: MarkerId | None = None,
                    direction: Literal["previous", "next"] | None = None, edge: Literal["start", "end"] = "start") -> dict[str, Any]:
    """Jump to a marker or the previous/next locator. Loop requires a range marker and jumps to its start."""
    if (marker_id is None) == (direction is None):
        raise ValueError("Choose one of marker_id or direction")
    if action == "loop" and (marker_id is None or edge != "start"):
        raise ValueError("Loop requires a range marker_id and starts at its first beat")
    target = {"markerId": marker_id} if marker_id is not None else {"direction": direction}
    if action == "jump":
        target["edge"] = edge
    response = _mutate(f"marker.{action}", target)
    return _result(response, f"Marker: {action}.", marker=_marker_summary(response["result"]))


@_tool()
def add_track(name: Name, kind: Annotated[TrackKind, Field(description="instrument inserts 4OSC; audio holds clips; group sums track outputs; return receives sends.")],
              color: Color | None = None) -> dict[str, Any]:
    """Create an instrument, audio, group or return track and return its ID."""
    params = {"name": name, "kind": kind}
    if color is not None:
        params["color"] = color
    return _result(_mutate("track.add", params), f"Created {kind} track '{name}'.")


@_tool()
def delete_track(track_id: TrackId) -> dict[str, Any]:
    """Delete a track and all of its clips and plugins."""
    return _result(_mutate("track.delete", {"trackId": track_id}), "Deleted track.", track_id=track_id)


@_tool()
def duplicate_track(track_id: TrackId) -> dict[str, Any]:
    """Duplicate a track below itself, including independent clips, notes, plugin state, automation and mix. Return the new track ID."""
    return _result(_mutate("track.duplicate", {"trackId": track_id}), "Duplicated track.")


TrackVersionRevision = Annotated[int, Field(strict=True, ge=0, description="Revision returned by get_track_versions.")]


@_tool(annotations=READ_ONLY)
def get_track_versions(track_id: TrackId, version_id: TrackVersionId | None = None) -> dict[str, Any]:
    """List alternate arrangements on an audio or instrument track and preview the selected version's placements. Related entries identify linked tracks and the version each used before the linked copy."""
    params = {"trackId": track_id}
    if version_id is not None:
        params["versionId"] = version_id
    data = _read("track_versions.get", params)
    versions = [{"id": row["id"], "name": row["name"], "midi_clips": row["midiClips"], "audio_clips": row["audioClips"],
                 "related": [{"track_id": t["trackId"], "name": t["name"], "version_id": t["versionId"],
                              "active": t["active"], "editable": t["editable"],
                              **({"source_version_id": t["sourceVersionId"]} if "sourceVersionId" in t else {})}
                             for t in row["related"]]} for row in data["versions"]]
    clips = [{"clip_id": c["clipId"], "name": c["name"], "kind": c["kind"], "start_beat": c["startBeat"],
              "end_beat": c["endBeat"], "muted": c["muted"]} for c in data["clips"]]
    return {"track_id": track_id, "revision": data["revision"], "active_version_id": data["activeVersionId"],
            "selected_version_id": data["selectedVersionId"], "versions": versions, "clips": clips}


@_tool()
def edit_track_versions(command: TrackVersionCommand, revision: TrackVersionRevision) -> dict[str, Any]:
    """Create empty or copied arrangements, activate a set of track/version pairs, rename or delete versions, or copy selected inactive clips into the current version. Each edit is atomic and undoable. Instruments, effects, routing and track automation are shared."""
    method = f"track_versions.{command.action}"
    response = _mutate_at_revision(method, command.model_dump(by_alias=True, exclude={"action"}), revision)
    data = response["result"]
    details = {}
    if data.get("versionId"):
        details["version_id"] = data["versionId"]
    if "active" in data:
        details["active"] = [{"track_id": t["trackId"], "version_id": t["versionId"]} for t in data["active"]]
    return _result(response, "Updated track versions.", **details)


MacroRevision = Annotated[int, Field(strict=True, ge=0, description="Revision from get_track_macros.")]


@_tool(annotations=READ_ONLY)
def get_track_macros(track_id: TrackId) -> dict[str, Any]:
    """Read a track's named knobs, automation targets, mapped plugin parameters and saved knob positions. Values are normalized to 0..1."""
    data = _read("macro.get", {"trackId": track_id})
    macros = [{"id": m["id"], "name": m["name"], "value": m["value"], "base": m["base"], "default": m["default"],
               "automated": m["automated"], "automation_param": m["automationParam"],
               **({"modulator_ids": m["modulatorIds"]} if "modulatorIds" in m else {}),
               "mappings": [{"instance_id": t["instanceId"], "parameter_id": t["parameterId"], "device": t["device"],
                             "name": t["name"], "from_value": t["from"], "to_value": t["to"], "curve": t["curve"],
                             "available": t["available"], "value_text": t["valueText"]} for t in m["mappings"]]}
              for m in data["macros"]]
    return {"track_id": track_id, "revision": data["revision"], "editable": data["editable"],
            "macros": macros, "variations": data["variations"]}


@_tool()
def edit_track_macros(track_id: TrackId, command: TrackMacroCommand, revision: MacroRevision) -> dict[str, Any]:
    """Configure or move a macro, remove it, or save and recall knob positions. From/to values may be inverted. Each target belongs to one macro on its track. Use an automation_param from get_track_macros for timeline automation."""
    params = {"trackId": track_id, **command.model_dump(by_alias=True, exclude={"action"}, exclude_none=True)}
    response = _mutate_at_revision(f"macro.{command.action}", params, revision)
    data = response["result"]
    fields = {"macroId": "macro_id", "variationId": "variation_id", "value": "value", "macros": "macros"}
    details = {name: data[key] for key, name in fields.items() if isinstance(data, dict) and key in data}
    return _result(response, "Updated track macro controls.", track_id=track_id, **details)


ArticulationRevision = Annotated[int, Field(strict=True, ge=0, description="Revision from the articulation read tool.")]


def _articulation_lane(lane: dict[str, Any] | None) -> dict[str, Any]:
    lane = lane or {}
    return {"initial_id": lane.get("initialId", 0), "changes": lane.get("changes", []),
            "truncated": lane.get("truncated", False)}


@_tool(annotations=READ_ONLY)
def get_track_articulations(track_id: TrackId) -> dict[str, Any]:
    """Read a track's named keyswitch, CC and program mappings. The first slot is the default."""
    data = _read("articulation.map_get", {"trackId": track_id})
    return {"track_id": track_id, "revision": data["revision"], "slots": data["slots"]}


@_tool()
def set_track_articulations(track_id: TrackId, slots: ArticulationMap, revision: ArticulationRevision) -> dict[str, Any]:
    """Replace the ordered map while stopped. Keep IDs for existing slots to preserve clip markers. Omit an ID to add a slot. An empty list clears the map."""
    params = {"trackId": track_id, "slots": [s.model_dump(exclude_none=True) for s in slots]}
    response = _mutate_at_revision("articulation.map_set", params, revision)
    return _result(response, "Updated the track's articulation map.", track_id=track_id, slots=response["result"]["slots"])


@_tool(annotations=READ_ONLY)
def get_clip_articulations(clip_id: Id) -> dict[str, Any]:
    """Read named articulation IDs and their clip-relative beats in an arrangement or scene MIDI clip."""
    data = _read("articulation.clip_get", {"clipId": clip_id})
    return {"clip_id": clip_id, "track_id": data["trackId"], "revision": data["revision"],
            **_articulation_lane(data["lane"])}


@_tool()
def set_clip_articulation(
    clip_id: Id, beat: Beat,
    articulation_id: Annotated[int, Field(strict=True, ge=0, le=2147483647, description="Map slot ID, or 0 to remove the marker.")],
    revision: ArticulationRevision,
) -> dict[str, Any]:
    """Set, replace or remove the switch at a clip-relative beat. In a looped clip all occurrences at the source position change together."""
    params = {"clipId": clip_id, "beat": beat, "id": articulation_id}
    response = _mutate_at_revision("articulation.marker_set", params, revision)
    return _result(response, "Updated the clip's articulation lane.", clip_id=clip_id,
                   **_articulation_lane(response["result"]))


@_tool(annotations=READ_ONLY)
def get_track_racks(track_id: TrackId) -> dict[str, Any]:
    """Read rack branches, mix controls, plugin IDs, instrument zones and the chain selector's automation target."""
    state, revision = _snapshot()
    track = next((t for t in state["tracks"] if t["id"] == track_id), None)
    if track is None:
        raise ValueError("Track not found")
    racks = []
    for slot in track["plugins"]:
        if "branches" in slot:
            branches = []
            for b in slot["branches"]:
                branch = {"id": b["id"], "name": b["name"], "gain_db": b["gainDb"], "pan": b["pan"], "muted": b["muted"],
                          "solo": b["solo"], "gain_param": b["gainParam"], "pan_param": b["panParam"],
                          "gain_automated": b["gainAutomated"], "pan_automated": b["panAutomated"],
                          "devices": [_plugin_summary(d) for d in b["devices"]]}
                if "zone" in b:
                    zone = b["zone"]
                    branch["zone"] = {"transpose": zone["transpose"], **{
                        key: {"low": zone[key]["low"], "high": zone[key]["high"],
                              "fade_in": zone[key]["fadeIn"], "fade_out": zone[key]["fadeOut"]}
                        for key in ("keys", "velocity", "selector")}}
                branches.append(branch)
            rack = {**_plugin_summary(slot), "branches": branches}
            if "selector" in slot:
                rack["selector"] = slot["selector"]
            racks.append(rack)
    return {"track_id": track_id, "revision": revision, "editable": not bool(track.get("frozen")), "racks": racks}


@_tool()
def edit_track_racks(track_id: TrackId, command: TrackRackCommand,
                     revision: Annotated[int, Field(strict=True, ge=0, description="Revision from get_track_racks.")]) -> dict[str, Any]:
    """Edit one track's racks. Use zones_set to replace the selected branches' key, velocity and selector ranges, or selector_set to switch future notes. Stop playback to rewire or to initialise zones in an older rack."""
    params = {"trackId": track_id, **command.model_dump(by_alias=True, exclude={"action"}, exclude_none=True)}
    response = _mutate_at_revision("rack." + command.action, params, revision)
    data = response["result"]
    fields = {"rackId": "rack_id", "branchId": "branch_id"}
    details = {name: data[key] for key, name in fields.items() if isinstance(data, dict) and key in data}
    return _result(response, "Updated parallel rack.", track_id=track_id, **details)


@_tool(annotations=READ_ONLY)
def preview_rack_note(rack_id: Id, pitch: RackPitch, velocity: MidiVelocity = 100,
                      position: RackMidiValue | None = None) -> dict[str, Any]:
    """Plan one note through the current zones without playing it. Omit position to use the effective chain selector. Pitches accept MIDI 0..127 or names such as C4."""
    params = {"rackId": rack_id, "pitch": pitch, "velocity": velocity}
    if position is not None:
        params["position"] = position
    data = _read("rack.preview_note", params)
    return {"rack_id": rack_id, "position": data["position"], "revision": data["revision"], "routes": [
        {("branch_id" if k == "branchId" else k): v for k, v in route.items()} for route in data["routes"]]}


@_tool()
def freeze_track(
    track_id: TrackId,
    mode: Annotated[Literal["pre_fader", "instrument"], Field(description="pre_fader commits clips and inserts; instrument keeps downstream effects live.")] = "pre_fader",
    tail_seconds: TailSeconds = 0,
    scene_id: Annotated[SceneId | None, Field(description="Optional starting scene row to freeze with deterministic follow actions.")] = None,
    end_beat: Annotated[Beat | None, Field(description="Optional beat end when freezing a scene.")] = None,
) -> dict[str, Any]:
    """Freeze a disarmed track while stopped. Poll get_track_render; the completed job is one reversible edit."""
    if end_beat is not None and scene_id is None:
        raise ValueError("end_beat on freeze_track requires scene_id")
    if end_beat is not None and end_beat <= 0:
        raise ValueError("end_beat must be greater than 0")
    params: dict[str, Any] = {"trackId": track_id, "mode": mode, "tailSeconds": tail_seconds}
    if scene_id is not None:
        params["sceneId"] = scene_id
    if end_beat is not None:
        params["endBeat"] = end_beat
    response = _mutate("track.freeze", params)
    return _result(response, "Started track freeze.", track_id=track_id)


@_tool()
def unfreeze_track(track_id: TrackId) -> dict[str, Any]:
    """Restore the original clips, device chain and device automation of a frozen track."""
    return _result(_mutate("track.unfreeze", {"trackId": track_id}), "Unfroze track.", track_id=track_id)


@_tool()
def bounce_track_to_audio(
    track_id: TrackId,
    start_beat: Beat | None = None,
    end_beat: Beat | None = None,
    tail_seconds: TailSeconds = 0,
    mute_source: Annotated[bool, Field(strict=True)] | None = None,
    scene_id: Annotated[SceneId | None, Field(description="Optional starting scene row to bounce with deterministic follow actions.")] = None,
) -> dict[str, Any]:
    """Create an editable audio track after inserts, before the fader. Supply both beat bounds for an arrangement range, or scene_id for scene playback."""
    params: dict[str, Any] = {"trackId": track_id, "tailSeconds": tail_seconds}
    if scene_id is not None:
        params["sceneId"] = scene_id
        if start_beat is not None and end_beat is not None and start_beat >= end_beat:
            raise ValueError("end_beat must be greater than start_beat")
        if end_beat is not None and start_beat is None and end_beat <= 0:
            raise ValueError("end_beat must be greater than 0")
        if start_beat is not None:
            params["startBeat"] = start_beat
        if end_beat is not None:
            params["endBeat"] = end_beat
    elif start_beat is not None or end_beat is not None:
        if start_beat is None or end_beat is None or start_beat >= end_beat:
            raise ValueError("Provide both beats with end_beat greater than start_beat")
        params.update(startBeat=start_beat, endBeat=end_beat)
    if mute_source is not None:
        params["muteSource"] = mute_source
    return _result(_mutate("track.bounce", params), "Started bounce to audio.", source_track_id=track_id)


@_tool(annotations=READ_ONLY)
def get_track_render(job_id: Id) -> dict[str, Any]:
    """Check a freeze, bounce, or slice-to-pads job and return the finished track, clip, and managed audio path."""
    job = _read("jobs.get", {"jobId": job_id})
    if job["kind"] != "track_render":
        raise ValueError("Use a job ID from freeze_track, bounce_track_to_audio or apply_transient_edit in pads mode")
    result = job["result"]
    names = {"trackId": "track_id", "trackName": "track_name", "sourceTrackId": "source_track_id",
             "clipId": "clip_id", "sampleRate": "sample_rate", "startSeconds": "start_seconds",
             "tailSeconds": "tail_seconds", "sourceMuted": "source_muted", "padCount": "pad_count", "sourceClipId": "source_clip_id"}
    return {"job_id": job_id, "running": job["running"], "result": {names.get(k, k): v for k, v in result.items()}}


@_tool()
def cancel_track_render(job_id: Id) -> dict[str, Any]:
    """Cancel a running freeze, bounce, or slice-to-pads job before it changes the project."""
    job = get_track_render(job_id)
    if not job["running"]:
        raise ValueError("This track render has already finished")
    return _result(_mutate("jobs.cancel", {"jobId": job_id}), "Cancelled track render.", job_id=job_id)


@_tool()
def set_track_output(track_ids: Annotated[list[TrackId], Field(min_length=1, max_length=128, description="Source tracks. All are rerouted in one edit.")],
                     output_id: Annotated[Id, Field(description="Group track ID from get_project, or 'master'.")]) -> dict[str, Any]:
    """Set the main output of one or more tracks. Return tracks feed master. Feedback loops are rejected."""
    unique = list(dict.fromkeys(track_ids))
    return _result(_mutate("routing.output_set", {"trackIds": unique, "outputId": output_id}),
                   f"Routed {len(unique)} track(s).", output_id=output_id, track_ids=unique)


@_tool()
def set_plugin_sidechain(instance_id: Id, source_track_id: TrackId | None) -> dict[str, Any]:
    """Connect a post-fader detector signal to an insert effect with sidechain_channels in get_project. Pass null to disconnect. Third-party effects may also need their own external detector mode enabled."""
    payload = {"instanceId": instance_id, "sourceTrackId": source_track_id}
    response = _mutate("routing.sidechain_set", payload)
    return _result(response, "Updated effect sidechain.", source_track_id=response["result"]["sourceTrackId"])



@_tool(annotations=READ_ONLY)
def get_latency_report() -> dict[str, Any]:
    """Whole signal-chain latency and delay compensation: each track's plugins (latency, bypassed, sidechain waits),
    where signals meet (bus/folder outputs, aux sends, sidechain keys) and how much the engine delays each arrival,
    the master chain, the total (compared with the running engine's own figure) and the audio device's latency.
    Use it to find which plugin makes the project laggy for live input or which track is holding the others back."""
    report = _read("routing.latency", {})
    rate = float(report.get("sampleRate") or 48000)
    tracks = report.get("tracks", [])
    worst = sorted((p for t in tracks for p in t.get("plugins", []) if p.get("latencySamples", 0) > 0),
                   key=lambda p: -p["latencySamples"])[:5]
    report["largest_plugins"] = [{"instance_id": p["instanceId"], "name": p["name"], "latency_ms": round(p["latencySamples"] * 1000 / rate, 2)}
                                 for p in worst]
    return report


MonitorMode = Literal["stereo", "mono", "side", "left", "right", "swap"]
SnapshotScope = Literal["levels", "pans", "mutes", "polarity", "delay", "sends", "plugins"]
_MONITOR_WRITE = ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False)


def _monitor(state: dict[str, Any]) -> dict[str, Any]:
    reference = state.get("reference")
    return {"mode": state["mode"], "level_db": state["levelDb"], "dim": state["dim"], "dim_db": state["dimDb"], "cut": state["cut"],
            "reference_on": state["referenceOn"], "reference_match": state["referenceMatch"],
            "reference_offset_seconds": state["referenceOffsetSeconds"],
            "reference": None if not reference else {"name": reference["name"], "path": reference["path"],
                                                     "duration_seconds": reference["durationSeconds"], "lufs": reference["lufs"]},
            "mix_lufs": state.get("mixLufs"), "reference_gain_db": state.get("referenceGainDb", 0),
            "listen_mode": state.get("listenMode", "afl"), "listening_track_ids": state.get("listening", [])}


@_tool(annotations=READ_ONLY)
def get_monitor() -> dict[str, Any]:
    """Read the monitor (control-room) section on the main output: listening mode, monitor level, dim, cut, and the
    loaded reference track with its loudness, the mix loudness measured while playing and the matching gain."""
    return _monitor(_read("monitor.get", {}))


@_tool(annotations=_MONITOR_WRITE)
def set_monitor(mode: Annotated[MonitorMode | None, Field(description=(
                    "stereo; mono (L+R)/2 to check mono compatibility; side (L-R)/2 to hear only the stereo difference "
                    "(phase problems, width); left or right alone on both speakers; swap left and right."))] = None,
                level_db: Annotated[float | None, Field(strict=True, ge=-60, le=12, allow_inf_nan=False, description="Monitor level, -60..+12 dB.")] = None,
                dim: Annotated[bool | None, Field(strict=True, description="Turn the dim on or off.")] = None,
                dim_db: Annotated[float | None, Field(strict=True, ge=-40, le=0, allow_inf_nan=False, description="Dim amount, -40..0 dB (default -20).")] = None,
                cut: Annotated[bool | None, Field(strict=True, description="Silence the main output.")] = None,
                reference_on: Annotated[bool | None, Field(strict=True, description="Listen to the reference track instead of the mix.")] = None,
                reference_match: Annotated[bool | None, Field(strict=True, description="Match the reference's loudness to the mix.")] = None,
                reference_offset_seconds: Annotated[float | None, Field(strict=True, ge=-600, le=600, allow_inf_nan=False, description=(
                    "Where the reference starts on the timeline, in seconds (positive starts it later)."))] = None) -> dict[str, Any]:
    """Change how the main output is monitored. This only affects listening: renders, exports, the master meters and
    the project are untouched, and nothing goes into the undo history."""
    params = {key: value for key, value in (("mode", mode), ("levelDb", level_db), ("dim", dim), ("dimDb", dim_db), ("cut", cut),
                                             ("referenceOn", reference_on), ("referenceMatch", reference_match),
                                             ("referenceOffsetSeconds", reference_offset_seconds)) if value is not None}
    if not params:
        raise ValueError("Give at least one monitor setting to change")
    return _monitor(_read("monitor.set", params))


@_tool(annotations=_MONITOR_WRITE)
def set_monitor_reference(path: Annotated[str | None, Field(min_length=1, description=(
        "Absolute path of a reference song (WAV, AIFF, FLAC, MP3, OGG; up to 20 minutes). Omit to unload the reference."))] = None) -> dict[str, Any]:
    """Load a reference song into the monitor section (played in time with the transport, loudness-matched to the mix
    by default) or unload it. Switch between mix and reference with set_monitor(reference_on=...)."""
    if path is not None and not Path(path).is_absolute():
        raise ValueError("path must be absolute")
    return _monitor(_read("monitor.reference_load", {"path": path}) if path is not None else _read("monitor.reference_clear", {}))


@_tool(annotations=_MONITOR_WRITE)
def listen_to_channel(track_id: Annotated[TrackId | None, Field(description="Channel to listen to; omit with clear=true to stop listening.")] = None,
                      enabled: Annotated[bool, Field(strict=True, description="Start (true) or stop (false) listening to this channel.")] = True,
                      exclusive: Annotated[bool, Field(strict=True, description="Listen to this channel alone (true) or add it to the channels already listened to.")] = True,
                      mode: Annotated[Literal["afl", "pfl"] | None, Field(description=(
                          "afl: after the fader and pan (what the channel sends to the mix); pfl: before the fader (the source as it is). "
                          "The mode applies to every listened channel."))] = None,
                      clear: Annotated[bool, Field(strict=True, description="Stop listening to every channel first.")] = False) -> dict[str, Any]:
    """Listen to one or more channels alone on the monitor (AFL / PFL), like a console's listen buttons. Unlike solo
    this changes nothing in the mix: renders, exports and the project stay as they are, and nothing goes into the undo
    history. While any channel is listened to, the monitor plays only those channels."""
    if mode is not None:
        _read("monitor.set", {"listenMode": mode})
    params: dict[str, Any] = {}
    if clear:
        params["clear"] = True
    if track_id is not None:
        params.update({"trackId": track_id, "enabled": enabled, "exclusive": exclusive})
    if not params:
        return _monitor(_read("monitor.get", {}))
    return _monitor(_read("monitor.listen", params))


@_tool()
def set_track_delay(track_id: TrackId, ms: Annotated[float, Field(strict=True, ge=-250, le=250, allow_inf_nan=False, description=(
        "Time offset in milliseconds: positive plays the track later, negative earlier (0 removes it)."))]) -> dict[str, Any]:
    """Shift one track in time by a few milliseconds (track delay), e.g. to tighten a late bass against the kick or to
    line up a re-amped guitar. It is part of the mix (renders and exports follow it) and is undoable; negative values use
    the delay compensation, so they add that much latency to live playback."""
    response = _mutate("track.delay", {"trackId": track_id, "ms": ms})
    return _result(response, f"Track delay on {track_id} is now {response['result']['delayMs']:+.2f} ms.", delay_ms=response["result"]["delayMs"])


@_tool()
def set_solo_safe(track_id: TrackId, enabled: Annotated[bool, Field(strict=True)]) -> dict[str, Any]:
    """Solo safe: a solo-safe track stays audible when other tracks are soloed (useful for an FX bus, a reference or a
    click). Return tracks are always solo safe. Undoable."""
    response = _mutate("track.solo_safe", {"trackId": track_id, "enabled": enabled})
    return _result(response, f"Solo safe {'on' if enabled else 'off'} for {track_id}.", solo_safe=response["result"]["soloSafe"])


@_tool()
def match_eq(instance_id: Annotated[Id, Field(description="An afm_spectral_eq (built-in spectral equaliser) on the track to match.")],
             action: Annotated[Literal["status", "learn", "stop", "apply"], Field(description=(
                 "learn: start collecting this track's long-term spectrum (then play the song); stop: stop collecting; "
                 "apply: fit the equaliser's eight bands to the reference; status: what has been learned."))],
             amount: Annotated[float, Field(strict=True, ge=0, le=100, allow_inf_nan=False, description="How much of the tonal difference to apply, in percent.")] = 75,
             reference_path: Annotated[str | None, Field(min_length=1, description=(
                 "Absolute path of a reference song; omit to use the reference loaded in the monitor section."))] = None) -> dict[str, Any]:
    """Match EQ: make a track's (or the master's) tonal balance follow a reference song. Learn first while the music
    plays (at least 3 seconds of audio), then apply. Only the tonal difference is matched: the overall level difference
    is removed and corrections are limited to +-12 dB. The result is a low shelf, six bells and a high shelf in the same
    equaliser, applied in one undo step and editable afterwards. Set the equaliser's 'phase' parameter to 1 for
    linear phase (no phase shift, about 50 ms of compensated latency)."""
    if action == "status":
        return _read("eq.match_status", {"instanceId": instance_id})
    if action in ("learn", "stop"):
        return _read("eq.match_learn", {"instanceId": instance_id, "enabled": action == "learn"})
    params: dict[str, Any] = {"instanceId": instance_id, "amount": amount}
    if reference_path is not None:
        if not Path(reference_path).is_absolute():
            raise ValueError("reference_path must be absolute")
        params["referencePath"] = reference_path
    response = _mutate("eq.match_apply", params)
    result = response["result"]
    used = len([b for b in result["bands"] if abs(b["gainDb"]) >= 0.1])
    return _result(response, f"Matched the equaliser to {result.get('reference')} ({used} bands).",
                   bands=result["bands"], level_offset_db=result.get("levelOffsetDb"), curve=result.get("curve"))


@_tool(annotations=READ_ONLY)
def list_mixer_snapshots() -> dict[str, Any]:
    """List the project's mixer snapshots (saved whole-mix states) and which one was saved or recalled last."""
    result = _read("mixer.snapshots", {})
    return {"active_id": result.get("activeId"), "snapshots": [
        {"snapshot_id": s["id"], "name": s["name"], "created_at_ms": s["createdAt"], "tracks": s["tracks"], "plugins": s["plugins"]}
        for s in result["snapshots"]]}


@_tool()
def save_mixer_snapshot(name: Annotated[str | None, Field(min_length=1, max_length=80, description="Snapshot name, e.g. 'vocal up'.")] = None,
                        snapshot_id: Annotated[Id | None, Field(description="Overwrite this snapshot with the current mix instead of adding one.")] = None) -> dict[str, Any]:
    """Save the current mix as a named snapshot in the project: every channel's fader, pan, mute/solo, polarity, send
    levels and plugin on/off and parameters, master included. Up to 32 per project; undoable."""
    params: dict[str, Any] = {}
    if name is not None:
        params["name"] = name
    if snapshot_id is not None:
        params["snapshotId"] = snapshot_id
    response = _mutate("mixer.snapshot_save", params)
    return _result(response, f"Saved mixer snapshot {response['result']['name']}.", snapshot_id=response["result"]["snapshotId"])


def _snapshot_scope(include: list[SnapshotScope] | None, track_ids: list[str] | None) -> dict[str, Any]:
    params: dict[str, Any] = {}
    if include is not None:
        params["include"] = list(dict.fromkeys(include))
    if track_ids is not None:
        params["trackIds"] = list(dict.fromkeys(track_ids))
    return params


@_tool()
def recall_mixer_snapshot(snapshot_id: Id,
                          include: Annotated[list[SnapshotScope] | None, Field(min_length=1, description=(
                              "Only recall these parts (default all): levels, pans, mutes (mute and solo), polarity, sends, plugins."))] = None,
                          track_ids: Annotated[list[TrackId] | None, Field(min_length=1, max_length=512, description=(
                              "Only recall these channels ('master' for the master); default every channel."))] = None) -> dict[str, Any]:
    """Recall a mixer snapshot as one undo step. Values under automation, deleted tracks and removed plugins are
    skipped and listed in `skipped`."""
    response = _mutate("mixer.snapshot_recall", {"snapshotId": snapshot_id, **_snapshot_scope(include, track_ids)})
    result = response["result"]
    return _result(response, f"Recalled {result['name']}: {result['applied']} change(s).", snapshot_id=snapshot_id,
                   applied=result["applied"], skipped=result["skipped"])


@_tool(annotations=READ_ONLY)
def compare_mixer_snapshot(snapshot_id: Id,
                           include: Annotated[list[SnapshotScope] | None, Field(min_length=1)] = None,
                           track_ids: Annotated[list[TrackId] | None, Field(min_length=1, max_length=512)] = None) -> dict[str, Any]:
    """What recalling a snapshot would change: per channel the field, its current and stored value (plugin parameter
    changes are counted per plugin), plus what would be skipped. `matches` is true when the mix equals the snapshot."""
    result = _read("mixer.snapshot_diff", {"snapshotId": snapshot_id, **_snapshot_scope(include, track_ids)})
    return {"snapshot_id": snapshot_id, "matches": result["matches"], "changes": result["changes"], "skipped": result["skipped"]}


@_tool()
def edit_mixer_snapshot(snapshot_id: Id,
                        name: Annotated[str | None, Field(min_length=1, max_length=80, description="New name.")] = None,
                        delete: Annotated[bool, Field(strict=True, description="Delete the snapshot.")] = False) -> dict[str, Any]:
    """Rename or delete a mixer snapshot (undoable). The mix itself does not change."""
    if delete == (name is not None):
        raise ValueError("Give either a new name or delete=true")
    if delete:
        return _result(_mutate("mixer.snapshot_delete", {"snapshotId": snapshot_id}), "Deleted the mixer snapshot.")
    response = _mutate("mixer.snapshot_rename", {"snapshotId": snapshot_id, "name": name})
    return _result(response, f"Renamed the snapshot to {name}.", snapshot_id=snapshot_id)


@_tool()
def set_plugin_sidechain_sources(instance_id: Id,
                                 sources: Annotated[list[SidechainSourceInput], Field(max_length=8, description=(
                                     "0..8 detector sources. Each has its own gain and a pre- or post-fader tap; "
                                     "an empty list disconnects."))]) -> dict[str, Any]:
    """Key an effect's sidechain from several tracks at once (e.g. kick and snare ducking a pad), each with a
    detector gain in dB and a pre- or post-fader tap. Use set_plugin_sidechain for a single post-fader source."""
    payload = {"instanceId": instance_id, "sources": [
        {"trackId": source.track_id, "gainDb": source.gain_db, "preFader": source.pre_fader} for source in sources]}
    response = _mutate("routing.sidechain_set", payload)
    result = response.get("result") or {}
    return _result(response, f"Keyed the effect from {len(sources)} source(s).", sources=[
        {"track_id": row["trackId"], "gain_db": row["gainDb"], "pre_fader": row["preFader"]} for row in result.get("sources", [])])


@_tool()
def set_instrument_outputs(instance_id: Id, bus_indices: Annotated[list[InstrumentBusIndex], Field(max_length=64)]) -> dict[str, Any]:
    """Set which additional output buses of one instrument have mixer channels. Use get_project to discover bus indices. An empty list deactivates the additional buses and keeps their channel settings."""
    payload = {"instanceId": instance_id, "busIndices": list(dict.fromkeys(bus_indices))}
    response = _mutate("routing.instrument_outputs_set", payload)
    return _result(response, "Updated instrument outputs.", output_buses=[_output_bus(bus) for bus in response["result"]["outputBuses"]])


@_tool()
def set_send(track_id: TrackId, return_id: TrackId,
             gain_db: Annotated[float | None, Field(strict=True, ge=-100, le=6, allow_inf_nan=False, description="Send amount, -100..+6 dB. New sends default to -18 dB.")] = None,
             pre_fader: Annotated[bool | None, Field(strict=True, description="True taps before track gain and pan; false taps after both. New sends default to post-fader.")] = None,
             enabled: Annotated[bool | None, Field(strict=True)] = None) -> dict[str, Any]:
    """Create or update a send to a return track. Omitted settings preserve existing values. Returns a stable send ID."""
    fields = {key: value for key, value in (("db", gain_db), ("preFader", pre_fader), ("enabled", enabled)) if value is not None}
    return _result(_mutate("routing.send_set", {"trackId": track_id, "returnId": return_id, **fields}),
                   "Set send.", track_id=track_id, return_id=return_id)


@_tool()
def remove_send(track_id: TrackId, return_id: TrackId) -> dict[str, Any]:
    """Remove a send and its automation in one edit. Undo restores both."""
    return _result(_mutate("routing.send_remove", {"trackId": track_id, "returnId": return_id}),
                   "Removed send.", track_id=track_id, return_id=return_id)


@_tool(annotations=READ_ONLY)
def get_track_automation_mode(track_id: TrackId) -> dict[str, Any]:
    """Read the saved Off/Read/Touch/Latch/Write mode and the project's return glide in milliseconds."""
    return _read("track.automation_mode", {"trackId": track_id})[0]


@_tool()
def create_folder(name: Name, track_ids: Annotated[list[TrackId], Field(max_length=512)], folder_type: Literal['organizational','summing']='organizational', parent_id: TrackId | None=None) -> dict[str, Any]:
    """Create an organizational or summing folder around tracks; optional parent supports nesting. Organizational folders preserve routing."""
    params={'name':name,'trackIds':track_ids,'type':folder_type}
    if parent_id is not None: params['parentId']=parent_id
    return _result(_mutate('folder.create',params),'Created folder.')


@_tool()
def add_tracks_to_folder(folder_id: TrackId, track_ids: Annotated[list[TrackId],Field(min_length=1,max_length=512)]) -> dict[str, Any]:
    """Move tracks and their subtrees into a folder. Cycles are rejected."""
    return _result(_mutate('folder.add_tracks',{'folderId':folder_id,'trackIds':track_ids}),'Moved tracks into folder.')


@_tool()
def remove_tracks_from_folder(folder_id: TrackId, track_ids: Annotated[list[TrackId],Field(min_length=1,max_length=512)]) -> dict[str, Any]:
    """Move direct members up one folder level and restore original summing routes."""
    return _result(_mutate('folder.remove_tracks',{'folderId':folder_id,'trackIds':track_ids}),'Moved tracks out of folder.')


@_tool()
def set_folder_collapsed(folder_id: TrackId, collapsed: bool) -> dict[str, Any]:
    """Collapse/expand the folder in the arranger and mixer; audio routing is unchanged."""
    return _result(_mutate('folder.set_collapsed',{'folderId':folder_id,'collapsed':collapsed}),'Updated folder visibility.')


@_tool()
def set_folder_type(folder_id: TrackId, folder_type: Literal['organizational','summing']) -> dict[str, Any]:
    """Convert folder type. Remove its plugins before returning to organizational mode."""
    return _result(_mutate('folder.set_type',{'folderId':folder_id,'type':folder_type}),'Converted folder type.')


@_tool()
def delete_folder(folder_id: TrackId, mode: Literal['keep_tracks','delete_tracks']) -> dict[str, Any]:
    """Explicitly choose whether to preserve member tracks or delete the complete subtree; undoable."""
    return _result(_mutate('folder.delete',{'folderId':folder_id,'mode':mode}),'Deleted folder.')


@_tool()
def create_vca(name: Name, track_ids: Annotated[list[TrackId] | None, Field(max_length=512)] = None) -> dict[str, Any]:
    """Create a control-only VCA with optional track, folder or nested VCA members. Returns vca_id."""
    return _result(_mutate('vca.create', {'name': name, 'trackIds': track_ids or []}), 'Created VCA.')


@_tool()
def assign_vca(vca_id: TrackId, track_ids: Annotated[list[TrackId], Field(min_length=1, max_length=512)]) -> dict[str, Any]:
    """Assign members. Multiple VCA offsets add in dB and shared ancestors count once. Cycles are rejected."""
    return _result(_mutate('vca.assign', {'vcaId': vca_id, 'trackIds': track_ids}), 'Assigned VCA members.')


@_tool()
def unassign_vca(vca_id: TrackId, track_ids: Annotated[list[TrackId], Field(min_length=1, max_length=512)]) -> dict[str, Any]:
    """Remove direct VCA memberships without moving member faders."""
    return _result(_mutate('vca.unassign', {'vcaId': vca_id, 'trackIds': track_ids}), 'Removed VCA members.')


@_tool()
def set_vca_gain(vca_id: TrackId, db: Annotated[float, Field(ge=-100, le=12)]) -> dict[str, Any]:
    """Set a VCA offset from silence (-100) to +12 dB. Total member VCA gain caps at +24 dB after summing. Uses normal volume automation/modes."""
    return _result(_mutate('vca.gain', {'vcaId': vca_id, 'db': db}), 'Changed VCA gain.')


@_tool()
def delete_vca(vca_id: TrackId) -> dict[str, Any]:
    """Delete the controller and its memberships in one undo step, preserving member tracks."""
    return _result(_mutate('vca.delete', {'vcaId': vca_id}), 'Deleted VCA.')


@_tool()
def combine_vca(vca_id: TrackId) -> dict[str, Any]:
    """While stopped, copy lost VCA contributions into member gain envelopes and remove the controller. One undo step."""
    return _result(_mutate('vca.combine', {'vcaId': vca_id}), 'Combined VCA into members.')


@_tool(annotations=ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False))
def set_track_automation_mode(
    mode: Literal["off", "read", "touch", "latch", "write"],
    track_ids: Annotated[list[TrackId] | None, Field(min_length=1, max_length=512)] = None,
    all_tracks: bool = False,
    glide_ms: Annotated[float | None, Field(ge=1, le=2000)] = None,
) -> dict[str, Any]:
    """Set track modes atomically while stopped. Use all_tracks for global Read/Off. A written playback pass is one undo action; Touch returns to the original curve over glide_ms (default 50)."""
    if all_tracks == (track_ids is not None):
        raise ValueError("Supply track_ids or all_tracks=True")
    params: dict[str, Any] = {"mode": mode, "all": all_tracks}
    if track_ids is not None:
        params["trackIds"] = track_ids
    if glide_ms is not None:
        params["glideMs"] = glide_ms
    return _result(_mutate("track.automation_mode", params), "Updated track automation modes.")


@_tool(annotations=READ_ONLY)
def get_automation_params(track_id: TrackId) -> dict[str, Any]:
    """Discover up to 400 targets: volume, pan, sends, macros and user plugins, with mode, writing, writable and restriction. Values are normalized 0..1; volume and sends use Tracktion's native fader (0.740818 = 0 dB), pan 0.5 is center."""
    parameters = _read("automation.params", {"trackId": track_id})
    return {"track_id": track_id, "parameters": parameters, "count": len(parameters)}


@_tool()
def write_automation(track_id: TrackId, param: Id, points: AutomationPoints) -> dict[str, Any]:
    """Replace one curve in one undo transaction. Discover param in get_automation_params, including send:<sendId>. Empty points removes the curve and holds its current value. Beats are absolute."""
    return _result(_mutate("automation.set", {"trackId": track_id, "param": param,
                                             "points": [point.model_dump() for point in points]}),
                   f"Wrote {len(points)} automation points.", track_id=track_id, param=param, point_count=len(points))


@_tool(annotations=READ_ONLY)
def get_inputs() -> dict[str, Any]:
    """List available native audio and MIDI input device IDs for set_track_input and arm_track."""
    state, revision = _snapshot()
    inputs = state.get("inputs", [])
    return {"revision": revision, "inputs": inputs, "count": len(inputs)}


@_tool()
def set_track_input(track_id: TrackId, input_id: Id | None) -> dict[str, Any]:
    """Assign an input ID from get_inputs; null clears it. Audio tracks require audio inputs; instruments require MIDI inputs."""
    return _result(_mutate("track.input", {"trackId": track_id, "inputId": input_id}),
                   "Updated track input.", track_id=track_id, input_id=input_id)


@_tool()
def arm_track(track_id: TrackId, enabled: Annotated[bool, Field(description="Enable recording and live monitoring on this track; false disarms it.")]) -> dict[str, Any]:
    """Arm/disarm a track. Arming auto-assigns the first suitable input when unset and enables MIDI monitoring through the instrument. Recording requires an available input."""
    return _result(_mutate("track.arm", {"trackId": track_id, "enabled": enabled}),
                   "Armed track." if enabled else "Disarmed track.", track_id=track_id, armed=enabled)


@_tool()
def record() -> dict[str, Any]:
    """Toggle recording on armed tracks. Audio looping keeps passes. MIDI cycle mode chooses separate passes or live overdub. Punch captures audio and MIDI inside the marked range and stops after post-roll. One undo restores the previous arrangement."""
    return _result(_mutate("transport.record", {}), "Toggled recording.")


@_tool(annotations=READ_ONLY)
def read_plugin_isolation(instance_id: Id) -> dict[str, Any]:
    """Read an external plugin's process mode, running/fault status, child generation and local crash history."""
    return {"instance_id": instance_id, **_read("plugin.isolation.status", {"instanceId": instance_id})}


@_tool()
def set_plugin_isolation(instance_id: Id, mode: Literal["in_process", "per_instance"]) -> dict[str, Any]:
    """Switch one VST2/VST3 plugin's process mode, preserving state and automation. Undoable; stop recording first."""
    return _result(_mutate("plugin.isolation.set", {"instanceId": instance_id, "mode": mode}),
                   "Updated plugin isolation mode.", instance_id=instance_id)


@_tool()
def reload_plugin(instance_id: Id) -> dict[str, Any]:
    """Reload an isolated plugin from its coherent recovery cache. Other tracks may keep recording; no undo entry."""
    return _result(_mutate("plugin.isolation.reload", {"instanceId": instance_id}),
                   "Reloaded isolated plugin.", instance_id=instance_id)


@_tool(annotations=READ_ONLY)
def get_plugin_state(instance_id: Id) -> dict[str, Any]:
    """Read non-automatable numeric/boolean properties of 4OSC, EQ, compressor, reverb, delay or chorus built-ins, with the native XML type. Names are exact ValueTree keys; FourOsc delayValue is stored as 'delay'. For external VST2/VST3 use get_plugin_parameters/set_plugin_parameters."""
    return {"instance_id": instance_id, **_read("plugin.state", {"instanceId": instance_id})}


@_tool()
def set_plugin_state(instance_id: Id, properties: PluginStateProperties) -> dict[str, Any]:
    """Set existing non-automatable built-in properties from get_plugin_state in one undo transaction. Preserve discovered types (e.g. waveShape1 integer, reverbOn boolean). Unknown/internal/automatable names are rejected. External VST2/VST3 plugins require set_plugin_parameters."""
    return _result(_mutate("plugin.state_set", {"instanceId": instance_id, "properties": properties}),
                   f"Updated {len(properties)} built-in properties.", instance_id=instance_id)


@_tool()
def update_track(track_id: TrackId, name: Name | None = None, color: Color | None = None,
                 index: Annotated[int | None, Field(ge=0, strict=True, description="Zero-based destination track index, 0 or greater.")] = None) -> dict[str, Any]:
    """Rename, recolor or reorder a track. Supply at least one field. Multiple fields use separate native undo transactions."""
    steps = []
    for method, key, value in (("track.rename", "name", name), ("track.color", "color", color), ("track.move", "index", index)):
        if value is not None:
            steps.append((method, {"trackId": track_id, key: value}))
    if not steps:
        raise ValueError("Supply at least one of name, color or index")
    return _result(_steps(steps), f"Updated {len(steps)} track field(s).", track_id=track_id)


@_tool()
def set_mix(track_id: MixTrackId, gain_db: Gain | None = None, pan: Pan | None = None,
            mute: Annotated[bool | None, Field(description="Mute/unmute a track; unavailable on master.")] = None,
            solo: Annotated[bool | None, Field(description="Solo/unsolo a track; unavailable on master.")] = None) -> dict[str, Any]:
    """Set track mix, or master gain/pan. Supply at least one field. Multiple fields use separate native undo transactions."""
    if track_id == "master" and (mute is not None or solo is not None):
        raise ValueError("Master supports gain_db and pan; mute/solo require a track ID")
    steps = []
    for method, key, value in (("track.gain", "db", gain_db), ("track.pan", "pan", pan),
                                ("track.mute", "enabled", mute), ("track.solo", "enabled", solo)):
        if value is not None:
            steps.append((method, {"trackId": track_id, key: value}))
    if not steps:
        raise ValueError("Supply at least one of gain_db, pan, mute or solo")
    return _result(_steps(steps), f"Updated {len(steps)} mix field(s).", track_id=track_id)


@_tool()
def import_midi(path: HostPath, start_beat: Beat = 0, adopt_tempo: bool = False,
                adopt_time_signatures: bool = False) -> dict[str, Any]:
    """Import a PPQ type-0/1 MIDI file (max 1 MiB) as instrument tracks, one undo action. Optional maps replace the timeline from start_beat onward."""
    return _mutate("midi.import", {"path": path, "startBeat": start_beat, "adoptTempo": adopt_tempo,
                                   "adoptTimeSignatures": adopt_time_signatures})["result"]


@_tool()
def export_midi(scope: Literal["project", "track", "clips"] = "project", path: HostPath | None = None,
                track_id: TrackId | None = None,
                clip_ids: Annotated[list[Id] | None, Field(min_length=1, max_length=128)] = None) -> dict[str, Any]:
    """Write a standard MIDI file with full tempo/meter maps and absolute arrangement positions. Exports one track, selected MIDI clips, or the project; never overwrites an existing file."""
    if scope == "track" and track_id is None or scope == "clips" and not clip_ids:
        raise ValueError("Supply track_id for track scope or clip_ids for clips scope")
    params = {"scope": scope}
    if path is not None:
        params["path"] = path
    if track_id is not None:
        params["trackId"] = track_id
    if clip_ids is not None:
        params["clipIds"] = clip_ids
    return _mutate("midi.export", params)["result"]


@_tool()
def create_midi_clip(track_id: TrackId, start_beat: Beat, length_beats: ClipLength,
                     notes: Notes, name: Name | None = None, midi_channel: MidiChannel | None = None,
                     seed: FollowSeed | None = None) -> dict[str, Any]:
    """Create a MIDI clip. Clip position/duration and clip-relative notes use quarter-note beats. Return the new clip ID."""
    native_notes = [note.native() for note in notes]
    _validate_notes(native_notes, length_beats)
    payload: dict[str, Any] = {"trackId": track_id, "startBeat": start_beat, "lengthBeats": length_beats,
                               "notes": native_notes, "name": name or "MIDI"}
    if midi_channel is not None:
        payload["midiChannel"] = midi_channel
    if seed is not None:
        payload["seed"] = seed
    return _result(_mutate("midi.add", payload), f"Created MIDI clip with {len(notes)} notes.")


@_tool()
def set_midi_channel(clip_id: Id, midi_channel: MidiChannel) -> dict[str, Any]:
    """Set which MIDI channel an existing clip plays on. This routes notes to a part of a multitimbral instrument."""
    payload = {"clipId": clip_id, "midiChannel": midi_channel}
    return _result(_mutate("midi.channel_set", payload), "Updated MIDI clip channel.", clip_id=clip_id, midi_channel=midi_channel)


@_tool()
def write_notes(clip_id: Id, notes: Notes,
                mode: Annotated[Literal["replace", "add"], Field(description="replace overwrites all notes (empty clears); add appends to current notes.")] = "replace",
                seed: FollowSeed | None = None) -> dict[str, Any]:
    """Write notes in one native transaction, rebasing additions on conflict. Note starts are relative quarter-note beats."""
    new_notes = [note.native() for note in notes]
    count = 0

    def prepare(state: dict[str, Any]) -> dict[str, Any]:
        nonlocal count
        clip = _clip(state, clip_id, midi=True)
        merged = list(clip.get("notes", [])) + new_notes if mode == "add" else new_notes
        _validate_notes(merged, clip["lengthBeats"])
        count = len(merged)
        payload: dict[str, Any] = {"clipId": clip_id, "notes": merged}
        if seed is not None:
            payload["seed"] = seed
        return payload

    response = _mutate("midi.set_notes", prepare)
    return _result(response, f"Clip now contains {count} notes.", clip_id=clip_id, note_count=count)


@_tool()
def move_clip(clip_id: Id, start_beat: Beat, track_id: TrackId | None = None) -> dict[str, Any]:
    """Move a clip to an absolute quarter-note beat, optionally onto another track; preserve its length."""
    params = {"clipId": clip_id, "startBeat": start_beat}
    if track_id is not None:
        params["trackId"] = track_id
    return _result(_mutate("clip.move", params), f"Moved clip to beat {start_beat:g}.", clip_id=clip_id)


@_tool()
def resize_clip(clip_id: Id, start_beat: Beat, length_beats: ClipLength) -> dict[str, Any]:
    """Trim a clip's edges using absolute start and duration in quarter-note beats. Audio content stays aligned."""
    return _result(_mutate("clip.resize", {"clipId": clip_id, "startBeat": start_beat, "lengthBeats": length_beats}),
                   f"Resized clip to {length_beats:g} beats.", clip_id=clip_id)


@_tool()
def duplicate_clip(clip_id: Id, start_beat: Beat | None = None, track_id: TrackId | None = None) -> dict[str, Any]:
    """Duplicate a clip; default position is its end on the same track. Positions are absolute quarter-note beats."""
    params = {"clipId": clip_id}
    if start_beat is not None:
        params["startBeat"] = start_beat
    if track_id is not None:
        params["trackId"] = track_id
    return _result(_mutate("clip.duplicate", params), "Duplicated clip.")


@_tool()
def split_clip(clip_id: Id, beat: Beat) -> dict[str, Any]:
    """Split a clip at an absolute quarter-note beat strictly inside its range; return left/right clip IDs."""
    return _result(_mutate("clip.split", {"clipId": clip_id, "beat": beat}), f"Split clip at beat {beat:g}.")


@_tool()
def delete_clips(clip_ids: Annotated[list[Id], Field(min_length=1, max_length=10000, description="IDs of 1..10000 clips to delete in one native transaction.")]) -> dict[str, Any]:
    """Delete one or more clips in one native undo transaction."""
    unique = list(dict.fromkeys(clip_ids))
    return _result(_mutate("clip.delete", {"clipIds": unique}), f"Deleted {len(unique)} clip(s).", clip_ids=unique)


@_tool()
def quantize(clip_id: Id,
             grid: Annotated[float, Field(gt=0, le=4096, allow_inf_nan=False, description="Grid spacing in quarter-note beats, >0..4096; 0.25 is a sixteenth note.")],
             strength: Annotated[float, Field(ge=0, le=1, allow_inf_nan=False, description="Fraction moved toward the grid, 0 unchanged..1 fully quantized.")] = 1.0,
             grid_type: Literal['straight', 'triplet', 'dotted', 'bar'] | None = None,
             swing: Annotated[float | None, Field(ge=.5, le=.75, allow_inf_nan=False)] = None,
             capture_range: Annotated[float | None, Field(ge=0, le=4096, allow_inf_nan=False, description='Distance from the swung grid in quarter-note beats.')] = None,
             capture_mode: Literal['inside', 'outside'] | None = None,
             ends: Literal['off', 'end', 'length'] | None = None,
             random_ticks: Annotated[float | None, Field(ge=0, le=960, allow_inf_nan=False)] = None,
             seed: Annotated[int | None, Field(strict=True, ge=0, le=4294967295)] = None,
             from_original: bool | None = None, groove_id: GrooveId | None = None,
             note_indices: Annotated[list[Annotated[int, Field(strict=True, ge=0, le=9999)]] | None, Field(min_length=1, max_length=10000)] = None) -> dict[str, Any]:
    """Destructively quantize selected/all MIDI notes in one undo step. Original timing survives repeated edits and save/reopen. Optional parameters retain legacy defaults when omitted. One tick is 1/960 quarter note."""
    params = {"clipId": clip_id, "grid": grid, "strength": strength}
    params.update({key: value for key, value in [('gridType', grid_type), ('swing', swing), ('captureRange', capture_range),
                  ('captureMode', capture_mode), ('ends', ends), ('randomTicks', random_ticks), ('seed', seed),
                  ('fromOriginal', from_original), ('grooveId', groove_id), ('noteIndices', note_indices)] if value is not None})
    return _result(_mutate("midi.quantize", params),
                   f"Quantized clip to {grid:g}-beat grid at strength {strength:g}.", clip_id=clip_id)


# Preserve the established quantize name and provide the native command name.
_tool(name='midi.quantize')(quantize)

NoteIndices = Annotated[list[Annotated[int, Field(strict=True, ge=0, le=9999)]], Field(min_length=1, max_length=10000)]
MidiScaleName = Literal['off', 'major', 'minor', 'dorian', 'phrygian', 'lydian', 'mixolydian', 'locrian',
                        'harmonic', 'melodic', 'pentaMajor', 'pentaMinor', 'blues']
MidiSeed = Annotated[int, Field(strict=True, ge=0, le=4294967295)]
MidiSpread = Annotated[float, Field(ge=0, le=960, allow_inf_nan=False)]


def _note_target(clip_id: str, note_indices: list[int] | None):
    return {'clipId': clip_id, **({'noteIndices': note_indices} if note_indices is not None else {})}


@_tool(name='midi.restore_timing')
def restore_midi_timing(clip_id: Id, note_indices: NoteIndices | None = None) -> dict[str, Any]:
    """Restore each selected/all note's first saved pre-quantization start and length in one undo step."""
    return _result(_mutate('midi.restore_timing', _note_target(clip_id, note_indices)), 'Restored original MIDI timing.')


@_tool(name='midi.groove_extract')
def extract_midi_groove(source: GrooveCapture) -> dict[str, Any]:
    """Save a repeating project groove from MIDI notes or detected audio hits. Apply its ID through midi.quantize groove_id."""
    response = _mutate('midi.groove_extract', source.model_dump(by_alias=True, exclude_none=True))
    return {'revision': response['revision'], 'groove': _groove_template(response['result'])}


@_tool(name='project.key')
def project_key(root: Annotated[int | None, Field(strict=True, ge=0, le=11)] = None, mode: MidiScaleName | None = None,
                clip_id: Id | None = None, inherit: bool | None = None, fold: bool | None = None, snap: bool | None = None,
                reference_mode: Literal['auto', 'selected', 'off'] | None = None,
                reference_track_ids: Annotated[list[TrackId] | None, Field(max_length=512)] = None) -> dict[str, Any]:
    """Read or set persistent project key/editor settings. clip_id targets an independent clip override. inherit=true releases it. References use other tracks by default."""
    params = {k: v for k, v in [('root', root), ('mode', mode), ('clipId', clip_id), ('inherit', inherit), ('fold', fold),
              ('snap', snap), ('referenceMode', reference_mode), ('referenceTrackIds', reference_track_ids)] if v is not None}
    if not any(key != 'clipId' for key in params):
        return {'settings': _read('project.key', params)}
    response = _mutate('project.key', params)
    return {'revision': response['revision'], 'settings': response['result']}


@_tool(name='midi.scale_quantize')
def scale_quantize_midi(clip_id: Id, root: Annotated[int | None, Field(strict=True, ge=0, le=11)] = None,
                       mode: MidiScaleName | None = None, note_indices: NoteIndices | None = None) -> dict[str, Any]:
    """Move selected/all notes to the nearest scale pitch. Equal-distance ties choose the lower pitch. Omitted key uses the clip/project key."""
    params = _note_target(clip_id, note_indices)
    params.update({k: v for k, v in [('root', root), ('mode', mode)] if v is not None})
    return _result(_mutate('midi.scale_quantize', params), 'Quantized MIDI pitches to the scale.')


@_tool(name='midi.humanize')
def humanize_midi(clip_id: Id, time: MidiSpread = 0, velocity: Annotated[float, Field(ge=0, le=126, allow_inf_nan=False)] = 0,
                  length: MidiSpread = 0, time_unit: Literal['ticks', 'ms'] = 'ticks', seed: MidiSeed = 0,
                  note_indices: NoteIndices | None = None) -> dict[str, Any]:
    """Apply independent seeded symmetric timing, velocity and length ranges, bounded by the clip and same-pitch neighbours. Each call is one undo step."""
    return _result(_mutate('midi.humanize', {**_note_target(clip_id, note_indices), 'time': time, 'velocity': velocity,
                    'length': length, 'timeUnit': time_unit, 'seed': seed}), 'Humanized MIDI notes.')


@_tool(name='midi.legato')
def legato_midi(clip_id: Id, length_beats: Annotated[float | None, Field(ge=.001, le=4096, allow_inf_nan=False)] = None,
                note_indices: NoteIndices | None = None) -> dict[str, Any]:
    """Extend notes to the next selected onset or the clip end. Supply length_beats for fixed length, clipped at the clip end."""
    return _result(_mutate('midi.legato', {**_note_target(clip_id, note_indices),
                   **({'lengthBeats': length_beats} if length_beats is not None else {})}), 'Updated MIDI note lengths.')


@_tool(name='midi.velocity')
def velocity_midi(clip_id: Id, mode: Literal['fixed', 'ramp', 'scale'] = 'fixed',
                  value: Annotated[float, Field(ge=1, le=127, allow_inf_nan=False)] = 100,
                  end: Annotated[float | None, Field(ge=1, le=127, allow_inf_nan=False)] = None,
                  factor: Annotated[float, Field(ge=0, le=4, allow_inf_nan=False)] = 1,
                  centre: Annotated[float, Field(ge=1, le=127, allow_inf_nan=False)] = 64,
                  note_indices: NoteIndices | None = None) -> dict[str, Any]:
    """Set fixed velocities, ramp by onset, or scale around centre. factor below/above 1 compresses/expands. Clamp outputs to 1..127."""
    return _result(_mutate('midi.velocity', {**_note_target(clip_id, note_indices), 'mode': mode, 'value': value,
                   'end': value if end is None else end, 'factor': factor, 'centre': centre}), 'Updated MIDI velocities.')


@_tool(name='midi.strum')
def strum_midi(clip_id: Id, ticks: MidiSpread = 12, direction: Literal['up', 'down'] = 'up',
               note_indices: NoteIndices | None = None) -> dict[str, Any]:
    """Offset simultaneous selected notes by ticks per neighbouring pitch, low-to-high or high-to-low, within clip and same-pitch bounds."""
    return _result(_mutate('midi.strum', {**_note_target(clip_id, note_indices), 'ticks': ticks, 'direction': direction}), 'Strummed MIDI notes.')


@_tool(name='midi.note_chance_set')
def set_midi_note_chance(
    clip_id: Id,
    chance: Annotated[NoteChance | None, Field(description='Playback probability 0..1 for selected or all notes (1.0 restores deterministic every-cycle playback).')] = None,
    velocity_range: Annotated[NoteVelocityRange | None, Field(description='Signed uniform velocity deviation -127..127 around each note velocity (0 disables variation).')] = None,
    note_indices: Annotated[NoteIndices | None, Field(description='Optional zero-based note indices in get_clip_notes order; omit to target every note in the clip.')] = None,
    seed: Annotated[FollowSeed | None, Field(description='Optional explicit uint32 PRNG seed for this clip.')] = None,
    reroll: Annotated[PlayerStrictBool | None, Field(description='True generates a fresh non-zero uint32 clip seed.')] = None,
) -> dict[str, Any]:
    """Set per-note playback probability (0..1), uniform velocity deviation (-127..127), or clip PRNG seed/reroll on an ordinary MIDI clip in one undo step."""
    if seed is not None and reroll is True:
        raise ValueError('Specify an explicit seed or reroll=True, not both')
    if note_indices is not None and len(set(note_indices)) != len(note_indices):
        raise ValueError('note_indices must not contain duplicates')
    if chance is None and velocity_range is None and seed is None and not reroll:
        raise ValueError('Supply chance, velocity_range, seed or reroll=True')
    if note_indices is not None and chance is None and velocity_range is None:
        raise ValueError('Supply chance or velocity_range when targeting note_indices')
    params: dict[str, Any] = {'clipId': clip_id}
    if chance is not None:
        params['chance'] = float(chance)
    if velocity_range is not None:
        params['velocityRange'] = velocity_range
    if note_indices is not None:
        params['noteIndices'] = note_indices
    if seed is not None:
        params['seed'] = seed
    if reroll is not None:
        params['reroll'] = reroll
    response = _mutate('midi.note_chance_set', params)
    native = response.get('result') if isinstance(response.get('result'), dict) else {}
    details = {target: native[src] for src, target in (('seed', 'seed'), ('changedNotes', 'changed_notes'), ('noteCount', 'note_count')) if src in native}
    return _result(response, 'Updated MIDI note probability settings.', clip_id=clip_id, **details)


@_tool(name='clip.merge')
def merge_midi_clips(clip_ids: Annotated[list[Id], Field(min_length=2, max_length=128)], name: Name | None = None) -> dict[str, Any]:
    """Consolidate MIDI clips on one track, expanding loops and preserving gaps, muted notes, CC and pitch bend, in one undo step."""
    return _result(_mutate('clip.merge', {'clipIds': clip_ids, **({'name': name} if name else {})}), 'Merged MIDI clips.')


@_tool(name='clip.split')
def split_midi_clip(clip_id: Id, beat: Beat | None = None, start_beat: Beat | None = None, end_beat: Beat | None = None) -> dict[str, Any]:
    """Split at beat, at both range boundaries, or at the playhead when positions are omitted. One undo step."""
    if (start_beat is None) != (end_beat is None) or (beat is not None and start_beat is not None):
        raise ValueError('Supply beat or a complete start_beat/end_beat range')
    return _result(_mutate('clip.split', {'clipId': clip_id, **{k: v for k, v in [('beat', beat), ('startBeat', start_beat),
                   ('endBeat', end_beat)] if v is not None}}), 'Split clip.')


@_tool(name='arp.set')
def set_arpeggiator(track_id: TrackId, enabled: bool | None = None,
                    mode: Literal['up', 'down', 'up_down', 'played', 'random', 'chord'] | None = None,
                    rate: Annotated[float | None, Field(ge=1/64, le=16, allow_inf_nan=False)] = None,
                    rate_type: Literal['straight', 'triplet', 'dotted'] | None = None,
                    rate_hz: Annotated[float | None, Field(ge=.1, le=100, allow_inf_nan=False)] = None,
                    gate: Annotated[float | None, Field(ge=.01, le=1, allow_inf_nan=False)] = None,
                    octaves: Annotated[int | None, Field(strict=True, ge=1, le=4)] = None,
                    swing: Annotated[float | None, Field(ge=.5, le=.75, allow_inf_nan=False)] = None,
                    latch: bool | None = None, sync: bool | None = None,
                    velocity: Literal['original', 'fixed'] | None = None,
                    fixed_velocity: Annotated[int | None, Field(strict=True, ge=1, le=127)] = None,
                    seed: MidiSeed | None = None) -> dict[str, Any]:
    """Read/update a persistent zero-latency pre-instrument track arpeggiator. sync selects quarter-note rate or free Hz rate. gate is a fraction of each swung interval. Omit settings to query."""
    params = {'trackId': track_id, **{k: v for k, v in [('enabled', enabled), ('mode', mode), ('rate', rate), ('rateType', rate_type),
              ('rateHz', rate_hz), ('gate', gate), ('octaves', octaves), ('swing', swing), ('latch', latch), ('sync', sync),
              ('velocity', velocity), ('fixedVelocity', fixed_velocity), ('seed', seed)] if v is not None}}
    if len(params) == 1:
        return {'settings': _read('arp.set', params)}
    response = _mutate('arp.set', params)
    return {'revision': response['revision'], 'settings': response['result']}


@_tool(name='arp.render')
def render_arpeggiator(track_id: TrackId, clip_ids: Annotated[list[Id] | None, Field(min_length=1, max_length=128)] = None,
                       start_beat: Beat | None = None, end_beat: Beat | None = None, name: Name | None = None) -> dict[str, Any]:
    """Print the realtime arpeggiator through the same sample-clock scheduler. Create a copied instrument track with its arpeggiator disabled and one new MIDI clip, mute source clips, and undo the entire operation in one step. Stop playback first."""
    params = {'trackId': track_id, **{k: v for k, v in [('clipIds', clip_ids), ('startBeat', start_beat), ('endBeat', end_beat), ('name', name)] if v is not None}}
    return _result(_mutate('arp.render', params), 'Rendered arpeggiator to MIDI.')


@_tool()
def import_audio(track_id: TrackId, path: HostPath, start_beat: Beat) -> dict[str, Any]:
    """Copy an audio file into project assets and create a clip at an absolute quarter-note beat."""
    return _result(_mutate("audio.import", {"trackId": track_id, "path": path, "startBeat": start_beat}), "Imported audio clip.")


@_tool(annotations=READ_ONLY)
def get_audio_takes(clip_id: Id) -> dict[str, Any]:
    """Read the source audio takes, their available beat ranges, and chosen sections of the current comp."""
    return {"clip_id": clip_id, **_take_summary(_read("takes.get", {"clipId": clip_id}))}


@_tool()
def add_audio_take(
    clip_id: Id, path: HostPath, name: Name | None = None,
    offset_seconds: Annotated[float, Field(strict=True, ge=0, allow_inf_nan=False, description="Source-file trim, not a project position.")] = 0,
) -> dict[str, Any]:
    """Copy a recording into the project as an alternative take. A plain audio clip becomes a take stack and gets a new clip ID."""
    params = {"clipId": clip_id, "path": path, "offsetSeconds": offset_seconds}
    if name is not None:
        params["name"] = name
    response = _mutate("takes.import", params)
    return _result(response, "Added audio take.", take_id=response["result"]["takeId"])


def _take_range(clip_id: str, take_id: int, start: float | None, end: float | None) -> dict[str, Any]:
    params = {"clipId": clip_id, "takeId": take_id}
    if start is not None or end is not None:
        if start is None or end is None or start >= end:
            raise ValueError("Provide both beats with end_beat greater than start_beat")
        params.update(startBeat=start, endBeat=end)
    return params


def _midi_take_summary(stack: dict[str, Any]) -> dict[str, Any]:
    def section(item):
        return {"take_id": item["takeId"], "start_beat": item["startBeat"], "end_beat": item["endBeat"]}
    return {"editable": stack["editable"], "sections": [section(s) for s in stack["sections"]],
            "takes": [{**section(take), "lap": take["lap"], "kind": take.get("kind", "cycle"),
                       "name": take["name"], "complete": take["complete"],
                       **({"notes": [{"pitch": n["pitch"], "start_beat": n["startBeat"],
                                      "length_beats": n["lengthBeats"], "velocity": n["velocity"]} for n in take["notes"]]}
                          if "notes" in take else {})} for take in stack["takes"]]}


@_tool(annotations=READ_ONLY)
def get_midi_takes(clip_id: Id) -> dict[str, Any]:
    """Read each MIDI pass, its recorded coverage and the current comp. Lane ranges are absolute project beats. Note starts are relative to the visible clip."""
    return {"clip_id": clip_id, **_midi_take_summary(_read("midi_takes.get", {"clipId": clip_id}))}


MidiRecallPreviewId = Annotated[str, Field(pattern=r"^[0-9a-f]{32}$", description="Preview ID from preview_midi_recall.")]
MidiRecallRevision = Annotated[int, Field(strict=True, ge=0, description="Revision from the same preview_midi_recall result.")]
MidiPerformanceId = Annotated[str, Field(pattern=r"^[1-9][0-9]{0,18}$", description="Performance ID from preview_midi_recall.")]


@_tool(annotations=READ_ONLY)
def preview_midi_recall(track_id: Id, performance_id: MidiPerformanceId | None = None,
                        anchor_beat: Beat | None = None) -> dict[str, Any]:
    """Inspect recent unrecorded MIDI on a monitored instrument track. Omit performance_id for the latest phrase. An anchor_beat may relocate stopped performances. Playback and cycle phrases keep their performed positions."""
    params = {"trackId": track_id}
    if performance_id is not None:
        params["performanceId"] = performance_id
    if anchor_beat is not None:
        params["anchorBeat"] = anchor_beat
    native = _read("midi.recall_preview", params)
    result = {"track_id": track_id, "revision": native["revision"], "dropped_events": native["droppedEvents"],
              "performances": [{"id": p["id"], "mode": p["mode"], "note_count": p["noteCount"],
                                "age_seconds": p["ageSeconds"]} for p in native["performances"]]}
    if "previewId" in native:
        result.update(preview_id=native["previewId"], selected_id=native["selectedId"], mode=native["mode"],
                      closed_notes=native["closedNotes"],
                      clips=[{"channel": c["channel"], "start_beat": c["startBeat"], "end_beat": c["endBeat"],
                              "overlap_clip_ids": c["overlapClipIds"],
                              "passes": [{"lap": p["lap"], "note_count": p["noteCount"], "controller_count": p["controllerCount"],
                                          "notes": [{"pitch": n["pitch"], "start_beat": n["beat"], "length_beats": n["length"],
                                                     "velocity": n["velocity"]} for n in p["notes"]]}
                                         for p in c["passes"]]} for c in native["clips"]])
    return result


@_tool()
def apply_midi_recall(preview_id: MidiRecallPreviewId, revision: MidiRecallRevision) -> dict[str, Any]:
    """Write the reviewed performance to the timeline as one undoable edit. Use the preview ID and revision together. Cycle passes remain available as takes."""
    response = _mutate_at_revision("midi.recall_apply", {"previewId": preview_id}, revision)
    return _result(response, "Recovered MIDI to the timeline.", mode=response["result"]["mode"])


@_tool()
def edit_midi_take(command: MidiTakeCommand) -> dict[str, Any]:
    """Choose or audition a whole MIDI take or an absolute beat range, rename a take, or stop audition. Audition plays the track's instrument locally and preserves project history."""
    action = command.action
    if action == "stop_audition":
        return _result(_mutate("midi_takes.audition_stop", {}), "Stopped MIDI take audition.")
    if action == "rename":
        params = {"clipId": command.clip_id, "takeId": command.take_id, "name": command.name}
    else:
        params = _take_range(command.clip_id, command.take_id, command.start_beat, command.end_beat)
    reply = _mutate(f"midi_takes.{action}", params)
    info = {} if action == "audition" else _midi_take_summary(reply["result"])
    return _result(reply, f"MIDI take {action}.", clip_id=command.clip_id, take_id=command.take_id, **info)


@_tool()
def choose_audio_take(clip_id: Id, take_id: TakeId, start_beat: Beat | None = None, end_beat: Beat | None = None) -> dict[str, Any]:
    """Use a take for an absolute beat range in the clip. Omit both beats to use the entire available part and keep the remaining selections."""
    response = _mutate("takes.choose", _take_range(clip_id, take_id, start_beat, end_beat))
    return _result(response, "Updated comp selection.", clip_id=clip_id, **_take_summary(response["result"]))


@_tool()
def rename_audio_take(clip_id: Id, take_id: TakeId, name: Name) -> dict[str, Any]:
    """Rename a take within the clip without changing its source file."""
    return _result(_mutate("takes.rename", {"clipId": clip_id, "takeId": take_id, "name": name}),
                   "Renamed take.", clip_id=clip_id, take_id=take_id)


@_tool()
def set_take_crossfade(clip_id: Id, milliseconds: Annotated[float, Field(strict=True, ge=0, le=100, allow_inf_nan=False)]) -> dict[str, Any]:
    """Set transition length between selected takes. The host limits each crossfade to actual overlapping audio."""
    return _result(_mutate("takes.crossfade_set", {"clipId": clip_id, "milliseconds": milliseconds}),
                   "Updated take crossfade.", clip_id=clip_id, crossfade_ms=milliseconds)


@_tool()
def audition_audio_take(clip_id: Id, take_id: TakeId, start_beat: Beat | None = None, end_beat: Beat | None = None) -> dict[str, Any]:
    """Play the original take through the local audio device while transport is stopped, without changing the comp or edit history."""
    return _result(_mutate("takes.audition", _take_range(clip_id, take_id, start_beat, end_beat)),
                   "Started local take audition.", clip_id=clip_id, take_id=take_id)


@_tool()
def stop_take_audition() -> dict[str, Any]:
    """Stop the original take's local preview."""
    return _result(_mutate("takes.audition_stop", {}), "Stopped take audition.")


FadeCurve = Literal["linear", "equal_power", "smooth", "slow"]
CrossfadeCurve = Literal["linear", "equal_power"]
CrossfadeLength = Annotated[float, Field(strict=True, ge=0, le=86400000, allow_inf_nan=False,
                                        description="Requested overlap in milliseconds. Omit to use the overlap or 20 ms at an adjacent cut. Zero restores a hard cut.")]
CrossfadeRevision = Annotated[int, Field(strict=True, ge=0, description="Revision returned by preview_audio_crossfade.")]


@_tool()
def set_audio_clip(clip_id: Id, gain_db: Gain | None = None,
                   fade_in_ms: Annotated[float | None, Field(ge=0, allow_inf_nan=False, description="Fade-in duration in milliseconds; 0 clears the fade.")] = None,
                   fade_out_ms: Annotated[float | None, Field(ge=0, allow_inf_nan=False, description="Fade-out duration in milliseconds; 0 clears the fade.")] = None,
                   fade_in_curve: FadeCurve | None = None, fade_out_curve: FadeCurve | None = None,
                   fade_in_end_beat: Beat | None = None, fade_out_start_beat: Beat | None = None,
                   transpose: Annotated[float, Field(ge=-24, le=24, allow_inf_nan=False)] | None = None,
                   reversed: bool | None = None, polarity_inverted: bool | None = None,
                   channels: Literal["stereo", "left", "right", "mono", "swap"] | None = None,
                   pan: Annotated[float, Field(ge=-1, le=1, allow_inf_nan=False)] | None = None) -> dict[str, Any]:
    """Set clip gain and fade lengths or shapes in one undoable edit. Beat positions are absolute on the timeline. Choose one unit per edge."""
    if (fade_in_ms is not None and fade_in_end_beat is not None) or (fade_out_ms is not None and fade_out_start_beat is not None):
        raise ValueError("Choose either a duration or an absolute beat for each fade")
    params = {key: value for key, value in (("gainDb", gain_db), ("fadeInMs", fade_in_ms), ("fadeOutMs", fade_out_ms),
              ("fadeInCurve", fade_in_curve), ("fadeOutCurve", fade_out_curve), ("fadeInEndBeat", fade_in_end_beat),
              ("fadeOutStartBeat", fade_out_start_beat), ("transpose", transpose), ("reversed", reversed),
              ("polarityInverted", polarity_inverted), ("channels", channels), ("pan", pan)) if value is not None}
    if not params:
        raise ValueError("Provide gain, a fade length or a fade curve")
    return _result(_mutate("clip.audio_set", {"clipId": clip_id, **params}), "Updated audio clip gain or fades.", clip_id=clip_id)


@_tool()
def clip_normalize(clip_id: Id, target_db: Annotated[float, Field(ge=-24, le=0, allow_inf_nan=False)] = -0.1,
                   mode: Literal["peak"] = "peak") -> dict[str, Any]:
    """Normalize the visible source window non-destructively; returns gainDb and source peakDb."""
    return _result(_mutate("clip.normalize", {"clipId": clip_id, "targetDb": target_db, "mode": mode}),
                   "Normalized audio clip.", clip_id=clip_id)


def _silence_fields(clip_id: str, threshold_db: float, min_silence_ms: float, pre_ms: float, post_ms: float,
                    min_region_ms: float) -> dict[str, Any]:
    return {"clipId": clip_id, "thresholdDb": threshold_db, "minSilenceMs": min_silence_ms, "preMs": pre_ms,
            "postMs": post_ms, "minRegionMs": min_region_ms}


@_tool()
def strip_silence(clip_id: Id,
                  threshold_db: Annotated[float, Field(ge=-96, le=0, allow_inf_nan=False, description="Level below which audio counts as silence")] = -40,
                  min_silence_ms: Annotated[float, Field(ge=1, le=10000, allow_inf_nan=False, description="Shorter pauses are kept (not cut)")] = 100,
                  pre_ms: Annotated[float, Field(ge=0, le=2000, allow_inf_nan=False, description="Time kept before each region's attack")] = 10,
                  post_ms: Annotated[float, Field(ge=0, le=5000, allow_inf_nan=False, description="Time kept after each region's release")] = 60,
                  min_region_ms: Annotated[float, Field(ge=0, le=10000, allow_inf_nan=False, description="Shorter sounds (clicks) are removed too")] = 30,
                  fade_ms: Annotated[float, Field(ge=0, le=500, allow_inf_nan=False, description="Fade on each new cut edge")] = 5,
                  preview: bool = False) -> dict[str, Any]:
    """Strip silence from an audio clip (Logic's Strip Silence / Cubase's Detect Silence): split it around the regions
    above threshold_db and remove the silent pieces, in one undo step. preview=True only reports the regions
    [[startBeat, endBeat]] (timeline beats), the silent fraction and a dBFS level overview, changing nothing."""
    fields = _silence_fields(clip_id, threshold_db, min_silence_ms, pre_ms, post_ms, min_region_ms)
    if preview:
        return _read("audio.silence_detect", fields)
    return _result(_mutate("clip.strip_silence", {**fields, "fadeMs": fade_ms}), "Stripped silence from the audio clip.", clip_id=clip_id)


@_tool()
def edit_audio_clip_timing(clip_id: Id, action: Literal["slip", "stretch", "repeat"],
                           delta_beats: Annotated[float | None, Field(ge=-100000, le=100000, allow_inf_nan=False)] = None,
                           start_beat: Annotated[float | None, Field(ge=0, allow_inf_nan=False)] = None,
                           length_beats: Annotated[float | None, Field(gt=0, allow_inf_nan=False)] = None,
                           count: Annotated[int | None, Field(ge=1, le=64)] = None) -> dict[str, Any]:
    """Audio clip timing edits, each one undo step:
    slip (delta_beats): move the audio inside the clip's window, the clip stays (positive = content later); fades stay at the edges.
    stretch (start_beat, length_beats): time-stretch the whole clip to a new span, pitch kept (25%..400%); not for warped or tempo-following clips.
    repeat (count): copy the clip count times right after itself (works for MIDI clips too)."""
    if action == "slip":
        if delta_beats is None:
            raise ValueError("slip needs delta_beats")
        return _result(_mutate("clip.slip", {"clipId": clip_id, "deltaBeats": delta_beats}), "Slipped the clip's audio.", clip_id=clip_id)
    if action == "stretch":
        if start_beat is None or length_beats is None:
            raise ValueError("stretch needs start_beat and length_beats")
        return _result(_mutate("clip.stretch", {"clipId": clip_id, "startBeat": start_beat, "lengthBeats": length_beats}),
                       "Time-stretched the clip.", clip_id=clip_id)
    if count is None:
        raise ValueError("repeat needs count")
    return _result(_mutate("clip.repeat", {"clipId": clip_id, "count": count}), f"Repeated the clip {count} times.", clip_id=clip_id)


def _crossfade_fields(left_clip_id: str, right_clip_id: str, length_ms: float | None, curve: CrossfadeCurve) -> dict[str, Any]:
    if left_clip_id == right_clip_id:
        raise ValueError("Choose two different audio clips on one track")
    fields = {"leftClipId": left_clip_id, "rightClipId": right_clip_id, "curve": curve}
    return fields if length_ms is None else {**fields, "lengthMs": length_ms}


def _crossfade_result(response: dict[str, Any], summary: str) -> dict[str, Any]:
    plan = response["result"]
    return _result(response, summary, crossfade={
        "left_clip_id": plan["leftClipId"], "right_clip_id": plan["rightClipId"],
        "start_beat": plan["startBeat"], "end_beat": plan["endBeat"], "start_seconds": plan["startSeconds"],
        "end_seconds": plan["endSeconds"], "length_ms": plan["lengthMs"], "requested_ms": plan["requestedMs"],
        "curve": plan["curve"], "clamped": plan["clamped"],
    })


@_tool(annotations=READ_ONLY)
def preview_audio_crossfade(left_clip_id: Id, right_clip_id: Id, length_ms: CrossfadeLength | None = None,
                            curve: CrossfadeCurve = "equal_power") -> dict[str, Any]:
    """Plan an overlap between consecutive audio clips on one track. Reports the achievable length and exact time range without editing."""
    method = "clip.crossfade_preview"
    response = _check(_send(method, _crossfade_fields(left_clip_id, right_clip_id, length_ms, curve)), method)
    return _crossfade_result(response, "Planned the audio crossfade.")


@_tool()
def apply_audio_crossfade(left_clip_id: Id, right_clip_id: Id, revision: CrossfadeRevision,
                          length_ms: CrossfadeLength | None = None, curve: CrossfadeCurve = "equal_power") -> dict[str, Any]:
    """Apply the preview's settings at its exact revision, trimming both sides and setting both gain fades in one undo step."""
    response = _mutate_at_revision("clip.crossfade", _crossfade_fields(left_clip_id, right_clip_id, length_ms, curve), revision)
    return _crossfade_result(response, "Applied the audio crossfade.")


@_tool()
def set_midi_step(clip_id: Id, pitch: Annotated[int, Field(strict=True, ge=0, le=127, description="MIDI pitch, 0..127 (C4 = 60).")],
                  start_beat: Annotated[float, Field(ge=0, le=1_000_000, allow_inf_nan=False, description="Start relative to the clip in quarter-note beats.")],
                  enabled: Annotated[bool, Field(strict=True)],
                  length_beats: Annotated[float | None, Field(ge=0.001, le=16, allow_inf_nan=False)] = None,
                  velocity: Annotated[int | None, Field(strict=True, ge=1, le=127)] = None) -> dict[str, Any]:
    """Set or clear a MIDI step by pitch and onset. Enabling requires a length for new notes. Existing notes keep their length. An optional velocity updates matching notes."""
    params = {"clipId": clip_id, "pitch": pitch, "startBeat": start_beat, "enabled": enabled}
    if enabled:
        if length_beats is None:
            raise ValueError("Provide length_beats when enabling a step")
        params["lengthBeats"] = length_beats
        if velocity is not None:
            params["velocity"] = velocity
    return _result(_mutate("midi.step_set", params), "Updated MIDI step.", clip_id=clip_id)


def _preset_summary(preset: dict[str, Any]) -> dict[str, Any]:
    result = {key: preset[key] for key in ("id", "name", "kind", "favorite", "devices")}
    result.update(track_kind=preset.get("trackKind"), missing_devices=preset.get("missingDevices", []),
                  version_differences=preset.get("versionDifferences", []))
    if "rackLayout" in preset:
        result["rack_count"] = sum("branches" in slot for slot in preset["rackLayout"])
    return result


@_tool(annotations=READ_ONLY)
def list_sound_presets(query: Annotated[str | None, Field(max_length=100, description="Match the preset name, device name or maker.")] = None,
                       kind: PresetKind | None = None, favorite_only: bool = False, include_factory: bool = False) -> dict[str, Any]:
    """Search the workspace's reusable plugin, effects chain, and track sound presets. Reports missing plugins."""
    result = _read("preset.list", {"includeFactory": True}) if include_factory else _read("preset.list")
    needle = (query or "").strip().casefold()
    presets = []
    for preset in result["presets"]:
        if (kind is not None and kind != preset["kind"]) or (favorite_only and not preset["favorite"]):
            continue
        searchable = [preset["name"], *[value for device in preset["devices"] for value in (device["name"], device["manufacturer"])]]
        if any(needle in value.casefold() for value in searchable):
            presets.append(_preset_summary(preset))
    presets.sort(key=lambda preset: (not preset["favorite"], preset["name"].casefold()))
    return {"count": len(presets), "presets": presets, "unreadable": result["unreadable"]}


@_tool()
def save_sound_preset(name: PresetName, kind: PresetKind, track_id: MixTrackId | None = None,
                      instance_id: Id | None = None) -> dict[str, Any]:
    """Save reusable sound state. Use instance_id for a device or track_id for effects or a track sound. Track sounds include inserts and static mix settings."""
    if kind == "device" and (instance_id is None or track_id is not None):
        raise ValueError("Provide only instance_id for a device preset")
    if kind != "device" and (track_id is None or instance_id is not None):
        raise ValueError("Provide only track_id for an effects or track preset")
    params = {"kind": kind, "name": name}
    params.update({"instanceId": instance_id} if kind == "device" else {"trackId": track_id})
    response = _mutate("preset.save", params)
    return _result(response, "Saved a reusable sound preset.", preset=_preset_summary(response["result"]))


@_tool()
def load_sound_preset(preset_id: PresetId, track_id: MixTrackId | None = None, instance_id: Id | None = None,
                      new_track: bool = False, replace_effects: bool = False) -> dict[str, Any]:
    """Load a sound preset in one undoable edit. Choose a new track, an existing track, or a compatible existing device. Effects append unless replace_effects is true."""
    if sum((track_id is not None, instance_id is not None, new_track)) != 1:
        raise ValueError("Choose one of track_id, instance_id or new_track")
    if replace_effects and track_id is None:
        raise ValueError("replace_effects requires an existing track_id")
    params = {"presetId": preset_id}
    if new_track:
        params["newTrack"] = True
    elif track_id is not None:
        params["trackId"] = track_id
        if replace_effects:
            params["replaceEffects"] = True
    else:
        params["instanceId"] = instance_id
    response = _mutate("preset.apply", params)
    result = response["result"]
    extra = {"warnings": result["warnings"]} if result.get("warnings") else {}
    return _result(response, "Loaded the sound preset.", preset_id=preset_id, instance_ids=result["instanceIds"],
                   version_differences=result["versionDifferences"], **extra)


@_tool()
def update_sound_preset(preset_id: PresetId, name: PresetName | None = None, favorite: bool | None = None) -> dict[str, Any]:
    """Rename or star a reusable preset in the workspace library."""
    updates = {key: value for key, value in (("name", name), ("favorite", favorite)) if value is not None}
    if not updates:
        raise ValueError("Supply a new name or favorite state")
    response = _mutate("preset.update", {"presetId": preset_id, **updates})
    return _result(response, "Updated the library entry.", preset=_preset_summary(response["result"]))


@_tool(annotations=READ_ONLY)
def list_available_plugins(filter: Annotated[str | None, Field(description="Case-insensitive substring of plugin name, ID, manufacturer or category.")] = None,
                            type: Annotated[Literal["instrument", "effect"] | None, Field(description="Only instruments or effects; omit for both.")] = None,
                            show_all_formats: bool | None = None) -> dict[str, Any]:
    """List scanned VST2/VST3 plugin IDs, ARA/ARA2 capability and API generation bounds. Built-in types need no scan."""
    plugins = []
    fields = ("id", "name", "manufacturer", "category", "version", "format", "architecture", "defaultIsolationMode",
              "isolationWarning", "isolationSuggested", "previousCrashCount", "otherFormats", "preferredPluginId",
              "ara", "ara2", "araLowestApiGeneration", "araHighestApiGeneration")
    for plugin in (_read("plugins.list") if show_all_formats is None else _read("plugins.list", {"showAllFormats": show_all_formats})):
        kind = "instrument" if plugin["instrument"] else "effect"
        haystack = " ".join(str(plugin.get(key, "")) for key in ("id", "name", "manufacturer", "category"))
        if (type is None or kind == type) and (filter is None or filter.casefold() in haystack.casefold()):
            plugins.append({key: plugin[key] for key in fields if key in plugin} | {"type": kind})
    return {"count": len(plugins), "plugins": plugins}


@_tool()
def scan_plugins(path: HostPath | None = None) -> dict[str, Any]:
    """Start a VST2/VST3 file/bundle or folder scan. Omit path for the configured system VST2/VST3 folders. Check recent jobs with get_project."""
    single_plugin = path is not None and PureWindowsPath(path.rstrip("/\\")).suffix.casefold() in (".vst3", ".dll")
    method = "plugins.scan" if single_plugin else "plugins.scan_folder"
    return _result(_mutate(method, {"path": path} if path is not None else {}), "Started plugin scan; check get_project jobs for completion.")


@_tool(annotations=READ_ONLY)
def get_plugin_scan_paths() -> dict[str, Any]:
    """Read persistent VST2/VST3 scan paths. Only 64-bit VST2 plugins are supported."""
    return _read("plugins.settings")


@_tool()
def set_plugin_scan_paths(paths: Annotated[list[HostPath] | None, Field(max_length=64)] = None, show_all_formats: bool | None = None) -> dict[str, Any]:
    """Replace the plugin scan paths. Empty disables default folder scanning; does not edit the project."""
    params = {} if paths is None else {"paths": paths}
    if show_all_formats is not None:
        params["showAllFormats"] = show_all_formats
    return _result(_mutate("plugins.settings_set", params), "Updated plugin scan paths and format preference.")


@_tool()
def convert_plugin_to_native_vst2(instance_id: Id) -> dict[str, Any]:
    """Convert a single Ildaeil/Carla VST2 chunk to native VST2. Scan its DLL first and stop playback. Preserves the instance ID, bypass and safely mapped automation; undo restores the wrapper. Unsupported states remain unchanged."""
    return _result(_mutate("plugin.convert_to_vst2", {"instanceId": instance_id}), "Converted wrapper to native VST2.")


@_tool()
def add_plugin(track_id: MixTrackId | None = None,
                plugin_id: Annotated[str | None, Field(min_length=1, description="Scanned VST2/VST3 ID from list_available_plugins; supply this OR builtin_type.")] = None,
                builtin_type: Annotated[BuiltinType | None, Field(description="Built-in plugin type; supply this OR plugin_id.")] = None,
                new_track_name: Name | None = None,
                branch: ParallelBranchTarget | None = None,
                isolation_mode: Literal["in_process", "per_instance"] | None = None) -> dict[str, Any]:
    """Insert a scanned VST2/VST3 or built-in into a track, a parallel branch, or a new track. For branch IDs, read get_track_racks.
    afm_synth is the AI for Music synthesizer (3 wavetable oscillators, sub, noise, 2 filters, 3 envelopes, 4 LFOs, 16-slot
    modulation matrix, FX); put it on a new track with new_track_name, then load one of its 64 factory sounds
    (list_sound_presets query="合成器" include_factory=True, then load_sound_preset) or set
    its parameters with set_plugin_parameters.
    afm_multisample is the AI for Music SFZ/SF2 player (pianos, orchestral libraries, GM soundfonts); after adding it,
    call load_multisample_instrument (find files with list_multisample_library).
    afm_drumsynth is the AI for Music drum synthesizer (kick, snare, clap, closed/open hat, three toms on the General MIDI
    drum notes 36/38/39/42/46/41/45/48); per drum <drum>Pitch Hz, Sweep st, SweepTime ms, Decay ms (T60), Tone Hz, Noise %,
    Drive dB, Level dB, Pan (e.g. kickDecay, hatClosedTone); 11 factory kits (list_sound_presets query="鼓合成器").
    afm_epiano is the AI for Music electric piano (physical model: model 0 tine like a Rhodes, 1 reed like a Wurlitzer);
    voicing % (pickup offset), bark % (pickup drive), bell dB / bellDecay ms (6.267 f0 partial), decay s (T60 at middle C),
    release ms, velocity, bass/treble dB, drive dB, tremRate Hz, tremDepth %, tremMode (0 stereo pan, 1 level), tune cents;
    sustain pedal CC 64; 10 factory sounds (list_sound_presets query="电钢琴").
    afm_organ is the AI for Music tonewheel organ (Hammond B-3 model, 61 keys C2-C7): drawbars db16 db513 db8 db4 db223
    db2 db135 db113 db1 (0..8, 3 dB a step; registration "888000000" = 16' 5 1/3' 8' ...), perc (on/off), percHarmonic
    (0 second, 1 third), percDecay ms, percLevel dB, click %, vibrato (0 off, 1-3 V1-V3, 4-6 C1-C3), leakage dB, drive dB,
    leslie (0 off, 1 slow, 2 fast; CC 1 >= 64 = fast), hornRamp s, drumRamp s, width deg; 10 factory registrations
    (list_sound_presets query="音轮风琴").
    afm_physmod is the AI for Music physical-model instrument: model 0 plucked string (Karplus-Strong loop, exact tuning),
    1 struck (modal) with material 0 tuned bar 1:4:10, 1 free bar, 2 bell, 3 membrane; decay s (fundamental T60 at
    middle C), damping % (upper partials die faster), hardness % (pick / mallet), position % (pluck or strike point),
    body %, release ms, velocity, tone dB, spread %, gain dB, tune cents; 10 factory sounds (list_sound_presets query="物理建模").
    afm_granular is the AI for Music granular texture instrument: source 正弦/扫频/弦乐/人声/钟/风 (built in, root C4) or 导入
    (an audio file: load_granular_source), position %, scan %/s, spray %, size ms, density grains/s, jitter %, shape %
    (Tukey taper), pitch st, detune cents, spread %, attack ms, release ms, velocity, tone dB, gain dB; 10 factory sounds
    (list_sound_presets query="颗粒纹理")."""
    if (plugin_id is None) == (builtin_type is None):
        raise ValueError("Supply exactly one of plugin_id or builtin_type")
    if sum(value is not None for value in (track_id, new_track_name, branch)) != 1:
        raise ValueError("Supply exactly one of track_id, new_track_name or branch")
    if branch is not None:
        target = branch.model_dump(by_alias=True)
    else:
        target = {"trackId": track_id} if track_id is not None else {"newTrack": True, "name": new_track_name}
    if builtin_type is not None:
        if isolation_mode is not None:
            raise ValueError("isolation_mode applies to external VST2/VST3 plugins only")
        if track_id == "master" and builtin_type not in ("afm_limiter", "afm_gate", "afm_saturator", "afm_multiband",
                                                        "afm_compressor", "afm_deesser", "afm_transient", "afm_imager",
                                                        "afm_reverb", "afm_delay", "afm_modulation", "afm_utility",
                                                        "afm_dynamic_eq", "afm_convolution", "afm_amp", "afm_tape",
                                                        "afm_auto_filter", "afm_tremolo", "afm_lofi",
                                                        "afm_spectral_eq", "afm_lufs", "afm_spectrum"):
            raise ValueError("The bridge documents master support for external VST2/VST3s and AI for Music effects only")
        method, params = "plugin.builtin", {**target, "type": builtin_type}
    else:
        method, params = "plugin.load", {**target, "pluginId": plugin_id}
        if isolation_mode is not None:
            params["isolationMode"] = isolation_mode
    return _result(_mutate(method, params), "Added plugin; inspect readiness with get_project.")


@_tool()
def control_plugin(instance_id: Id, command: PluginCommand) -> dict[str, Any]:
    """Remove a plugin, set_enabled (bypass), or open_editor. Use instance IDs from get_project/add_plugin."""
    method = {"remove": "plugin.remove", "set_enabled": "plugin.enable", "open_editor": "plugin.editor"}[command.action]
    params = {"instanceId": instance_id}
    if isinstance(command, EnablePlugin):
        params["enabled"] = command.enabled
    return _result(_mutate(method, params), f"Plugin: {command.action}.", instance_id=instance_id)


@_tool(annotations=READ_ONLY)
def get_plugin_parameters(instance_id: Id,
                           search: Annotated[str | None, Field(description="Case-insensitive substring of parameter name, ID or unit label.")] = None) -> dict[str, Any]:
    """Read parameter IDs, names, display text, unit labels and normalized values 0..1; optionally search."""
    parameters = []
    for parameter in _read("plugin.parameters", {"instanceId": instance_id}):
        haystack = " ".join(str(parameter.get(key, "")) for key in ("id", "name", "label"))
        if search is None or search.casefold() in haystack.casefold():
            item = {"parameter_id": parameter["id"], **{key: parameter[key] for key in
                    ("name", "label", "text", "normalized", "minimum", "maximum", "defaultValue", "step", "unit", "choices") if key in parameter}}
            if "macroId" in parameter:
                item["macro_id"] = parameter["macroId"]
            if "modulatorIds" in parameter:
                item["modulator_ids"] = parameter["modulatorIds"]
            parameters.append(item)
    return {"instance_id": instance_id, "count": len(parameters), "parameters": parameters}


@_tool(annotations=READ_ONLY)
def get_builtin_plugin_telemetry(instance_id: Id) -> dict[str, Any]:
    """Read built-in latency, gain reduction, EQ response and LUFS/history; for afm_synth, active voices, output peak,
    envelope/LFO values and each oscillator's current single-cycle shape. Use instance_id='master' for master loudness."""
    return _read("plugin.telemetry", {"instanceId": instance_id})


@_tool(annotations=READ_ONLY)
def get_builtin_spectrum(instance_id: Id) -> dict[str, Any]:
    """Read calibrated stereo/M-S FFT averages and peak hold from afm_spectrum or afm_spectral_eq. Acquires a temporary subscription."""
    subscription = uuid.uuid4().hex
    params = {"instanceId": instance_id, "subscriptionId": subscription}
    _read("plugin.analysis_subscribe", {**params, "enabled": True})
    try:
        initial = _read("plugin.telemetry", {"instanceId": instance_id})
        deadline = time.monotonic()+2
        result = initial
        while not result.get("frozen") and result.get("fftFrames", 0) <= initial.get("fftFrames", 0) and time.monotonic() < deadline:
            time.sleep(.04)
            result = _read("plugin.telemetry", {"instanceId": instance_id})
        updated = result.get("fftFrames", 0) > initial.get("fftFrames", 0)
        result["status"] = "ready" if updated or (result.get("frozen") and result.get("fftFrames", 0) > 0) else "waiting_for_audio"
        return result
    finally:
        _read("plugin.analysis_subscribe", {**params, "enabled": False})


@_tool()
def reset_builtin_analysis(instance_id: Id) -> dict[str, Any]:
    """Reset integrated loudness, loudness range, maxima, history and spectrum peak hold. 'master' resets master loudness."""
    return _read("plugin.analysis_reset", {"instanceId": instance_id})


@_tool()
def load_impulse_response(instance_id: Id, path: HostPath) -> dict[str, Any]:
    """Load a WAV/AIFF/FLAC impulse response into an afm_convolution reverb. The file is copied into the project's
    Assets/Impulses, resampled to the session rate (up to 8 s), normalised to unit energy, and the reverb's
    source switches to the loaded file, in one undo step."""
    return _result(_mutate("plugin.state_set", {"instanceId": instance_id, "properties": {"impulse": path}}),
                   "Loaded the impulse response.", instance_id=instance_id)


@_tool()
def set_plugin_parameters(instance_id: Id,
                           values: Annotated[list[ParameterValue], Field(min_length=1, max_length=10000, description="1..10000 parameter ID/value pairs: normalized 0..1, value in the parameter's unit, or choice label (AI for Music built-ins).")]) -> dict[str, Any]:
    """Set a batch of plugin values. Built-in AI for Music devices accept physical values (value=-18 for -18 dB) using the
    minimum/maximum/unit from get_plugin_parameters, and choice parameters accept their option label (choice='梯形低通');
    third-party plugins take normalized 0..1. One native request/undo transaction per parameter; partial failures are reported.

    afm_synth IDs: global master/polyphony/voiceMode/glide/glideCurve (-1..1)/glideMode (总是/仅连奏)/bendRange/velocity/velocityCurve/
    noteCurve (-1..1, shape the 力度/音符 sources)/transpose/filterRouting/mpe/mpeBendRange; arpeggiator arp.on/mode (上行 下行 上下 下上
    按弹奏 随机 和弦)/rate/octaves/gate/swing/latch; oscillators a./b./c.
    (on, table, position, warp, warpAmount, warp2, warp2Amount (second warp stage), octave, semi, fine, unison, detune, blend, width,
    phase, randomPhase, level, pan, route, fmSource = source of the FM/ring warps), quality (标准 / 高品质 2x: voices at twice the sample rate); sub.* and noise.*; filters f1./f2. (on, type, cutoff Hz, resonance,
    drive dB, keytrack, envAmount semitones of envelope 2, mix, fm = audio-rate cutoff modulation +/-4 octaves, fmSource); env1 (amplitude), env2, env3, env4 (attack/hold/decay/release ms, sustain, curve); lfo1-6 (shape, rate Hz,
    sync, division, mode, phase, fade, delay ms, smooth 0..1); macro1-8; matrix slots m1-m16 (source, via, target, amount -1..1); FX dist./chorus./
    phaser./delay./reverb.*, eq.* (3-band: low/high shelf, mid peak) and comp.* (OTT-style 3-band up/down compressor);
    reorder them with set_synth_fx_order. Matrix amount 1.0 means: pitch targets +24 semitones, cutoff +10 octaves, LFO rate x16,
    amplitude x2, every other target its full parameter range."""
    ids = [value.parameter_id for value in values]
    if len(ids) != len(set(ids)):
        raise ValueError("Each parameter_id must appear only once in the batch")
    available = {parameter["id"]: parameter for parameter in _read("plugin.parameters", {"instanceId": instance_id})}
    missing = set(ids) - available.keys()
    if missing:
        raise ValueError(f"Unknown parameter IDs: {', '.join(sorted(missing))}")
    if mapped := [i for i in ids if available[i].get("macroId")]:
        raise ValueError(f"Parameters controlled by a track macro: {', '.join(mapped)}")
    steps = [("plugin.parameter_set", {"instanceId": instance_id, "parameterId": value.parameter_id,
                                        "normalized": _normalized(available[value.parameter_id], value)}) for value in values]
    return _result(_steps(steps), f"Set {len(values)} plugin parameter(s).", instance_id=instance_id, parameter_ids=ids)


WavetableRow = Annotated[list[Annotated[float, Field(allow_inf_nan=False)]], Field(min_length=1, max_length=4096)]


@_tool()
def set_synth_wavetable(instance_id: Id,
                        oscillator: Annotated[Literal["a", "b", "c"], Field(description="Oscillator A, B or C of the afm_synth.")],
                        path: Annotated[HostPath | None, Field(description="Audio file to turn into a wavetable (up to 60 s).")] = None,
                        mode: Annotated[Literal["pitched", "windows"], Field(description=(
                            "pitched: detect the pitch and take one period per frame across the sound (resynthesis; set "
                            "frequency_hz to skip detection); windows: Serum-style fixed windows of window_samples."))] = "pitched",
                        window_samples: Annotated[int | None, Field(strict=True, ge=16, le=65536)] = None,
                        frequency_hz: Annotated[float | None, Field(ge=1, le=20000, allow_inf_nan=False)] = None,
                        cycles: Annotated[list[WavetableRow] | None, Field(min_length=1, max_length=64, description=(
                            "Single-cycle waveforms (16..4096 samples each, any scale). 1 row = static; several rows are "
                            "spread over the 31 table positions and crossfaded."))] = None,
                        harmonics: Annotated[list[WavetableRow] | None, Field(min_length=1, max_length=64, description=(
                            "Keyframes of harmonic amplitudes, index 0 = fundamental (up to 1023 harmonics); keyframes are "
                            "spread over the table positions. Design spectra directly, e.g. [[1, 0, .33, 0, .2]]."))] = None,
                        phases: Annotated[list[WavetableRow] | None, Field(min_length=1, max_length=64, description=(
                            "Optional phases in radians, same shape as harmonics; default sine phase."))] = None,
                        name: Annotated[str | None, Field(min_length=1, max_length=64)] = None,
                        select: Annotated[bool, Field(description="Also switch the oscillator's table to 自定义.")] = True,
                        clear: bool = False) -> dict[str, Any]:
    """Give one afm_synth oscillator its own wavetable (31 frames, band-limited, saved with the project, one undo step).
    Supply exactly one of path (audio import), cycles, harmonics or clear=true. Scan it with the oscillator's position
    parameter (a.position etc.); read it back with get_builtin_plugin_telemetry. The table choice '自定义' (index 10) plays it."""
    sources = sum(item is not None and item is not False for item in (path, cycles, harmonics, clear or None))
    if sources != 1:
        raise ValueError("Supply exactly one of path, cycles, harmonics or clear=true")
    if phases is not None and harmonics is None:
        raise ValueError("phases need harmonics")
    params: dict[str, Any] = {"instanceId": instance_id, "oscillator": oscillator, "select": select}
    if clear:
        params["action"] = "clear"
    elif path is not None:
        params.update(action="import", path=path, mode=mode)
        if window_samples is not None:
            params["windowSamples"] = window_samples
        if frequency_hz is not None:
            params["frequency"] = frequency_hz
    else:
        if (window_samples, frequency_hz) != (None, None):
            raise ValueError("window_samples and frequency_hz apply to audio import only")
        params["action"] = "set"
        if cycles is not None:
            if any(len(row) < 16 for row in cycles):
                raise ValueError("Each cycle needs at least 16 samples")
            params["cycles"] = cycles
        else:
            if any(len(row) > 1023 for row in harmonics):
                raise ValueError("Use up to 1023 harmonics per keyframe")
            params["harmonics"] = harmonics
            if phases is not None:
                if [len(row) for row in phases] != [len(row) for row in harmonics]:
                    raise ValueError("phases must have the same shape as harmonics")
                params["phases"] = phases
    if name is not None:
        params["name"] = name
    response = _mutate("plugin.synth_wavetable", params)
    native = response.get("result") if isinstance(response.get("result"), dict) else {}
    return _result(response, "Cleared the custom wavetable." if clear else "Loaded the custom wavetable.", **{
        key: value for key, value in native.items() if key in ("oscillator", "name", "frames", "detectedFrequency",
                                                              "confidence", "windowSamples", "fellBackToWindows")})


CurvePointInput = Annotated[list[Annotated[float, Field(ge=-1, le=1, allow_inf_nan=False)]], Field(min_length=2, max_length=3)]


@_tool()
def set_synth_lfo_shape(instance_id: Id, lfo: Annotated[int, Field(strict=True, ge=1, le=4, description="LFO 1..4 of the afm_synth.")],
                        points: Annotated[list[CurvePointInput] | None, Field(min_length=2, max_length=128, description=(
                            "Breakpoints [x 0..1, y -1..1, bend -1..1 (optional; >0 slow start, <0 fast start)] with rising x; "
                            "two points at the same x make a hard step."))] = None,
                        steps: Annotated[list[Annotated[float, Field(ge=-1, le=1, allow_inf_nan=False)]] | None,
                                         Field(min_length=1, max_length=64, description="Step-sequencer values -1..1, one per equal slice of the cycle.")] = None,
                        glide: Annotated[float, Field(ge=0, le=1, allow_inf_nan=False, description="Steps only: slide time as a share of each step.")] = 0,
                        select: Annotated[bool, Field(description="Also switch the LFO's shape to 自定义.")] = True,
                        clear: bool = False) -> dict[str, Any]:
    """Draw one afm_synth LFO as a breakpoint curve or step sequence (saved with the project, one undo step). In one-shot
    mode (lfoN.mode = 单次) the drawn shape is a multi-segment envelope (MSEG); route it in the matrix with source LFOn.
    Supply exactly one of points, steps or clear=true."""
    if sum(item is not None for item in (points, steps, clear or None)) != 1:
        raise ValueError("Supply exactly one of points, steps or clear=true")
    params: dict[str, Any] = {"instanceId": instance_id, "lfo": lfo}
    if clear:
        params["clear"] = True
    elif steps is not None:
        params.update(steps=steps, glide=glide, select=select)
    else:
        if any(point[0] < 0 for point in points):
            raise ValueError("Point x must be 0..1")
        if any(b[0] < a[0] for a, b in zip(points, points[1:])):
            raise ValueError("Point x values must not decrease")
        if glide:
            raise ValueError("glide applies to steps only")
        params.update(points=points, select=select)
    return _result(_mutate("plugin.synth_lfo_shape", params), "Cleared the drawn LFO shape." if clear else "Drew the LFO shape.", lfo=lfo)


@_tool()
def set_synth_tuning(instance_id: Id,
                     scala_text: Annotated[str | None, Field(min_length=3, max_length=262144, description="Contents of a Scala .scl file.")] = None,
                     scala_path: Annotated[HostPath | None, Field(description="A Scala .scl file on the host.")] = None,
                     edo: Annotated[int | None, Field(strict=True, ge=1, le=1024, description="Equal divisions of the period (19, 24, 31 ...).")] = None,
                     period: Annotated[float | None, Field(gt=1, le=16, allow_inf_nan=False, description="EDO period ratio; default 2 (octave), 3 = Bohlen-Pierce tritave.")] = None,
                     root_note: Annotated[int, Field(strict=True, ge=0, le=127, description="MIDI note that plays root_frequency_hz (scale degree 0).")] = 60,
                     root_frequency_hz: Annotated[float, Field(ge=1, le=20000, allow_inf_nan=False)] = 261.6255653,
                     clear: bool = False) -> dict[str, Any]:
    """Microtune an afm_synth (saved with the project, one undo step): a Scala scale (text or file) or N equal divisions.
    Consecutive MIDI notes play consecutive scale degrees from root_note; clear=true returns to 12-tone equal temperament.
    For MPE controllers set the synth's mpe parameter to 开 (channels 2-16 then carry per-note bend, pressure and CC74 slide)."""
    if sum(item is not None for item in (scala_text, scala_path, edo, clear or None)) != 1:
        raise ValueError("Supply exactly one of scala_text, scala_path, edo or clear=true")
    if period is not None and edo is None:
        raise ValueError("period applies to edo only")
    params: dict[str, Any] = {"instanceId": instance_id}
    if clear:
        params["clear"] = True
    else:
        params.update(rootNote=root_note, rootFrequency=root_frequency_hz)
        if edo is not None:
            params["edo"] = edo
            if period is not None:
                params["period"] = period
        elif scala_path is not None:
            params["path"] = scala_path
        else:
            params["scala"] = scala_text
    response = _mutate("plugin.synth_tuning", params)
    native = response.get("result") if isinstance(response.get("result"), dict) else {}
    return _result(response, "Returned to 12-tone equal temperament." if clear else "Applied the tuning.",
                   **{key: native[key] for key in ("name", "degrees", "rootNote", "rootFrequency", "note69Hz") if key in native})


SynthFxUnit = Literal["dist", "comp", "eq", "chorus", "phaser", "delay", "reverb"]


@_tool()
def set_synth_fx_order(instance_id: Id,
                       order: Annotated[list[SynthFxUnit] | None, Field(min_length=7, max_length=7, description=(
                           "All seven afm_synth FX units once each, first processed first: dist (distortion), comp (OTT-style "
                           "3-band compressor), eq (3-band EQ), chorus, phaser, delay, reverb."))] = None,
                       reset: Annotated[bool, Field(description="Back to the default order dist, comp, eq, chorus, phaser, delay, reverb.")] = False) -> dict[str, Any]:
    """Reorder the afm_synth FX chain (saved with the project, one undo step). Each unit is switched and set with
    set_plugin_parameters (dist.*, comp.on/depth/time/upward/downward/gain, eq.on/lowFreq/lowGain/midFreq/midGain/midQ/
    highFreq/highGain, chorus.*, phaser.*, delay.*, reverb.*); a unit that is off costs nothing wherever it sits."""
    if (order is None) == (not reset):
        raise ValueError("Supply exactly one of order or reset=true")
    if order is not None and len(set(order)) != 7:
        raise ValueError("order must list each FX unit exactly once")
    params: dict[str, Any] = {"instanceId": instance_id}
    if reset:
        params["reset"] = True
    else:
        params["order"] = list(order or [])
    response = _mutate("plugin.synth_fx_order", params)
    native = response.get("result") if isinstance(response.get("result"), dict) else {}
    return _result(response, "Reordered the FX chain." if order else "Restored the default FX order.", order=native.get("order"))


@_tool()
def randomize_synth(instance_id: Id,
                    style: Annotated[Literal["any", "bass", "lead", "pad", "pluck", "keys", "fx"], Field(description=(
                        "Keeps envelopes, register, filter range and effects musical for this role; any = pick a role."))] = "any",
                    amount: Annotated[float, Field(ge=0, le=1, allow_inf_nan=False, description=(
                        "1 = a new sound; small values (0.1-0.3) nudge the current one (continuous values move that far "
                        "toward random targets, switches flip with that probability)."))] = 1,
                    groups: Annotated[list[Literal["osc", "filter", "env", "lfo", "matrix", "fx", "voice"]] | None, Field(
                        min_length=1, max_length=7, description="Only touch these sections (default: all).")] = None,
                    seed: Annotated[int | None, Field(strict=True, ge=1, le=2147483647, description="Repeatable result for the same seed and starting sound.")] = None) -> dict[str, Any]:
    """Constrained random sound for an afm_synth, as one undo step. Oscillator A always stays on, the matrix gets macro 1 ->
    filter cutoff and macro 2 -> A wavetable position plus 1-4 musical routes (amount >= 0.6), and the master level is
    balanced so a C-major triad peaks near -6 dBFS. Tuning, MPE, quality and custom tables are kept."""
    params: dict[str, Any] = {"instanceId": instance_id, "style": style, "amount": amount}
    if groups:
        if len(set(groups)) != len(groups):
            raise ValueError("Each group may appear only once")
        params["groups"] = list(groups)
    if seed is not None:
        params["seed"] = seed
    response = _mutate("plugin.synth_randomize", params)
    native = response.get("result") if isinstance(response.get("result"), dict) else {}
    return _result(response, f"Generated a {style} sound." if amount >= 1 else "Varied the sound.",
                   **{key: native[key] for key in ("seed", "style", "amount", "master") if key in native})


@_tool()
def match_synth_sound(instance_id: Id,
                      path: Annotated[HostPath | None, Field(description="A recording of one held note (WAV/AIFF/FLAC/MP3/OGG, at least 0.2 s).")] = None,
                      seconds: Annotated[float, Field(ge=.3, le=6, allow_inf_nan=False, description="How much of the recording to compare, from its onset.")] = 3,
                      evaluations: Annotated[int, Field(strict=True, ge=16, le=6000, description="Search budget (synth renders); ~2000 takes about 10 s.")] = 2000,
                      note: Annotated[int | None, Field(strict=True, ge=0, le=127, description="MIDI note of the recording; omit to detect it.")] = None,
                      seed: Annotated[int | None, Field(strict=True, ge=1, le=2147483647)] = None,
                      action: Annotated[Literal["start", "status", "cancel"], Field(description="start a match, read the status of the last one, or cancel it.")] = "start",
                      wait: Annotated[bool, Field(description="With start: wait until the match finishes (or timeout_seconds).")] = True,
                      timeout_seconds: Annotated[float, Field(gt=0, le=600, allow_inf_nan=False)] = 120) -> dict[str, Any]:
    """Sound matching for an afm_synth: search oscillators, filter, envelopes and switchable FX so one held note resembles the
    recording (spectral shape over time and loudness contour, pitch-normalised to the detected note). The search starts
    from the closest factory sounds and the init patch; the result is applied as one undo step when it finishes and the
    level is balanced to about -6 dBFS. distance is the matcher's error (lower is closer; startDistance = closest factory
    sound); holdSeconds is how long to hold the key to sound like the recording."""
    if action != "start":
        if path is not None:
            raise ValueError("path applies to action='start' only")
        status = _read("plugin.synth_match", {"instanceId": instance_id, "action": action})
        return {"ok": True, "status": status}
    if path is None:
        raise ValueError("path is required to start a match")
    params: dict[str, Any] = {"instanceId": instance_id, "action": "start", "path": path, "seconds": seconds, "evaluations": evaluations}
    if note is not None:
        params["note"] = note
    if seed is not None:
        params["seed"] = seed
    response = _mutate("plugin.synth_match", params)
    if not wait:
        return _result(response, "Matching in the background; call match_synth_sound action='status' for progress.")
    deadline = time.monotonic() + timeout_seconds
    status: dict[str, Any] = {}
    while True:
        status = _read("plugin.synth_match", {"instanceId": instance_id, "action": "status"}) or {}
        if (not status.get("running") and (status.get("applied") or status.get("error"))) or time.monotonic() >= deadline:
            break
        time.sleep(.25)
    if status.get("error"):
        raise RuntimeError(f"Sound matching failed: {status['error']}")
    done = not status.get("running")
    return _result(response, "Matched and applied the sound." if done and status.get("applied") else "Still matching; poll with action='status'.",
                   **{key: status[key] for key in ("distance", "startDistance", "startedFrom", "note", "frequency", "cents",
                                                   "holdSeconds", "evaluations", "progress", "applied") if key in status})


@_tool()
def load_multisample_instrument(instance_id: Id,
                                path: Annotated[HostPath | None, Field(description="An .sfz or .sf2 file on the host; omit to unload.")] = None,
                                program: Annotated[int, Field(strict=True, ge=0, le=65535, description="SF2 preset index from list_soundfont_presets (sorted by bank, program); 0 for SFZ.")] = 0,
                                wait: Annotated[bool, Field(description="Wait until the samples are loaded (or failed).")] = True,
                                timeout_seconds: Annotated[float, Field(gt=0, le=600, allow_inf_nan=False)] = 180) -> dict[str, Any]:
    """Load an SFZ or SF2 instrument into an afm_multisample (the AI for Music multisample player; add it with
    add_plugin builtin_type='afm_multisample'). The file path is saved with the project and the change is one undo step.
    Find instruments with list_multisample_library. Supported: velocity layers, key ranges, round robin, release
    triggers, loops, per-region envelopes and filters, keyswitches, sustain pedal, CC conditions; large samples stream
    from disk. Playing style is set with set_plugin_parameters (gain dB, transpose st, velocity x, ampMode 文件/自定义,
    attack/hold/decay/release ms, sustain %, attackScale/decayScale/releaseScale x, filter 文件/关闭/低通12/低通24/高通12/
    高通24/带通/陷波, cutoff Hz, resonance dB, brightness st, filterVelocity st, pedal, releaseTriggers, releaseGain dB,
    roundRobin 文件顺序/随机/关闭, startOffset ms, width x, interpolation) or a factory sound (list_sound_presets query='多采样')."""
    params: dict[str, Any] = {"instanceId": instance_id, "path": path or ""}
    if path and program:
        params["program"] = program
    response = _mutate("multisample.load", params)
    if not path:
        return _result(response, "Unloaded the instrument.")
    if not wait:
        return _result(response, "Loading the instrument; poll get_multisample_instrument for status.")
    deadline = time.monotonic() + timeout_seconds
    info: dict[str, Any] = {}
    while True:
        info = _read("multisample.get", {"instanceId": instance_id})
        if info.get("status") in ("ready", "error") or time.monotonic() >= deadline:
            break
        time.sleep(.2)
    status = info.get("status")
    if status == "error":
        raise RuntimeError(f"Could not load {path}: {info.get('error') or 'unknown error'}")
    instrument = info.get("instrument") or {}
    return _result(response, f"Loaded {instrument.get('name', path)}." if status == "ready" else "Still loading; poll get_multisample_instrument.",
                   status=status, instrument=instrument, problems=info.get("problems", [])[:10],
                   unsupported=info.get("unsupported", []), keyswitches=info.get("keyswitches", []))


@_tool()
def load_granular_source(instance_id: Id,
                         path: Annotated[HostPath | None, Field(description="An audio file on the host (WAV, AIFF, FLAC, MP3, OGG; the first 30 s); omit to drop it.")] = None) -> dict[str, Any]:
    """Import an audio file as the source of an afm_granular (the AI for Music granular texture instrument; add it with
    add_plugin builtin_type='afm_granular') and select it (source = 导入). The file is mixed to mono, resampled to the
    host rate and played with C4 as its root; the path is saved with the project and the change is one undo step.
    Shape the cloud with set_plugin_parameters (position %, scan %/s, spray %, size ms, density /s, jitter %, shape %,
    pitch st, detune cents, spread %, attack/release ms) or a factory sound (list_sound_presets query='颗粒纹理')."""
    response = _mutate("granular.load", {"instanceId": instance_id, "path": path or ""})
    if not path:
        return _result(response, "Dropped the imported audio.")
    if (response.get("result") or {}).get("loadError"):
        raise RuntimeError(f"Could not load {path}: {response['result']['loadError']}")
    seconds = (response.get("result") or {}).get("seconds")
    return _result(response, f"Imported {path} ({seconds:.1f} s) as the granular source." if isinstance(seconds, (int, float)) else f"Imported {path}.")


@_tool(annotations=READ_ONLY)
def get_multisample_instrument(instance_id: Id) -> dict[str, Any]:
    """Read an afm_multisample's instrument: status (empty/loading/ready/error), name, format, regions, memory, SF2 presets,
    keyswitches (key, label), controller labels, problems (missing samples) and unsupported opcodes, the per-key map
    [velocity layers, attack regions, release regions] and live key states."""
    return _read("multisample.get", {"instanceId": instance_id})


@_tool(annotations=READ_ONLY)
def list_multisample_library(folder: Annotated[HostPath | None, Field(description="Extra folder to scan besides <project root>/.runtime/instruments.")] = None,
                             query: Annotated[str | None, Field(min_length=1, max_length=200, description="Case-insensitive substring of the relative path.")] = None,
                             limit: Annotated[int, Field(strict=True, ge=1, le=2000)] = 200) -> dict[str, Any]:
    """List .sfz and .sf2 instruments in the instrument library (and an optional extra folder) for load_multisample_instrument."""
    params: dict[str, Any] = {"limit": limit}
    if folder:
        params["folder"] = folder
    if query:
        params["query"] = query
    return _read("multisample.library", params)


@_tool(annotations=READ_ONLY)
def list_soundfont_presets(path: HostPath) -> dict[str, Any]:
    """List the presets of an .sf2 file (index, name, bank, program) without loading it; pass index as program."""
    return _read("multisample.presets", {"path": path})


def _normalized(parameter: dict[str, Any], value: ParameterValue) -> float:
    """Map a unit value or choice label onto 0..1. Built-in AI for Music ranges are linear (JUCE NormalisableRange, skew 1)."""
    if value.normalized is not None:
        return value.normalized
    if value.choice is not None:
        choices = parameter.get("choices") or []
        if value.choice not in choices:
            raise ValueError(f"{value.parameter_id} has no option '{value.choice}'; choose one of: {', '.join(choices) or 'none'}")
        return choices.index(value.choice) / max(1, len(choices) - 1)
    low, high = parameter.get("minimum"), parameter.get("maximum")
    if low is None or high is None or high <= low:
        raise ValueError(f"{value.parameter_id} reports no unit range; set it with normalized 0..1 instead")
    if not low <= value.value <= high:
        unit = parameter.get("unit") or ""
        raise ValueError(f"{value.parameter_id} = {value.value:g} is outside {low:g}..{high:g} {unit}".rstrip())
    return (value.value - low) / (high - low)


async def _wait_job(job_id: str) -> dict[str, Any]:
    deadline = time.monotonic() + JOB_TIMEOUT_SECONDS
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError(f"Job {job_id} did not finish within {JOB_TIMEOUT_SECONDS:g}s; inspect get_project jobs before starting another render")
        try:
            status = await asyncio.wait_for(asyncio.to_thread(_read, "jobs.get", {"jobId": job_id}), timeout=remaining)
        except TimeoutError as error:
            raise TimeoutError(f"Timed out polling job {job_id}; inspect get_project jobs") from error
        if not status["running"]:
            result = status["result"]
            if not isinstance(result, dict) or not result.get("ok"):
                message = result.get("error", "Worker failed") if isinstance(result, dict) else "Worker returned no result"
                raise RuntimeError(f"Job {job_id}: {message}")
            return result
        await asyncio.sleep(min(JOB_POLL_SECONDS, max(0, deadline - time.monotonic())))


def _dbfs(amplitude: float) -> float | str:
    if not math.isfinite(amplitude) or amplitude < 0:
        raise ValueError("Render returned an invalid audio amplitude")
    return round(20 * math.log10(amplitude), 2) if amplitude else "-inf"


@_tool()
def export_stems(
    mode: Annotated[Literal["mix_stems", "tracks"], Field(description="mix_stems exports top-level channels before master processing, including groups and returns; tracks exports individual source channels with inserts and automation.")],
    start_beat: Beat | None = None,
    end_beat: Beat | None = None,
    track_ids: Annotated[list[TrackId] | None, Field(min_length=1, max_length=128, description="Optional track IDs. Omit for all channels eligible in this mode.")] = None,
    sample_rate: Literal[44100, 48000, 96000] = 48000,
    bit_depth: Literal[24, 32] | None = None,
    tail_seconds: TailSeconds = 0,
    include_mix: Annotated[bool, Field(strict=True)] = True,
    marker_id: Annotated[MarkerId | None, Field(description="Export the bounds of this range marker. Omit start_beat and end_beat.")] = None,
    chain_id: Annotated[ChainId | None, Field(description="Export this saved playback order. Omit marker and beat bounds.")] = None,
    scene_id: Annotated[SceneId | None, Field(description="Optional starting scene row to render with deterministic follow actions.")] = None,
    format: Literal["wav", "flac"] = "wav",
) -> dict[str, Any]:
    """Start aligned WAV/FLAC stems. Defaults: WAV 32-bit float; FLAC 24-bit PCM. Returns a job ID; poll get_stem_export."""
    bits = bit_depth if bit_depth is not None else (24 if format == "flac" else 32)
    if format == "flac" and bits != 24:
        raise ValueError("FLAC supports 24-bit PCM")
    if chain_id is not None and any(value is not None for value in (marker_id, scene_id, start_beat, end_beat)):
        raise ValueError("Choose chain_id or a render range")
    if scene_id is not None and marker_id is not None:
        raise ValueError("Choose scene_id or marker_id, not both")
    if marker_id is not None and (start_beat is not None or end_beat is not None):
        raise ValueError("Choose a range marker_id or explicit beat bounds")

    def prepare(state: dict[str, Any]) -> dict[str, Any]:
        fields: dict[str, Any] = {"mode": mode, "sampleRate": sample_rate,
                                  "bitDepth": bits, "format": format, "tailSeconds": tail_seconds, "includeMix": include_mix}
        if chain_id is not None:
            fields["chainId"] = chain_id
        elif marker_id is not None:
            fields["markerId"] = marker_id
        elif scene_id is not None:
            fields["sceneId"] = scene_id
            start = start_beat if start_beat is not None else 0
            if end_beat is not None:
                if end_beat <= start:
                    raise ValueError("end_beat must be greater than start_beat")
                fields.update(startBeat=start, endBeat=end_beat)
            elif start_beat is not None:
                fields["startBeat"] = start
        else:
            start = start_beat if start_beat is not None else 0
            end = end_beat if end_beat is not None else max(1, state["lengthBeats"])
            if end <= start:
                raise ValueError("end_beat must be greater than start_beat")
            fields.update(startBeat=start, endBeat=end)
        if track_ids is not None:
            fields["trackIds"] = list(dict.fromkeys(track_ids))
        return fields

    response = _mutate("render.stems", prepare)
    return _result(response, "Started stem export.", total_files=response["result"]["total"])


@_tool(annotations=READ_ONLY)
def get_stem_export(job_id: Id) -> dict[str, Any]:
    """Get stem export progress or the published folder, WAV paths, common start/length and format."""
    job = _read("jobs.get", {"jobId": job_id})
    if job["kind"] != "stems":
        raise ValueError("Use the job ID returned by export_stems")
    return {"job_id": job_id, "running": job["running"], "result": job["result"]}


@_tool()
def cancel_stem_export(job_id: Id) -> dict[str, Any]:
    """Cancel an unpublished stem batch and discard its temporary output."""
    return _result(_mutate("jobs.cancel", {"jobId": job_id}), "Cancelled stem export.", job_id=job_id)


@_tool()
async def render_and_analyze(start_beat: Beat | None = None, end_beat: Beat | None = None,
                             marker_id: MarkerId | None = None, chain_id: ChainId | None = None,
                             scene_id: SceneId | None = None, track_id: TrackId | None = None,
                             tail_seconds: TailSeconds = 0, format: Literal["wav", "flac"] = "wav",
                             sample_rate: Literal[44100, 48000, 96000] = 48000,
                             bit_depth: Literal[24, 32] = 24) -> dict[str, Any]:
    """Render a beat range, marker, scene or playback order to WAV (24 PCM/32 float) or FLAC (24 PCM), with peak/RMS dBFS. Tails apply to playback orders."""
    if format == "flac" and bit_depth != 24:
        raise ValueError("FLAC supports 24-bit PCM")
    if chain_id is not None and any(value is not None for value in (marker_id, scene_id, track_id, start_beat, end_beat)):
        raise ValueError("Choose chain_id or a render range")
    if scene_id is not None and marker_id is not None:
        raise ValueError("Choose scene_id or marker_id, not both")
    if track_id is not None and scene_id is None:
        raise ValueError("track_id on render_and_analyze requires scene_id")
    if chain_id is None and tail_seconds:
        raise ValueError("tail_seconds needs a playback order")
    if marker_id is not None and (start_beat is not None or end_beat is not None):
        raise ValueError("Choose a range marker_id or explicit beat bounds")
    rendered_range: dict[str, Any] = {}

    def prepare_range(state: dict[str, Any]) -> dict[str, Any]:
        if chain_id is not None:
            return {"chainId": chain_id, "tailSeconds": tail_seconds}
        if marker_id is not None:
            marker = next((m for m in state.get("markers", []) if m["id"] == marker_id), None)
            if marker is None or marker["endBeat"] is None:
                raise ValueError("Choose a marker_id with a start and end")
            rendered_range.update(start_beat=marker["startBeat"], end_beat=marker["endBeat"])
            return {"markerId": marker_id}
        if scene_id is not None:
            fields: dict[str, Any] = {"sceneId": scene_id}
            if track_id is not None:
                fields["trackId"] = track_id
            start = 0.0 if start_beat is None else start_beat
            rendered_range["scene_id"] = scene_id
            rendered_range["start_beat"] = start
            if end_beat is not None:
                if end_beat <= start:
                    raise ValueError("Render end_beat must be greater than start_beat")
                rendered_range["end_beat"] = end_beat
                fields.update(startBeat=start, endBeat=end_beat)
            elif start_beat is not None:
                fields["startBeat"] = start
            return fields
        start = 0.0 if start_beat is None else start_beat
        end = state["lengthBeats"] if end_beat is None else end_beat
        if end <= start:
            raise ValueError("Render end_beat must be greater than start_beat; specify an end for an empty project")
        rendered_range.update({"start_beat": start, "end_beat": end})
        return {"startBeat": start, "endBeat": end}

    def prepare(state: dict[str, Any]) -> dict[str, Any]:
        return {**prepare_range(state), "format": format, "sampleRate": sample_rate, "bitDepth": bit_depth}

    response = await asyncio.to_thread(_mutate, "render.start", prepare)
    job_id = response["result"]["jobId"]
    rendered = await _wait_job(job_id)
    return _result(response, "Rendered and analyzed audio.", job_id=job_id, path=rendered["path"],
                   format=rendered["audioFormat"], sample_rate=rendered["sampleRate"], bit_depth=rendered["bitDepth"],
                   peak_dbfs=_dbfs(rendered["peak"]), rms_dbfs=_dbfs(rendered["rms"]),
                   **({"chain_id": chain_id} if chain_id is not None else rendered_range))


@_tool()
def edit_history(action: Annotated[Literal["undo", "redo"], Field(description="Undo or redo one native transaction.")]) -> dict[str, Any]:
    """Undo or redo one native edit; report whether an action was available."""
    response = _mutate(f"edit.{action}", {})
    applied = bool(response["result"])
    return _result(response, f"{action.capitalize()} applied." if applied else f"Nothing to {action}.", applied=applied)


@_tool()
def save_project() -> dict[str, Any]:
    """Save the current project to disk and return its path."""
    return _result(_mutate("project.save", {}), "Saved project.")



@_tool(name="midi_map.list", annotations=READ_ONLY)
def list_midi_maps() -> dict[str, Any]:
    """List project/global MIDI mappings, missing targets, conflicts, pickup direction and learning status. Project sources override global sources."""
    return _read("midi_map.list")


@_tool(name="midi_map.create")
def create_midi_map(mapping: MidiMappingInput) -> dict[str, Any]:
    """Create a MIDI mapping. Defaults: project scope, pickup, consume messages, linear curve (volume is linear in dB), 500 ms gesture timeout."""
    return _mutate("midi_map.create", mapping.model_dump(by_alias=True, exclude_none=True))


@_tool(name="midi_map.update")
def update_midi_map(mapping_id: Id, changes: MidiMappingPatch) -> dict[str, Any]:
    """Edit a mapping's source, target or behavior. Set scope=global to move it to settings. Discover stable target IDs before editing."""
    return _mutate("midi_map.update", {"id": mapping_id, **changes.model_dump(by_alias=True, exclude_none=True, exclude_unset=True)})


@_tool(name="midi_map.delete")
def delete_midi_map(mapping_id: Id) -> dict[str, Any]:
    """Delete one MIDI mapping by its ID."""
    return _mutate("midi_map.delete", {"id": mapping_id})


@_tool(name="midi_map.learn")
def learn_midi_map(target: MidiTarget | None = None, options: MidiOptions | None = None, cancel: bool = False) -> dict[str, Any]:
    """Start or cancel learning on enabled MIDI ports. Move the control both directions to classify a relative encoder. Read midi_map.list after the 250 ms idle recognition window. Ambiguous patterns can be edited manually."""
    if cancel:
        return _check(_send("midi_map.learn", {"cancel": True}), "midi_map.learn")
    if target is None:
        raise ValueError("A target is required to start MIDI learning")
    payload = (options or MidiOptions()).model_dump(by_alias=True, exclude_none=True)
    payload["target"] = target.model_dump(by_alias=True, exclude_none=True)
    return _check(_send("midi_map.learn", payload), "midi_map.learn")


@_tool(name="midi_map.set_enabled")
def set_midi_map_enabled(mapping_id: Id, enabled: bool) -> dict[str, Any]:
    """Temporarily enable/disable a mapping without deleting it. Disabled project sources let a matching global source take over."""
    return _mutate("midi_map.set_enabled", {"id": mapping_id, "enabled": enabled})


PitchBlobIds = Annotated[list[Id], Field(min_length=1, max_length=10000)]
PitchMergeIds = Annotated[list[Id], Field(min_length=2, max_length=10000)]
PitchCents = Annotated[float, Field(strict=True, ge=-2400, le=2400, allow_inf_nan=False)]
PitchStrength = Annotated[float, Field(strict=True, ge=0, le=1, allow_inf_nan=False)]
PitchVibrato = Annotated[float, Field(strict=True, ge=0, le=2, allow_inf_nan=False)]
PitchFormant = Annotated[float, Field(strict=True, ge=-24, le=24, allow_inf_nan=False)]


@_tool(name="pitch.analyze")
def analyze_vocal_pitch(clip_id: Id) -> dict[str, Any]:
    """Detect source-relative pYIN note blobs in a background job. Poll get_analysis_job for completion."""
    return _mutate("pitch.analyze", {"clipId": clip_id})


@_tool(name="pitch.get", annotations=READ_ONLY)
def get_vocal_pitch(clip_id: Id) -> dict[str, Any]:
    """Read note curves, edits, cache readiness and monophonic/polyphonic warning."""
    return _read("pitch.get", {"clipId": clip_id})


@_tool(name="pitch.edit")
def edit_vocal_pitch(clip_id: Id, blob_ids: PitchBlobIds, transpose_cents: PitchCents | None = None,
                     drift_strength: PitchStrength | None = None, vibrato_scale: PitchVibrato | None = None,
                     formant_semitones: PitchFormant | None = None, preserve_formants: bool | None = None,
                     target_first_seconds: SourceSeconds | None = None, target_end_seconds: SourceSeconds | None = None) -> dict[str, Any]:
    """Set absolute note edits in one undo step. Time targets use source-file seconds. Returns a cache job."""
    params = {"clipId": clip_id, "blobIds": blob_ids}
    for key, value in [("transposeCents", transpose_cents), ("driftStrength", drift_strength),
                       ("vibratoScale", vibrato_scale), ("formantSemitones", formant_semitones),
                       ("preserveFormants", preserve_formants), ("targetFirstSeconds", target_first_seconds),
                       ("targetEndSeconds", target_end_seconds)]:
        if value is not None:
            params[key] = value
    if len(params) == 2:
        raise ValueError("Choose a pitch edit parameter")
    return _mutate("pitch.edit", params)


@_tool(name="pitch.quantize")
def quantize_vocal_pitch(clip_id: Id, strength: PitchStrength = 1., blob_ids: PitchBlobIds | None = None) -> dict[str, Any]:
    """Quantize selected or all note centres to the current project scale. Half strength applies half the correction."""
    return _mutate("pitch.quantize", {"clipId": clip_id, "strength": strength, **({"blobIds": blob_ids} if blob_ids is not None else {})})


@_tool(name="pitch.split")
def split_vocal_note(clip_id: Id, blob_id: Id, source_seconds: SourceSeconds) -> dict[str, Any]:
    """Split one note blob at a source-relative time, preserving its current pitch and time edits."""
    return _mutate("pitch.split", {"clipId": clip_id, "blobId": blob_id, "sourceSeconds": source_seconds})


@_tool(name="pitch.merge")
def merge_vocal_notes(clip_id: Id, blob_ids: PitchMergeIds) -> dict[str, Any]:
    """Merge adjacent blobs while retaining their curves and time anchors."""
    return _mutate("pitch.merge", {"clipId": clip_id, "blobIds": blob_ids})


@_tool(name="pitch.reset")
def reset_vocal_pitch(clip_id: Id, blob_ids: PitchBlobIds | None = None) -> dict[str, Any]:
    """Reset selected notes or every note. A complete reset restores original audio samples."""
    return _mutate("pitch.reset", {"clipId": clip_id, **({"blobIds": blob_ids} if blob_ids is not None else {})})


@_tool(name="pitch.bounce")
def bounce_vocal_pitch(clip_id: Id) -> dict[str, Any]:
    """Solidify the current pitch render to a new managed WAV and retain the original asset for undo."""
    return _mutate("pitch.bounce", {"clipId": clip_id})


@_tool(name="pitch.render")
def render_vocal_pitch(clip_id: Id) -> dict[str, Any]:
    """Rebuild the managed background pitch cache from saved parameters."""
    return _mutate("pitch.render", {"clipId": clip_id})


@_tool(name="pitch.cancel", annotations=READ_ONLY)
def cancel_vocal_pitch(job_id: Id) -> dict[str, Any]:
    """Cancel an owned pitch worker. Saved parameters remain available for another render."""
    return _read("pitch.cancel", {"jobId": job_id})


@_tool(name="stems.separate")
def separate_audio_stems(clip_id: Id, mode: Literal["four", "vocals", "instrumental"] | None = None,
                         quality: Literal["fast", "high"] = "fast", lossless: bool = True,
                         tier: Literal["fast", "quality", "vocals"] | None = None) -> dict[str, Any]:
    """Separate the visible audio clip locally. Fast and quality use SCNet and SCNet-large INT8.
    The vocals tier uses Kim Mel-Band RoFormer, requires an explicit model download, and defaults to vocals mode.
    Poll stems.status. Completion creates aligned Assets and an organizational folder, mutes the original,
    and is one undo step. Lossless puts the residual into other/accompaniment. Cancel leaves no partial tracks.
    """
    params = {"clipId": clip_id, "quality": quality, "lossless": lossless}
    if tier is not None:
        params["tier"] = tier
    if mode is not None or tier != "vocals":
        params["mode"] = "four" if mode is None else mode
    return _mutate("stems.separate", params)


@_tool(name="stems.models_status", annotations=READ_ONLY)
def get_stem_models() -> dict[str, Any]:
    """List stem models, download sizes and availability, and estimated seconds per minute of audio."""
    return _read("stems.models_status", {})


@_tool(name="stems.model_download")
def download_stem_model(id: Id) -> dict[str, Any]:
    """Explicitly download or resume an optional model. This transfers data to workspace Models.
    Poll stems.status for progress and SHA-256 verification, or use stems.cancel to stop the transfer.
    """
    return _read("stems.model_download", {"id": id})


@_tool(name="stems.status", annotations=READ_ONLY)
def get_stem_separation(job_id: Id) -> dict[str, Any]:
    """Read progress and results for a separation or model download."""
    return _read("stems.status", {"jobId": job_id})


@_tool(name="stems.cancel", annotations=READ_ONLY)
def cancel_stem_separation(job_id: Id) -> dict[str, Any]:
    """Cancel a running separation or model download. A partial download can be resumed."""
    return {"job_id": job_id, "cancelled": bool(_read("stems.cancel", {"jobId": job_id}))}


@_tool(name="analysis.audio_to_midi", annotations=READ_ONLY)
def analyze_audio_to_midi(clip_id: Id, mode: Literal["melody", "harmony", "drums"] = "melody", pitch_bends: bool = False,
                         sensitivity: AnalysisSensitivity = .5) -> dict[str, Any]:
    """Start native background transcription. Melody uses pYIN; harmony uses local Basic Pitch with onset-aware harmonic filtering and sensitivity (default .5); drums use multiband attacks. Poll jobId then explicitly apply. Original audio stays intact."""
    params = {"clipId": clip_id, "mode": mode, "pitchBends": pitch_bends}
    if mode == "harmony": params["sensitivity"] = sensitivity
    return _read("analysis.audio_to_midi", params)


@_tool(name="analysis.tempo", annotations=READ_ONLY)
def analyze_audio_tempo(clip_id: Id) -> dict[str, Any]:
    """Start constant-tempo analysis. Result has preferred and half/double BPM and first beat in clip-relative seconds. No project edits."""
    return _read("analysis.tempo", {"clipId": clip_id})


@_tool(name="tempo.detect_curve", annotations=READ_ONLY)
def detect_tempo_curve(clip_id: Id,
                       beats_per_bar: Annotated[int | None, Field(strict=True, ge=1, le=32)] = None) -> dict[str, Any]:
    """Analyze a free audio or MIDI performance in an isolated background worker. Returns jobId for get_analysis_job. The completed result contains every beat in clip-relative seconds, first downbeat index, meter and confidence. Leaves the project untouched."""
    params: dict[str, Any] = {"clipId": clip_id}
    if beats_per_bar is not None:
        params["beatsPerBar"] = beats_per_bar
    return _read("tempo.detect_curve", params)


@_tool(name="tempo.adapt_to_clip")
def adapt_tempo_to_clip(clip_id: Id, job_id: Id | None = None,
                        other_content: Literal["time", "bars"] = "time") -> dict[str, Any]:
    """Apply a completed Smart Tempo job or a saved corrected curve. Generates a variable project tempo map and aligns bar lines with the performance downbeats. Keeps the source performance at its original absolute times. Other clips default to absolute time with preserved MIDI event timing. Choose bars explicitly to retain their musical positions. One undo step."""
    params: dict[str, Any] = {"clipId": clip_id, "otherContent": other_content}
    if job_id is not None:
        params["jobId"] = job_id
    return _mutate("tempo.adapt_to_clip", params)


@_tool(name="tempo.conform_clip")
def conform_tempo_clip(clip_id: Id, job_id: Id | None = None,
                       target_beat: Beat | None = None) -> dict[str, Any]:
    """Conform a free audio or MIDI performance to the existing project beat grid using its completed Smart Tempo job or saved corrections. Audio uses pitch-preserving Warp anchors at every beat. MIDI maps notes, controllers and SysEx events through the same piecewise timing curve. target_beat optionally sets the first detected beat. One undo step."""
    params: dict[str, Any] = {"clipId": clip_id}
    if job_id is not None:
        params["jobId"] = job_id
    if target_beat is not None:
        params["targetBeat"] = target_beat
    return _mutate("tempo.conform_clip", params)


@_tool(name="analysis.key", annotations=READ_ONLY)
def analyze_audio_key(clip_id: Id) -> dict[str, Any]:
    """Start HPCP/Krumhansl-Schmuckler key analysis. Result ranks three major/minor keys; no project edits."""
    return _read("analysis.key", {"clipId": clip_id})


@_tool(annotations=READ_ONLY)
def get_analysis_job(job_id: Id) -> dict[str, Any]:
    """Read progress, running state, result, and seconds per minute for an analysis job."""
    return _read("jobs.get", {"jobId": job_id})


@_tool()
def cancel_audio_analysis(job_id: Id) -> dict[str, Any]:
    """Cancel only this owned analysis worker; completed/unknown jobs are rejected. Does not edit musical content."""
    return _read("analysis.cancel", {"jobId": job_id})


@_tool(name="analysis.apply_midi")
def apply_audio_midi(job_id: Id) -> dict[str, Any]:
    """Apply completed transcription to a new MIDI instrument track in one undo step. Changed source/project and duplicate application are rejected."""
    return _mutate("analysis.apply_midi", {"jobId": job_id})


@_tool(name="analysis.apply_tempo")
def apply_audio_tempo(job_id: Id, candidate: Literal[0, 1] = 0, action: Literal["project", "stretch"] = "project") -> dict[str, Any]:
    """Apply selected BPM to project tempo, or stretch the source clip and align its detected first beat to project grid. One undo step."""
    return _mutate("analysis.apply_tempo", {"jobId": job_id, "candidate": candidate, "action": action})


@_tool(name="analysis.apply_key")
def apply_audio_key(job_id: Id, candidate: Literal[0, 1, 2] = 0) -> dict[str, Any]:
    """Apply one of three detected keys through project.key. Piano-roll scale settings follow the project key; one undo step."""
    return _mutate("analysis.apply_key", {"jobId": job_id, "candidate": candidate})


@_tool(name="ara.plugins", annotations=READ_ONLY)
def list_ara_plugins() -> dict[str, Any]:
    """List scanned ARA2-capable VST3 plugins and the host SDK version. ARA clip processors run in the main process."""
    return _read("ara.plugins", {})


@_tool(name="ara.get", annotations=READ_ONLY)
def get_clip_ara(clip_id: Id) -> dict[str, Any]:
    """Read clip ARA binding, actual source access, reported analysis, submitted playback regions and errors."""
    return _read("ara.get", {"clipId": clip_id})


@_tool(name="ara.enable")
def enable_clip_ara(clip_id: Id, plugin_id: Id) -> dict[str, Any]:
    """Enable a scanned ARA2 VST3 on one audio clip in one undo step. The processor runs in the main process."""
    return _mutate("ara.enable", {"clipId": clip_id, "pluginId": plugin_id})


@_tool(name="ara.disable")
def disable_clip_ara(clip_id: Id) -> dict[str, Any]:
    """Disable clip ARA and preserve its document and processor state for undo and re-enabling."""
    return _mutate("ara.disable", {"clipId": clip_id})


@_tool(name="ara.editor")
def show_clip_ara_editor(clip_id: Id, visible: bool) -> dict[str, Any]:
    """Open or close the enabled clip ARA editor. Close a briefly inspected editor when verification is finished."""
    return _mutate("ara.editor", {"clipId": clip_id, "visible": visible})


def _player_settings(*, style: PlayerStyle | None = None, complexity: PlayerUnit | None = None,
                     energy: PlayerUnit | None = None, fill: PlayerUnit | None = None,
                     swing: PlayerSwing | None = None, humanize: PlayerUnit | None = None,
                     seed: PlayerSeed | None = None, pieces: PlayerPieces | None = None,
                     low: PlayerPitch | None = None, high: PlayerPitch | None = None,
                     follow_kick: PlayerStrictBool | None = None, texture: PlayerTexture | None = None,
                     groove_track_id: PlayerReferenceId | None = None, groove_id: PlayerReferenceId | None = None,
                     groove_amount: PlayerUnit | None = None, kick_track_id: PlayerReferenceId | None = None) -> dict[str, Any]:
    low_pitch = parse_note_pitch(low) if low is not None else None
    high_pitch = parse_note_pitch(high) if high is not None else None
    if low_pitch is not None and high_pitch is not None and high_pitch < low_pitch:
        raise ValueError("high must be greater than or equal to low")
    if groove_track_id and groove_id:
        raise ValueError("Choose groove_track_id or groove_id, not both")
    params: dict[str, Any] = {}
    for key, value in [
        ("style", style), ("complexity", complexity), ("energy", energy), ("fill", fill),
        ("swing", swing), ("humanize", humanize), ("seed", seed), ("low", low_pitch), ("high", high_pitch),
        ("followKick", follow_kick), ("texture", texture), ("grooveTrackId", groove_track_id),
        ("grooveId", groove_id), ("grooveAmount", groove_amount), ("kickTrackId", kick_track_id),
    ]:
        if value is not None:
            params[key] = value
    if pieces is not None:
        params["pieces"] = pieces.model_dump(by_alias=True, exclude_none=True)
    return params


@_tool(name="players.list", annotations=READ_ONLY)
def list_players() -> dict[str, Any]:
    """List active and frozen AI session-player clips with diagnostics, plus the eight built-in style definitions."""
    return _read("players.list")


@_tool(name="players.create")
def create_player(kind: PlayerKind, track_id: TrackId | None = None, start_beat: PlayerStartBeat | None = None,
                  length_beats: PlayerLengthBeats | None = None, name: Name | None = None,
                  style: PlayerStyle | None = None, complexity: PlayerUnit | None = None,
                  energy: PlayerUnit | None = None, fill: PlayerUnit | None = None,
                  swing: PlayerSwing | None = None, humanize: PlayerUnit | None = None,
                  seed: PlayerSeed | None = None, pieces: PlayerPieces | None = None,
                  low: PlayerPitch | None = None, high: PlayerPitch | None = None,
                  follow_kick: PlayerStrictBool | None = None, texture: PlayerTexture | None = None,
                  groove_track_id: PlayerReferenceId | None = None, groove_id: PlayerReferenceId | None = None,
                  groove_amount: PlayerUnit | None = None, kick_track_id: PlayerReferenceId | None = None) -> dict[str, Any]:
    """Create a linked drummer, bass or keyboard AI player clip in one undo step. Omit track_id to create a synthesized drum kit or FourOsc bass/electric-keyboard track."""
    params: dict[str, Any] = {"kind": kind}
    for key, value in (("trackId", track_id), ("startBeat", start_beat), ("lengthBeats", length_beats), ("name", name)):
        if value is not None:
            params[key] = value
    params.update(_player_settings(style=style, complexity=complexity, energy=energy, fill=fill, swing=swing,
                                   humanize=humanize, seed=seed, pieces=pieces, low=low, high=high,
                                   follow_kick=follow_kick, texture=texture, groove_track_id=groove_track_id,
                                   groove_id=groove_id, groove_amount=groove_amount, kick_track_id=kick_track_id))
    return _mutate("players.create", params)


@_tool(name="players.set")
def set_player(clip_id: Id, style: PlayerStyle | None = None, complexity: PlayerUnit | None = None,
               energy: PlayerUnit | None = None, fill: PlayerUnit | None = None,
               swing: PlayerSwing | None = None, humanize: PlayerUnit | None = None,
               seed: PlayerSeed | None = None, pieces: PlayerPieces | None = None,
               low: PlayerPitch | None = None, high: PlayerPitch | None = None,
               follow_kick: PlayerStrictBool | None = None, texture: PlayerTexture | None = None,
               groove_track_id: PlayerReferenceId | None = None, groove_id: PlayerReferenceId | None = None,
               groove_amount: PlayerUnit | None = None, kick_track_id: PlayerReferenceId | None = None) -> dict[str, Any]:
    """Update settings of an existing AI player clip and regenerate invalidated bars in one undo step. Pass empty strings to clear reference IDs."""
    settings = _player_settings(style=style, complexity=complexity, energy=energy, fill=fill, swing=swing,
                                humanize=humanize, seed=seed, pieces=pieces, low=low, high=high,
                                follow_kick=follow_kick, texture=texture, groove_track_id=groove_track_id,
                                groove_id=groove_id, groove_amount=groove_amount, kick_track_id=kick_track_id)
    if not settings:
        raise ValueError("Choose at least one player setting to update")
    return _mutate("players.set", {"clipId": clip_id, **settings})


@_tool(name="players.regenerate")
def regenerate_player(clip_id: Id) -> dict[str, Any]:
    """Advance an AI player clip's unsigned 32-bit seed and regenerate a new deterministic variation in one undo step."""
    return _mutate("players.regenerate", {"clipId": clip_id})


@_tool(name="players.convert")
def convert_player_to_midi(clip_id: Id) -> dict[str, Any]:
    """Detach the AI player link while preserving its exact native MIDI note sequence for manual editing in one undo step."""
    return _mutate("players.convert", {"clipId": clip_id})


@_tool(name="players.generate")
def generate_player_clip(clip_id: Id, kind: PlayerKind, style: PlayerStyle | None = None,
                         complexity: PlayerUnit | None = None, energy: PlayerUnit | None = None,
                         fill: PlayerUnit | None = None, swing: PlayerSwing | None = None,
                         humanize: PlayerUnit | None = None, seed: PlayerSeed | None = None,
                         pieces: PlayerPieces | None = None, low: PlayerPitch | None = None,
                         high: PlayerPitch | None = None, follow_kick: PlayerStrictBool | None = None,
                         texture: PlayerTexture | None = None, groove_track_id: PlayerReferenceId | None = None,
                         groove_id: PlayerReferenceId | None = None, groove_amount: PlayerUnit | None = None,
                         kick_track_id: PlayerReferenceId | None = None) -> dict[str, Any]:
    """Generate drummer, bass or keyboard notes once into an existing ordinary non-looped instrument MIDI clip in one undo step."""
    settings = _player_settings(style=style, complexity=complexity, energy=energy, fill=fill, swing=swing,
                                humanize=humanize, seed=seed, pieces=pieces, low=low, high=high,
                                follow_kick=follow_kick, texture=texture, groove_track_id=groove_track_id,
                                groove_id=groove_id, groove_amount=groove_amount, kick_track_id=kick_track_id)
    return _mutate("players.generate", {"clipId": clip_id, "kind": kind, **settings})


@_tool(name="track.polarity", annotations=ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False))
def set_track_polarity(track_id: MixTrackId, inverted: PlayerStrictBool) -> dict[str, Any]:
    """Invert (180 degrees) or restore channel polarity on any track or 'master' in one undo step."""
    response = _mutate("track.polarity", {"trackId": track_id, "inverted": inverted})
    return _result(response, f"{'Inverted' if inverted else 'Restored'} polarity on {track_id}",
                   polarity_inverted=response["result"]["polarityInverted"])


@_tool(name="mix.analyze", annotations=READ_ONLY)
def analyze_mix(goal: MixGoal = "balanced", ceiling_dbtp: MixCeilingDbTp = -1.0,
                target_loudness_lufs: MixTargetLoudnessLufs | None = None,
                reference_path: HostPath | None = None, reference_clip_id: Id | None = None,
                track_ids: Annotated[list[TrackId], Field(min_length=1, max_length=64)] | None = None,
                roles: dict[TrackId, MixTrackRole] | None = None,
                start_beat: Beat | None = None, end_beat: Beat | None = None,
                max_evaluations: Annotated[int, Field(strict=True, ge=16, le=256)] = 192,
                seed: PlayerSeed | None = None) -> dict[str, Any]:
    """Start background post-insert/pre-fader stem analysis and white-box mixing/mastering optimization. Poll with jobs.get or mix.get_plan; cancel with cancel_export_job."""
    if reference_path is not None and reference_clip_id is not None:
        raise ValueError("Choose reference_path or reference_clip_id, not both")
    if (start_beat is not None) != (end_beat is not None):
        raise ValueError("Supply both start_beat and end_beat, or omit both")
    if start_beat is not None and end_beat is not None and end_beat < start_beat + 0.25:
        raise ValueError("end_beat must be at least 0.25 beats after start_beat")
    params: dict[str, Any] = {
        "goal": goal,
        "ceilingDbTp": ceiling_dbtp,
        "maxEvaluations": max_evaluations,
    }
    if target_loudness_lufs is not None:
        params["targetLoudnessLufs"] = target_loudness_lufs
    if reference_path is not None:
        params["referencePath"] = reference_path
    if reference_clip_id is not None:
        params["referenceClipId"] = reference_clip_id
    if track_ids is not None:
        params["trackIds"] = track_ids
    if roles is not None:
        params["roles"] = roles
    if start_beat is not None and end_beat is not None:
        params["startBeat"] = start_beat
    if start_beat is not None and end_beat is not None:
        params["endBeat"] = end_beat
    if seed is not None:
        params["seed"] = seed
    return _read("mix.analyze", params)


@_tool(name="mix.get_plan", annotations=READ_ONLY)
def get_mix_plan(job_id: Id | None = None) -> dict[str, Any]:
    """Read the latest or specified white-box MixPlan, diagnostics, before/after LUFS & dBTP metrics, holdout validation, and staleness state."""
    return _read("mix.get_plan", {"jobId": job_id} if job_id is not None else {})


@_tool(name="mix.audition", annotations=ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False))
def audition_mix(mode: MixAuditionMode = "after", loudness_match: PlayerStrictBool = True,
                 restart: PlayerStrictBool = False, job_id: Id | None = None) -> dict[str, Any]:
    """Audition cached 'before', 'after', or 'reference' audio with fixed static loudness matching and 15 ms clickless crossfade, or pass mode='off' to stop. Does not edit project state or undo history."""
    if mode == "off":
        return _mutate("mix.audition_stop", {})["result"]
    params: dict[str, Any] = {"mode": mode, "loudnessMatch": loudness_match, "restart": restart}
    if job_id is not None:
        params["jobId"] = job_id
    return _mutate("mix.audition", params)["result"]


@_tool(name="mix.apply", annotations=ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False))
def apply_mix_plan(job_id: Id | None = None,
                   change_ids: Annotated[list[Id], Field(min_length=1, max_length=512)] | None = None) -> dict[str, Any]:
    """Apply all or selected changeIds from a completed white-box MixPlan onto native mixer controls and built-in DSP devices in a single undoable step. Rejects stale plans if the project changed since analysis."""
    params: dict[str, Any] = {}
    if job_id is not None:
        params["jobId"] = job_id
    if change_ids is not None:
        params["changeIds"] = change_ids
    response = _mutate("mix.apply", params)
    return _result(response, "Applied intelligent mix plan",
                   applied_changes=response["result"]["appliedChanges"],
                   inserted_devices=response["result"]["insertedDevices"])


def _pattern_note(note: dict[str, Any]) -> dict[str, Any]:
    item: dict[str, Any] = {
        "pitch": note["pitch"],
        "start_beat": note["startBeat"],
        "length_beats": note["lengthBeats"],
        "velocity": note["velocity"],
    }
    if "noteId" in note:
        item["note_id"] = note["noteId"]
    if note.get("muted"):
        item["muted"] = True
    if "chance" in note:
        item["chance"] = note["chance"]
    if "velocityRange" in note:
        item["velocity_range"] = note["velocityRange"]
    if "originalTiming" in note:
        orig = note["originalTiming"]
        item["original_timing"] = {
            "start_beat": orig["startBeat"],
            "length_beats": orig["lengthBeats"],
        }
    return item


def _multi_pattern(pattern: dict[str, Any]) -> dict[str, Any]:
    lanes = []
    for lane in pattern.get("lanes", []):
        entry: dict[str, Any] = {"track_id": lane["trackId"]}
        if "notes" in lane:
            entry["notes"] = [_pattern_note(note) for note in lane["notes"]]
        else:
            entry["note_count"] = lane["noteCount"]
        lanes.append(entry)
    return {
        "id": pattern["id"],
        "name": pattern["name"],
        "color": pattern["color"],
        "length_beats": pattern["lengthBeats"],
        "lanes": lanes,
        "instance_count": pattern["instanceCount"],
    }


@_tool(name="pattern.get", annotations=READ_ONLY)
def get_multi_patterns(pattern_id: MultiPatternId | None = None) -> dict[str, Any]:
    """List cross-track patterns with lane note counts and placement counts, or pass pattern_id to read every lane's relative quarter-note MIDI notes."""
    params = {"patternId": pattern_id} if pattern_id is not None else {}
    response = _check(_send("pattern.get", params), "pattern.get")
    result = response["result"]
    if pattern_id is not None:
        return {"revision": response["revision"], "pattern": _multi_pattern(result)}
    return {"revision": response["revision"], "patterns": [_multi_pattern(item) for item in result]}


@_tool(name="pattern.save")
def save_multi_pattern(
    pattern_id: MultiPatternId | None = None,
    name: PatternName | None = None,
    color: Color | None = None,
    length_beats: PatternLengthBeats | None = None,
    lanes: Annotated[list[PatternLaneInput] | None, Field(max_length=128)] = None,
) -> dict[str, Any]:
    """Create or update a cross-track pattern in one undo step. Supplying lanes replaces the pattern's lane set and atomically adds/updates/removes linked clips across all timeline and scene placements."""
    params: dict[str, Any] = {}
    if pattern_id is not None:
        params["patternId"] = pattern_id
    if name is not None:
        params["name"] = name
    if color is not None:
        params["color"] = color
    if length_beats is not None:
        params["lengthBeats"] = length_beats
    if lanes is not None:
        if len({lane.track_id for lane in lanes}) != len(lanes):
            raise ValueError("Pattern cannot contain duplicate lanes for the same track")
        native_lanes = [lane.native() for lane in lanes]
        if length_beats is not None or pattern_id is None:
            limit = length_beats if length_beats is not None else 16.0
            for lane_payload in native_lanes:
                _validate_notes(lane_payload["notes"], limit)
        params["lanes"] = native_lanes
    response = _mutate("pattern.save", params)
    result = response["result"]
    return _result(response, "Saved pattern.", pattern_id=result["id"], pattern=_multi_pattern(result))


@_tool(name="pattern.lane_set")
def set_multi_pattern_lane(
    pattern_id: MultiPatternId,
    track_id: TrackId,
    notes: Notes,
    midi_channel: MidiChannel | None = None,
) -> dict[str, Any]:
    """Add or replace one instrument track's lane in a cross-track pattern and synchronize all existing timeline and scene placements in one undo step."""
    native_notes = [note.native() for note in notes]
    params: dict[str, Any] = {"patternId": pattern_id, "trackId": track_id, "notes": native_notes}
    if midi_channel is not None:
        params["midiChannel"] = midi_channel
    response = _mutate("pattern.lane_set", params)
    result = response["result"]
    return _result(response, "Updated pattern lane.", pattern_id=result["id"], track_id=track_id, pattern=_multi_pattern(result))


@_tool(name="pattern.lane_remove")
def remove_multi_pattern_lane(pattern_id: MultiPatternId, track_id: TrackId) -> dict[str, Any]:
    """Remove an instrument track's lane from a cross-track pattern and delete that track's linked clips across all placements in one undo step."""
    response = _mutate("pattern.lane_remove", {"patternId": pattern_id, "trackId": track_id})
    result = response["result"]
    return _result(response, "Removed pattern lane.", pattern_id=result["id"], track_id=track_id, pattern=_multi_pattern(result))


@_tool(name="pattern.place")
def place_multi_pattern(
    pattern_id: MultiPatternId,
    start_beat: PatternBeat | None = None,
    scene_id: SceneId | None = None,
    loop: PlayerStrictBool = True,
) -> dict[str, Any]:
    """Place a cross-track pattern at a timeline start_beat or into a scene_id row, creating one linked MIDI clip per lane sharing a new instance_id in one undo step."""
    if (start_beat is None) == (scene_id is None):
        raise ValueError("Choose either start_beat or scene_id to place the pattern")
    params: dict[str, Any] = {"patternId": pattern_id}
    if start_beat is not None:
        params["startBeat"] = start_beat
    else:
        params["sceneId"] = scene_id
        params["loop"] = loop
    response = _mutate("pattern.place", params)
    result = response["result"]
    details: dict[str, Any] = {"pattern_id": result["patternId"], "length_beats": result["lengthBeats"]}
    if "startBeat" in result:
        details["start_beat"] = result["startBeat"]
    if "sceneId" in result:
        details["scene_id"] = result["sceneId"]
    return _result(response, "Placed pattern.", **details)


@_tool(name="pattern.move_instance")
def move_multi_pattern_instance(instance_id: PatternInstanceId, start_beat: PatternBeat) -> dict[str, Any]:
    """Move all lane clips of a timeline pattern placement together to start_beat in one undo step, preserving trimmed length and source offset."""
    response = _mutate("pattern.move_instance", {"instanceId": instance_id, "startBeat": start_beat})
    result = response["result"]
    return _result(response, "Moved pattern instance.", pattern_id=result["patternId"],
                   start_beat=result["startBeat"], length_beats=result["lengthBeats"])


@_tool(name="pattern.duplicate_instance")
def duplicate_multi_pattern_instance(instance_id: PatternInstanceId, start_beat: PatternBeat) -> dict[str, Any]:
    """Duplicate a pattern placement onto the timeline at start_beat under a new instance_id, linked to the same pattern, in one undo step."""
    response = _mutate("pattern.duplicate_instance", {"instanceId": instance_id, "startBeat": start_beat})
    result = response["result"]
    return _result(response, "Duplicated pattern instance.", pattern_id=result["patternId"],
                   start_beat=result["startBeat"], length_beats=result["lengthBeats"])


@_tool(name="pattern.trim_instance")
def trim_multi_pattern_instance(
    instance_id: PatternInstanceId,
    start_beat: PatternBeat | None = None,
    end_beat: PatternEndBeat | None = None,
) -> dict[str, Any]:
    """Trim the left and/or right timeline edges of a pattern placement as a group while preserving pattern-relative source offset."""
    if start_beat is None and end_beat is None:
        raise ValueError("Supply start_beat, end_beat, or both")
    if start_beat is not None and end_beat is not None and end_beat < start_beat + 0.001:
        raise ValueError("end_beat must be greater than start_beat")
    params: dict[str, Any] = {"instanceId": instance_id}
    if start_beat is not None:
        params["startBeat"] = start_beat
    if end_beat is not None:
        params["endBeat"] = end_beat
    response = _mutate("pattern.trim_instance", params)
    result = response["result"]
    return _result(response, "Trimmed pattern instance.", pattern_id=result["patternId"],
                   start_beat=result["startBeat"], end_beat=result["endBeat"],
                   length_beats=result["lengthBeats"], offset_beats=result["offsetBeats"])


@_tool(name="pattern.remove_instance")
def remove_multi_pattern_instance(instance_id: PatternInstanceId) -> dict[str, Any]:
    """Delete all linked lane clips of a timeline or scene pattern placement in one undo step."""
    response = _mutate("pattern.remove_instance", {"instanceId": instance_id})
    result = response["result"]
    return _result(response, "Removed pattern instance.", pattern_id=result["patternId"],
                   removed_clips=result["removedClips"])


@_tool(name="pattern.make_unique")
def make_multi_pattern_unique(instance_id: PatternInstanceId, name: PatternName | None = None) -> dict[str, Any]:
    """Clone the pattern referenced by instance_id into a new independent pattern and relink only this placement to the clone in one undo step."""
    params: dict[str, Any] = {"instanceId": instance_id}
    if name is not None:
        params["name"] = name
    response = _mutate("pattern.make_unique", params)
    result = response["result"]
    return _result(response, "Made pattern instance unique.", pattern_id=result["patternId"],
                   pattern=_multi_pattern(result["pattern"]))


@_tool(name="pattern.detach")
def detach_multi_pattern_instance(instance_id: PatternInstanceId) -> dict[str, Any]:
    """Convert a pattern placement into independent ordinary MIDI clips while keeping its exact notes, timing and trim window in one undo step."""
    response = _mutate("pattern.detach", {"instanceId": instance_id})
    return _result(response, "Detached pattern instance.")


@_tool(name="pattern.remove")
def remove_multi_pattern(pattern_id: MultiPatternId) -> dict[str, Any]:
    """Remove an unplaced pattern from the project library in one undo step. Rejects if any timeline, scene, frozen, or track-version placement still references it."""
    response = _mutate("pattern.remove", {"patternId": pattern_id})
    result = response["result"]
    return _result(response, "Removed pattern.", pattern_id=result["patternId"])


@_tool(name="pattern.from_clips")
def create_multi_pattern_from_clips(
    clip_ids: Annotated[list[Id], Field(min_length=1, max_length=128)],
    name: PatternName | None = None,
    color: Color | None = None,
) -> dict[str, Any]:
    """Synthesize a cross-track pattern from selected ordinary timeline MIDI clips and replace them in-place with one linked placement in one undo step."""
    if len(set(clip_ids)) != len(clip_ids):
        raise ValueError("Choose distinct clip IDs")
    params: dict[str, Any] = {"clipIds": clip_ids}
    if name is not None:
        params["name"] = name
    if color is not None:
        params["color"] = color
    response = _mutate("pattern.from_clips", params)
    result = response["result"]
    return _result(response, "Created pattern from clips.", pattern_id=result["patternId"],
                   start_beat=result["startBeat"], length_beats=result["lengthBeats"],
                   pattern=_multi_pattern(result["pattern"]))


def _cue_send_summary(send: dict[str, Any]) -> dict[str, Any]:
    return {
        "id": send["id"],
        "track_id": send["trackId"],
        "db": send["db"],
        "pan": send["pan"],
        "pre_fader": send["preFader"],
        "enabled": send["enabled"],
        "automated": send.get("automated", False),
    }


def _cue_summary(cue: dict[str, Any]) -> dict[str, Any]:
    output = cue.get("output")
    return {
        "id": cue["id"],
        "name": cue["name"],
        "color": cue["color"],
        "gain_db": cue["gainDb"],
        "muted": cue["muted"],
        "output": {"channels": list(output["channels"])} if isinstance(output, dict) and "channels" in output else None,
        "click_db": cue.get("clickDb"),
        "sends": [_cue_send_summary(send) for send in cue.get("sends", [])],
    }


@_tool(name="cue.get", annotations=READ_ONLY)
def get_cues(cue_id: CueId | None = None) -> dict[str, Any]:
    """Read independent cue mixes, per-track cue sends, active cue.listen state, metronome target, and available audio output channel names."""
    params: dict[str, Any] = {"cueId": cue_id} if cue_id is not None else {}
    response = _check(_send("cue.get", params), "cue.get")
    result = response["result"]
    if cue_id is not None:
        return {"revision": response["revision"], "cue": _cue_summary(result)}
    return {
        "revision": response["revision"],
        "cues": [_cue_summary(cue) for cue in result["cues"]],
        "cue_listen": result.get("cueListen"),
        "metronome_target": result.get("metronomeTarget", "both"),
        "output_channel_names": list(result.get("outputChannelNames", [])),
    }


_CUE_WRITE = ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False)


@_tool(name="cue.add", annotations=_CUE_WRITE)
def add_cue(name: CueName | None = None, color: Color | None = None) -> dict[str, Any]:
    """Create a new independent headphone cue mix (up to 4 per project). Cue mixes stay isolated from the main mix, stem exports, and track freeze."""
    params: dict[str, Any] = {}
    if name is not None:
        params["name"] = name
    if color is not None:
        params["color"] = color
    response = _mutate("cue.add", params)
    cue = _cue_summary(response["result"])
    return _result(response, "Added cue mix.", cue_id=cue["id"], cue=cue)


@_tool(name="cue.set", annotations=_CUE_WRITE)
def set_cue(
    cue_id: CueId,
    name: CueName | None = None,
    color: Color | None = None,
    gain_db: CueGainDb | None = None,
    muted: PlayerStrictBool | None = None,
    output_channels: CueOutputChannels | None = None,
    clear_output: PlayerStrictBool = False,
    click_db: CueGainDb | None = None,
    clear_click: PlayerStrictBool = False,
) -> dict[str, Any]:
    """Configure a cue mix's name, color, master gain_db, mute, hardware stereo output pair (e.g. [3, 4], never 1/2), or metronome click_db."""
    if output_channels is not None and clear_output:
        raise ValueError("Choose either output_channels or clear_output, not both")
    if click_db is not None and clear_click:
        raise ValueError("Choose either click_db or clear_click, not both")
    params: dict[str, Any] = {"cueId": cue_id}
    if name is not None:
        params["name"] = name
    if color is not None:
        params["color"] = color
    if gain_db is not None:
        params["gainDb"] = gain_db
    if muted is not None:
        params["muted"] = muted
    if clear_output:
        params["output"] = None
    elif output_channels is not None:
        params["output"] = {"channels": output_channels}
    if clear_click:
        params["clickDb"] = None
    elif click_db is not None:
        params["clickDb"] = click_db
    if len(params) == 1:
        raise ValueError("Provide at least one cue setting to update")
    response = _mutate("cue.set", params)
    cue = _cue_summary(response["result"])
    return _result(response, "Updated cue mix.", cue_id=cue["id"], cue=cue)


@_tool(name="cue.remove", annotations=ToolAnnotations(readOnlyHint=False, destructiveHint=True, openWorldHint=False))
def remove_cue(cue_id: CueId) -> dict[str, Any]:
    """Delete a cue mix and all of its per-track cue sends in one undo step."""
    response = _mutate("cue.remove", {"cueId": cue_id})
    return _result(response, "Removed cue mix.", cue_id=cue_id)


@_tool(name="cue.send_set", annotations=_CUE_WRITE)
def set_cue_send(
    cue_id: CueId,
    track_id: TrackId,
    db: CueGainDb | None = None,
    pan: Pan | None = None,
    pre_fader: PlayerStrictBool | None = None,
    enabled: PlayerStrictBool | None = None,
) -> dict[str, Any]:
    """Create or update a track's send into a cue mix. Defaults to pre-fader, 0 dB, center pan, enabled; unaffected by main track mute/solo."""
    params: dict[str, Any] = {"cueId": cue_id, "trackId": track_id}
    if db is not None:
        params["db"] = db
    if pan is not None:
        params["pan"] = pan
    if pre_fader is not None:
        params["preFader"] = pre_fader
    if enabled is not None:
        params["enabled"] = enabled
    response = _mutate("cue.send_set", params)
    send = response["result"]
    return _result(response, "Updated cue send.", cue_id=cue_id, track_id=track_id, send=_cue_send_summary(send))


@_tool(name="cue.copy_main", annotations=_CUE_WRITE)
def copy_main_to_cue(cue_id: CueId) -> dict[str, Any]:
    """Copy each direct material track's current static fader gain and pan into pre-fader sends of a cue mix in one undo step."""
    response = _mutate("cue.copy_main", {"cueId": cue_id})
    cue = _cue_summary(response["result"])
    return _result(response, "Copied main mix levels to cue.", cue_id=cue["id"], cue=cue)


@_tool(name="cue.listen", annotations=_CUE_WRITE)
def listen_cue(cue_id: CueId | None = None) -> dict[str, Any]:
    """Temporarily monitor a cue mix on the main output 1/2 (or pass null/omit cue_id to restore the main mix). Runtime-only: does not change revision, undo history, recording, or exports."""
    result = _read("cue.listen", {"cueId": cue_id})
    return {"cue_listen": result.get("cueListen")}


@_tool(name="transport.metronome_target", annotations=_CUE_WRITE)
def set_metronome_target(target: MetronomeTargetMode) -> dict[str, Any]:
    """Set where the metronome click routes when enabled: 'main' (main output only), 'cues' (only cues with click_db set), or 'both'."""
    response = _mutate("transport.metronome_target", {"target": target})
    return _result(response, f"Set metronome target to {target}.", metronome_target=response["result"]["metronomeTarget"])


@_tool(name="track.enable", annotations=_CUE_WRITE)
def set_track_processing_enabled(track_id: TrackId, enabled: PlayerStrictBool) -> dict[str, Any]:
    """Enable or disable processing on a track. Disabled tracks stop processing clips, plugins, main output, and cue sends."""
    response = _mutate("track.enable", {"trackId": track_id, "enabled": enabled})
    return _result(response, "Enabled track." if enabled else "Disabled track.", track_id=track_id, enabled=response["result"]["enabled"])


@_tool(name="render.cue", annotations=_CUE_WRITE)
async def render_cue_mix(
    cue_id: CueId,
    start_beat: Beat | None = None,
    end_beat: Beat | None = None,
    marker_id: MarkerId | None = None,
    scene_id: SceneId | None = None,
    track_id: TrackId | None = None,
    chain_id: ChainId | None = None,
    tail_seconds: TailSeconds = 0,
    format: Literal["wav", "flac"] = "wav",
    sample_rate: Literal[44100, 48000, 96000] = 48000,
    bit_depth: Literal[24, 32] = 24,
) -> dict[str, Any]:
    """Offline render a specific cue mix to WAV (24 PCM/32 float) or FLAC (24 PCM) using the same range/marker/scene/chain options as render_and_analyze."""
    if format == "flac" and bit_depth != 24:
        raise ValueError("FLAC supports 24-bit PCM")
    if chain_id is not None and any(value is not None for value in (marker_id, scene_id, track_id, start_beat, end_beat)):
        raise ValueError("Choose chain_id or a render range")
    if scene_id is not None and marker_id is not None:
        raise ValueError("Choose scene_id or marker_id, not both")
    if track_id is not None and scene_id is None:
        raise ValueError("track_id on render.cue requires scene_id")
    if chain_id is None and tail_seconds:
        raise ValueError("tail_seconds needs a playback order")
    if marker_id is not None and (start_beat is not None or end_beat is not None):
        raise ValueError("Choose a range marker_id or explicit beat bounds")
    rendered_range: dict[str, Any] = {}

    def prepare_range(state: dict[str, Any]) -> dict[str, Any]:
        if chain_id is not None:
            return {"chainId": chain_id, "tailSeconds": tail_seconds}
        if marker_id is not None:
            marker = next((m for m in state.get("markers", []) if m["id"] == marker_id), None)
            if marker is None or marker["endBeat"] is None:
                raise ValueError("Choose a marker_id with a start and end")
            rendered_range.update(start_beat=marker["startBeat"], end_beat=marker["endBeat"])
            return {"markerId": marker_id}
        if scene_id is not None:
            fields: dict[str, Any] = {"sceneId": scene_id}
            if track_id is not None:
                fields["trackId"] = track_id
            start = 0.0 if start_beat is None else start_beat
            rendered_range["scene_id"] = scene_id
            rendered_range["start_beat"] = start
            if end_beat is not None:
                if end_beat <= start:
                    raise ValueError("Render end_beat must be greater than start_beat")
                rendered_range["end_beat"] = end_beat
                fields.update(startBeat=start, endBeat=end_beat)
            elif start_beat is not None:
                fields["startBeat"] = start
            return fields
        start = 0.0 if start_beat is None else start_beat
        end = state["lengthBeats"] if end_beat is None else end_beat
        if end <= start:
            raise ValueError("Render end_beat must be greater than start_beat; specify an end for an empty project")
        rendered_range.update({"start_beat": start, "end_beat": end})
        return {"startBeat": start, "endBeat": end}

    def prepare(state: dict[str, Any]) -> dict[str, Any]:
        return {"cueId": cue_id, **prepare_range(state), "format": format, "sampleRate": sample_rate, "bitDepth": bit_depth}

    response = await asyncio.to_thread(_mutate, "render.cue", prepare)
    job_id = response["result"]["jobId"]
    rendered = await _wait_job(job_id)
    return _result(response, "Rendered cue mix.", cue_id=cue_id, job_id=job_id, path=rendered["path"],
                   format=rendered["audioFormat"], sample_rate=rendered["sampleRate"], bit_depth=rendered["bitDepth"],
                   peak_dbfs=_dbfs(rendered["peak"]), rms_dbfs=_dbfs(rendered["rms"]),
                   **({"chain_id": chain_id} if chain_id is not None else rendered_range))


_LOGICAL_WRITE = ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False)
_LOGICAL_DELETE = ToolAnnotations(readOnlyHint=False, destructiveHint=True, openWorldHint=False)


@_tool(annotations=_LOGICAL_WRITE)
def midi_logical(
    targets: Annotated[list[LogicalTarget], Field(min_length=1, max_length=128, description="1..128 target MIDI clips with optional 0-based visible noteIndices.")],
    mode: Annotated[LogicalMode | None, Field(description="Operation mode: select, transform, delete, or copy. Optional when preset_name is supplied.")] = None,
    conditions: Annotated[list[LogicalCondition] | None, Field(max_length=12, description="0..12 AND-combined filter conditions; mutually exclusive with preset_name.")] = None,
    actions: Annotated[list[LogicalAction] | None, Field(max_length=16, description="Transformation actions (1..16 for transform/copy; empty for select/delete); mutually exclusive with preset_name.")] = None,
    preset_name: Annotated[LogicalPresetName | None, Field(
        validation_alias=AliasChoices("preset_name", "presetName"),
        description="Optional factory or user preset name (mutually exclusive with conditions/actions).")] = None,
    preview: Annotated[PlayerStrictBool, Field(description="True returns matched indices, transformed visible notes, and clamped count without mutating project or undo.")] = False,
    seed: Annotated[MidiSeed, Field(description="Deterministic uint32 PRNG seed for random actions (0..4294967295).")] = 0,
) -> dict[str, Any]:
    """Run Logical Editor filtering and transformations (select, transform, delete, copy) across 1..128 MIDI clips in one undo step, or preview without mutating."""
    if len({t.clip_id for t in targets}) != len(targets):
        raise ValueError("Use each clip ID once")
    params: dict[str, Any] = {
        "targets": [t.native() for t in targets],
        "preview": preview,
        "seed": seed,
    }
    if preset_name is not None:
        if conditions is not None or actions is not None:
            raise ValueError("presetName cannot be combined with conditions or actions")
        params["presetName"] = preset_name
        if mode is not None:
            params["mode"] = mode
    else:
        if mode is None:
            raise ValueError("Provide mode or presetName")
        cond_list = conditions or []
        act_list = actions or []
        validate_logical_rule(mode, cond_list, act_list)
        params["mode"] = mode
        params["conditions"] = [c.native() for c in cond_list]
        params["actions"] = [a.native() for a in act_list]

    if preview or mode == "select":
        response = _check(_send("midi.logical", params), "midi.logical")
    else:
        response = _mutate("midi.logical", params)
    res = response["result"]
    return {
        "revision": response["revision"],
        "summary": "Previewed MIDI logical rule." if preview else "Executed MIDI logical rule.",
        "changed": res["changed"],
        "clips": res["clips"],
        "matchedCount": res["matchedCount"],
        "clamped": res["clamped"],
    }


@_tool(annotations=READ_ONLY)
def midi_logical_presets() -> dict[str, Any]:
    """List built-in Chinese factory presets and cross-project user presets for the MIDI Logical Editor."""
    res = _read("logical.presets", {})
    return {"factory": res["factory"], "user": res["user"]}


@_tool(annotations=_LOGICAL_WRITE)
def midi_logical_preset_save(
    name: LogicalPresetName,
    preset: LogicalPresetBody,
) -> dict[str, Any]:
    """Save or overwrite a cross-project user preset (up to 200 presets; factory preset names cannot be overwritten)."""
    response = _check(_send("logical.preset_save", {"name": name, "preset": preset.native()}), "logical.preset_save")
    saved = response["result"]
    return {"preset": saved, "summary": f"Saved logical preset '{saved['name']}'."}


@_tool(annotations=_LOGICAL_DELETE)
def midi_logical_preset_delete(name: LogicalPresetName) -> dict[str, Any]:
    """Delete a cross-project user preset by name (factory presets cannot be deleted)."""
    response = _check(_send("logical.preset_delete", {"name": name}), "logical.preset_delete")
    res = response["result"]
    return {"deleted": bool(res.get("deleted", True)), "name": res["name"], "summary": f"Deleted logical preset '{res['name']}'."}


_MODULATOR_WRITE = ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False)
_MODULATOR_DELETE = ToolAnnotations(readOnlyHint=False, destructiveHint=True, openWorldHint=False)


@_tool(annotations=READ_ONLY)
def modulator_get(
    track_id: Annotated[TrackId, Field(
        validation_alias=AliasChoices("track_id", "trackId"),
        description="Track ID from get_project.",
    )],
) -> dict[str, Any]:
    """Read all track modulators (up to 8 per track: 'lfo', 'envelope', or 'step'), their settings, assigned targets, current output value (-1..1 when bipolar else 0..1), and revision."""
    data = _read("modulator.get", {"trackId": track_id})
    return {
        "track_id": data["trackId"],
        "modulators": data["modulators"],
        "revision": data["revision"],
    }


@_tool(annotations=_MODULATOR_WRITE)
def modulator_configure(
    track_id: Annotated[TrackId, Field(
        validation_alias=AliasChoices("track_id", "trackId"),
        description="Track ID from get_project (up to 8 modulators per track).",
    )],
    modulator_id: Annotated[Id | None, Field(
        validation_alias=AliasChoices("modulator_id", "modulatorId"),
        description="Existing modulator ID from modulator_get to update; omit along with type to create a new modulator.",
    )] = None,
    type: Annotated[ModulatorType | None, Field(
        description="Modulator type: 'lfo' (default bipolar=True), 'envelope' (default bipolar=False), or 'step' (default bipolar=False). Required when creating; cannot change on an existing modulator.",
    )] = None,
    name: Annotated[ModulatorName | None, Field(
        description="Single-line name (1..80 chars). Defaults on creation to 'LFO 1' / '包络 1' / '步进 1'.",
    )] = None,
    enabled: Annotated[PlayerStrictBool | None, Field(
        description="Enable or bypass this modulator (default True).",
    )] = None,
    bipolar: Annotated[PlayerStrictBool | None, Field(
        description="Output polarity: True outputs -1..1 around base value; False outputs 0..1 unipolar.",
    )] = None,
    settings: Annotated[ModulatorSettings | None, Field(
        description=(
            "Partial settings patch. "
            "LFO: shape ('sine'|'triangle'|'saw_up'|'saw_down'|'square'|'sample_hold'|'smooth_random', default 'sine'), "
            "sync ('tempo'|'free', default 'tempo'), rate (tempo: 0.0625..64 beats/cycle, default 1; free: 0.01..40 Hz, default 1), "
            "phase (0..1, default 0), retrigger ('transport'|'note', default 'transport'), smooth (0..1 for random shapes, default 0), bipolar (bool). "
            "Envelope: source ('' for current track post-device/pre-fader, or another audio trackId for sidechain, default ''), "
            "attack_ms/attackMs (0.1..500, default 10), release_ms/releaseMs (5..5000, default 150), gain_db/gainDb (-24..24, default 0), bipolar (bool). "
            "Step: steps (1..32 numbers in 0..1, default [1,0.5,0.75,0.25,1,0,0.5,0.25]), step_beats/stepBeats (0.0625..4, default 0.25), glide (0..1, default 0), bipolar (bool)."
        ),
    )] = None,
    targets: Annotated[list[ModulatorTarget] | None, Field(
        max_length=32,
        description=(
            "Complete replacement list of 0..32 targets on this track: "
            "{instance_id/instanceId, parameter_id/parameterId, depth} or {macro_id/macroId, depth} with depth in -1..1. "
            "Modulation adds onto manual or automation base values clamped to 0..1 without overwriting stored parameter values. "
            "Parameters controlled by a track macro cannot be targeted directly—target that macro instead."
        ),
    )] = None,
) -> dict[str, Any]:
    """Create or update a track-level modulator ('lfo', 'envelope', or 'step'), its settings, and up to 32 device-parameter or macro targets in one atomic undo step."""
    creating = modulator_id is None
    if creating and type is None:
        raise ValueError("Modulator type is required when creating a modulator")
    if settings is not None:
        if bipolar is not None and settings.bipolar is not None and bipolar != settings.bipolar:
            raise ValueError("Conflicting bipolar values supplied")
        settings.validate_for_type(type, creating=creating)
    if targets is not None:
        keys = [t.key() for t in targets]
        if len(keys) != len(set(keys)):
            raise ValueError("Duplicate modulator target in the same modulator")

    params: dict[str, Any] = {"trackId": track_id}
    if modulator_id is not None:
        params["modulatorId"] = modulator_id
    if type is not None:
        params["type"] = type
    if name is not None:
        params["name"] = name
    if enabled is not None:
        params["enabled"] = enabled
    if bipolar is not None:
        params["bipolar"] = bipolar
    if settings is not None:
        native_settings = settings.native()
        if native_settings:
            params["settings"] = native_settings
    if targets is not None:
        params["targets"] = [t.native() for t in targets]

    response = _mutate("modulator.configure", params)
    res = response["result"]
    return _result(
        response,
        "Configured track modulator.",
        track_id=track_id,
        modulator_id=res["modulatorId"],
        modulator=res["modulator"],
    )


@_tool(annotations=_MODULATOR_DELETE)
def modulator_remove(
    track_id: Annotated[TrackId, Field(
        validation_alias=AliasChoices("track_id", "trackId"),
        description="Track ID from get_project.",
    )],
    modulator_id: Annotated[Id, Field(
        validation_alias=AliasChoices("modulator_id", "modulatorId"),
        description="Modulator ID from modulator_get.",
    )],
) -> dict[str, Any]:
    """Remove a track modulator and restore all targeted parameters and macros to their unmodulated base values in one undo step."""
    response = _mutate("modulator.remove", {"trackId": track_id, "modulatorId": modulator_id})
    return _result(response, "Removed track modulator.", track_id=track_id, modulator_id=modulator_id)


_CHORDPADS_WRITE = ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False)


@_tool(annotations=READ_ONLY)
def chordpads_get(
    track_id: Annotated[TrackId, Field(
        validation_alias=AliasChoices("track_id", "trackId"),
        description="Instrument track ID from get_project.",
    )],
) -> dict[str, Any]:
    """Read the chord pads configuration for a track without creating a processor if unconfigured: enabled (bool), pads (1..16 items of {root: 0..11, quality, inversion: 0..(tone_count-1), bass: 0..11|null, symbol}), triggerNote (0..127, default 36), octave (1..7, default 4), voiceLeading (bool, default True), spread ('close'|'open', default 'close'), bass (bool, default True), strumMs (0..200, default 0), latencySamples (0), and revision."""
    data = _read("chordpads.get", {"trackId": track_id})
    return {
        "track_id": data["trackId"],
        "trackId": data["trackId"],
        "enabled": data["enabled"],
        "pads": data["pads"],
        "trigger_note": data["triggerNote"],
        "triggerNote": data["triggerNote"],
        "octave": data["octave"],
        "voice_leading": data["voiceLeading"],
        "voiceLeading": data["voiceLeading"],
        "spread": data["spread"],
        "bass": data["bass"],
        "strum_ms": data["strumMs"],
        "strumMs": data["strumMs"],
        "latency_samples": data.get("latencySamples", 0),
        "latencySamples": data.get("latencySamples", 0),
        "revision": data.get("revision"),
    }


@_tool(annotations=_CHORDPADS_WRITE)
def chordpads_set(
    track_id: Annotated[TrackId, Field(
        validation_alias=AliasChoices("track_id", "trackId"),
        description="Unfrozen instrument track ID from get_project.",
    )],
    enabled: Annotated[PlayerStrictBool | None, Field(
        description="Enable or disable live MIDI chord pad transformation (default False; omitted from the audio graph when False).",
    )] = None,
    pads: Annotated[list[ChordPadInput] | None, Field(
        min_length=1, max_length=16,
        description=(
            "Complete replacement list of 1..16 chord pads. Each pad has root (0..11 or note name C..B), "
            "quality ('major'|'minor'|'diminished'|'augmented'|'sus2'|'sus4'|'power'|'sixth'|'minor6'|"
            "'dominant7'|'major7'|'minor7'|'half_diminished7'|'diminished7'|'minor_major7'|'add9'|'dominant9'|'major9'|'minor9'), "
            "inversion (0..tone_count-1, default 0), and bass (0..11 or null, default null)."
        ),
    )] = None,
    trigger_note: Annotated[ChordPadTriggerNote | None, Field(
        validation_alias=AliasChoices("trigger_note", "triggerNote"),
        description="Starting MIDI note for contiguous semitone pad triggers, 0..127 (default 36 = C1). triggerNote + len(pads) - 1 must be <= 127.",
    )] = None,
    octave: Annotated[ChordPadOctave | None, Field(
        description="Base voicing octave, 1..7 (default 4 = C4).",
    )] = None,
    voice_leading: Annotated[PlayerStrictBool | None, Field(
        validation_alias=AliasChoices("voice_leading", "voiceLeading"),
        description="Adaptive voice leading within MIDI 48..84 minimizing voice movement from the previous chord (default True).",
    )] = None,
    spread: Annotated[ChordPadSpread | None, Field(
        description="Chord spacing: 'close' (compact) or 'open' (drop-2 voicing) (default 'close').",
    )] = None,
    bass: Annotated[PlayerStrictBool | None, Field(
        description="Add root or slash-bass note in the octave below the upper chord structure (default True).",
    )] = None,
    strum_ms: Annotated[ChordPadStrumMs | None, Field(
        validation_alias=AliasChoices("strum_ms", "strumMs"),
        description="Low-to-high strum interval between adjacent chord tones in milliseconds, 0..200 (default 0 = simultaneous).",
    )] = None,
) -> dict[str, Any]:
    """Update chord pads settings on an instrument track in one atomic undo step. Only supplied fields are changed; supplying pads replaces the pad list. Rejects if trigger_note + len(pads) - 1 > 127."""
    if all(v is None for v in (enabled, pads, trigger_note, octave, voice_leading, spread, bass, strum_ms)):
        raise ValueError("Supply at least one chord pad setting to update")
    if trigger_note is not None and pads is not None and trigger_note + len(pads) - 1 > 127:
        raise ValueError("Trigger range must end at or below MIDI note 127")

    params: dict[str, Any] = {"trackId": track_id}
    if enabled is not None:
        params["enabled"] = enabled
    if pads is not None:
        params["pads"] = [p.native() for p in pads]
    if trigger_note is not None:
        params["triggerNote"] = trigger_note
    if octave is not None:
        params["octave"] = octave
    if voice_leading is not None:
        params["voiceLeading"] = voice_leading
    if spread is not None:
        params["spread"] = spread
    if bass is not None:
        params["bass"] = bass
    if strum_ms is not None:
        params["strumMs"] = strum_ms

    response = _mutate("chordpads.set", params)
    res = response["result"]
    return _result(
        response,
        "Updated chord pads.",
        track_id=track_id,
        enabled=res["enabled"],
        pads=res["pads"],
        trigger_note=res["triggerNote"],
        octave=res["octave"],
        voice_leading=res["voiceLeading"],
        spread=res["spread"],
        bass=res["bass"],
        strum_ms=res["strumMs"],
        latency_samples=res.get("latencySamples", 0),
    )


@_tool(annotations=READ_ONLY)
def chordpads_suggest(
    root: Annotated[PitchClass | None, Field(
        description="Key tonic pitch class 0..11 (C=0) or note name (C, F#, Bb). Omit to use the chord track key at the playhead (default C).",
    )] = None,
    scale: Annotated[ChordPadSuggestScale | None, Field(
        description="Key scale: 'major' or 'minor' (minor uses natural minor with harmonic-minor V/V7). Omit to use the chord track key at the playhead (default 'major').",
    )] = None,
    style: Annotated[ChordPadSuggestStyle, Field(
        description="Diatonic pad set style: 'triads' (I..vii° + V7 on pad 8) or 'sevenths' (diatonic 7ths + tonic triad on pad 8). Default 'triads'.",
    )] = "triads",
) -> dict[str, Any]:
    """Read-only diatonic 8-pad suggestion for a key ('major' or 'minor') and style ('triads' or 'sevenths'). Does not modify the project or revision; pass the returned pads to chordpads_set to apply."""
    params: dict[str, Any] = {"style": style}
    if root is not None:
        params["root"] = int(root)
    if scale is not None:
        params["scale"] = scale
    data = _read("chordpads.suggest", params)
    return {"pads": data["pads"]}


@_tool(annotations=_CHORDPADS_WRITE)
def chordpads_trigger(
    track_id: Annotated[TrackId, Field(
        validation_alias=AliasChoices("track_id", "trackId"),
        description="Unfrozen instrument track ID from get_project.",
    )],
    pad: Annotated[ChordPadIndex, Field(
        description="Zero-based pad index to trigger or release, 0..(len(pads)-1).",
    )],
    on: Annotated[PlayerStrictBool, Field(
        description="True to trigger the pad chord (retriggering closes any previous notes on that pad first); False to release only that pad's notes.",
    )],
    velocity: Annotated[MidiVelocity, Field(
        description="MIDI note-on velocity 1..127 (default 100).",
    )] = 100,
) -> dict[str, Any]:
    """Live-trigger or release a chord pad on an instrument track (auditionable while stopped and recorded as voiced chord notes during MIDI recording). Does not add an undo step or change project revision."""
    params: dict[str, Any] = {"trackId": track_id, "pad": pad, "on": on}
    if on:
        params["velocity"] = velocity
    data = _read("chordpads.trigger", params)
    return {"track_id": track_id, "pad": data["pad"], "notes": data["notes"]}




# ---------------------------------------------------------------------------
# Sample library search and TOMI composition plans.

if __package__:
    from . import musicjepa as _musicjepa
    from . import performance_align as _align
    from . import polydis as _polydis
    from . import tomi as _tomi
    from . import tomi_build as _tomi_build
else:
    import musicjepa as _musicjepa
    import performance_align as _align  # type: ignore[no-redef]
    import polydis as _polydis
    import tomi as _tomi
    import tomi_build as _tomi_build

TextureChoice = Annotated[str, Field(max_length=64, description=(
    "Poly-Dis texture: 'auto' (by groove speed), 'example1' (flowing 16ths), 'example2' (block chords), "
    "or a MIDI clip ID whose first two bars are the texture to imitate."))]


def _texture_roll(state: dict[str, Any], texture: str) -> list[list[float]] | None:
    if texture in ("auto", "example1", "example2"):
        return None
    clip = next((c for t in state.get("tracks", []) for c in t.get("clips", []) if c["id"] == texture), None)
    if clip is None or clip.get("type") != "midi":
        raise ValueError("texture must be auto, example1, example2 or a MIDI clip ID")
    notes = [{"pitch": n["pitch"], "start": clip["startBeat"] + n["startBeat"], "length": n["lengthBeats"]}
             for n in clip.get("notes", []) if not n.get("muted")]
    return _polydis.texture_from_notes(notes, clip["startBeat"])

LibraryKind = Literal["oneshot", "loop", "midi"]
LibrarySort = Literal["name", "pack", "bpm", "duration", "recent"]
TomiPlanInput = Annotated[dict[str, Any] | str, Field(description=(
    "TOMI plan object with Structure, Sections, Tracks, Clips, Transformations and Links (call tomi_guide for the format)."))]


def _library_row(item: dict[str, Any]) -> dict[str, Any]:
    row = {key: item.get(key) for key in ("path", "filename", "pack", "category", "kind", "bpm", "key")}
    row["duration_seconds"] = round(float(item.get("durationSeconds") or 0), 3)
    if item.get("favorite"):
        row["favorite"] = True
    if item.get("tags"):
        row["tags"] = item["tags"]
    return row


@_tool(annotations=READ_ONLY)
def search_sample_library(
        query: Annotated[str | None, Field(max_length=200, description="Words that must all appear in the filename, pack, category or tags.")] = None,
        category: Annotated[str | None, Field(max_length=40, description="Library category such as kick, snare, hihat_closed, loop_drum, loop_melodic, bass, fx, vocal (see get_sample_library).")] = None,
        kind: LibraryKind | None = None,
        bpm_min: Annotated[float | None, Field(ge=0, le=999)] = None,
        bpm_max: Annotated[float | None, Field(ge=0, le=999)] = None,
        key: Annotated[str | None, Field(max_length=12, description="Musical key such as Am, C, F#m.")] = None,
        pack: Annotated[str | None, Field(max_length=200, description="Exact pack (first folder level) name.")] = None,
        folder: Annotated[str | None, Field(max_length=1024, description="Absolute folder to search inside.")] = None,
        favorites_only: bool = False,
        sort: LibrarySort | None = None,
        limit: Annotated[int, Field(ge=1, le=200)] = 30,
        offset: Annotated[int, Field(ge=0)] = 0) -> dict[str, Any]:
    """Search the host's indexed sample library (audio one-shots, loops and MIDI files). Read-only. Loops report BPM and key when the filename or file carries them."""
    if bpm_min is not None and bpm_max is not None and bpm_max < bpm_min:
        raise ValueError("bpm_max must be at least bpm_min")
    params: dict[str, Any] = {"limit": limit, "offset": offset}
    for name, value in (("query", query), ("category", category), ("kind", kind), ("bpmMin", bpm_min), ("bpmMax", bpm_max),
                        ("key", key), ("pack", pack), ("folder", folder), ("sort", sort)):
        if value is not None:
            params[name] = value
    if favorites_only:
        params["favorites"] = True
    result = _read("library.search", params)
    return {"total": result["total"], "offset": offset, "items": [_library_row(item) for item in result["items"]]}


@_tool(annotations=READ_ONLY)
def get_sample_library() -> dict[str, Any]:
    """List the configured sample folders, indexed roots with counts, and categories with counts."""
    folders = _read("library.folders_get")["folders"]
    tree = _read("library.tree")["folders"]
    categories = _read("library.categories")["categories"]
    return {"folders": folders, "roots": tree, "categories": categories}


def _tomi_context(state: dict[str, Any], bpm: float | None, key: str | None) -> tuple[float, Any, bool]:
    tempo = state.get("tempoMap") or []
    current_bpm = float(tempo[0]["bpm"]) if tempo and "bpm" in tempo[0] else float(state.get("bpm") or 120)
    keys = (state.get("harmony") or {}).get("keys") or []
    if key:
        root, scale = _tomi_build.parse_key(key)
    elif keys:
        root, scale = int(keys[0]["root"]), str(keys[0]["scale"])
        if scale not in _tomi_build.SCALES:
            scale = "major"
    else:
        root, scale = 9, "minor"
    return (bpm or current_bpm), _tomi_build.Key(root, scale), bpm is not None and abs(bpm - current_bpm) > 1e-6


@_tool(annotations=READ_ONLY)
def tomi_guide() -> dict[str, Any]:
    """Explain the TOMI plan format (He, Xia & Wang, ISMIR 2025) and report the project's tempo, key and sample library so a plan can fit them. Write a plan, check it with tomi_validate, then call tomi_build."""
    state, _ = _snapshot()
    bpm, key, _ = _tomi_context(state, None, None)
    try:
        categories = _read("library.categories")["categories"]
    except Exception as error:  # library not configured
        categories = {"error": str(error)}
    return {"format": _tomi.SCHEMA_GUIDE,
            "project": {"bpm": bpm, "key": f"{_tomi_build.PITCH_NAMES[key.root]} {key.scale}",
                        "has_content": any(track.get("clips") for track in state.get("tracks", []))},
            "library_categories": categories,
            "polydis": _polydis.status(),
            "notes": ["Chord and Composite clips can be written by Poly-Dis instead of rules: tomi_build(accompaniment='polydis', texture=...).",
                      "Audio clips are retrieved from the sample library by type, keywords, tempo (+-20 BPM) and key, then ranked.",
                      "MIDI clips are generated from midi_type, length, groove speed and root progression in the project key.",
                      "Each section becomes a linked multi-track pattern and a range marker; repeated section names stay linked.",
                      "tomi_build is one undo step."]}


@_tool(annotations=READ_ONLY)
def tomi_validate(plan: TomiPlanInput) -> dict[str, Any]:
    """Check a TOMI plan for syntax, references and value ranges without changing the project. Returns errors with paths and hints to fix, plus warnings."""
    return _tomi.validate(plan)


@_tool()
def tomi_build(plan: TomiPlanInput,
               bpm: Annotated[float | None, Field(ge=40, le=240, description="Set the project tempo; omit to keep it.")] = None,
               key: Annotated[str | None, Field(max_length=20, description="Song key such as 'A minor' or 'F major'; omit to use the project key (default A minor).")] = None,
               start_bar: Annotated[int | None, Field(ge=1, le=4000, description="Bar where the song starts; default bar 1 for an empty project, else after the existing content.")] = None,
               accompaniment: Annotated[Literal["rules", "polydis"], Field(description="How Chord/Composite MIDI clips are written: built-in rules, or Poly-Dis (keep the clip's chords, take a texture).")] = "rules",
               texture: TextureChoice = "auto",
               dry_run: bool = False) -> dict[str, Any]:
    """Build a whole multi-track song from a TOMI plan in ONE undo step: markers per section, tracks with instruments chosen by role, linked section patterns for MIDI and drums, and ranked library samples for audio clips. Use dry_run to see sample and instrument choices first."""
    parsed, report = _tomi.parse(plan)
    if parsed is None:
        return {"ok": False, "applied": False, "errors": report.errors, "warnings": report.warnings}
    state, _ = _snapshot()
    if (state.get("transport") or {}).get("playing") or (state.get("transport") or {}).get("recording"):
        raise RuntimeError("Stop playback before building a TOMI plan")
    tempo, song_key, set_tempo = _tomi_context(state, bpm, key)
    content_end = max((clip["startBeat"] + clip["lengthBeats"] for track in state.get("tracks", []) for clip in track.get("clips", [])),
                      default=0.0)
    if start_bar is not None:
        start_beat = (start_bar - 1) * _tomi_build.BAR_BEATS
    else:
        start_beat = math.ceil(content_end / _tomi_build.BAR_BEATS - 1e-9) * _tomi_build.BAR_BEATS
    harmony = state.get("harmony") or {}
    write_chords = not harmony.get("chords") or start_beat == 0 and content_end == 0
    write_key = not harmony.get("keys") or key is not None

    def search(params: dict[str, Any]) -> list[dict[str, Any]]:
        try:
            return _read("library.search", params)["items"]
        except RuntimeError:
            return []
    samples, missing = _tomi_build.choose_samples(parsed, search, tempo, song_key)
    try:
        presets = _read("preset.list")["presets"]
    except RuntimeError:
        presets = []
    chosen_presets = _tomi_build.choose_presets(parsed, presets)
    overrides: dict[str, list[dict[str, Any]]] = {}
    if accompaniment == "polydis" and not dry_run:
        overrides = _tomi_build.polydis_overrides(parsed, song_key, _polydis.run, _polydis.chord_row, _polydis.segments_from_beats,
                                                  _polydis.to_notes, texture, _texture_roll(state, texture))
    ctx = _tomi_build.BuildContext(bpm=tempo, key=song_key, start_beat=start_beat, samples=samples, presets=chosen_presets,
                                   set_tempo=set_tempo, write_chords=write_chords, write_key=write_key, midi_override=overrides)
    compiled = _tomi_build.compile_plan(parsed, ctx)
    sample_report = {name: {"path": choice.path, "score": choice.score, "why": choice.reasons,
                            **({"transpose": choice.transpose} if choice.transpose else {})}
                     for name, choice in samples.items()}
    result: dict[str, Any] = {"ok": True, "applied": False, "warnings": report.warnings + compiled["warnings"],
                              "missing_samples": missing, "samples": sample_report, "summary": compiled["summary"],
                              "key": f"{_tomi_build.PITCH_NAMES[song_key.root]} {song_key.scale}", "bpm": tempo,
                              "steps": len(compiled["steps"]),
                              "accompaniment": {"mode": accompaniment, "polydis_clips": sorted(overrides)}}
    if dry_run:
        return result
    track_indices = sorted(compiled["track_steps"].values())
    payload = {"label": "TOMI build", "steps": compiled["steps"], "results": track_indices}
    if len(json.dumps(payload, separators=(",", ":"))) > 1_900_000:
        raise ValueError("The plan is too large for one host request (2 MB); use fewer or shorter sections")
    response = _mutate("batch.apply", payload)
    native = response["result"]["results"]
    result.update(applied=True, revision=response["revision"],
                  track_ids={name: native[str(index)]["trackId"] for name, index in compiled["track_steps"].items()})
    return result


@_tool(annotations=READ_ONLY)
def tomi_export() -> dict[str, Any]:
    """Describe the current project as a TOMI plan: sections from markers (repeated marker names are one section), shortest repeating clips, shared clips and transformations, and links. Also reports sections with identical content and inconsistencies."""
    result = _read("tomi.export")
    check = _tomi.validate(result["tomi"])
    result["validation"] = {"ok": check["ok"], "errors": check["errors"][:20], "warnings": check["warnings"][:20]}
    return result



def _phrase_type(name: str) -> str:
    text = name.casefold().replace(" ", "").replace("-", "").replace("_", "")
    for words, kind in ((("intro", "前奏", "引子"), "Intro"), (("prechorus", "pre", "build", "预副歌", "导歌"), "PreChorus"),
                        (("chorus", "drop", "hook", "副歌"), "Chorus"), (("bridge", "break", "桥段", "间奏"), "Bridge"),
                        (("outro", "ending", "尾奏", "结尾"), "Outro")):
        if any(word in text for word in words):
            return kind
    return "Verse"


@_tool()
async def measure_structure_consistency(
        label: Annotated[Literal["type", "name"], Field(description="Group bars by section type (verse, chorus...; the TOMI paper's phrase labels) or by exact marker name.")] = "type",
        include_matrix: bool = False) -> dict[str, Any]:
    """Render the marked song and score its structure with ILS from the TOMI paper: Cohen's d between same-label and different-label bar similarities (cosine, diagonal excluded) for log-mel and waveform features. Higher means repeated sections sound alike and different sections differ. Writes the full matrices to a JSON file next to the render."""
    import soundfile
    if __package__:
        from . import structure_metrics as metrics
    else:
        import structure_metrics as metrics  # type: ignore[no-redef]
    state, _ = await asyncio.to_thread(_snapshot)
    markers = sorted(state.get("markers", []), key=lambda marker: marker["startBeat"])
    if len(markers) < 2:
        raise ValueError("Mark at least two sections first (tomi_build adds one marker per section)")
    song_end = float(state.get("lengthBeats") or 0)
    spans = []
    for index, marker in enumerate(markers):
        end = marker["endBeat"] if marker.get("endBeat") is not None else (
            markers[index + 1]["startBeat"] if index + 1 < len(markers) else song_end)
        if end > marker["startBeat"]:
            spans.append((float(marker["startBeat"]), float(end), marker["name"]))
    start, end = spans[0][0], max(span[1] for span in spans)
    signatures = state.get("timeSignatureMap") or [{"numerator": 4, "denominator": 4}]
    bar_beats = 4.0 * signatures[0].get("numerator", 4) / signatures[0].get("denominator", 4)
    bar_starts = [start + index * bar_beats for index in range(int((end - start) / bar_beats + 1e-6))]
    if len(bar_starts) < 4:
        raise ValueError("The marked song is shorter than four bars")
    rendered = await render_and_analyze(start_beat=start, end_beat=end)
    seconds: list[float] = []
    beats = bar_starts + [bar_starts[-1] + bar_beats]
    for offset in range(0, len(beats), 64):
        converted = await asyncio.to_thread(_read, "tempo.convert", {"beats": beats[offset:offset + 64]})
        seconds.extend(float(item["seconds"]) for item in converted)
    origin = seconds[0]
    bars = [(seconds[i] - origin, seconds[i + 1] - origin) for i in range(len(bar_starts))]
    labels: list[str | None] = []
    for beat in bar_starts:
        span = next((span for span in spans if span[0] - 1e-6 <= beat < span[1] - 1e-6), None)
        labels.append(None if span is None else (_phrase_type(span[2]) if label == "type" else span[2]))
    audio, sample_rate = await asyncio.to_thread(soundfile.read, rendered["path"], dtype="float32", always_2d=True)
    result = await asyncio.to_thread(metrics.structure_consistency, audio, sample_rate, bars, labels, True)
    detail_path = str(Path(rendered["path"]).with_suffix(".ils.json"))
    Path(detail_path).write_text(json.dumps({**result, "bar_start_beats": bar_starts}, ensure_ascii=False), encoding="utf-8")
    summary = {"render_path": rendered["path"], "detail_path": detail_path, "bars": result["bars"], "label": label,
               "ils_ms": result["ils_ms"], "ils_wf": result["ils_wf"],
               "reference": "TOMI paper Table 2: TOMI 0.36 (MS) and 1.14 (WF); MusicGen 0.12 and 0.09"}
    if include_matrix:
        summary.update(labels=result["labels"], matrix_mel=result.get("matrix_mel"), matrix_waveform=result.get("matrix_waveform"))
    return summary



@_tool()
def melody_skeleton(clip_id: Annotated[Id, Field(description="MIDI clip holding a melody (the top voice is used).")],
                    phrase_bars: Annotated[int, Field(ge=1, le=32, description="Phrase length when no section markers fall inside the clip.")] = 4) -> dict[str, Any]:
    """Reduce a melody to its skeleton with Ziyu Wang's melody reduction algorithm (ICLR 2024; MIT) and write it to a new MIDI clip on a new track below, in one undo step. Uses the chord track for harmony and section markers for phrases; 3/4 or 4/4 only."""
    if __package__:
        from . import melody_skeleton as skeleton
    else:
        import melody_skeleton as skeleton  # type: ignore[no-redef]
    state, _ = _snapshot()
    track_index, source_track, clip = next(((index, track, item) for index, track in enumerate(state.get("tracks", []))
                                            for item in track.get("clips", []) if item["id"] == clip_id), (None, None, None))
    if clip is None or clip.get("type") != "midi":
        raise ValueError(f"Clip {clip_id} is not a MIDI clip on the timeline")
    signatures = state.get("timeSignatureMap") or [{"numerator": 4, "denominator": 4}]
    if len(signatures) > 1:
        raise ValueError("Melody reduction does not support time signature changes")
    beats_per_bar = 4 * signatures[0]["numerator"] / signatures[0]["denominator"]
    if abs(beats_per_bar - round(beats_per_bar)) > 1e-9:
        raise ValueError("Melody reduction supports 3/4 and 4/4 only")
    notes = [{"pitch": n["pitch"], "start": clip["startBeat"] + n["startBeat"], "length": n["lengthBeats"]}
             for n in clip.get("notes", []) if not n.get("muted")]
    result = skeleton.reduce_clip(notes, (state.get("harmony") or {}).get("chords", []), state.get("markers", []),
                                  clip["startBeat"], clip["startBeat"] + clip["lengthBeats"], int(round(beats_per_bar)), phrase_bars)
    if not result["skeleton"]:
        raise ValueError("The reduction produced no notes")
    start, length = result["start_beat"], result["end_beat"] - result["start_beat"]
    steps = [
        {"method": "track.add", "params": {"name": f"{source_track['name']} 骨干"[:128], "kind": "instrument", "index": track_index + 1}},
        {"method": "midi.add", "params": {"trackId": "$ref:0.trackId", "startBeat": start, "lengthBeats": length, "name": "旋律骨干",
                                          "notes": [{"pitch": n["pitch"], "startBeat": round(n["start"] - start, 6),
                                                     "lengthBeats": round(min(n["length"], start + length - n["start"]), 6),
                                                     "velocity": 90} for n in result["skeleton"]]}},
    ]
    response = _mutate("batch.apply", {"label": "旋律骨干", "steps": steps})
    native = response["result"]["results"]
    return _result(response, "Created the melody skeleton.", track_id=native[0]["trackId"], clip_id=native[1]["clipId"],
                   melody_notes=result["melody_notes"], skeleton_notes=len(result["skeleton"]),
                   reduction_rate=round(len(result["skeleton"]) / result["melody_notes"], 3), phrases=result["phrases"],
                   start_beat=start, bars=result["bars"])



@_tool()
def change_texture(clip_id: Annotated[Id, Field(description="MIDI clip whose time range (and chord-track chords) to keep.")],
                   texture: TextureChoice = "example2") -> dict[str, Any]:
    """Keep the chords, change the texture: Poly-Dis (Wang et al., ISMIR 2020) writes a new piano accompaniment for the clip's range from the chord track, imitating a texture reference, onto a new track below in one undo step. 4/4 only; works in two-bar segments."""
    state, _ = _snapshot()
    track_index, source_track, clip = next(((index, track, item) for index, track in enumerate(state.get("tracks", []))
                                            for item in track.get("clips", []) if item["id"] == clip_id), (None, None, None))
    if clip is None or clip.get("type") != "midi":
        raise ValueError(f"Clip {clip_id} is not a MIDI clip on the timeline")
    signatures = state.get("timeSignatureMap") or [{"numerator": 4, "denominator": 4}]
    if len(signatures) > 1 or (signatures[0]["numerator"], signatures[0]["denominator"]) != (4, 4):
        raise ValueError("Poly-Dis works in 4/4 without meter changes")
    start = math.floor(clip["startBeat"] / 4 + 1e-9) * 4
    end = math.ceil((clip["startBeat"] + clip["lengthBeats"]) / 4 - 1e-9) * 4
    rows = _polydis.beat_rows_from_lane((state.get("harmony") or {}).get("chords", []), start, int(end - start))
    roll = _texture_roll(state, texture)
    reference = {"pr_mat": roll} if roll is not None else {"example": 2 if texture in ("auto", "example2") else 1}
    segments = [{"chords": segment, "texture": 0} for segment in _polydis.segments_from_beats(rows)]
    notes = _polydis.to_notes(_polydis.run(segments, [reference]), end - start)
    if not notes:
        raise ValueError("Poly-Dis produced no notes")
    steps = [
        {"method": "track.add", "params": {"name": f"{source_track['name']} 织体"[:128], "kind": "instrument", "index": track_index + 1}},
        {"method": "midi.add", "params": {"trackId": "$ref:0.trackId", "startBeat": start, "lengthBeats": end - start,
                                          "name": "Poly-Dis 织体", "notes": notes}},
    ]
    response = _mutate("batch.apply", {"label": "换织体", "steps": steps})
    native = response["result"]["results"]
    return _result(response, "Wrote a new accompaniment that keeps the chords.", track_id=native[0]["trackId"],
                   clip_id=native[1]["clipId"], note_count=len(notes), segments=len(segments), start_beat=start, end_beat=end,
                   texture=texture)



@_tool()
def transcribe_piano(clip_id: Annotated[Id, Field(description="Audio clip with a solo piano recording.")],
                     piano_preset: Annotated[str | None, Field(max_length=100, description="Sound preset name to search for the new track, e.g. 'Piano'; omit to keep the default synth.")] = "Piano",
                     follow_performance: Annotated[bool, Field(description="Afterwards make bar lines follow the recording (align_tempo_to_recording) so the score is readable.")] = True) -> dict[str, Any]:
    """Transcribe a solo piano audio clip to MIDI with notes, velocities and sustain pedal (CC64) using Music-JEPA (Wang, Fang & LeCun 2026; amortized action inference) and import it on a new track aligned with the clip. Uses the separate PyTorch environment; about 1.5 minutes per 5 minutes of audio on the GTX 1060."""
    state, _ = _snapshot()
    clip = next((c for t in state.get("tracks", []) for c in t.get("clips", []) if c["id"] == clip_id), None)
    if clip is None or clip.get("type") != "audio" or not clip.get("file"):
        raise ValueError(f"Clip {clip_id} is not an audio clip with a source file")
    tempo = state.get("tempoMap") or [{"bpm": 120}]
    warnings = []
    if len(tempo) > 1:
        warnings.append("The project has tempo changes; the transcription uses the opening tempo")
    if clip.get("warp") or abs(float(clip.get("transpose") or 0)) > 1e-6:
        warnings.append("The clip is warped or transposed; the transcription follows the original audio file")
    bpm = float(tempo[0]["bpm"])
    out_dir = _musicjepa.ROOT / ".runtime" / "musicjepa" / "out"
    out_dir.mkdir(parents=True, exist_ok=True)
    midi_path = out_dir / f"{clip_id}-{int(time.time())}.mid"
    reply = _musicjepa.transcribe(clip["file"], str(midi_path), bpm)
    start = float(clip["startBeat"]) - float(clip.get("offsetBeats") or 0)
    if start < 0:
        warnings.append("The clip starts after the beginning of its file; notes before the project start were shifted")
        start = 0.0
    imported = _mutate("midi.import", {"path": str(midi_path), "startBeat": start, "adoptTempo": False,
                                       "adoptTimeSignatures": False})["result"]
    track_id = imported["trackIds"][0] if imported.get("trackIds") else None
    preset_name = None
    if track_id and piano_preset:
        try:
            presets = _read("preset.list")["presets"]
            candidates = [p for p in presets if piano_preset.casefold() in p["name"].casefold()
                          and not p.get("missingDevices") and p.get("kind") in ("device", "track")]
            candidates.sort(key=lambda p: (p["name"].casefold().startswith(("test", "qa ")), not p.get("favorite"), p["name"]))
            match = candidates[0] if candidates else None
            if match:
                track = next(t for t in _snapshot()[0]["tracks"] if t["id"] == track_id)
                for plugin in track.get("plugins", []):
                    _mutate("plugin.remove", {"instanceId": plugin["id"]})
                _mutate("preset.apply", {"presetId": match["id"], "trackId": track_id})
                preset_name = match["name"]
        except Exception as error:  # keep the transcription even if the sound cannot be loaded
            warnings.append(f"Piano preset not loaded: {error}")
    alignment = None
    if follow_performance and imported.get("clipIds"):
        try:
            alignment = align_tempo_to_recording(clip_id, imported["clipIds"][0])
        except Exception as error:
            warnings.append(f"Tempo alignment skipped: {error}")
    return {"track_id": track_id, "clip_ids": imported.get("clipIds"), "midi_path": str(midi_path), "start_beat": start,
            "alignment": alignment,
            "notes": reply["notes"], "pitch_range": reply["pitch_range"], "velocity_range": reply["velocity_range"],
            "pedal_down_fraction": reply["pedal_down_fraction"], "device": reply["device"],
            "seconds": {"audio": reply["seconds_audio"], "inference": reply["infer_seconds"], "total": reply["total_seconds"]},
            "preset": preset_name, "warnings": warnings,
            "source": "Music-JEPA bundle: inverse model -> action DAE -> action decoder (github.com/ZZWaang/music-jepa, MIT)"}



def _wait_read_job(job_id: str, timeout: float = 600.0) -> dict[str, Any]:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        status = _read("jobs.get", {"jobId": job_id})
        if not status["running"]:
            result = status["result"]
            if not isinstance(result, dict) or result.get("ok") is False:
                raise RuntimeError(f"Job {job_id} failed: {result}")
            return result
        time.sleep(0.4)
    raise TimeoutError(f"Job {job_id} did not finish")


def _clip_onsets_seconds(clip: dict[str, Any]) -> list[tuple[float, int, int]]:
    starts = [clip["startBeat"] + n["startBeat"] for n in clip.get("notes", []) if not n.get("muted")]
    seconds: list[float] = []
    for offset in range(0, len(starts), 64):
        seconds += [float(item["seconds"]) for item in _read("tempo.convert", {"beats": starts[offset:offset + 64]})]
    return [(sec, n["pitch"], n["velocity"]) for sec, n in zip(seconds, [n for n in clip.get("notes", []) if not n.get("muted")])]


@_tool()
def align_tempo_to_recording(audio_clip_id: Annotated[Id, Field(description="The recorded performance (audio clip).")],
                             reference_clip_id: Annotated[Id | None, Field(description="A MIDI clip of the same performance (e.g. its transcription) used to pick the beat level, meter and downbeat.")] = None,
                             beats_per_bar: Annotated[int | None, Field(ge=2, le=12, description="Force the meter (quarter-note beats per bar); omit to estimate it from the reference.")] = None,
                             tempo_level: Literal["auto", "detected", "half", "double"] = "auto") -> dict[str, Any]:
    """Make the project's bar lines follow a recorded performance, like Logic's Smart Tempo: detect beats, fix the beat level (trackers often count eighth notes) and the meter/downbeat from the reference MIDI (bass notes favour downbeats), then apply a variable tempo map. Other clips keep their absolute timing, so a transcription of the recording lands on musical beats and its score becomes readable."""
    state, _ = _snapshot()
    clips = {c["id"]: c for t in state.get("tracks", []) for c in t.get("clips", [])}
    audio = clips.get(audio_clip_id)
    if audio is None or audio.get("type") != "audio":
        raise ValueError("audio_clip_id must be an audio clip")
    reference = clips.get(reference_clip_id) if reference_clip_id else None
    notes = _clip_onsets_seconds(reference) if reference else []
    clip_start = float(audio.get("startSeconds") or 0.0)
    notes_rel = [(sec - clip_start, pitch, vel) for sec, pitch, vel in notes]
    detect = lambda params: (lambda job: job.get("jobId") or job["id"])(_read("tempo.detect_curve", params))  # noqa: E731
    first = _wait_read_job(detect({"clipId": audio_clip_id}))
    raw = [float(b["seconds"]) for b in first["beats"]]
    level = _align.tempo_level(raw) if tempo_level == "auto" else tempo_level
    beats = _align.apply_level(raw, level, notes_rel)
    # Transcription onsets trail the tracked beats by a roughly constant lag; correct it before judging accents,
    # otherwise the +-70 ms accent windows miss the downbeat notes and the meter comes out wrong.
    first_lag = _align.onset_offset(beats, notes_rel) if notes_rel else 0.0
    beats = [b + first_lag for b in beats]
    if beats_per_bar is None:
        count, phase, contrast = _align.meter_and_phase(beats, notes_rel) if notes_rel else (4, 0, 0.0)
    else:
        count = beats_per_bar
        phase = _align.meter_and_phase(beats, notes_rel, (count,))[1] if notes_rel else 0
        contrast = None
    current = (state.get("timeSignatureMap") or [{"numerator": 4, "denominator": 4}])[0]
    if (current.get("numerator"), current.get("denominator")) != (count, 4):
        _mutate("timesig.set", {"beat": 0, "numerator": count, "denominator": 4})
    job = detect({"clipId": audio_clip_id, "beatsPerBar": count})
    second = _wait_read_job(job)
    beats2 = _align.apply_level([float(b["seconds"]) for b in second["beats"]], level, notes_rel)
    lag = _align.onset_offset(beats2, notes_rel) if notes_rel else 0.0
    duration = float(audio.get("lengthSeconds") or beats2[-1])
    beats2 = [b + lag for b in beats2 if 0.0 <= b + lag <= duration]
    phase2 = _align.meter_and_phase(beats2, notes_rel, (count,))[1] if notes_rel else int(second.get("downbeatIndex", 0))
    applied = _mutate("tempo.adapt_to_clip", {"clipId": audio_clip_id, "jobId": job, "otherContent": "time",
                                              "beats": [{"seconds": b} for b in beats2], "downbeatIndex": phase2})
    tempo = _snapshot()[0].get("tempoMap") or []
    bpms = sorted(p["bpm"] for p in tempo)
    return {"revision": applied["revision"], "beats": len(beats2), "beat_level": level, "meter": f"{count}/4",
            "downbeat_index": phase2, "accent_contrast": contrast, "onset_lag_ms": round(lag * 1000, 1), "median_bpm": round(bpms[len(bpms) // 2], 1) if bpms else None,
            "note": "Bars now follow the recording. Score display quantize still applies on top."}


if __name__ == "__main__":
    mcp.run(transport="stdio")
