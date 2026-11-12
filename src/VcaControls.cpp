#include "VcaControls.h"
#include "Commands.h"
#include "TrackFolders.h"
#include "AutomationModes.h"
#include "RealtimeLatencyProbe.h"
#include <algorithm>

namespace afm {
using namespace juce;
namespace {
const Identifier membersType("AFM_VCA_MEMBERS"), memberType("MEMBER"), targetKey("trackId");

// Each combined source retains its original fader-domain curve. Its contribution
// is converted to dB at playback time, exactly as on the original controller.
class VcaEnvelope final : public te::Plugin {
public:
    static constexpr auto xmlTypeName = vcaEnvelopeType;
    explicit VcaEnvelope(te::PluginCreationInfo info) : Plugin(info) {
        level.referTo(state, "level", getUndoManager(), te::decibelsToVolumeFaderPosition(0));
        const auto explicitLevel = (float)state.getProperty("AFM_STATIC_VCA_LEVEL", (float)level);
        state.setProperty("AFM_STATIC_VCA_LEVEL", explicitLevel, nullptr);
        level.setValue(explicitLevel, nullptr);
        addAutomatableParameter(gain = new te::AutomatableParameter("gain", getName(), *this,
            {0.0f, te::decibelsToVolumeFaderPosition(12)}));
        gain->valueToStringFunction = [](float value) { return Decibels::toString(te::volumeFaderPositionToDB(value)); };
        gain->attachToCurrentValue(level);
    }
    ~VcaEnvelope() override {
        notifyListenersOfDeletion();
        gain->detachFromCurrentValue();
    }
    String getName() const override { return state.getProperty("name", "VCA").toString(); }
    String getPluginType() override { return xmlTypeName; }
    String getSelectableDescription() override { return getName(); }
    void initialise(const te::PluginInitialisationInfo&) override {}
    void deinitialise() override {}
    void applyToBuffer(const te::PluginRenderContext&) override {}
    int getNumOutputChannelsGivenInputs(int inputs) override { return inputs; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    bool shouldMeasureCpuUsage() const noexcept override { return false; }
    void restorePluginStateFromValueTree(const ValueTree& value) override {
        level = (float)value["level"];
    }
    CachedValue<float> level;
    te::AutomatableParameter::Ptr gain;
};

struct Source {
    te::Plugin::Ptr owner;
    te::AutomatableParameter::Ptr parameter;
    bool baked = false;
    bool forceStatic = false;
};
using Sources = std::map<String, Source>;

ValueTree members(te::AudioTrack& controller) { return controller.state.getChildWithName(membersType); }

bool targets(te::AudioTrack& controller, te::AudioTrack& target, bool gainOnly) {
    std::set<String> accepted{target.itemID.toString()};
    auto id = folderParent(target);
    while (id.isNotEmpty() && accepted.insert(id).second) {
        auto* folder = te::findAudioTrackForID(target.edit, te::EditItemID::fromString(id));
        if (!folder) break;
        // The summing bus already scales its routed descendants.
        if (gainOnly && isSummingFolder(*folder)) {
            accepted.erase(id);
            break;
        }
        id = folderParent(*folder);
    }
    for (auto member : members(controller))
        if (accepted.contains(member[targetKey].toString())) return true;
    return false;
}

Array<te::AudioTrack*> controllers(te::AudioTrack& target, bool gainOnly) {
    const auto tracks = te::getAudioTracks(target.edit);
    Array<te::AudioTrack*> result;
    std::vector<te::AudioTrack*> pending{&target};
    while (!pending.empty()) {
        auto* current = pending.back();
        pending.pop_back();
        for (auto* candidate : tracks) {
            if (!isVcaTrack(*candidate) || candidate == &target || result.contains(candidate)) continue;
            if (!targets(*candidate, *current, gainOnly)) continue;
            result.add(candidate);
            pending.push_back(candidate);
        }
    }
    return result;
}

Sources sources(te::AudioTrack& target) {
    Sources result;
    for (auto* controller : controllers(target, true)) {
        auto* volume = controller->getVolumePlugin();
        result.emplace(controller->itemID.toString(), Source{volume, volume->volParam, false});
    }
    for (auto* plugin : target.pluginList) if (auto* envelope = dynamic_cast<VcaEnvelope*>(plugin)) {
        const bool preserved = envelope->state.hasProperty("AFM_VCA_BAKED_READ");
        result.emplace(envelope->itemID.toString(), Source{envelope, envelope->gain, preserved,
            preserved && !(bool)envelope->state["AFM_VCA_BAKED_READ"]});
    }
    return result;
}

struct ObservedControl { te::AutomatableParameter* parameter = nullptr; float value = 0; bool consumed = false; };
float offsetAt(const Sources& sources, te::TimePosition time, ObservedControl* observation = nullptr) {
    double db = 0;
    for (const auto& [id, source] : sources) {
        const auto value = source.forceStatic ? source.parameter->getCurrentExplicitValue()
            : source.parameter->getControlValueAt(time, !source.baked);
        if (observation && source.parameter.get() == observation->parameter) {
            observation->value = value; observation->consumed = true;
        }
        if (value <= 0) return -1000.0f;
        db += te::volumeFaderPositionToDB(value);
    }
    return (float)db;
}

// One processor sums every live/baked source before limiting and smoothing. It
// stays adjacent to volume/pan so pre-fader sends retain their original signal.
class VcaGain final : public te::Plugin {
public:
    static constexpr auto xmlTypeName = vcaGainType;
    explicit VcaGain(te::PluginCreationInfo info) : Plugin(info) {}
    String getName() const override { return "VCA Gain"; }
    String getPluginType() override { return xmlTypeName; }
    String getSelectableDescription() override { return getName(); }
    bool canBeMoved() override { return false; }
    bool canBeAddedToRack() override { return false; }
    bool shouldMeasureCpuUsage() const noexcept override { return false; }
    void restorePluginStateFromValueTree(const ValueTree&) override {}
    void setSources(Sources next) {
        const std::scoped_lock lock(sourceLock);
        resolved = std::move(next);
    }
    float rawDb(te::TimePosition time) {
        const std::scoped_lock lock(sourceLock);
        return offsetAt(resolved, time);
    }
    float dbAt(te::TimePosition time) { return std::min(24.0f, rawDb(time)); }
    void initialise(const te::PluginInitialisationInfo& info) override {
        ++initialisations;
        gain.setCurrentAndTargetValue(Decibels::decibelsToGain(dbAt(info.startTime), -1000.0f));
        gain.reset(info.sampleRate, 0.015);
    }
    void deinitialise() override {}
    void applyToBuffer(const te::PluginRenderContext& context) override {
        auto* buffer = context.destBuffer;
        if (!buffer || buffer->getNumChannels() == 0) return;
        if (auto* watched = RealtimeLatencyProbe::watchedParameter()) {
            ObservedControl observation{watched};
            float db;
            {
                const std::scoped_lock lock(sourceLock);
                db = std::min(24.0f, offsetAt(resolved, context.editTime.getStart(), &observation));
            }
            gain.setTargetValue(Decibels::decibelsToGain(db, -1000.0f));
            if (observation.consumed)
                RealtimeLatencyProbe::observeGain(*watched, observation.value, context);
        } else gain.setTargetValue(Decibels::decibelsToGain(dbAt(context.editTime.getStart()), -1000.0f));
        const auto start = gain;
        for (int channel = 0; channel < buffer->getNumChannels(); ++channel) {
            gain = start;
            gain.applyGain(buffer->getWritePointer(channel, context.bufferStartSample), context.bufferNumSamples);
        }
    }
    int getNumOutputChannelsGivenInputs(int inputs) override { return inputs; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    std::atomic<int> initialisations{0};
private:
    te::RealTimeSpinLock sourceLock;
    Sources resolved;
    SmoothedValue<float> gain{1.0f};
};

void configureControllerFader(te::AudioTrack& track) {
    auto* volume = track.getVolumePlugin();
    if (!isVcaTrack(track) || (bool)volume->state["AFM_VCA_CONTROL"]) return;
    auto state = volume->state.createCopy();
    state.removeProperty(te::IDs::id, nullptr);
    state.setProperty("AFM_VCA_CONTROL", true, nullptr);
    const auto index = track.pluginList.indexOf(volume);
    volume->deleteFromParent();
    require(track.pluginList.insertPlugin(state, index) != nullptr, "Could not create the VCA fader");
}

float effectiveGain(te::AudioTrack& track, te::TimePosition time) {
    auto* volume = track.getVolumePlugin();
    const auto own = volume->volParam->getControlValueAt(time);
    if (own <= 0) return -1000.0f;
    const auto db = std::min(24.0f, offsetAt(sources(track), time));
    return te::volumeFaderPositionToDB(own) + db;
}

void copyEnvelope(te::AudioTrack& target, const Source& source) {
    ValueTree state(te::IDs::PLUGIN);
    state.setProperty(te::IDs::type, vcaEnvelopeType, nullptr);
    auto* owner = dynamic_cast<te::AudioTrack*>(source.owner->getOwnerTrack());
    state.setProperty("name", String::fromUTF8("合并 VCA · ") + (owner ? owner->getName() : source.owner->getName()), nullptr);
    state.setProperty("level", source.parameter->getCurrentExplicitValue(), nullptr);
    state.setProperty("AFM_STATIC_VCA_LEVEL", source.parameter->getCurrentExplicitValue(), nullptr);
    state.setProperty("AFM_VCA_BAKED_READ", !owner || automationMode(*owner) != "off", nullptr);
    auto curve = source.parameter->getCurve().state.createCopy();
    curve.setProperty(te::IDs::paramID, "gain", nullptr);
    if (source.parameter->hasAutomationPoints()) state.addChild(curve, -1, nullptr);
    auto* meter = target.pluginList.findFirstPluginOfType<te::LevelMeterPlugin>();
    const int index = meter ? target.pluginList.indexOf(meter) : target.pluginList.size();
    require(target.pluginList.insertPlugin(state, index) != nullptr, "Could not combine VCA automation");
}
}

void registerVcaEnvelopes(te::Engine& engine) {
    engine.getPluginManager().createBuiltInType<VcaEnvelope>();
    engine.getPluginManager().createBuiltInType<VcaGain>();
}

void refreshVcaControls(te::Edit& edit) {
    const auto tracks = te::getAudioTracks(edit);
    const bool active = std::any_of(tracks.begin(), tracks.end(), [](auto* track) {
        return isVcaTrack(*track) || track->pluginList.findFirstPluginOfType<VcaEnvelope>();
    });
    const bool wasActive = edit.state["AFM_VCA_ACTIVE"];
    edit.state.setProperty("AFM_VCA_ACTIVE", active, nullptr);
    if (!active && !wasActive) return;
    for (auto* track : tracks) {
        configureControllerFader(*track);
        auto* volume = track->getVolumePlugin();
        if (!volume) continue;
        auto resolved = sources(*track);
        for (const auto& [id, source] : resolved) {
            source.parameter->updateStream();
            source.parameter->hasActiveModifierAssignments();
        }
        volume->volParam->updateStream();
        auto* processor = track->pluginList.findFirstPluginOfType<VcaGain>();
        const bool audioMember = !isVcaTrack(*track) && (!isFolderTrack(*track) || isSummingFolder(*track));
        if (!processor && audioMember && !resolved.empty()) {
            ValueTree state(te::IDs::PLUGIN);
            state.setProperty(te::IDs::type, vcaGainType, nullptr);
            processor = dynamic_cast<VcaGain*>(track->pluginList.insertPlugin(state, track->pluginList.indexOf(volume) + 1).get());
            require(processor != nullptr, "Could not create the VCA gain stage");
        }
        if (processor) {
            processor->setSources(audioMember ? std::move(resolved) : Sources{});
            auto parent = processor->state.getParent();
            const auto from = parent.indexOf(processor->state);
            const auto anchor = parent.indexOf(volume->state);
            const auto to = from < anchor ? anchor : anchor + 1;
            if (from != to) parent.moveChild(from, to, &edit.getUndoManager());
        }
        volume->volParam->setAutomationReadEnabled(automationMode(*track) != "off");
    }
}

void syncVcaMuteSolo(te::Edit& edit) {
    const auto tracks = te::getAudioTracks(edit);
    if (std::none_of(tracks.begin(), tracks.end(), [](auto* t) { return isVcaTrack(*t); })) return;
    for (auto* track : tracks) {
        bool mute = track->isMuted(false), solo = track->isSolo(false);
        for (auto* controller : controllers(*track, false)) {
            mute |= (bool)controller->state["AFM_OWN_MUTE"];
            solo |= (bool)controller->state["AFM_OWN_SOLO"];
        }
        track->state.setProperty(te::IDs::mute, mute, nullptr);
        track->state.setProperty(te::IDs::solo, solo, nullptr);
    }
}

void removeVcaReferences(te::AudioTrack& target) {
    for (auto* controller : te::getAudioTracks(target.edit)) {
        auto list = members(*controller);
        for (int i = list.getNumChildren(); --i >= 0;)
            if (list.getChild(i)[targetKey].toString() == target.itemID.toString())
                list.removeChild(i, &target.edit.getUndoManager());
    }
}

void addVcaAutomationTargets(te::AudioTrack& track, std::vector<AutomationTarget>& targets) {
    for (auto* plugin : track.pluginList) if (auto* envelope = dynamic_cast<VcaEnvelope*>(plugin))
        targets.push_back({"vca:" + envelope->itemID.toString(), envelope->getName(), envelope->gain.get()});
}

void releaseVcaEnvelopeReadModes(te::AudioTrack& track) {
    for (auto* plugin : track.pluginList) if (dynamic_cast<VcaEnvelope*>(plugin))
        plugin->state.removeProperty("AFM_VCA_BAKED_READ", &track.edit.getUndoManager());
}

void describeVca(te::AudioTrack& track, var& state) {
    if (!(bool)track.edit.state["AFM_VCA_ACTIVE"]) return;
    auto* object = state.getDynamicObject();
    Array<var> assigned;
    for (auto* controller : controllers(track, true))
        assigned.add(afm::object({{"id", controller->itemID.toString()}, {"name", controller->getName()}}));
    if (assigned.isEmpty() && !isVcaTrack(track) && sources(track).empty()) return;
    object->setProperty("vcaControllers", assigned);
    object->setProperty("effectiveGainDb", effectiveGain(track, track.edit.getTransport().getPosition()));
    object->setProperty("vcaGainLimited", offsetAt(sources(track), track.edit.getTransport().getPosition()) >= 24.0f);
    if (isVcaTrack(track)) {
        Array<var> children;
        for (auto child : members(track)) children.add(child[targetKey]);
        object->setProperty("vcaMembers", children);
    }
}

var vcaEffectiveGains(te::Edit& edit) {
    var result(new DynamicObject());
    if (!(bool)edit.state["AFM_VCA_ACTIVE"]) return result;
    const auto tracks = te::getAudioTracks(edit);
    auto time = edit.getTransport().getPosition();
    if (auto* context = edit.getCurrentPlaybackContext()) time = context->getPosition();
    for (auto* track : tracks)
        result.getDynamicObject()->setProperty(track->itemID.toString(), effectiveGain(*track, time));
    return result;
}

var vcaGainLimits(te::Edit& edit) {
    Array<var> result;
    if (!(bool)edit.state["AFM_VCA_ACTIVE"]) return result;
    auto time = edit.getTransport().getPosition();
    if (auto* context = edit.getCurrentPlaybackContext()) time = context->getPosition();
    for (auto* track : te::getAudioTracks(edit))
        if (offsetAt(sources(*track), time) >= 24.0f) result.add(track->itemID.toString());
    return result;
}

int vcaGainInitialisations(te::Edit& edit) {
    int total = 0;
    for (auto* track : te::getAudioTracks(edit))
        if (auto* gain = track->pluginList.findFirstPluginOfType<VcaGain>()) total += gain->initialisations.load();
    return total;
}

var Session::executeVca(const String& method, const var& p) {
    if (method == "vca.gain") {
        auto* controller = track(stringField(p, "vcaId"));
        require(isVcaTrack(*controller), "Select a VCA controller");
        return execute("track.gain", object({{"trackId", controller->itemID.toString()}, {"db", p["db"]}}));
    }
    require(!edit->getTransport().isRecording(), String::fromUTF8("停止录音后再修改 VCA 成员"));
    auto* undo = &edit->getUndoManager();
    if (method == "vca.create") {
        const auto name = stringField(p, "name").substring(0, 128);
        if (p.hasProperty("trackIds")) {
            auto* ids = p["trackIds"].getArray();
            require(ids && ids->size() <= 512, "trackIds must be an array of up to 512 tracks");
        }
        const auto result = execute("track.add", object({{"kind", "audio"}, {"name", name}}));
        auto* controller = track(result["trackId"].toString());
        controller->state.setProperty("AFM_KIND", "vca", undo);
        configureControllerFader(*controller);
        controller->state.setProperty("AFM_OWN_MUTE", false, undo);
        controller->state.setProperty("AFM_OWN_SOLO", false, undo);
        execute("track.gain", object({{"trackId", controller->itemID.toString()}, {"db", 0}}));
        if (auto* ids = p["trackIds"].getArray(); ids && !ids->isEmpty())
            executeVca("vca.assign", object({{"vcaId", controller->itemID.toString()}, {"trackIds", p["trackIds"]}}));
        return object({{"vcaId", controller->itemID.toString()}});
    }
    auto* controller = track(stringField(p, "vcaId"));
    require(isVcaTrack(*controller), "Select a VCA controller");
    if (method == "vca.assign" || method == "vca.unassign") {
        auto* ids = p["trackIds"].getArray();
        require(ids && ids->size() <= 512 && !ids->isEmpty(), "Supply 1 to 512 member track IDs");
        Array<te::AudioTrack*> selected;
        for (const auto& id : *ids) {
            require(id.isString(), "VCA members must be track IDs");
            auto* member = track(id.toString());
            require(member != controller, "VCA cannot control itself");
            if (method == "vca.assign" && isVcaTrack(*member))
                require(!controllers(*controller, false).contains(member), "VCA membership would create a cycle");
            selected.addIfNotAlreadyThere(member);
        }
        auto list = members(*controller);
        if (!list.isValid()) {
            list = ValueTree(membersType);
            controller->state.addChild(list, -1, undo);
        }
        for (auto* member : selected) {
            auto child = list.getChildWithProperty(targetKey, member->itemID.toString());
            if (method == "vca.unassign") {
                if (child.isValid()) list.removeChild(child, undo);
            } else if (!child.isValid()) {
                ValueTree item(memberType);
                item.setProperty(targetKey, member->itemID.toString(), nullptr);
                list.addChild(item, -1, undo);
            }
        }
        // Seed own flags before applying inherited controller states.
        for (auto* member : te::getAudioTracks(*edit)) {
            if (!member->state.hasProperty("AFM_OWN_MUTE")) member->state.setProperty("AFM_OWN_MUTE", member->isMuted(false), undo);
            if (!member->state.hasProperty("AFM_OWN_SOLO")) member->state.setProperty("AFM_OWN_SOLO", member->isSolo(false), undo);
        }
        return true;
    }
    require(method == "vca.delete" || method == "vca.combine", "Unknown VCA method");
    require(method != "vca.combine" || !edit->getTransport().isPlaying(), String::fromUTF8("停止播放后再合并 VCA 自动化"));
    std::map<String, Sources> before;
    std::map<String, std::pair<bool, bool>> beforeFlags;
    if (method == "vca.combine") {
        for (auto* target : te::getAudioTracks(*edit))
            if (!isVcaTrack(*target) && (!isFolderTrack(*target) || isSummingFolder(*target)))
            {
                const auto id = target->itemID.toString();
                before.emplace(id, sources(*target));
                beforeFlags.emplace(id, std::make_pair(target->isMuted(false), target->isSolo(false)));
            }
    }
    removeVcaReferences(*controller);
    // Removing outgoing membership first permits an exact before/after source diff.
    auto outgoing = members(*controller);
    if (outgoing.isValid()) controller->state.removeChild(outgoing, undo);
    for (const auto& [id, original] : before) {
        auto* target = track(id);
        const auto remaining = sources(*target);
        for (const auto& [token, source] : original)
            if (!remaining.contains(token)) copyEnvelope(*target, source);
    }
    removeTrackRoutes(*controller);
    edit->deleteTrack(controller);
    if (method == "vca.combine") {
        syncFolderControls(*edit);
        syncVcaMuteSolo(*edit);
        for (const auto& [id, flags] : beforeFlags) {
            auto* target = track(id);
            if (flags.first && !target->isMuted(false)) target->state.setProperty("AFM_OWN_MUTE", true, undo);
            if (flags.second && !target->isSolo(false)) target->state.setProperty("AFM_OWN_SOLO", true, undo);
        }
    }
    return true;
}
}
