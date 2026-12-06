#pragma once
#include "Session.h"

namespace afm {
inline constexpr auto drumRackType = "drum_rack";
inline constexpr auto samplerType = "afm_sampler", drumMachineType = "afm_drum_machine";
inline const juce::Identifier drumPadType("AFM_DRUM_PAD");
inline constexpr int drumPadLimit = 32;
inline constexpr int drumPadMinFrames = 32;
inline constexpr int drumRackMaxFrames = 16 * 1024 * 1024;
inline constexpr double drumPadMaxSeconds = 30.0;

void registerDrumRack(te::Engine&);
bool isDrumRack(const te::Plugin&);
bool isModernSampler(const te::Plugin&);
bool isModernSamplerType(const String&);
bool isDrumMachine(const te::Plugin&);
var samplerSnapshot(te::Plugin&);
// plugin.telemetry for afm_sampler / afm_drum_machine: voices, peak, sounding keys [[note, level]], read heads
// [[slot, position 0..1]] and the live scope (scope, scopeHz).
var samplerStatistics(te::Plugin&, const var& request);
void addSamplerParameterMetadata(te::Plugin&, const String&, juce::DynamicObject&);
var benchmarkSamplerWrappers(Session&);
juce::ValueTree captureSamplerAssets(te::Plugin&);
void restoreSamplerAssets(te::Plugin&, const juce::ValueTree&, const juce::File& projectFolder);
var drumRackSnapshot(te::AudioTrack&);
}
