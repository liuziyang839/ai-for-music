#include "AutomationModes.h"
#include "Commands.h"
#include "TrackMacros.h"
#include "Modulators.h"
#include "RemotePluginInstance.h"
#include <cmath>
#include <algorithm>

namespace afm {
using namespace juce;
namespace {
te::TimePosition seconds(double t) { return te::TimePosition::fromSeconds(std::max(0.0, t)); }
void restore(te::AutomatableParameter& parameter, const ValueTree& state, float explicitValue) {
    auto& curve = parameter.getCurve();
    curve.state.copyPropertiesAndChildrenFrom(state, nullptr);
    // An initially empty curve may have been detached from its parent.
    if (curve.getNumPoints() && !curve.state.getParent().isValid())
        curve.parentState.addChild(curve.state, -1, nullptr);
    parameter.setLiveParameter(explicitValue, false);
    parameter.updateStream();
    parameter.updateToFollowCurve(parameter.getEdit().getTransport().getPosition());
    if (auto* owner = parameter.getPlugin()) owner->changed();
}
// RDP with separate time (one hosted block, 10 ms) and normalized-value
// (0.0005) budgets, plus a hard 0.0035 vertical-error ceiling.
// A retained line may shift horizontally by at most the time budget: its
// vertical error bound is valueBudget + abs(slope) * timeBudget.
std::vector<std::pair<double, float>> simplify(const std::vector<std::pair<double, float>>& input,
                                              const te::AutomatableParameter& parameter, std::optional<size_t> firstInput) {
    if (input.size() < 3 || parameter.isDiscrete()) return input;
    const auto& devices = parameter.getEdit().engine.getDeviceManager();
    const double timeBudget = std::min(0.01, devices.getBlockSize() / std::max(1.0, devices.getSampleRate()));
    std::vector<bool> keep(input.size(), false);
    keep.front() = keep.back() = true;
    std::vector<std::pair<size_t, size_t>> pending{{0, input.size() - 1}};
    // Write starts before the first physical edit. Keep that first input's
    // timestamp even when it equals the initial held value; otherwise thinning
    // can move the apparent punch-in all the way back to playback start.
    if (firstInput && *firstInput > 0 && *firstInput < input.size() - 1) {
        keep[*firstInput] = true;
        pending = {{0, *firstInput}, {*firstInput, input.size() - 1}};
    }
    while (!pending.empty()) {
        const auto [first, last] = pending.back(); pending.pop_back();
        const auto [a, av] = input[first];
        const auto [b, bv] = input[last];
        const double y1 = parameter.valueRange.convertTo0to1(av), y2 = parameter.valueRange.convertTo0to1(bv);
        const double slope = (y2 - y1) / std::max(1.0e-9, b - a);
        const double budget = std::min(0.0035, 0.0005 + std::abs(slope) * timeBudget);
        double error = budget;
        size_t selected = first;
        for (size_t i = first + 1; i < last; ++i) {
            const double expected = y1 + slope * (input[i].first - a);
            const double distance = std::abs(parameter.valueRange.convertTo0to1(input[i].second) - expected);
            if (distance > error) { selected = i; error = distance; }
        }
        if (selected != first) {
            keep[selected] = true;
            pending.emplace_back(first, selected); pending.emplace_back(selected, last);
        }
    }
    std::vector<std::pair<double, float>> result;
    for (size_t i = 0; i < input.size(); ++i) if (keep[i]) result.push_back(input[i]);
    return result;
}
}

String automationMode(const te::Track& track) {
    return track.state.getProperty("AFM_AUTOMATION_MODE", "read").toString();
}
bool automationWriting(te::AudioTrack& track) {
    for (const auto& target : automationTargets(track))
        if (target.parameter->isCurrentlyRecording()) return true;
    return false;
}

AutomationModes::AutomationModes(Session& s) : session(s) {
    session.edit->getAutomationRecordManager().setWritingAutomation(false);
    refresh();
    startTimer(10);
}
AutomationModes::~AutomationModes() {
    stopTimer();
    for (auto& [parameter, binding] : bindings) {
        parameter->liveEditHandler = {};
        parameter->removeListener(this);
        if (binding.nativeTouch || owns(*parameter))
            parameter->setLiveParameter(parameter->getCurrentExplicitValue(), false);
        parameter->resetRecordingStatus();
    }
}
double AutomationModes::position() const {
    auto& transport = session.edit->getTransport();
    if (auto* context = transport.getCurrentPlaybackContext(); context && transport.isPlaying())
        return context->getPosition().inSeconds();
    return transport.getPosition().inSeconds();
}
double AutomationModes::gesturePosition() const {
    if (auto event = te::AutomatableParameter::nativeEdit) return event->seconds;
    return position();
}
double AutomationModes::glide() const {
    return (double)session.edit->state.getProperty("AFM_AUTOMATION_GLIDE_MS", 50.0) / 1000.0;
}
bool AutomationModes::writable(const Binding& binding) const {
    auto* track = dynamic_cast<te::AudioTrack*>(binding.track.get());
    if (!track) return false;
    // Freeze renders a pre-fader prefix. Its surviving mixer/sends remain editable;
    // the macro bank still controls archived devices and stays locked.
    if (isFrozenTrack(*track) && (dynamic_cast<te::MacroParameter*>(binding.parameter.get())
        || isModulatorAutomationParam(*binding.parameter))) return false;
    if (binding.owner && controllingMacro(*binding.owner, binding.parameter->paramID).isNotEmpty()) return false;
    return true;
}
void AutomationModes::refresh() {
    std::set<te::AutomatableParameter*> present;
    for (auto* track : te::getAudioTracks(*session.edit)) {
        for (const auto& target : automationTargets(*track)) {
            auto* parameter = target.parameter;
            present.insert(parameter);
            parameter->setAutomationReadEnabled(automationMode(*track) != "off");
            if (bindings.contains(parameter)) continue;
            bindings.emplace(parameter, Binding{parameter->getPlugin(), parameter, track});
            parameter->addListener(this);
            parameter->liveEditHandler = [this, parameter](float value) {
                const auto it = bindings.find(parameter);
                if (internal || it == bindings.end() || !it->second.nativeTouch) return false;
                if (!writable(it->second)) return true;
                // Generic plugin/display refreshes have no source edit time.
                // A timestamped native gesture supplies its own ordered values.
                if (it->second.nativeTimed && te::AutomatableParameter::nativeParameterRefresh) return true;
                if (owns(*parameter)) update(*parameter, value);
                else parameter->setLiveParameter(value, true);
                return true;
            };
        }
    }
    for (auto it = bindings.begin(); it != bindings.end();) {
        if (present.contains(it->first)) { ++it; continue; }
        it->first->liveEditHandler = {};
        it->first->removeListener(this);
        it->first->resetRecordingStatus();
        recorded.erase(it->first);
        it = bindings.erase(it);
    }
}
bool AutomationModes::owns(te::AutomatableParameter& parameter) const {
    auto it = recorded.find(&parameter);
    return it != recorded.end() && it->second.active;
}
void AutomationModes::startSegment(Recording& r, double time) {
    auto& parameter = *r.binding.parameter;
    auto& curve = parameter.getCurve();
    r.reference = curve.state.createCopy();
    r.segmentBefore = r.reference.createCopy();
    r.start = r.lastChange = r.lastClock = time;
    r.samples = {{time, r.value}};
    r.firstInput.reset();
    r.active = true;
    const auto old = curve.getValueAt(seconds(time), parameter.getCurrentExplicitValue());
    // Preserve all preceding automation, including its value at the punch-in.
    if (time > 0) curve.addPoint(seconds(time - 0.000001), old, 0, nullptr);
    curve.removePointsInRegion({seconds(time), seconds(time + 0.0000001)}, nullptr);
    curve.addPoint(seconds(time), r.value, 0, nullptr);
    curve.bypass = false;
    parameter.startRecordingStatus();
    parameter.setLiveParameter(r.value, true);
    parameter.updateStream();
}
bool AutomationModes::begin(te::AutomatableParameter& parameter) {
    const auto it = bindings.find(&parameter);
    if (it == bindings.end() || !(session.edit->getTransport().isPlaying()
        || (playing && te::AutomatableParameter::nativeEdit))) return false;
    const auto mode = automationMode(*it->second.track);
    if (mode != "touch" && mode != "latch" && mode != "write") return false;
    require(writable(it->second), String::fromUTF8("请先解冻轨道；宏控制的参数请使用对应宏"));
    if (owns(parameter)) return true;
    auto [entry, inserted] = recorded.try_emplace(&parameter);
    auto& r = entry->second;
    if (inserted) {
        r.binding = it->second;
        r.before = parameter.getCurve().state.createCopy();
        r.initial = parameter.getCurrentExplicitValue();
    }
    r.value = r.latest = parameter.getCurrentValue();
    if (auto event = te::AutomatableParameter::nativeEdit) r.nativeClock = event->seconds;
    startSegment(r, gesturePosition());
    return true;
}
void AutomationModes::advance(Recording& r, double time, float value, bool input) {
    auto& parameter = *r.binding.parameter;
    auto& curve = parameter.getCurve();
    const bool sourceTimed = te::AutomatableParameter::nativeEdit.has_value();
    const auto previousClock = sourceTimed ? r.nativeClock.value_or(time) : r.lastClock;
    if ((bool)session.edit->getTransport().looping && time + 0.000001 < previousClock) {
        // Split the written interval at the actual loop edges, not timer times.
        const auto loop = session.edit->getTransport().getLoopRange();
        closeSegment(r, loop.getEnd().inSeconds(), false);
        startSegment(r, loop.getStart().inSeconds());
    }
    // Source edits may precede a provisional message-thread hold. Replace that
    // hold, including its old endpoint, while retaining the source event time.
    const auto previousEnd = r.lastClock;
    time = std::max(time, sourceTimed ? r.lastChange : r.lastClock);
    if (sourceTimed) r.nativeClock = time;
    if (input) {
        if (!r.firstInput) r.firstInput = time == r.samples.back().first ? r.samples.size() - 1 : r.samples.size();
        // Never drop a short gesture. Within one block the newest value wins.
        if (time == r.samples.back().first) r.samples.back().second = value;
        else {
            if (parameter.isDiscrete() && r.samples.back().second != value)
                r.samples.emplace_back(std::max(r.samples.back().first, time - 0.000001), r.value);
            r.samples.emplace_back(time, value);
        }
        r.lastChange = time;
    }
    r.value = value;
    auto points = r.samples;
    // Timer endpoints extend held values but never become input knots. A later
    // drag update replaces this provisional hold with a straight segment.
    if (time > points.back().first) points.emplace_back(time, value);
    points = simplify(points, parameter, r.firstInput);
    curve.removePointsInRegion({seconds(r.start), seconds(std::max(time, previousEnd) + 0.0000001)}, nullptr);
    for (const auto& [stamp, v] : points) curve.addPoint(seconds(stamp), v, 0, nullptr);
    r.lastClock = time;
    parameter.updateStream();
}
void AutomationModes::update(te::AutomatableParameter& parameter, float value) {
    auto it = recorded.find(&parameter);
    if (it == recorded.end() || !it->second.active) return;
    value = parameter.snapToState(parameter.getValueRange().clipValue(value));
    it->second.latest = value;
    const auto event = te::AutomatableParameter::nativeEdit;
    advance(it->second, gesturePosition(), value, !event || event->input);
    // Follow every control update even if the curve point is below the thinning threshold.
    parameter.setLiveParameter(value, true);
}
void AutomationModes::closeSegment(Recording& r, double time, bool returnToCurve) {
    auto& parameter = *r.binding.parameter;
    auto& curve = parameter.getCurve();
    time = std::max(time, r.lastChange);
    advance(r, time, r.latest);
    // A loop boundary continues the same live gesture and recording status.
    if (!returnToCurve) return;
    te::AutomationCurve original(session.monitoredEdit(), curve.timeBase);
    original.state.copyPropertiesAndChildrenFrom(r.reference, nullptr);
    const double end = time + glide();
    const auto originalValue = original.getValueAt(seconds(end), r.initial);
    curve.removePointsInRegion({seconds(time + 0.0000001), seconds(end + 0.0000001)}, nullptr);
    curve.addPoint(seconds(end), originalValue, 0, nullptr);
    r.active = false;
    parameter.resetRecordingStatus();
    parameter.setLiveParameter(r.value, false);
    parameter.updateStream();
    parameter.updateToFollowCurve(seconds(time));
    if (r.binding.owner) r.binding.owner->changed();
}
void AutomationModes::end(te::AutomatableParameter& parameter, bool cancel) {
    auto it = recorded.find(&parameter);
    if (it == recorded.end() || !it->second.active) return;
    auto& r = it->second;
    if (cancel) {
        restore(parameter, r.segmentBefore, r.initial);
        r.active = false;
        parameter.resetRecordingStatus();
        if (r.before.isEquivalentTo(parameter.getCurve().state)) recorded.erase(it);
    } else if (automationMode(*r.binding.track) == "touch") {
        closeSegment(r, gesturePosition(), true);
    }
}
void AutomationModes::playbackStarted() {
    if (playing) return;
    playing = true;
    refresh();
    for (auto& [parameter, binding] : bindings)
        if (automationMode(*binding.track) == "write" && writable(binding)) begin(*parameter);
}
bool AutomationModes::finishPass() {
    std::set<juce::AudioPluginInstance*> instances;
    for (auto& [parameter, binding] : bindings)
        if (auto* external = dynamic_cast<te::ExternalPlugin*>(binding.owner.get()))
            if (auto* instance = external->getAudioPluginInstance(); instance && instances.insert(instance).second)
                remotePlugin::flushParameterEvents(*instance);
    const auto stop = position();
    playing = false;
    for (auto& [parameter, r] : recorded)
        if (r.active) closeSegment(r, stop, true);
    if (recorded.empty()) return false;
    struct Change { Binding binding; ValueTree before, after; float beforeValue, afterValue; };
    auto changes = std::make_shared<std::vector<Change>>();
    for (auto& [parameter, r] : recorded)
        changes->push_back({r.binding, r.before, parameter->getCurve().state.createCopy(), r.initial, r.value});
    recorded.clear();
    auto apply = [changes](bool after) {
        for (const auto& change : *changes)
            restore(*change.binding.parameter, after ? change.after : change.before,
                    after ? change.afterValue : change.beforeValue);
    };
    auto& undo = session.edit->getUndoManager();
    undo.beginNewTransaction("Record automation");
    undo.perform(new CallbackAction([apply] { apply(true); }, [apply] { apply(false); }));
    undo.beginNewTransaction();
    ++session.revision;
    return true;
}
void AutomationModes::timerCallback() {
    const juce::MessageManager::ScopedTaskObservation task("automation.timer");
    if (session.isRequestActive() || !session.edit) return;
    const bool nowPlaying = session.edit->getTransport().isPlaying();
    if (nowPlaying && !playing) playbackStarted();
    if (!nowPlaying && playing) { finishPass(); return; }
    if (!nowPlaying) return;
    const auto now = position();
    for (auto& [parameter, r] : recorded) if (r.active) {
        // Child playhead samples advance timestamped native gestures. Local
        // timers resume for Latch/Write after the native gesture is released.
        const auto binding = bindings.find(parameter);
        if (r.nativeClock && binding != bindings.end() && binding->second.nativeTouch) {
            if (binding->second.nativeHolds) continue;
            auto* external = dynamic_cast<te::ExternalPlugin*>(binding->second.owner.get());
            auto* instance = external ? external->getAudioPluginInstance() : nullptr;
            if (auto* head = instance ? instance->getPlayHead() : nullptr)
                if (auto position = head->getPosition()) if (auto time = position->getTimeInSeconds()) {
                    const ScopedValueSetter<std::optional<te::AutomatableParameter::NativeEdit>> timeScope(
                        te::AutomatableParameter::nativeEdit, te::AutomatableParameter::NativeEdit{*time, false, false});
                    advance(r, *time, r.latest);
                    continue;
                }
        }
        advance(r, now, r.latest);
    }
}
void AutomationModes::parameterChangeGestureBegin(te::AutomatableParameter& parameter) {
    auto it = bindings.find(&parameter);
    if (it == bindings.end() || internal || !(session.edit->getTransport().isPlaying()
        || (playing && te::AutomatableParameter::nativeEdit))) return;
    auto& binding = it->second;
    binding.nativeTouch = true;
    binding.nativeTimed = te::AutomatableParameter::nativeEdit.has_value();
    binding.nativeHolds = binding.nativeTimed && te::AutomatableParameter::nativeEdit->sourceHolds;
    binding.nativeBefore = parameter.getCurrentExplicitValue();
    if (writable(binding)) {
        begin(parameter);
        if (auto recording = recorded.find(&parameter); recording != recorded.end())
            if (auto event = te::AutomatableParameter::nativeEdit) {
                recording->second.nativeClock = event->seconds;
                advance(recording->second, event->seconds, recording->second.latest);
            }
        parameter.setLiveParameter(parameter.getCurrentValue(), true);
    }
}
void AutomationModes::parameterChangeGestureEnd(te::AutomatableParameter& parameter) {
    auto it = bindings.find(&parameter);
    if (it == bindings.end() || internal || !it->second.nativeTouch) return;
    it->second.nativeTouch = false;
    if (owns(parameter)) end(parameter);
    else {
        const auto value = parameter.getCurrentValue();
        const bool read = parameter.hasAutomationPoints() && session.edit->getTransport().isPlaying()
            && automationMode(*it->second.track) == "read";
        parameter.setLiveParameter(read ? it->second.nativeBefore : value, false);
        parameter.updateToFollowCurve(seconds(position()));
    }
}
}
