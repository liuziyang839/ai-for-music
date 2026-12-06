#include "ChannelStrip.h"
#include "Commands.h"
#include "TrackFolders.h"
#include <tracktion_graph/tracktion_graph/tracktion_TestUtilities.h>
#include <tracktion_graph/tracktion_graph/tracktion_TestNodes.h>
#include <tracktion_engine/playback/graph/tracktion_TracktionEngineNode.h>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <set>

namespace afm {
using namespace juce;
namespace tg = tracktion::graph;

namespace {
const Identifier trackDelayProperty("AFM_TRACK_DELAY_MS");
constexpr int listenBusId = -0x4c49534e;          // private bus for the AFL / PFL taps
constexpr double listenFadeSeconds = 0.005;

//==============================================================================
// Listen state: one per edit, shared by the graph nodes and the message thread.
struct ListenSlot { std::atomic<bool> on{false}; };

struct ListenState {
    std::atomic<int> prefader{0};                  // 0 = AFL, 1 = PFL
    std::atomic<int> active{0};                    // channels being listened to
    std::mutex lock;
    std::map<uint64, std::shared_ptr<ListenSlot>> slots;

    std::shared_ptr<ListenSlot> slot(uint64 id) {
        const std::scoped_lock guard(lock);
        auto& found = slots[id];
        if (!found) found = std::make_shared<ListenSlot>();
        return found;
    }
    void recount() {
        int count = 0;
        for (const auto& [id, s] : slots) count += s->on.load() ? 1 : 0;
        active.store(count, std::memory_order_release);
    }
};

std::mutex registryLock;
std::map<const te::Edit*, std::shared_ptr<ListenState>> registry;

std::shared_ptr<ListenState> listenState(const te::Edit& edit) {
    const std::scoped_lock guard(registryLock);
    auto& state = registry[&edit];
    if (!state) state = std::make_shared<ListenState>();
    return state;
}

bool canListen(const te::AudioTrack& track) {
    return !isVcaTrack(track) && (!isFolderTrack(track) || isSummingFolder(track));
}

//==============================================================================
// Copies its input; used to keep the main signal flowing past a side branch.
class SplitNode final : public tg::Node {
public:
    SplitNode(std::shared_ptr<Node> mainInput, std::unique_ptr<Node> sideSink, size_t salt)
        : mainNode(std::move(mainInput)), sideNode(std::move(sideSink)), hashSalt(salt) {
        setOptimisations({tg::ClearBuffers::no, tg::AllocateAudioBuffer::yes});
    }
    tg::NodeProperties getNodeProperties() override {
        auto props = mainNode->getNodeProperties();
        if (props.nodeID != 0) tracktion::hash_combine(props.nodeID, hashSalt);
        return props;
    }
    std::vector<Node*> getDirectInputNodes() override { return {mainNode.get(), sideNode.get()}; }
    bool isReadyToProcess() override { return mainNode->hasProcessed() && sideNode->hasProcessed(); }
    void process(ProcessContext& pc) override {
        auto src = mainNode->getProcessedOutput();
        const auto channels = std::min(pc.buffers.audio.getNumChannels(), src.audio.getNumChannels());
        if (channels > 0) choc::buffer::copy(pc.buffers.audio.getFirstChannels(channels), src.audio.getFirstChannels(channels));
        if (channels < pc.buffers.audio.getNumChannels())
            pc.buffers.audio.getChannelRange({channels, pc.buffers.audio.getNumChannels()}).clear();
        pc.buffers.midi.copyFrom(src.midi);
    }
private:
    std::shared_ptr<Node> mainNode;
    std::unique_ptr<Node> sideNode;
    const size_t hashSalt;
};

// A stereo copy of the channel that fades in while this channel is listened to at this tap point.
class ListenTapNode final : public tg::Node {
public:
    ListenTapNode(std::unique_ptr<Node> source, std::shared_ptr<ListenState> s, std::shared_ptr<ListenSlot> sl, bool pre, size_t salt)
        : input(std::move(source)), state(std::move(s)), slot(std::move(sl)), prefader(pre), hashSalt(salt) {
        setOptimisations({tg::ClearBuffers::no, tg::AllocateAudioBuffer::yes});
    }
    tg::NodeProperties getNodeProperties() override {
        auto props = input->getNodeProperties();
        props.hasAudio = true; props.hasMidi = false; props.numberOfChannels = 2;
        if (props.nodeID != 0) tracktion::hash_combine(props.nodeID, hashSalt);
        return props;
    }
    std::vector<Node*> getDirectInputNodes() override { return {input.get()}; }
    bool isReadyToProcess() override { return input->hasProcessed(); }
    void prepareToPlay(const tg::PlaybackInitialisationInfo& info) override {
        step = 1.0f / (float)std::max(1.0, std::round(info.sampleRate * listenFadeSeconds));
        weight = target();
    }
    void process(ProcessContext& pc) override {
        auto dest = pc.buffers.audio;
        pc.buffers.midi.clear();
        const float goal = target();
        if (weight == 0.0f && goal == 0.0f) { dest.clear(); return; }
        const auto src = input->getProcessedOutput().audio;
        const auto sourceChannels = src.getNumChannels();
        for (choc::buffer::FrameCount f = 0; f < dest.getNumFrames(); ++f) {
            if (weight < goal) weight = std::min(goal, weight + step);
            else if (weight > goal) weight = std::max(goal, weight - step);
            for (choc::buffer::ChannelCount c = 0; c < dest.getNumChannels(); ++c) {
                const float sample = sourceChannels == 0 ? 0.0f : src.getSample(std::min(c, sourceChannels - 1), f);
                dest.getSample(c, f) = sample * weight;
            }
        }
    }
private:
    float target() const noexcept {
        return slot->on.load(std::memory_order_relaxed) && (state->prefader.load(std::memory_order_relaxed) == 1) == prefader ? 1.0f : 0.0f;
    }
    std::unique_ptr<Node> input;
    std::shared_ptr<ListenState> state;
    std::shared_ptr<ListenSlot> slot;
    const bool prefader;
    const size_t hashSalt;
    float weight = 0.0f, step = 1.0f / 240.0f;
};

// One side of the monitor's listen switch: the main output while nothing is listened to, the listen bus otherwise.
class ListenGateNode final : public tg::Node {
public:
    ListenGateNode(std::unique_ptr<Node> source, std::shared_ptr<ListenState> s, bool listenSide, size_t salt)
        : input(std::move(source)), state(std::move(s)), listen(listenSide), hashSalt(salt) {
        setOptimisations({tg::ClearBuffers::no, tg::AllocateAudioBuffer::yes});
    }
    tg::NodeProperties getNodeProperties() override {
        auto props = input->getNodeProperties();
        if (props.nodeID != 0) tracktion::hash_combine(props.nodeID, hashSalt);
        return props;
    }
    std::vector<Node*> getDirectInputNodes() override { return {input.get()}; }
    bool isReadyToProcess() override { return input->hasProcessed(); }
    void prepareToPlay(const tg::PlaybackInitialisationInfo& info) override {
        step = 1.0f / (float)std::max(1.0, std::round(info.sampleRate * listenFadeSeconds));
        weight = target();
    }
    void process(ProcessContext& pc) override {
        auto dest = pc.buffers.audio;
        const auto src = input->getProcessedOutput();
        const float goal = target();
        if (weight == 0.0f && goal == 0.0f) { dest.clear(); pc.buffers.midi.clear(); return; }
        const auto sourceChannels = src.audio.getNumChannels();
        if (weight == 1.0f && goal == 1.0f) {
            const auto copied = std::min(sourceChannels, dest.getNumChannels());
            if (copied > 0) choc::buffer::copy(dest.getFirstChannels(copied), src.audio.getFirstChannels(copied));
            if (copied < dest.getNumChannels()) dest.getChannelRange({copied, dest.getNumChannels()}).clear();
            pc.buffers.midi.copyFrom(src.midi);
            return;
        }
        for (choc::buffer::FrameCount f = 0; f < dest.getNumFrames(); ++f) {
            if (weight < goal) weight = std::min(goal, weight + step);
            else if (weight > goal) weight = std::max(goal, weight - step);
            for (choc::buffer::ChannelCount c = 0; c < dest.getNumChannels(); ++c)
                dest.getSample(c, f) = (c < sourceChannels ? src.audio.getSample(c, f) : 0.0f) * weight;
        }
        if (goal > 0.0f) pc.buffers.midi.copyFrom(src.midi); else pc.buffers.midi.clear();
    }
private:
    float target() const noexcept { return (state->active.load(std::memory_order_relaxed) > 0) == listen ? 1.0f : 0.0f; }
    std::unique_ptr<Node> input;
    std::shared_ptr<ListenState> state;
    const bool listen;
    const size_t hashSalt;
    float weight = 1.0f, step = 1.0f / 240.0f;
};

std::unique_ptr<tg::Node> addListenTap(te::AudioTrack& track, std::unique_ptr<tg::Node> node, const te::CreateNodeParams& params, bool prefader) {
    if (!node || params.forRendering || !canListen(track)) return node;
    auto state = listenState(track.edit);
    auto slot = state->slot(track.itemID.getRawID());
    const size_t salt = (size_t)track.itemID.getRawID() ^ (prefader ? 0x50464c546170ull : 0x41464c546170ull);
    auto shared = std::shared_ptr<tg::Node>(std::move(node));
    auto tap = tg::makeNode<tg::ForwardingNode>(shared, salt ^ 0x466f7277ull);
    auto gated = std::make_unique<ListenTapNode>(std::move(tap), state, slot, prefader, salt ^ 0x47617465ull);
    auto send = tg::makeNode<tg::SendNode>(std::move(gated), listenBusId, nullptr, salt ^ 0x53656e64ull);
    auto sink = tg::makeNode<tg::SinkNode>(std::move(send));
    return std::make_unique<SplitNode>(std::move(shared), std::move(sink), salt ^ 0x53706c74ull);
}

//==============================================================================
// Track delay: positive values delay audio and MIDI; negative ones report latency so the track plays early.
class TrackDelayNode final : public tg::Node {
public:
    TrackDelayNode(std::unique_ptr<Node> source, int offsetSamples, size_t salt)
        : input(std::move(source)), offset(offsetSamples), hashSalt(salt) {
        setOptimisations({tg::ClearBuffers::no, tg::AllocateAudioBuffer::yes});
    }
    tg::NodeProperties getNodeProperties() override {
        auto props = input->getNodeProperties();
        if (offset < 0) props.latencyNumSamples += -offset;
        if (props.nodeID != 0) { tracktion::hash_combine(props.nodeID, hashSalt); tracktion::hash_combine(props.nodeID, (size_t)(int64)offset); }
        return props;
    }
    std::vector<Node*> getDirectInputNodes() override { return {input.get()}; }
    bool isReadyToProcess() override { return input->hasProcessed(); }
    void prepareToPlay(const tg::PlaybackInitialisationInfo& info) override {
        if (offset <= 0) return;
        delay.setLatencyNumSamples(offset);
        delay.prepareToPlay(info.sampleRate, info.blockSize, std::max(1, input->getNodeProperties().numberOfChannels));
    }
    void process(ProcessContext& pc) override {
        auto src = input->getProcessedOutput();
        auto dest = pc.buffers.audio;
        const auto channels = std::min(src.audio.getNumChannels(), dest.getNumChannels());
        if (offset <= 0) {
            if (channels > 0) choc::buffer::copy(dest.getFirstChannels(channels), src.audio.getFirstChannels(channels));
            if (channels < dest.getNumChannels()) dest.getChannelRange({channels, dest.getNumChannels()}).clear();
            pc.buffers.midi.copyFrom(src.midi);
            return;
        }
        dest.clear();
        if (channels > 0) {
            delay.writeAudio(src.audio.getFirstChannels(channels));
            delay.readAudioOverwriting(dest.getFirstChannels(channels));
        }
        pc.buffers.midi.clear();
        delay.writeMIDI(src.midi);
        delay.readMIDI(pc.buffers.midi, (int)dest.getNumFrames());
    }
private:
    std::unique_ptr<Node> input;
    const int offset;
    const size_t hashSalt;
    tg::LatencyProcessor delay;
};

std::unique_ptr<tg::Node> applyTrackDelay(te::AudioTrack& track, std::unique_ptr<tg::Node> node, const te::CreateNodeParams& params) {
    if (!node || isFrozenTrack(track)) return node;
    const auto ms = trackDelayMs(track);
    const int samples = (int)std::llround(ms * 0.001 * params.sampleRate);
    if (samples == 0) return node;
    return std::make_unique<TrackDelayNode>(std::move(node), samples, (size_t)track.itemID.getRawID() ^ 0x5472446cull);
}

//==============================================================================
// Rebuilds the graph when a track delay changes (undo and redo included) and forgets listens on deleted tracks.
struct EditWatcher final : private ValueTree::Listener, private AsyncUpdater {
    explicit EditWatcher(te::Edit& e) : edit(e) { edit.state.addListener(this); }
    ~EditWatcher() override { edit.state.removeListener(this); cancelPendingUpdate(); }
    void valueTreePropertyChanged(ValueTree&, const Identifier& id) override {
        // Rebuild right away so playback started by the next command already hears the new offset.
        if (id == trackDelayProperty) edit.restartPlayback();
    }
    void valueTreeChildRemoved(ValueTree&, ValueTree& child, int) override {
        if (child.hasType(te::IDs::TRACK)) { prune = true; triggerAsyncUpdate(); }
    }
    void handleAsyncUpdate() override {
        if (std::exchange(prune, false)) {
            auto state = listenState(edit);
            std::set<uint64> present;
            for (auto* track : te::getAudioTracks(edit)) present.insert(track->itemID.getRawID());
            const std::scoped_lock guard(state->lock);
            for (auto& [id, slot] : state->slots) if (!present.contains(id)) slot->on = false;
            state->recount();
        }
    }
    te::Edit& edit;
    bool prune = false;
};
std::map<const te::Edit*, std::unique_ptr<EditWatcher>> watchers;     // message thread only
}

//==============================================================================
double trackDelayMs(const te::AudioTrack& track) {
    return jlimit(-maxTrackDelayMs, maxTrackDelayMs, (double)track.state.getProperty(trackDelayProperty, 0.0));
}

bool isSoloSafe(const te::AudioTrack& track) {
    return (bool)track.state.getProperty(te::IDs::soloIsolate, false);
}

void installChannelStripHooks() {
    static bool installed = false;
    if (installed) return;
    installed = true;
    // Track delay sits ahead of the track's devices and its input monitoring, so live input is never delayed.
    auto prePlugin = te::EditNodeBuilder::createPrePluginTrackModulatorNode;
    te::EditNodeBuilder::createPrePluginTrackModulatorNode = [prePlugin](te::Track& track, std::unique_ptr<tg::Node> node,
            tg::PlayHeadState& playHead, const te::CreateNodeParams& params) -> std::unique_ptr<tg::Node> {
        if (auto* audio = dynamic_cast<te::AudioTrack*>(&track)) node = applyTrackDelay(*audio, std::move(node), params);
        if (prePlugin) node = prePlugin(track, std::move(node), playHead, params);
        return node;
    };
    auto preFader = te::EditNodeBuilder::createPreFaderTrackModulatorNode;
    te::EditNodeBuilder::createPreFaderTrackModulatorNode = [preFader](te::AudioTrack& track, std::unique_ptr<tg::Node> node,
            tg::PlayHeadState& playHead, const te::CreateNodeParams& params) -> std::unique_ptr<tg::Node> {
        if (preFader) node = preFader(track, std::move(node), playHead, params);
        return addListenTap(track, std::move(node), params, true);
    };
    auto postMute = te::EditNodeBuilder::createPostMuteTrackModulatorSendNode;
    te::EditNodeBuilder::createPostMuteTrackModulatorSendNode = [postMute](te::AudioTrack& track, std::unique_ptr<tg::Node> node,
            const te::CreateNodeParams& params) -> std::unique_ptr<tg::Node> {
        if (postMute) node = postMute(track, std::move(node), params);
        return addListenTap(track, std::move(node), params, false);
    };
}

std::unique_ptr<tg::Node> wrapChannelListen(te::Edit& edit, const te::CreateNodeParams& params, std::unique_ptr<tg::Node> node) {
    if (!node || params.forRendering) return node;
    auto state = listenState(edit);
    auto bus = tg::makeNode<tg::ReturnNode>(tg::makeNode<tg::SilentNode>(2), listenBusId);
    std::vector<std::unique_ptr<tg::Node>> sides;
    sides.push_back(std::make_unique<ListenGateNode>(std::move(node), state, false, 0x4d61696eull));
    sides.push_back(std::make_unique<ListenGateNode>(std::move(bus), state, true, 0x4c69736eull));
    auto sum = std::make_unique<tg::SummingNode>(std::move(sides));
    sum->setDoubleProcessingPrecision(edit.engine.getPropertyStorage().getProperty(te::SettingID::use64Bit, false));
    return sum;
}

void attachChannelStrip(te::Edit& edit) {
    listenState(edit);
    if (!watchers.contains(&edit)) watchers.emplace(&edit, std::make_unique<EditWatcher>(edit));
}

void detachChannelStrip(te::Edit& edit) {
    watchers.erase(&edit);
    const std::scoped_lock guard(registryLock);
    registry.erase(&edit);
}

var channelListenState(te::Edit& edit) {
    auto state = listenState(edit);
    Array<var> listening;
    {
        const std::scoped_lock guard(state->lock);
        for (auto* track : te::getAudioTracks(edit))
            if (auto found = state->slots.find(track->itemID.getRawID()); found != state->slots.end() && found->second->on)
                listening.add(track->itemID.toString());
    }
    return object({{"listenMode", state->prefader.load() ? "pfl" : "afl"}, {"listening", listening}});
}

var channelListenSet(te::Edit& edit, const var& p) {
    auto state = listenState(edit);
    if (p.hasProperty("listenMode")) {
        const auto mode = stringField(p, "listenMode");
        require(mode == "afl" || mode == "pfl", "listenMode must be afl or pfl");
        state->prefader = mode == "pfl" ? 1 : 0;
    }
    if (p.hasProperty("clear") && boolField(p, "clear")) {
        const std::scoped_lock guard(state->lock);
        for (auto& [id, slot] : state->slots) slot->on = false;
        state->recount();
    }
    if (p.hasProperty("trackId")) {
        const auto id = stringField(p, "trackId");
        te::AudioTrack* target = nullptr;
        for (auto* track : te::getAudioTracks(edit)) if (track->itemID.toString() == id) target = track;
        require(target != nullptr, "Track not found");
        require(canListen(*target), "This track has no audio of its own to listen to");
        const bool enabled = boolField(p, "enabled");
        const bool exclusive = p.hasProperty("exclusive") && boolField(p, "exclusive");
        auto slot = state->slot(target->itemID.getRawID());
        const std::scoped_lock guard(state->lock);
        if (exclusive) for (auto& [key, other] : state->slots) other->on = false;
        slot->on = enabled;
        state->recount();
    }
    return channelListenState(edit);
}

//==============================================================================
var Session::executeChannelStrip(const String& method, const var& p) {
    auto* t = track(stringField(p, "trackId"));
    if (method == "track.delay") {
        require(!edit->getTransport().isRecording(), "Stop recording before changing a track delay");
        require(!isVcaTrack(*t) && (!isFolderTrack(*t) || isSummingFolder(*t)), "This track has no audio to delay");
        const double ms = std::round(numberField(p, "ms", -maxTrackDelayMs, maxTrackDelayMs) * 100.0) / 100.0;
        if (std::abs(ms) < 0.005) t->state.removeProperty(trackDelayProperty, &edit->getUndoManager());
        else t->state.setProperty(trackDelayProperty, ms, &edit->getUndoManager());
        return object({{"trackId", t->itemID.toString()}, {"delayMs", trackDelayMs(*t)}});
    }
    if (method == "track.solo_safe") {
        const bool enabled = boolField(p, "enabled");
        require(!isVcaTrack(*t), "VCA tracks are not soloed");
        require(enabled || !isReturnTrack(*t), "Return tracks always stay safe so they follow their soloed sources");
        Array<te::AudioTrack*> targets{t};
        if (isFolderTrack(*t) && !isSummingFolder(*t)) targets.addArray(folderMembers(*t));
        for (auto* target : targets)
            if (!isReturnTrack(*target)) target->state.setProperty(te::IDs::soloIsolate, enabled, &edit->getUndoManager());
        return object({{"trackId", t->itemID.toString()}, {"soloSafe", isSoloSafe(*t)}});
    }
    throw std::runtime_error("Unknown channel strip command: " + method.toStdString());
}
}
