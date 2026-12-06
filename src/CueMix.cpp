#include "CueMix.h"
#include "MonitorSection.h"
#include "ChannelStrip.h"
#include "Commands.h"
#include "AudioDevices.h"
#include "BuiltinContinuity.h"
#include <tracktion_graph/tracktion_graph.h>
#include <tracktion_graph/tracktion_graph/tracktion_TestUtilities.h>
#include <tracktion_graph/tracktion_graph/tracktion_TestNodes.h>
#include <tracktion_engine/playback/graph/tracktion_TracktionEngineNode.h>
#include <tracktion_engine/playback/graph/tracktion_EditNodeBuilder.h>
#include <tracktion_engine/playback/graph/tracktion_ClickNode.h>
#include <tracktion_engine/playback/graph/tracktion_ChannelRemappingNode.h>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>

namespace afm {
using namespace juce;

namespace {

const Identifier cuesTreeType("AFM_CUES");
const Identifier cueTreeType("CUE");
const Identifier cueRenderIdProperty("AFM_RENDER_CUE_ID");
const Identifier metronomeTargetProperty("AFM_METRONOME_TARGET");

constexpr double cueSmoothingSeconds = 0.015;
constexpr double listenCrossfadeSeconds = 0.005;
constexpr int cueBaseBusId = -0x43554500;

static const char* const cuePalette[maxProjectCues] = {
    "#38bdf8", "#a78bfa", "#34d399", "#fbbf24"
};

struct CueGainParameter final : public te::AutomatableParameter {
    CueGainParameter(const String& tag, const String& label, te::Plugin& owner, Range<float> range)
        : AutomatableParameter(tag, label, owner, range) {}
    ~CueGainParameter() override { notifyListenersOfDeletion(); }
    String valueToString(float v) override { return Decibels::toString(te::volumeFaderPositionToDB(v) + 0.001); }
    float stringToValue(const String& s) override { return te::decibelsToVolumeFaderPosition(te::dbStringToDb(s)); }
};

struct CuePanParameter final : public te::AutomatableParameter {
    CuePanParameter(const String& tag, const String& label, te::Plugin& owner, Range<float> range)
        : AutomatableParameter(tag, label, owner, range) {}
    ~CuePanParameter() override { notifyListenersOfDeletion(); }
    String valueToString(float v) override { return te::getPanString(v); }
    float stringToValue(const String& s) override {
        const float v = s.retainCharacters("0123456789.-").getFloatValue();
        return s.contains(TRANS("Left")) ? -v : v;
    }
};

// Metronome target encoding for lock-free audio thread reads: 0 = main, 1 = cues, 2 = both.
int encodeMetronomeTarget(const String& target) noexcept {
    if (target == "main") return 0;
    if (target == "cues") return 1;
    return 2;
}

struct CueSlotRealtime {
    std::atomic<float> gainLinear{1.0f};
    std::atomic<float> clickGainLinear{-1.0f};
    std::atomic<float> peakLeft{0.0f};
    std::atomic<float> peakRight{0.0f};
};

struct CueRealtimeState {
    std::array<CueSlotRealtime, maxProjectCues> slots{};
    std::atomic<int> metronomeTarget{2};
    std::atomic<int> listenCueIndex{-1};
};

std::mutex gCueRegistryMutex;
std::map<const te::Edit*, std::shared_ptr<CueRealtimeState>> gCueRegistry;

std::shared_ptr<CueRealtimeState> getOrCreateRealtimeState(const te::Edit& edit) {
    const std::scoped_lock lock(gCueRegistryMutex);
    auto& ptr = gCueRegistry[&edit];
    if (!ptr) ptr = std::make_shared<CueRealtimeState>();
    return ptr;
}

std::shared_ptr<CueRealtimeState> findRealtimeState(const te::Edit& edit) {
    const std::scoped_lock lock(gCueRegistryMutex);
    const auto it = gCueRegistry.find(&edit);
    return it != gCueRegistry.end() ? it->second : nullptr;
}

void updateAtomicMax(std::atomic<float>& dest, float candidate) noexcept {
    float prev = dest.load(std::memory_order_relaxed);
    while (candidate > prev && !dest.compare_exchange_weak(prev, candidate, std::memory_order_relaxed)) {}
}

ValueTree cuesRoot(const te::Edit& edit) {
    return edit.state.getChildWithName(cuesTreeType);
}

StringArray orderedCueIds(const te::Edit& edit) {
    StringArray ids;
    if (const auto root = cuesRoot(edit); root.isValid())
        for (const auto& child : root)
            if (child.hasType(cueTreeType))
                ids.add(child["id"].toString());
    return ids;
}

ValueTree findCueTree(const te::Edit& edit, const String& cueId) {
    if (cueId.isEmpty()) return {};
    if (const auto root = cuesRoot(edit); root.isValid())
        for (const auto& child : root)
            if (child.hasType(cueTreeType) && child["id"].toString() == cueId)
                return child;
    return {};
}

bool isCueSendPreFader(te::AudioTrack& track, CueSendPlugin& send) {
    auto* volume = track.getVolumePlugin();
    if (!volume) return true;
    return track.pluginList.indexOf(&send) < track.pluginList.indexOf(volume);
}

bool canTrackSendToCue(const te::AudioTrack& track) {
    if (isVcaTrack(track)) return false;
    if (isFolderTrack(track) && !isSummingFolder(track)) return false;
    return true;
}

String validateCueName(const var& p, const String& fallback = {}) {
    if (!p.hasProperty("name")) return fallback;
    const auto name = stringField(p, "name").trim();
    require(name.isNotEmpty() && name.length() <= 100 && !name.containsAnyOf("\r\n\t"),
        "Cue name must be 1 to 100 characters on one line");
    return name;
}

String validateCueColor(const var& p, const String& fallback) {
    if (!p.hasProperty("color")) return fallback;
    const auto s = stringField(p, "color").trim();
    require(s.length() == 7 && s[0] == '#' && s.substring(1).containsOnly("0123456789abcdefABCDEF"),
        "Color must be #RRGGBB");
    return s.toLowerCase();
}

//==============================================================================
// Graph Nodes
//==============================================================================
class CueSplitNode final : public te::graph::Node {
public:
    CueSplitNode(std::shared_ptr<Node> mainInput, std::unique_ptr<Node> sideSink, size_t splitHash)
        : mainNode(std::move(mainInput)), sideNode(std::move(sideSink)), hashSalt(splitHash) {
        setOptimisations({te::graph::ClearBuffers::no, te::graph::AllocateAudioBuffer::yes});
    }

