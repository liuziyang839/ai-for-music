#include "AutomationModes.h"
#include "Commands.h"
#include "TrackMacros.h"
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
                                              const te::AutomatableParameter& parameter) {
    if (input.size() < 3 || parameter.isDiscrete()) return input;
    const auto& devices = parameter.getEdit().engine.getDeviceManager();
    const double timeBudget = std::min(0.01, devices.getBlockSize() / std::max(1.0, devices.getSampleRate()));
    std::vector<bool> keep(input.size(), false);
    keep.front() = keep.back() = true;
    std::vector<std::pair<size_t, size_t>> pending{{0, input.size() - 1}};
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
double AutomationModes::glide() const {
    return (double)session.edit->state.getProperty("AFM_AUTOMATION_GLIDE_MS", 50.0) / 1000.0;
}
bool AutomationModes::writable(const Binding& binding) const {
    auto* track = dynamic_cast<te::AudioTrack*>(binding.track.get());
    if (!track) return false;
    // Freeze renders a pre-fader prefix. Its surviving mixer/sends remain editable;
    // the macro bank still controls archived devices and stays locked.
    if (isFrozenTrack(*track) && dynamic_cast<te::MacroParameter*>(binding.parameter.get())) return false;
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
    if (it == bindings.end() || !session.edit->getTransport().isPlaying()) return false;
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
    startSegment(r, position());
    return true;
}
void AutomationModes::advance(Recording& r, double time, float value, bool input) {
    auto& parameter = *r.binding.parameter;
    auto& curve = parameter.getCurve();
    if (time + 0.000001 < r.lastClock) {
        // Split the written interval at the actual loop edges, not timer times.
        const auto loop = session.edit->getTransport().getLoopRange();
        closeSegment(r, loop.getEnd().inSeconds(), false);
        startSegment(r, loop.getStart().inSeconds());
    }
    time = std::max(time, r.lastClock);
    if (input) {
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
    points = simplify(points, parameter);
    curve.removePointsInRegion({seconds(r.start), seconds(time + 0.0000001)}, nullptr);
    for (const auto& [stamp, v] : points) curve.addPoint(seconds(stamp), v, 0, nullptr);
    r.lastClock = time;
    parameter.updateStream();
}
void AutomationModes::update(te::AutomatableParameter& parameter, float value) {
    auto it = recorded.find(&parameter);
    if (it == recorded.end() || !it->second.active) return;
    value = parameter.snapToState(parameter.getValueRange().clipValue(value));
    it->second.latest = value;
    advance(it->second, position(), value, true);
    // Follow every control update even if the curve point is below the thinning threshold.
    parameter.setLiveParameter(value, true);
}
void AutomationModes::closeSegment(Recording& r, double time, bool returnToCurve) {
    auto& parameter = *r.binding.parameter;
    auto& curve = parameter.getCurve();
    time = std::max(time, r.lastChange);
    advance(r, time, r.latest);
    if (returnToCurve) {
        te::AutomationCurve original(session.monitoredEdit(), curve.timeBase);
        original.state.copyPropertiesAndChildrenFrom(r.reference, nullptr);
        const double end = time + glide();
        const auto originalValue = original.getValueAt(seconds(end), r.initial);
        curve.removePointsInRegion({seconds(time + 0.0000001), seconds(end + 0.0000001)}, nullptr);
        curve.addPoint(seconds(end), originalValue, 0, nullptr);
    }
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
        closeSegment(r, position(), true);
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
    if (session.isRequestActive() || !session.edit) return;
    const bool nowPlaying = session.edit->getTransport().isPlaying();
    if (nowPlaying && !playing) playbackStarted();
    if (!nowPlaying && playing) { finishPass(); return; }
    if (!nowPlaying) return;
    const auto now = position();
    for (auto& [parameter, r] : recorded) if (r.active) advance(r, now, r.latest);
}
void AutomationModes::parameterChangeGestureBegin(te::AutomatableParameter& parameter) {
    auto it = bindings.find(&parameter);
    if (it == bindings.end() || internal || !session.edit->getTransport().isPlaying()) return;
    auto& binding = it->second;
    binding.nativeTouch = true;
    binding.nativeBefore = parameter.getCurrentExplicitValue();
    if (writable(binding)) {
        begin(parameter);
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
