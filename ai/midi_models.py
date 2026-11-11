"""Bounded public schemas for MIDI Learn. No test injection is exposed to MCP."""
from typing import Annotated, Literal
from pydantic import BaseModel, ConfigDict, Field, model_validator

class MidiSource(BaseModel):
    model_config = ConfigDict(extra='forbid', populate_by_name=True)
    device: Annotated[str, Field(min_length=1, max_length=256)] = '*'
    channel: Annotated[int, Field(strict=True, ge=1, le=16)] = 1
    type: Literal['cc', 'cc14', 'nrpn', 'pitch', 'pressure', 'note'] = 'cc'
    number: Annotated[int, Field(strict=True, ge=0, le=16383)] = 0
    encoding: Literal['absolute', 'twos_complement', 'offset_64', 'sign_magnitude'] = 'absolute'

    @model_validator(mode='after')
    def check_source(self):
        maximum = 16383 if self.type == 'nrpn' else 31 if self.type == 'cc14' else 127
        if self.number > maximum or (self.type != 'cc' and self.encoding != 'absolute'):
            raise ValueError('Source number or relative encoding is invalid for the MIDI message type')
        return self

class MidiTargetParams(BaseModel):
    model_config = ConfigDict(extra='forbid', populate_by_name=True)
    track_id: str | None = Field(default=None, alias='trackId', min_length=1)
    vca_id: str | None = Field(default=None, alias='vcaId', min_length=1)
    return_id: str | None = Field(default=None, alias='returnId', min_length=1)
    instance_id: str | None = Field(default=None, alias='instanceId', min_length=1)
    parameter_id: str | None = Field(default=None, alias='parameterId', min_length=1)
    macro_id: str | None = Field(default=None, alias='macroId', min_length=1)
    marker_id: str | None = Field(default=None, alias='markerId', min_length=1)
    index: Annotated[int | None, Field(strict=True, ge=0, le=7)] = None
    beat: Annotated[float | None, Field(ge=0, le=1000000, allow_inf_nan=False)] = None

class MidiTarget(BaseModel):
    model_config = ConfigDict(extra='forbid')
    method: Literal['track.gain', 'track.pan', 'track.mute', 'track.solo', 'track.arm', 'vca.gain', 'routing.send_set',
                    'plugin.parameter_set', 'macro.set', 'transport.play', 'transport.stop', 'transport.toggle',
                    'transport.record', 'transport.loop', 'transport.metronome', 'transport.seek', 'marker.jump',
                    'focus.macro', 'focus.gain', 'focus.pan', 'focus.send', 'focus.plugin', 'bank.gain']
    params: MidiTargetParams

    @model_validator(mode='after')
    def check_target(self):
        p = self.params
        needed = []
        if self.method.startswith('track.') or self.method in ('macro.set', 'routing.send_set'):
            needed.append(p.track_id)
        if self.method == 'macro.set': needed.append(p.macro_id)
        if self.method == 'routing.send_set': needed.append(p.return_id)
        if self.method == 'plugin.parameter_set': needed.extend([p.instance_id, p.parameter_id])
        if self.method == 'vca.gain': needed.append(p.vca_id)
        if self.method == 'marker.jump': needed.append(p.marker_id)
        if self.method == 'transport.seek': needed.append(p.beat)
        if self.method in ('focus.macro', 'focus.plugin', 'focus.send', 'bank.gain'): needed.append(p.index)
        if any(value is None for value in needed) or (self.method == 'focus.send' and p.index is not None and p.index > 1):
            raise ValueError('Required target identity or index is missing/invalid')
        return self

class MidiOptions(BaseModel):
    model_config = ConfigDict(extra='forbid', populate_by_name=True)
    name: str | None = Field(default=None, min_length=1, max_length=128)
    scope: Literal['project', 'global'] = 'project'
    min: Annotated[float | None, Field(ge=-100, le=12, allow_inf_nan=False)] = None
    max: Annotated[float | None, Field(ge=-100, le=12, allow_inf_nan=False)] = None
    takeover: Literal['pickup', 'jump', 'scaling'] = 'pickup'
    button_mode: Literal['toggle', 'momentary', 'trigger'] = Field(default='toggle', alias='buttonMode')
    curve: Literal['linear', 'log'] = 'linear'
    invert: bool = False
    forward: bool = False
    enabled: bool = True
    timeout_ms: Annotated[int, Field(strict=True, ge=50, le=5000)] = Field(default=500, alias='timeoutMs')

    @model_validator(mode='after')
    def check_range(self):
        if self.min is not None and self.max is not None and self.min >= self.max:
            raise ValueError('min must be less than max; use invert to reverse')
        return self

class MidiMappingInput(MidiOptions):
    source: MidiSource
    target: MidiTarget

class MidiMappingPatch(BaseModel):
    model_config = ConfigDict(extra='forbid', populate_by_name=True)
    source: MidiSource | None = None
    target: MidiTarget | None = None
    name: str | None = Field(default=None, min_length=1, max_length=128)
    scope: Literal['project', 'global'] | None = None
    min: Annotated[float | None, Field(ge=-100, le=12, allow_inf_nan=False)] = None
    max: Annotated[float | None, Field(ge=-100, le=12, allow_inf_nan=False)] = None
    takeover: Literal['pickup', 'jump', 'scaling'] | None = None
    button_mode: Literal['toggle', 'momentary', 'trigger'] | None = Field(default=None, alias='buttonMode')
    curve: Literal['linear', 'log'] | None = None
    invert: bool | None = None
    forward: bool | None = None
    enabled: bool | None = None
    timeout_ms: Annotated[int | None, Field(strict=True, ge=50, le=5000)] = Field(default=None, alias='timeoutMs')
