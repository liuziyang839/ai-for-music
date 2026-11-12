#include "BuiltinContinuity.h"
#include <tracktion_graph/tracktion_graph.h>
#include <array>

namespace afm {
namespace { std::map<te::Edit*, BuiltinContinuity*> managers; } // Message thread only.
struct BuiltinContinuity::OutputState {
    std::atomic<unsigned> requested{0};
    // The device's active audio graph is the single reader/writer of these.
    unsigned accepted = 0;
    unsigned builtGeneration = 0, activeGeneration = 0;
    int remaining = 0;
    bool armed = false;
    std::array<float, 64> last{};
};
class BuiltinContinuity::OutputNode final : public te::graph::Node {
public:
    OutputNode(std::unique_ptr<Node> source, std::shared_ptr<OutputState> output)
        : input(std::move(source)), state(std::move(output)), generation(++state->builtGeneration) {
        setOptimisations({te::graph::ClearBuffers::no, te::graph::AllocateAudioBuffer::yes});
    }
    te::graph::NodeProperties getNodeProperties() override {
        auto props = input->getNodeProperties(); props.nodeID = 0; return props;
    }
    std::vector<Node*> getDirectInputNodes() override { return {input.get()}; }
    bool isReadyToProcess() override { return input->hasProcessed(); }
    void prepareToPlay(const te::graph::PlaybackInitialisationInfo& info) override {
        guardLength = std::max(1, (int)std::lround(info.sampleRate * .02));
        fadeLength = std::max(1, (int)std::lround(info.sampleRate * .005));
        coefficient = (float)std::exp(-1 / (info.sampleRate * .00025));
    }
    void process(ProcessContext& pc) override {
        const auto source = input->getProcessedOutput();
        auto dest = pc.buffers.audio;
        const auto requested = state->requested.load(std::memory_order_relaxed);
        if (requested != state->accepted) {
            state->accepted = requested; state->remaining = guardLength + fadeLength; state->armed = true;
        }
        // The same history survives graph replacement. Restart the short guard
        // when the new graph actually runs, including its latency FIFO priming.
        if (state->activeGeneration != generation && state->armed) {
            state->remaining = guardLength + fadeLength; state->armed = false;
        }
        state->activeGeneration = generation;
        for (choc::buffer::FrameCount i = 0; i < dest.getNumFrames(); ++i) {
            for (choc::buffer::ChannelCount c = 0; c < dest.getNumChannels(); ++c) {
                const auto raw = source.audio.getSample(c, i);
                auto value = raw;
                if (c < state->last.size()) {
                    if (state->remaining > 0) {
                        const auto filtered = raw + coefficient * (state->last[c] - raw);
                        const auto weight = std::min(1.0f, (float)state->remaining / fadeLength);
                        value = raw + weight * (filtered - raw);
                    }
                    state->last[c] = value;
                }
                dest.getSample(c, i) = value;
            }
            if (state->remaining > 0) --state->remaining;
        }
        pc.buffers.midi.copyFrom(source.midi);
    }
private:
    std::unique_ptr<Node> input;
    std::shared_ptr<OutputState> state;
    const unsigned generation;
    int guardLength = 960, fadeLength = 240;
    float coefficient = 0;
};
BuiltinContinuity::BuiltinContinuity(te::Edit& owner) : edit(owner) {
    managers[&edit] = this;
    edit.getTransport().addListener(this);
    playbackContextChanged();
}
BuiltinContinuity::~BuiltinContinuity() {
    edit.getTransport().removeListener(this);
    if (auto* context = edit.getCurrentPlaybackContext()) context->setInsertOptionalLastStageNodeForDeviceCallback({});
    managers.erase(&edit);
}
void BuiltinContinuity::playbackContextChanged() {
    if (auto* context = edit.getCurrentPlaybackContext()) {
        context->setInsertOptionalLastStageNodeForDeviceCallback([this](te::OutputDevice& device,
            const te::CreateNodeParams&, std::unique_ptr<te::graph::Node> input) -> std::unique_ptr<te::graph::Node> {
            auto& state = outputs[&device];
            if (!state) state = std::make_shared<OutputState>();
            return std::make_unique<OutputNode>(std::move(input), state);
        });
        // Context allocation notifies listeners after constructing its first
        // graph. Install the hook on the next build before any latency change.
        edit.restartPlayback();
    }
}
void BuiltinContinuity::arm() {
    if (edit.getTransport().isPlaying())
        for (auto& [device, state] : outputs) state->requested.fetch_add(1, std::memory_order_relaxed);
}
void requestBuiltinLatencyChange(te::Edit& edit) {
    if (const auto found = managers.find(&edit); found != managers.end()) found->second->arm();
    edit.restartPlayback();
}
}
