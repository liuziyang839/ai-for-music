#pragma once
#include "Commands.h"
#include <tracktion_graph/tracktion_graph.h>
#include <tracktion_engine/playback/graph/tracktion_TracktionEngineNode.h>
#include <tracktion_engine/playback/graph/tracktion_EditNodeBuilder.h>

namespace afm {
inline constexpr auto monitorAnchorType = "afm_input_monitor";
void registerTrackMonitoring(te::Engine&);
void ensureMonitorAnchor(te::AudioTrack&, juce::UndoManager*);
std::unique_ptr<te::graph::Node> addTrackMonitoring(te::AudioTrack&, std::unique_ptr<te::graph::Node>,
    te::graph::PlayHeadState&, const te::CreateNodeParams&);
} // namespace afm