    te::graph::NodeProperties getNodeProperties() override {
        auto props = mainNode->getNodeProperties();
        if (props.nodeID != 0)
            te::hash_combine(props.nodeID, hashSalt);
        return props;
    }

    std::vector<Node*> getDirectInputNodes() override {
        return {mainNode.get(), sideNode.get()};
    }

    bool isReadyToProcess() override {
        return mainNode->hasProcessed() && sideNode->hasProcessed();
    }

    void process(ProcessContext& pc) override {
        auto src = mainNode->getProcessedOutput();
        const auto numCh = std::min(pc.buffers.audio.getNumChannels(), src.audio.getNumChannels());
        if (numCh > 0)
            choc::buffer::copy(pc.buffers.audio.getFirstChannels(numCh), src.audio.getFirstChannels(numCh));
        if (numCh < pc.buffers.audio.getNumChannels())
            pc.buffers.audio.getChannelRange({numCh, pc.buffers.audio.getNumChannels()}).clear();
        pc.buffers.midi.copyFrom(src.midi);
    }

private:
    std::shared_ptr<Node> mainNode;
    std::unique_ptr<Node> sideNode;
    const size_t hashSalt;
};

class CuePanGainNode final : public te::graph::Node {
public:
    CuePanGainNode(std::unique_ptr<Node> source, CueSendPlugin& send, te::graph::PlayHeadState& phs)
        : input(std::move(source)), pluginPtr(&send), sendPlugin(send), playHeadState(phs) {
        setOptimisations({te::graph::ClearBuffers::no, te::graph::AllocateAudioBuffer::yes});
    }

    te::graph::NodeProperties getNodeProperties() override {
        auto props = input->getNodeProperties();
        props.hasAudio = true;
        props.hasMidi = false;
        props.numberOfChannels = 2;
        if (props.nodeID != 0) {
            te::hash_combine(props.nodeID, static_cast<size_t>(sendPlugin.itemID.getRawID()));
            te::hash_combine(props.nodeID, static_cast<size_t>(0x43756550616eull));
        }
        return props;
    }

    std::vector<Node*> getDirectInputNodes() override { return {input.get()}; }
    bool isReadyToProcess() override { return input->hasProcessed(); }

    void prepareToPlay(const te::graph::PlaybackInitialisationInfo& info) override {
        sampleRate = info.sampleRate;
        if (const auto props = input->getNodeProperties(); props.latencyNumSamples > 0)
            automationAdjustmentTime = te::TimeDuration::fromSamples(-props.latencyNumSamples, sampleRate);

        if (sendPlugin.isAutomationNeeded() && sendPlugin.edit.getAutomationRecordManager().isReadingAutomation()) {
            const auto startPos = te::TimePosition::fromSamples(playHeadState.playHead.getPosition(), sampleRate) + automationAdjustmentTime;
            sendPlugin.updateParameterStreams(startPos);
        }

        float gainL = 0.0f, gainR = 0.0f;
        computeTargets(gainL, gainR);
        smoothedGainL.setCurrentAndTargetValue(gainL);
        smoothedGainR.setCurrentAndTargetValue(gainR);
        smoothedGainL.reset(sampleRate, cueSmoothingSeconds);
        smoothedGainR.reset(sampleRate, cueSmoothingSeconds);
        smoothedGainL.setCurrentAndTargetValue(gainL);
        smoothedGainR.setCurrentAndTargetValue(gainR);
    }

    void process(ProcessContext& pc) override {
        if (sendPlugin.isAutomationNeeded() && sendPlugin.edit.getAutomationRecordManager().isReadingAutomation()) {
            const auto editSamplePos = playHeadState.playHead.referenceSamplePositionToTimelinePosition(pc.referenceSampleRange.getStart());
            const auto editTime = te::TimePosition::fromSamples(editSamplePos, sampleRate) + automationAdjustmentTime;
            sendPlugin.updateParameterStreams(editTime);
        }

        float gainL = 0.0f, gainR = 0.0f;
        computeTargets(gainL, gainR);
        smoothedGainL.setTargetValue(gainL);
        smoothedGainR.setTargetValue(gainR);

        auto dest = pc.buffers.audio;
        pc.buffers.midi.clear();

        if (!smoothedGainL.isSmoothing() && !smoothedGainR.isSmoothing() && gainL == 0.0f && gainR == 0.0f) {
            dest.clear();
            return;
        }

        const auto src = input->getProcessedOutput().audio;
        const auto srcChans = src.getNumChannels();
        const auto numFrames = dest.getNumFrames();
        if (srcChans == 0 || numFrames == 0) {
            dest.clear();
            return;
        }

        choc::buffer::copy(dest.getChannelRange({0, 1}), src.getChannelRange({0, 1}));
        if (srcChans > 1)
            choc::buffer::copy(dest.getChannelRange({1, 2}), src.getChannelRange({1, 2}));
        else
            choc::buffer::copy(dest.getChannelRange({1, 2}), src.getChannelRange({0, 1}));

        auto audioBuf = te::graph::toAudioBuffer(dest);
        smoothedGainL.applyGain(audioBuf.getWritePointer(0), (int)numFrames);
        smoothedGainR.applyGain(audioBuf.getWritePointer(1), (int)numFrames);
    }

private:
    void computeTargets(float& gainL, float& gainR) const noexcept {
        if (!sendPlugin.isEnabled()) {
            gainL = 0.0f;
            gainR = 0.0f;
            return;
        }
        te::getGainsFromVolumeFaderPositionAndPan(
            sendPlugin.gain->getCurrentValue(),
            sendPlugin.pan->getCurrentValue(),
            te::getDefaultPanLaw(),
            gainL, gainR);
    }

    std::unique_ptr<Node> input;
    te::Plugin::Ptr pluginPtr;
    CueSendPlugin& sendPlugin;
    te::graph::PlayHeadState& playHeadState;
    double sampleRate = 48000.0;
    te::TimeDuration automationAdjustmentTime;
    SmoothedValue<float> smoothedGainL, smoothedGainR;
};

class CueBusGainAndMeterNode final : public te::graph::Node {
public:
    CueBusGainAndMeterNode(std::unique_ptr<Node> source, std::shared_ptr<CueRealtimeState> state, int slot, bool updateMeters)
        : input(std::move(source)), rt(std::move(state)), slotIndex(slot), meterEnabled(updateMeters) {
        setOptimisations({te::graph::ClearBuffers::no, te::graph::AllocateAudioBuffer::yes});
    }

