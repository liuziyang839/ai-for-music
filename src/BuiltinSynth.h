#pragma once
#include "Session.h"

namespace afm {
void registerBuiltinSynth(te::Engine&);
bool isBuiltinSynth(const te::Plugin&);
bool isBuiltinSynthType(const String&);
// plugin.telemetry for afm_synth: voices, peak, envelope/LFO values and the
// current single-cycle shape of each oscillator ({"light": true} omits the
// shapes, for meter pushes). With {"wavetable": n} it
// returns frames of built-in table n instead (for the 3-D table view).
var builtinSynthStatistics(te::Plugin&, const var& request);
void addBuiltinSynthParameterMetadata(te::Plugin&, const String& parameterId, juce::DynamicObject&);
// plugin.synth_wavetable: give one oscillator its own wavetable, stored in the project (undoable).
// {"instanceId", "oscillator": 0..2 | "a".."c", "action": "import" | "set" | "clear",
//  import: "path", "mode": "pitched" | "windows", "windowSamples", "frequency";
//  set: "cycles" [[samples]] or "harmonics" [[amplitudes]] (+ "phases"); optional "name", "select" (default true)}
var builtinSynthWavetable(te::Plugin&, const var& request, juce::UndoManager*);
// plugin.synth_lfo_shape: draw an LFO (1..4) as breakpoints, stored in the project (undoable).
// {"instanceId", "lfo": 1..4, "points": [[x, y, bend], ...] | "steps": [...] (+ "glide") | "clear": true, "select" (default true)}
var builtinSynthLfoShape(te::Plugin&, const var& request, juce::UndoManager*);
// plugin.synth_tuning: microtuning stored in the project (undoable).
// {"instanceId", "scala": text | "path": .scl file | "edo": n (+ "period" ratio, default 2) | "clear": true,
//  "rootNote" (default 60), "rootFrequency" (default 261.6256 Hz)}
var builtinSynthTuning(te::Plugin&, const var& request, juce::UndoManager*);
// {order: ["eq", "dist", ...] (all seven once)} or {reset: true}.
var builtinSynthFxOrder(te::Plugin&, const var& request, juce::UndoManager*);
// {amount 0..1, style any|bass|lead|pad|pluck|keys|fx, groups [...], seed}: constrained random patch, level-balanced.
// {bend -1..1, modWheel 0..1}: the synth window's pitch and mod wheels (live performance input, no undo).
var builtinSynthControls(te::Plugin&, const var& request);
var builtinSynthRandomize(te::Plugin&, const var& request, juce::UndoManager*);
// {action start|status|cancel, path, seconds, evaluations, note, seed}: background sound matching, applied when done.
var builtinSynthMatch(te::Plugin&, const var& request, juce::UndoManager*);
}
