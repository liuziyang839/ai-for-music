#pragma once
#include "Commands.h"
#include <tracktion_graph/tracktion_graph.h>
#include <tracktion_engine/playback/graph/tracktion_TracktionEngineNode.h>
#include <tracktion_engine/playback/graph/tracktion_EditNodeBuilder.h>

namespace afm {
inline constexpr auto monitorAnchorType = "afm_input_monitor";
void registerTrackMonitoring(te::Engine&);
void ensureMonitorAnchor(te::AudioTrack&, juce::UndoManager*);
/** Moves insert effects that sit ahead of the input-monitor anchor (and so ahead of the instrument, where they
 *  process silence) to the end of the insert chain, keeping their order. Older builds put every new effect there
 *  once a track had an input. Returns how many moved. */
int repairEffectsAheadOfMonitor(te::AudioTrack&);
std::unique_ptr<te::graph::Node> addTrackMonitoring(te::AudioTrack&, std::unique_ptr<te::graph::Node>,
    te::graph::PlayHeadState&, const te::CreateNodeParams&);
} // namespace afm
