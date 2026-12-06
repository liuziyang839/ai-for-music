#pragma once
#include "Session.h"
#include <tracktion_graph/tracktion_graph.h>
#include <tracktion_engine/playback/graph/tracktion_EditNodeBuilder.h>

// Channel-strip tools that live in the playback graph rather than in a plugin slot:
//  - track delay: a per-track time offset (-250..+250 ms) applied before the track's devices. A positive
//    offset delays the track's audio and MIDI; a negative one reports latency without delaying, so the
//    engine's delay compensation plays the track early. It is part of the mix: renders and exports follow it.
//  - channel listen (AFL / PFL): taps after the track's mute (AFL) or just before its fader (PFL) feed a
//    listen bus that replaces the main output on the monitor while any channel is being listened to.
//    It is a listening aid only: no undo, no revision change, never in renders.

namespace afm {
constexpr double maxTrackDelayMs = 250.0;
void installChannelStripHooks();
// Called from the live device graph, after the cue mux and before the monitor section.
std::unique_ptr<tracktion::graph::Node> wrapChannelListen(te::Edit&, const te::CreateNodeParams&,
                                                          std::unique_ptr<tracktion::graph::Node>);
void attachChannelStrip(te::Edit&);
void detachChannelStrip(te::Edit&);
double trackDelayMs(const te::AudioTrack&);
bool isSoloSafe(const te::AudioTrack&);
var channelListenState(te::Edit&);
var channelListenSet(te::Edit&, const var& params);
}