    te::graph::NodeProperties getNodeProperties() override {
        auto props = input->getNodeProperties();
        props.hasAudio = true;
        props.hasMidi = false;
        props.numberOfChannels = 2;
        if (props.nodeID != 0)
            te::hash_combine(props.nodeID, static_cast<size_t>(0x437565427573ull + (size_t)slotIndex));
        return props;
    }

    std::vector<Node*> getDirectInputNodes() override { return {input.get()}; }
    bool isReadyToProcess() override { return input->hasProcessed(); }

    void prepareToPlay(const te::graph::PlaybackInitialisationInfo& info) override {
        const float g = rt->slots[(size_t)slotIndex].gainLinear.load(std::memory_order_relaxed);
        smoothedGain.reset(info.sampleRate, cueSmoothingSeconds);
        smoothedGain.setCurrentAndTargetValue(g);
    }

    void process(ProcessContext& pc) override {
        const auto src = input->getProcessedOutput().audio;
        auto dest = pc.buffers.audio;
        pc.buffers.midi.clear();

        const float target = rt->slots[(size_t)slotIndex].gainLinear.load(std::memory_order_relaxed);
        smoothedGain.setTargetValue(target);

        const auto srcChans = src.getNumChannels();
        const auto numFrames = dest.getNumFrames();
        if (srcChans == 0 || numFrames == 0 || (!smoothedGain.isSmoothing() && target == 0.0f)) {
            dest.clear();
            return;
        }

        choc::buffer::copy(dest.getChannelRange({0, 1}), src.getChannelRange({0, 1}));
        if (srcChans > 1)
            choc::buffer::copy(dest.getChannelRange({1, 2}), src.getChannelRange({1, 2}));
        else
            choc::buffer::copy(dest.getChannelRange({1, 2}), src.getChannelRange({0, 1}));

        auto audioBuf = te::graph::toAudioBuffer(dest);
        smoothedGain.applyGain(audioBuf, (int)numFrames);

        float maxL = 0.0f, maxR = 0.0f;
        float* chL = audioBuf.getWritePointer(0);
        float* chR = audioBuf.getWritePointer(1);
        for (choc::buffer::FrameCount i = 0; i < numFrames; ++i) {
            if (!std::isnormal(chL[i])) chL[i] = 0.0f;
            if (!std::isnormal(chR[i])) chR[i] = 0.0f;
            maxL = std::max(maxL, std::abs(chL[i]));
            maxR = std::max(maxR, std::abs(chR[i]));
        }

        if (meterEnabled) {
            updateAtomicMax(rt->slots[(size_t)slotIndex].peakLeft, maxL);
            updateAtomicMax(rt->slots[(size_t)slotIndex].peakRight, maxR);
        }
    }

private:
    std::unique_ptr<Node> input;
    std::shared_ptr<CueRealtimeState> rt;
    const int slotIndex;
    const bool meterEnabled;
    SmoothedValue<float> smoothedGain;
};

class CueMuxBranchNode final : public te::graph::Node {
public:
    CueMuxBranchNode(std::unique_ptr<Node> source, std::shared_ptr<CueRealtimeState> state, int branchIdx)
        : input(std::move(source)), rt(std::move(state)), branch(branchIdx) {
        setOptimisations({te::graph::ClearBuffers::no, te::graph::AllocateAudioBuffer::yes});
    }

    te::graph::NodeProperties getNodeProperties() override {
        auto props = input->getNodeProperties();
        if (props.nodeID != 0)
            te::hash_combine(props.nodeID, static_cast<size_t>(0x4375654d7578ull + (size_t)(branch + 2)));
        return props;
    }

    std::vector<Node*> getDirectInputNodes() override { return {input.get()}; }
    bool isReadyToProcess() override { return input->hasProcessed(); }

    void prepareToPlay(const te::graph::PlaybackInitialisationInfo& info) override {
        const int active = rt->listenCueIndex.load(std::memory_order_relaxed);
        const float initial = (active == branch) ? 1.0f : 0.0f;
        step = 1.0f / (float)std::max(1.0, std::round(info.sampleRate * listenCrossfadeSeconds));
        weight = initial;
    }

