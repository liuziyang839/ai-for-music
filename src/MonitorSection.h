#pragma once
#include "Session.h"
#include <tracktion_graph/tracktion_graph.h>
#include <tracktion_engine/playback/graph/tracktion_EditNodeBuilder.h>

// Control-room style monitor section on the main device output: stereo/mono/side/left/right/swap
// listening, dim, cut, a monitor level and a reference track played in time with the transport,
// optionally loudness-matched to the mix. It runs after the master (and after a cue listen), only in
// the live device graph, so it never reaches renders, exports or the meters of the master channel.
// The settings belong to the listening session, not the project: no undo, no revision change, and
// they stay as they are when another project opens.

namespace afm {
std::unique_ptr<tracktion::graph::Node> wrapMonitorSection(te::Edit&, const te::CreateNodeParams&,
                                                           std::unique_ptr<tracktion::graph::Node>);
var monitorState(te::Engine&);
var monitorSet(te::Engine&, const var& params);
var monitorReferenceLoad(te::Engine&, const juce::File&);
var monitorReferenceClear(te::Engine&);
// Runs `use` on the reference loaded in the monitor section (false when none), or on an audio file read
// and resampled the same way. Used by the match EQ.
bool withMonitorReference(te::Engine&, const std::function<void(const juce::AudioBuffer<float>&, double, const juce::String&)>& use);
void withReferenceFile(te::Engine&, const juce::File&, const std::function<void(const juce::AudioBuffer<float>&, double, const juce::String&)>& use);

// Gated integrated loudness (ITU-R BS.1770: K-weighting, 400 ms blocks, 75 % overlap, -70 LUFS absolute
// and -10 LU relative gates) of a stereo signal; -120 when everything is gated away.
double integratedLoudness(const float* left, const float* right, int frames, double sampleRate);
}