    void process(ProcessContext& pc) override {
        const auto src = input->getProcessedOutput();
        auto dest = pc.buffers.audio;
        const float target = (rt->listenCueIndex.load(std::memory_order_relaxed) == branch) ? 1.0f : 0.0f;

        if (weight == 0.0f && target == 0.0f) {
            dest.clear();
            pc.buffers.midi.clear();
            return;
        }

        const auto srcChans = src.audio.getNumChannels();
        const auto dstChans = dest.getNumChannels();
        const auto numFrames = dest.getNumFrames();

        if (weight == 1.0f && target == 1.0f) {
            const auto copyCh = std::min(srcChans, dstChans);
            if (copyCh > 0)
                choc::buffer::copy(dest.getFirstChannels(copyCh), src.audio.getFirstChannels(copyCh));
            if (copyCh < dstChans)
                dest.getChannelRange({copyCh, dstChans}).clear();
            pc.buffers.midi.copyFrom(src.midi);
            return;
        }

        for (choc::buffer::FrameCount f = 0; f < numFrames; ++f) {
            if (weight < target) weight = std::min(target, weight + step);
            else if (weight > target) weight = std::max(target, weight - step);

            for (choc::buffer::ChannelCount c = 0; c < dstChans; ++c) {
                const float sample = c < srcChans ? src.audio.getSample(c, f)
                    : (srcChans == 1 ? src.audio.getSample(0, f) : 0.0f);
                dest.getSample(c, f) = sample * weight;
            }
        }
        if (target > 0.0f) pc.buffers.midi.copyFrom(src.midi);
        else pc.buffers.midi.clear();
    }

private:
    std::unique_ptr<Node> input;
    std::shared_ptr<CueRealtimeState> rt;
    const int branch;
    float weight = 0.0f;
    float step = 1.0f / 240.0f;
};

std::unique_ptr<te::graph::Node> buildCueBusNode(te::Edit& edit, const std::shared_ptr<CueRealtimeState>& rt,
                                                 int slotIndex, const te::CreateNodeParams& params, bool updateMeters) {
    const int busId = cueBaseBusId - slotIndex;
    auto returnNode = te::graph::makeNode<te::graph::ReturnNode>(
        te::graph::makeNode<te::graph::SilentNode>(2), busId);

    auto clickGain = [rt, slotIndex]() noexcept -> float {
        if (rt->metronomeTarget.load(std::memory_order_relaxed) == 0)
            return 0.0f;
        const float cg = rt->slots[(size_t)slotIndex].clickGainLinear.load(std::memory_order_relaxed);
        return cg >= 0.0f ? cg : 0.0f;
    };

    auto clickNode = te::graph::makeNode<te::ClickNode>(
        edit, 2, false, params.processState.playHeadState.playHead,
        std::move(clickGain), static_cast<size_t>(0x437565436c6bull + (size_t)slotIndex));

    auto summed = te::graph::makeSummingNode({returnNode.release(), clickNode.release()});
    summed->setDoubleProcessingPrecision(edit.engine.getPropertyStorage().getProperty(te::SettingID::use64Bit, false));

    return std::make_unique<CueBusGainAndMeterNode>(std::move(summed), rt, slotIndex, updateMeters);
}

int maxAvailableOutputChannels(te::Engine& engine) {
    auto* device = engine.getDeviceManager().deviceManager.getCurrentAudioDevice();
    if (!device || !device->isOpen()) return 0;
    return device->getOutputChannelNames().size();
}

} // namespace

//==============================================================================
// CueSendPlugin
//==============================================================================
const char* CueSendPlugin::xmlTypeName = cueSendPluginType;

CueSendPlugin::CueSendPlugin(te::PluginCreationInfo info) : Plugin(info) {
    auto* um = getUndoManager();
    cueId.referTo(state, "cueId", um);
    gainValue.referTo(state, "gain", um, te::decibelsToVolumeFaderPosition(0.0f));
    panValue.referTo(state, "pan", um, 0.0f);

    addAutomatableParameter(gain = new CueGainParameter(
        "gain", "Cue Send Level", *this, {0.0f, te::decibelsToVolumeFaderPosition(12.0f)}));
    addAutomatableParameter(pan = new CuePanParameter(
        "pan", "Cue Send Pan", *this, {-1.0f, 1.0f}));

    gain->attachToCurrentValue(gainValue);
    pan->attachToCurrentValue(panValue);
}

CueSendPlugin::~CueSendPlugin() {
    notifyListenersOfDeletion();
    gain->detachFromCurrentValue();
    pan->detachFromCurrentValue();
}

ValueTree CueSendPlugin::create() {
    ValueTree v(te::IDs::PLUGIN);
    v.setProperty(te::IDs::type, xmlTypeName, nullptr);
    return v;
}

void CueSendPlugin::restorePluginStateFromValueTree(const ValueTree& v) {
    te::copyPropertiesToCachedValues(v, cueId, gainValue, panValue);
    for (auto* p : getAutomatableParameters())
        p->updateFromAttachedValue();
}

float CueSendPlugin::staticDb() const {
    const float raw = state.hasProperty(staticCueGainProperty)
        ? (float)state[staticCueGainProperty]
        : gain->getCurrentExplicitValue();
    return te::volumeFaderPositionToDB(raw);
}

float CueSendPlugin::staticPanValue() const {
    return state.hasProperty(staticCuePanProperty)
        ? (float)state[staticCuePanProperty]
        : pan->getCurrentExplicitValue();
}

void CueSendPlugin::setStaticDb(float db, UndoManager* um) {
    const float pos = gain->getValueRange().clipValue(te::decibelsToVolumeFaderPosition(db));
    gain->setParameter(pos, sendNotification);
    state.setProperty(staticCueGainProperty, pos, um);
}

void CueSendPlugin::setStaticPanValue(float p, UndoManager* um) {
    if (p >= -0.005f && p <= 0.005f) p = 0.0f;
    const float clamped = jlimit(-1.0f, 1.0f, p);
    pan->setParameter(clamped, sendNotification);
    state.setProperty(staticCuePanProperty, clamped, um);
}

//==============================================================================
// Engine Registration & Realtime Sync
//==============================================================================
namespace {
void augmentLiveCues(te::EditPlaybackContext& epc, const te::CreateNodeParams& params,
                     std::unique_ptr<te::graph::Node>& defaultDeviceNode,
                     std::vector<std::unique_ptr<te::graph::Node>>& extraOutputNodes) {
    auto& edit = epc.edit;
    const auto root = cuesRoot(edit);
    if (!root.isValid()) return;

    std::vector<ValueTree> cueTrees;
    for (const auto& child : root)
        if (child.hasType(cueTreeType) && (int)cueTrees.size() < maxProjectCues)
            cueTrees.push_back(child);
    if (cueTrees.empty()) return;

    auto rt = getOrCreateRealtimeState(edit);
    const int maxCh = maxAvailableOutputChannels(edit.engine);

    std::vector<std::unique_ptr<te::graph::Node>> muxBranches;
    muxBranches.push_back(std::make_unique<CueMuxBranchNode>(std::move(defaultDeviceNode), rt, -1));

    for (int i = 0; i < (int)cueTrees.size(); ++i) {
        auto sharedCueBus = std::shared_ptr<te::graph::Node>(buildCueBusNode(edit, rt, i, params, true));
        auto listenTap = te::graph::makeNode<te::graph::ForwardingNode>(
            sharedCueBus, static_cast<size_t>(0x4c736e546170ull + (size_t)i));
        muxBranches.push_back(std::make_unique<CueMuxBranchNode>(std::move(listenTap), rt, i));

        const auto& c = cueTrees[(size_t)i];
        if (c.hasProperty("outputLeft") && c.hasProperty("outputRight")) {
            const int left = (int)c["outputLeft"];
            const int right = (int)c["outputRight"];
            if (left > 2 && right > 2 && left != right && left <= maxCh && right <= maxCh) {
                auto outTap = te::graph::makeNode<te::graph::ForwardingNode>(
                    sharedCueBus, static_cast<size_t>(0x4f7574546170ull + (size_t)i));
                te::ChannelMap map;
                map.entries.emplace_back(0, left - 1);
                map.entries.emplace_back(1, right - 1);
                extraOutputNodes.push_back(te::graph::makeNode<te::ChannelRemappingNode>(
                    std::move(outTap), std::move(map)));
            }
        }
    }

    auto muxSum = std::make_unique<te::graph::SummingNode>(std::move(muxBranches));
    muxSum->setDoubleProcessingPrecision(edit.engine.getPropertyStorage().getProperty(te::SettingID::use64Bit, false));
    defaultDeviceNode = std::move(muxSum);
}
}

void registerCueMix(te::Engine& engine) {
    engine.getPluginManager().createBuiltInType<CueSendPlugin>();
    // Track delay and the AFL / PFL taps chain onto the modulator and sidechain hooks installed before this.
    installChannelStripHooks();

    te::EditNodeBuilder::createCueSendNode = [](te::Plugin& plugin, std::unique_ptr<te::graph::Node> node,
                                                const te::CreateNodeParams& params) -> std::unique_ptr<te::graph::Node> {
        if (!node) return node;
        auto* send = dynamic_cast<CueSendPlugin*>(&plugin);
        if (!send) return node;

        const auto renderCueId = send->edit.state[cueRenderIdProperty].toString();
        if (params.forRendering) {
            if (renderCueId.isEmpty() || send->cueId.get() != renderCueId || !send->isEnabled())
                return node;
        }

        const auto ids = orderedCueIds(send->edit);
        const int slot = ids.indexOf(send->cueId.get());
        if (slot < 0 || slot >= maxProjectCues)
            return node;

        const int busId = cueBaseBusId - slot;
        const size_t itemHash = static_cast<size_t>(send->itemID.getRawID());

        auto sharedMain = std::shared_ptr<te::graph::Node>(std::move(node));
        auto tap = te::graph::makeNode<te::graph::ForwardingNode>(sharedMain, itemHash ^ 0x54617031ull);
        auto panned = std::make_unique<CuePanGainNode>(std::move(tap), *send, params.processState.playHeadState);
        auto sendNode = te::graph::makeNode<te::graph::SendNode>(std::move(panned), busId, nullptr, itemHash ^ 0x536e6431ull);
        auto sink = te::graph::makeNode<te::graph::SinkNode>(std::move(sendNode));
        return std::make_unique<CueSplitNode>(std::move(sharedMain), std::move(sink), itemHash ^ 0x53706c31ull);
    };

    te::EditNodeBuilder::getMainClickGain = [](te::Edit& edit) -> float {
        if (auto rt = findRealtimeState(edit))
            if (rt->metronomeTarget.load(std::memory_order_relaxed) == 1)
                return 0.0f;
        return -1.0f;
    };

    // The monitor section (MonitorSection.cpp) follows whatever the main output plays, a cue listen included.
    te::EditNodeBuilder::augmentLiveCueGraph = [](te::EditPlaybackContext& epc, const te::CreateNodeParams& params,
                                                  std::unique_ptr<te::graph::Node>& defaultDeviceNode,
                                                  std::vector<std::unique_ptr<te::graph::Node>>& extraOutputNodes) {
        augmentLiveCues(epc, params, defaultDeviceNode, extraOutputNodes);
        defaultDeviceNode = wrapChannelListen(epc.edit, params, std::move(defaultDeviceNode));
        defaultDeviceNode = wrapMonitorSection(epc.edit, params, std::move(defaultDeviceNode));
    };

    te::EditNodeBuilder::createCueRenderNode = [](te::Edit& edit,
                                                  std::vector<std::unique_ptr<te::graph::Node>>& trackNodes,
                                                  const te::CreateNodeParams& params) -> std::unique_ptr<te::graph::Node> {
        const auto targetCueId = edit.state[cueRenderIdProperty].toString();
        if (targetCueId.isEmpty()) return {};

        const auto ids = orderedCueIds(edit);
        const int slot = ids.indexOf(targetCueId);
        require(slot >= 0 && slot < maxProjectCues, "Cue not found");

        auto rt = getOrCreateRealtimeState(edit);
        syncCueMixRealtime(edit, {});

        std::vector<std::unique_ptr<te::graph::Node>> nodes;
        nodes.reserve(trackNodes.size() + 1);
        for (auto& trackNode : trackNodes)
            if (trackNode)
                nodes.push_back(te::graph::makeNode<te::graph::SinkNode>(std::move(trackNode)));
        trackNodes.clear();

        nodes.push_back(buildCueBusNode(edit, rt, slot, params, false));
        auto sum = std::make_unique<te::graph::SummingNode>(std::move(nodes));
        sum->setDoubleProcessingPrecision(edit.engine.getPropertyStorage().getProperty(te::SettingID::use64Bit, false));
        return sum;
    };
}

void attachCueMixEdit(te::Edit& edit, const String& cueListenId) {
    attachChannelStrip(edit);
    getOrCreateRealtimeState(edit);
    syncCueMixRealtime(edit, cueListenId);
}

void detachCueMixEdit(te::Edit& edit) {
    detachChannelStrip(edit);
    const std::scoped_lock lock(gCueRegistryMutex);
    gCueRegistry.erase(&edit);
}

String syncCueMixRealtime(te::Edit& edit, const String& cueListenId) {
    auto rt = getOrCreateRealtimeState(edit);
    rt->metronomeTarget.store(encodeMetronomeTarget(metronomeTargetSnapshot(edit)), std::memory_order_relaxed);

    const auto root = cuesRoot(edit);
    int resolvedListen = -1;
    String validListenId;
    int slot = 0;

    if (root.isValid()) {
        for (const auto& child : root) {
            if (!child.hasType(cueTreeType) || slot >= maxProjectCues) continue;
            const auto id = child["id"].toString();
            const float gainDb = (float)child.getProperty("gainDb", 0.0);
            const bool muted = (bool)child.getProperty("muted", false);
            const float linear = muted ? 0.0f : Decibels::decibelsToGain(gainDb, -100.0f);
            rt->slots[(size_t)slot].gainLinear.store(linear, std::memory_order_relaxed);

            if (child.hasProperty("clickDb") && !child["clickDb"].isVoid()) {
                const float clickDb = (float)child["clickDb"];
                rt->slots[(size_t)slot].clickGainLinear.store(Decibels::decibelsToGain(clickDb, -100.0f), std::memory_order_relaxed);
            } else {
                rt->slots[(size_t)slot].clickGainLinear.store(-1.0f, std::memory_order_relaxed);
            }

            if (cueListenId.isNotEmpty() && id == cueListenId) {
                resolvedListen = slot;
                validListenId = id;
            }
            ++slot;
        }
    }

    for (int i = slot; i < maxProjectCues; ++i) {
        rt->slots[(size_t)i].gainLinear.store(0.0f, std::memory_order_relaxed);
        rt->slots[(size_t)i].clickGainLinear.store(-1.0f, std::memory_order_relaxed);
        rt->slots[(size_t)i].peakLeft.store(0.0f, std::memory_order_relaxed);
        rt->slots[(size_t)i].peakRight.store(0.0f, std::memory_order_relaxed);
    }

    rt->listenCueIndex.store(resolvedListen, std::memory_order_relaxed);
    return validListenId;
}

//==============================================================================
// Snapshots & Helpers
//==============================================================================
CueSendPlugin* findCueSendPlugin(te::AudioTrack& track, const String& cueId) {
    for (auto* plugin : track.pluginList)
        if (auto* send = dynamic_cast<CueSendPlugin*>(plugin); send && send->cueId.get() == cueId)
            return send;
    return nullptr;
}

static var describeCue(te::Edit& edit, const ValueTree& cue) {
    const auto id = cue["id"].toString();
    var output;
    if (cue.hasProperty("outputLeft") && cue.hasProperty("outputRight")) {
        Array<var> channels{(int)cue["outputLeft"], (int)cue["outputRight"]};
        output = object({{"channels", channels}});
    }
    var clickDb;
    if (cue.hasProperty("clickDb") && !cue["clickDb"].isVoid())
        clickDb = (double)cue["clickDb"];

    Array<var> sends;
    for (auto* track : te::getAudioTracks(edit)) {
        if (auto* send = findCueSendPlugin(*track, id)) {
            sends.add(object({
                {"id", send->itemID.toString()},
                {"trackId", track->itemID.toString()},
                {"db", (double)send->staticDb()},
                {"pan", (double)send->staticPanValue()},
                {"preFader", isCueSendPreFader(*track, *send)},
                {"enabled", send->isEnabled()},
                {"automated", send->gain->hasAutomationPoints() || send->pan->hasAutomationPoints()}
            }));
        }
    }

    return object({
        {"id", id},
        {"name", cue["name"].toString()},
        {"color", cue["color"].toString()},
        {"gainDb", (double)cue.getProperty("gainDb", 0.0)},
        {"muted", (bool)cue.getProperty("muted", false)},
        {"output", output},
        {"clickDb", clickDb},
        {"sends", sends}
    });
}

Array<var> cuesSnapshot(te::Edit& edit) {
    Array<var> result;
    if (const auto root = cuesRoot(edit); root.isValid())
        for (const auto& child : root)
            if (child.hasType(cueTreeType) && result.size() < maxProjectCues)
                result.add(describeCue(edit, child));
    return result;
}

var findCueSnapshot(te::Edit& edit, const String& cueId) {
    const auto cue = findCueTree(edit, cueId);
    require(cue.isValid(), "Cue not found");
    return describeCue(edit, cue);
}

String metronomeTargetSnapshot(const te::Edit& edit) {
    const auto click = edit.state.getChildWithName(te::IDs::CLICKTRACK);
    if (!click.isValid() || !click.hasProperty(metronomeTargetProperty))
        return "both";
    const auto target = click[metronomeTargetProperty].toString();
    if (target == "main" || target == "cues" || target == "both")
        return target;
    return "both";
}

Array<var> currentOutputChannelNames(AudioDeviceManager& manager) {
    Array<var> names;
    if (auto* device = manager.getCurrentAudioDevice(); device && device->isOpen())
        for (const auto& name : device->getOutputChannelNames())
            names.add(name);
    return names;
}

var cueMetersSnapshot(te::Edit& edit, bool playing) {
    auto obj = object({});
    auto rt = findRealtimeState(edit);
    const auto ids = orderedCueIds(edit);
    for (int i = 0; i < std::min(ids.size(), maxProjectCues); ++i) {
        float left = 0.0f, right = 0.0f;
        if (rt) {
            left = rt->slots[(size_t)i].peakLeft.exchange(0.0f, std::memory_order_relaxed);
            right = rt->slots[(size_t)i].peakRight.exchange(0.0f, std::memory_order_relaxed);
            if (!playing) { left = 0.0f; right = 0.0f; }
        }
        obj.getDynamicObject()->setProperty(ids[i], Array<var>{left, right});
    }
    return obj;
}

void addCueAutomationTargets(te::AudioTrack& track, std::vector<AutomationTarget>& targets) {
    for (auto* plugin : track.pluginList) {
        if (auto* send = dynamic_cast<CueSendPlugin*>(plugin)) {
            const auto cue = findCueTree(track.edit, send->cueId.get());
            if (!cue.isValid()) continue;
            const auto cueName = cue["name"].toString();
            targets.push_back({"cue_send:" + send->itemID.toString(),
                cueName + " Cue Send", send->gain.get()});
            targets.push_back({"cue_pan:" + send->itemID.toString(),
                cueName + " Cue Pan", send->pan.get()});
        }
    }
}

void prepareCueRender(te::Edit& edit, const String& cueId) {
    const auto cue = findCueTree(edit, cueId);
    require(cue.isValid(), "Cue not found");
    edit.state.setProperty(cueRenderIdProperty, cueId, nullptr);
    attachCueMixEdit(edit, {});
}

//==============================================================================
// Session Commands
//==============================================================================
static CueSendPlugin& upsertCueSend(te::AudioTrack& source, const String& cueId,
                                    std::optional<float> db, std::optional<float> pan,
                                    std::optional<bool> preFader, std::optional<bool> enabled) {
    auto& edit = source.edit;
    auto* undo = &edit.getUndoManager();
    auto* send = findCueSendPlugin(source, cueId);

    const bool targetPreFader = preFader.has_value() ? *preFader : (send ? isCueSendPreFader(source, *send) : true);
    const bool targetEnabled = enabled.has_value() ? *enabled : (send ? send->isEnabled() : true);
    const float targetDb = db.has_value() ? *db : (send ? send->staticDb() : 0.0f);
    const float targetPan = pan.has_value() ? *pan : (send ? send->staticPanValue() : 0.0f);

    auto& chain = source.pluginList;
    auto* anchor = targetPreFader
        ? static_cast<te::Plugin*>(source.getVolumePlugin())
        : static_cast<te::Plugin*>(chain.findFirstPluginOfType<te::LevelMeterPlugin>());
    require(anchor != nullptr, "Could not find the channel fader and meter");

    if (send && (db.has_value() || pan.has_value()))
        beginParameterEdit(edit, {}, send);

    if (!send) {
        auto instance = edit.getPluginCache().createNewPlugin(CueSendPlugin::xmlTypeName, {});
        require(instance != nullptr, "Could not create cue send");
        send = static_cast<CueSendPlugin*>(instance.get());
        send->cueId.setValue(cueId, undo);
        require(chain.insertPlugin(send->state, chain.indexOf(anchor)) != nullptr, "Could not insert cue send");
    } else if (isCueSendPreFader(source, *send) != targetPreFader) {
        auto parent = send->state.getParent();
        const auto oldIdx = parent.indexOf(send->state);
        const auto endIdx = parent.indexOf(anchor->state);
        parent.moveChild(oldIdx, oldIdx < endIdx ? endIdx - 1 : endIdx, undo);
    }

    if (db.has_value() || !send->state.hasProperty(staticCueGainProperty))
        send->setStaticDb(targetDb, undo);
    if (pan.has_value() || !send->state.hasProperty(staticCuePanProperty))
        send->setStaticPanValue(targetPan, undo);
    if (send->isEnabled() != targetEnabled)
        send->setEnabled(targetEnabled);

    return *send;
}

void initializeProjectTemplateCue(te::Edit& edit) {
    auto root = edit.state.getOrCreateChildWithName(cuesTreeType, nullptr);
    ValueTree cue(cueTreeType);
    const auto id = Uuid().toString();
    cue.setProperty("id", id, nullptr);
    cue.setProperty("name", "Headphones", nullptr);
    cue.setProperty("color", cuePalette[0], nullptr);
    cue.setProperty("gainDb", 0.0, nullptr);
    cue.setProperty("muted", false, nullptr);
    root.addChild(cue, -1, nullptr);
    auto tracks = te::getAudioTracks(edit);
    for (auto* track : tracks) {
        auto plugin = edit.getPluginCache().createNewPlugin(CueSendPlugin::xmlTypeName, {});
        require(plugin != nullptr, "Cannot create template cue send");
        plugin->state.setProperty("cueId", id, nullptr);
        track->pluginList.insertPlugin(plugin, 0, nullptr);
    }
}

var Session::executeCueMix(const String& method, const var& p) {
    auto* undo = &edit->getUndoManager();
    auto& transport = edit->getTransport();

    if (method == "cue.get") {
        if (p.hasProperty("cueId") && !p["cueId"].isVoid())
            return findCueSnapshot(*edit, stringField(p, "cueId"));
        return object({
            {"cues", cuesSnapshot(*edit)},
            {"cueListen", cueListen.isEmpty() ? var() : var(cueListen)},
            {"metronomeTarget", metronomeTargetSnapshot(*edit)},
            {"outputChannelNames", currentOutputChannelNames(engine.getDeviceManager().deviceManager)}
        });
    }

    if (method == "transport.metronome_target") {
        const auto target = stringField(p, "target");
        require(target == "main" || target == "cues" || target == "both",
            "Metronome target must be main, cues or both");
        auto click = edit->state.getOrCreateChildWithName(te::IDs::CLICKTRACK, undo);
        click.setProperty(metronomeTargetProperty, target, undo);
        cueListen = syncCueMixRealtime(*edit, cueListen);
        return object({{"metronomeTarget", target}});
    }

    if (method == "cue.listen") {
        String nextId;
        if (p.hasProperty("cueId") && !p["cueId"].isVoid()) {
            nextId = stringField(p, "cueId");
            require(findCueTree(*edit, nextId).isValid(), "Cue not found");
        }
        cueListen = syncCueMixRealtime(*edit, nextId);
        syncHeaderDirty = true;
        return object({{"cueListen", cueListen.isEmpty() ? var() : var(cueListen)}});
    }

    if (method == "cue.add") {
        require(!transport.isRecording(), "Stop recording before adding or removing cues");
        const auto existing = orderedCueIds(*edit);
        require(existing.size() < maxProjectCues, "Project cue limit reached (maximum 4 cues)");

        String defaultName = "Cue " + String(existing.size() + 1);
        for (int n = 1; n <= maxProjectCues; ++n) {
            const String candidate = "Cue " + String(n);
            bool taken = false;
            if (const auto root = cuesRoot(*edit); root.isValid())
                for (const auto& child : root)
                    if (child["name"].toString().equalsIgnoreCase(candidate)) taken = true;
            if (!taken) { defaultName = candidate; break; }
        }

        const auto name = validateCueName(p, defaultName);
        const auto color = validateCueColor(p, cuePalette[existing.size() % maxProjectCues]);
        const auto id = Uuid().toString();

        if (builtinContinuity) builtinContinuity->arm();
        auto root = edit->state.getOrCreateChildWithName(cuesTreeType, undo);
        ValueTree cue(cueTreeType);
        cue.setProperty("id", id, nullptr);
        cue.setProperty("name", name, nullptr);
        cue.setProperty("color", color, nullptr);
        cue.setProperty("gainDb", 0.0, nullptr);
        cue.setProperty("muted", false, nullptr);
        root.addChild(cue, -1, undo);
        cueListen = syncCueMixRealtime(*edit, cueListen);
        return describeCue(*edit, cue);
    }

    if (method == "cue.remove") {
        require(!transport.isRecording(), "Stop recording before adding or removing cues");
        const auto cueId = stringField(p, "cueId");
        auto cue = findCueTree(*edit, cueId);
        require(cue.isValid(), "Cue not found");

        if (builtinContinuity) builtinContinuity->arm();
        for (auto* t : te::getAudioTracks(*edit))
            if (auto* send = findCueSendPlugin(*t, cueId))
                send->deleteFromParent();

        auto root = cuesRoot(*edit);
        root.removeChild(cue, undo);
        if (root.getNumChildren() == 0)
            edit->state.removeChild(root, undo);

        if (cueListen == cueId) cueListen.clear();
        cueListen = syncCueMixRealtime(*edit, cueListen);
        return object({{"removed", cueId}});
    }

    if (method == "cue.set") {
        const auto cueId = stringField(p, "cueId");
        auto cue = findCueTree(*edit, cueId);
        require(cue.isValid(), "Cue not found");

        const bool hasName = p.hasProperty("name");
        const bool hasColor = p.hasProperty("color");
        const bool hasGain = p.hasProperty("gainDb");
        const bool hasMuted = p.hasProperty("muted");
        const bool hasOutput = p.hasProperty("output");
        const bool hasClick = p.hasProperty("clickDb");
        require(hasName || hasColor || hasGain || hasMuted || hasOutput || hasClick,
            "Provide at least one cue setting to update");

        if (hasOutput)
            require(!transport.isRecording(), "Stop recording before changing cue output routing");

        const auto nextName = hasName ? validateCueName(p) : String();
        const auto nextColor = hasColor ? validateCueColor(p, {}) : String();
        const double nextGain = hasGain ? numberField(p, "gainDb", -100, 12) : 0.0;
        const bool nextMuted = hasMuted ? boolField(p, "muted") : false;

        int outL = 0, outR = 0;
        bool clearOutput = false;
        if (hasOutput) {
            const auto& outVal = p["output"];
            if (outVal.isVoid()) {
                clearOutput = true;
            } else {
                require(outVal.isObject() && outVal["channels"].isArray(),
                    "Cue output must be null or {channels: [left, right]}");
                const auto* arr = outVal["channels"].getArray();
                require(arr && arr->size() == 2, "Cue output channels must contain exactly 2 channel numbers");
                for (int i = 0; i < 2; ++i) {
                    const auto& item = (*arr)[i];
                    require((item.isInt() || item.isInt64() || item.isDouble()) && (double)item == std::floor((double)item),
                        "Cue output channels must be integers");
                }
                outL = (int)(*arr)[0];
                outR = (int)(*arr)[1];
                require(outL >= 1 && outR >= 1 && outL != outR,
                    "Cue output channels must be two distinct positive channel numbers");
                require(outL > 2 && outR > 2,
                    "Cue output cannot use main output channels 1/2");
                const int maxCh = maxAvailableOutputChannels(engine);
                require(outL <= maxCh && outR <= maxCh,
                    "Selected cue output channels are not available on the current audio device");
                if (const auto root = cuesRoot(*edit); root.isValid()) {
                    for (const auto& sibling : root) {
                        if (!sibling.hasType(cueTreeType) || sibling["id"].toString() == cueId) continue;
                        if (sibling.hasProperty("outputLeft") && sibling.hasProperty("outputRight")) {
                            const int sL = (int)sibling["outputLeft"], sR = (int)sibling["outputRight"];
                            require(outL != sL && outL != sR && outR != sL && outR != sR,
                                "Cue output channels conflict with another cue");
                        }
                    }
                }
            }
        }

        double nextClickDb = 0.0;
        bool clearClickDb = false;
        if (hasClick) {
            if (p["clickDb"].isVoid()) clearClickDb = true;
            else nextClickDb = numberField(p, "clickDb", -100, 12);
        }

        if (hasOutput && builtinContinuity) builtinContinuity->arm();

        if (hasName) cue.setProperty("name", nextName, undo);
        if (hasColor) cue.setProperty("color", nextColor, undo);
        if (hasGain) cue.setProperty("gainDb", nextGain, undo);
        if (hasMuted) cue.setProperty("muted", nextMuted, undo);
        if (hasOutput) {
            if (clearOutput) {
                cue.removeProperty("outputLeft", undo);
                cue.removeProperty("outputRight", undo);
            } else {
                cue.setProperty("outputLeft", outL, undo);
                cue.setProperty("outputRight", outR, undo);
            }
        }
        if (hasClick) {
            if (clearClickDb) cue.removeProperty("clickDb", undo);
            else cue.setProperty("clickDb", nextClickDb, undo);
        }

        cueListen = syncCueMixRealtime(*edit, cueListen);
        return describeCue(*edit, cue);
    }

    if (method == "cue.send_set") {
        const auto cueId = stringField(p, "cueId");
        auto cue = findCueTree(*edit, cueId);
        require(cue.isValid(), "Cue not found");

        auto* source = track(stringField(p, "trackId"));
        require(!isVcaTrack(*source), "VCA tracks cannot send to cues; set cue sends on member tracks");
        require(!isFolderTrack(*source) || isSummingFolder(*source),
            "Organizational folders have no audio to send to cues");

        const std::optional<float> db = p.hasProperty("db")
            ? std::optional<float>((float)numberField(p, "db", -100, 12)) : std::nullopt;
        const std::optional<float> pan = p.hasProperty("pan")
            ? std::optional<float>((float)numberField(p, "pan", -1, 1)) : std::nullopt;
        const std::optional<bool> preFader = p.hasProperty("preFader")
            ? std::optional<bool>(boolField(p, "preFader")) : std::nullopt;
        const std::optional<bool> enabled = p.hasProperty("enabled")
            ? std::optional<bool>(boolField(p, "enabled")) : std::nullopt;

        auto* existing = findCueSendPlugin(*source, cueId);
        if ((!existing || (preFader.has_value() && isCueSendPreFader(*source, *existing) != *preFader)) && builtinContinuity)
            builtinContinuity->arm();

        auto& send = upsertCueSend(*source, cueId, db, pan, preFader, enabled);
        return object({
            {"id", send.itemID.toString()},
            {"cueId", cueId},
            {"trackId", source->itemID.toString()},
            {"db", (double)send.staticDb()},
            {"pan", (double)send.staticPanValue()},
            {"preFader", isCueSendPreFader(*source, send)},
            {"enabled", send.isEnabled()},
            {"automated", send.gain->hasAutomationPoints() || send.pan->hasAutomationPoints()}
        });
    }

    if (method == "cue.send_remove") {
        require(!transport.isRecording(), "Stop recording before removing cue sends");
        const auto cueId = stringField(p, "cueId");
        require(findCueTree(*edit, cueId).isValid(), "Cue not found");
        auto* source = track(stringField(p, "trackId"));
        auto* send = findCueSendPlugin(*source, cueId);
        require(send != nullptr, "Cue send not found");
        if (builtinContinuity) builtinContinuity->arm();
        send->deleteFromParent();
        return object({{"removed", true}});
    }

    if (method == "cue.copy_main") {
        require(!transport.isRecording(), "Stop recording before copying main mix to cue");
        const auto cueId = stringField(p, "cueId");
        auto cue = findCueTree(*edit, cueId);
        require(cue.isValid(), "Cue not found");

        if (builtinContinuity) builtinContinuity->arm();
        beginParameterEdit(*edit);
        for (auto* t : te::getAudioTracks(*edit)) {
            const bool directMaterial = !isMixerTrack(*t) || (isInstrumentOutputTrack(*t) && activeInstrumentOutput(*t));
            if (!directMaterial) {
                if (auto* send = findCueSendPlugin(*t, cueId))
                    send->deleteFromParent();
                continue;
            }
            auto* volume = t->getVolumePlugin();
            const float db = jlimit(-100.0f, 12.0f, staticGain(volume));
            const float pan = jlimit(-1.0f, 1.0f, staticPan(volume));
            const bool audibleInMain = t->shouldBePlayed();
            upsertCueSend(*t, cueId, db, pan, true, audibleInMain);
        }
        return describeCue(*edit, cue);
    }

    throw std::runtime_error("Unknown cue method: " + method.toStdString());
}

} // namespace afm
