#include "Commands.h"
#include "ParallelRacks.h"

namespace afm {
using namespace juce;
namespace {
const Identifier punchType("AFM_PUNCH");
constexpr double minPunchSeconds = 0.02;

double measureBeats(const te::Edit& edit) {
    const auto* sig = edit.tempoSequence.getTimeSig(0);
    return 4.0 * sig->numerator.get() / sig->denominator.get();
}

te::TimePosition recordingPosition(te::TransportControl& transport) {
    if (auto* context = transport.getCurrentPlaybackContext()) return context->getUnloopedPosition();
    return transport.getPosition();
}
}

bool isInstrumentTrack(te::AudioTrack& track) {
    if (track.state["AFM_KIND"].toString() == "instrument") return true;
    if (auto source = frozenSource(track); source.isValid()) return (bool)source["instrument"];
    for (auto* slot : userPlugins(track.pluginList)) if (isInstrumentSlot(*slot)) return true;
    for (auto* clip : track.getClips()) if (dynamic_cast<te::MidiClip*>(clip)) return true;
    return false;
}

Array<te::InputDevice*> Session::availableInputs() const {
    auto& manager = engine.getDeviceManager();
    Array<te::InputDevice*> inputs;
    bool hasPhysicalMidi = false;
    for (auto device : manager.getMidiInDevices())
        hasPhysicalMidi |= device->getDeviceType() == te::InputDevice::physicalMidiDevice && device->isAvailableToEdit();
    for (int i = 0; i < manager.getNumInputDevices(); ++i) {
        auto* device = manager.getInputDevice(i);
        if (!device || device->isTrackDevice()) continue;
        if (auto* virtualMidi = dynamic_cast<te::VirtualMidiInputDevice*>(device)) {
            // An aggregate without a physical source cannot record anything.
            if (virtualMidi->useAllInputs) {
                if (hasPhysicalMidi && device->isAvailableToEdit()) inputs.insert(0, device);
                continue;
            }
            bool connected = false;
            for (auto source : virtualMidi->getMIDIInputSourceDevices())
                if (auto* physical = manager.findInputDeviceForID(source)) connected |= physical->isAvailableToEdit();
            if (!connected) continue;
        }
        if (!device->isMidi() || device->isAvailableToEdit()) inputs.add(device);
    }
    return inputs;
}

void Session::enableMidiInputs() {
    auto& manager = engine.getDeviceManager();
    if (!manager.deviceManager.getCurrentAudioDevice()) return;
    std::set<String> connected;
    for (auto device : manager.getMidiInDevices()) {
        if (device->isTrackDevice()) continue;
        connected.insert(device->getDeviceID());
        if (!seenMidiInputs.contains(device->getDeviceID()) && !device->isEnabled()) device->setEnabled(true);
    }
    seenMidiInputs = std::move(connected);
}

void Session::restoreInputAssignments() {
    if (!inputRestorePending || !edit || edit->getTransport().isRecording()) return;
    inputRestorePending = false;
    for (auto* track : te::getAudioTracks(*edit)) {
        auto id = track->state["AFM_INPUT"].toString();
        if (id.isEmpty()) continue;
        bool available = false;
        for (auto* input : availableInputs()) available |= input->getDeviceID() == id;
        if (!available) { inputRestorePending = true; continue; }
        try { assignInput(*track, id, false); }
        catch (const std::exception&) { inputRestorePending = true; }
    }
}

void Session::assignInput(te::AudioTrack& track, const String& inputId, bool undoable) {
    auto& transport = edit->getTransport();
    require(!transport.isRecording(), "Cannot change track inputs while recording");
    auto& manager = engine.getDeviceManager();
    te::InputDevice* selected = nullptr;
    if (inputId.isNotEmpty()) {
        for (auto* input : availableInputs()) if (input->getDeviceID() == inputId) selected = input;
        require(selected != nullptr, "Input device not found or unavailable");
        require(selected->isMidi() == isInstrumentTrack(track),
            isInstrumentTrack(track) ? "Instrument tracks require a MIDI input" : "Audio tracks require an audio input");
        if (auto* wave = dynamic_cast<te::WaveInputDevice*>(selected); wave && !wave->isEnabled()) {
            manager.setDeviceEnabled(*wave, true);
            manager.dispatchPendingUpdates();
            selected = manager.findInputDeviceForID(inputId);
        }
        require(selected && selected->isAvailableToEdit(), "Input device could not be enabled");
        if (auto* midi = dynamic_cast<te::MidiInputDevice*>(selected)) midi->recordingEnabled = true;
        // Automatic monitoring follows each destination's armed state. MIDI
        // enters the track's plugin chain, including its instrument, in stop too.
        selected->setMonitorMode(te::InputDevice::MonitorMode::automatic);
        transport.ensureContextAllocated();
        require(edit->getCurrentInstanceForInputDevice(selected) != nullptr, "Input device has no active playback instance");
    }
    auto* undo = undoable ? &edit->getUndoManager() : nullptr;
    for (auto* instance : edit->getAllInputDevices()) {
        if (&instance->getInputDevice() == selected) continue;
        auto result = instance->removeTarget(track.itemID, undo);
        require(result.wasOk(), result.getErrorMessage());
    }
    if (selected) {
        auto* instance = edit->getCurrentInstanceForInputDevice(selected);
        auto* destination = te::getDestination(*instance, track, 0);
        if (!destination) {
            auto result = instance->setTarget(track.itemID, false, undo, 0);
            require(result.has_value() && *result != nullptr, result.has_value() ? "Could not assign input" : result.error());
            destination = *result;
        }
        // setRecordingEnabled uses this same property, but without undo support.
        destination->recordEnabled.setValue((bool)track.state["AFM_ARMED"], undo);
    }
    track.state.setProperty("AFM_INPUT", inputId.isEmpty() ? var() : var(inputId), undo);
}

Session::PunchSettings Session::punchSettings() const {
    const auto state = edit->state.getChildWithName(punchType);
    return {(bool)state["enabled"], (bool)state["countIn"], state["midiMode"].toString() == "layer", (double)state["startBeat"],
        (double)state.getProperty("endBeat", measureBeats(*edit)),
        (int)state.getProperty("preRollBars", 1), (int)state["postRollBars"]};
}

String Session::punchPhase() const {
    if (!punchCapture) return punchPostRollEnd && edit->getTransport().isPlaying() ? "post_roll" : "idle";
    const auto position = recordingPosition(edit->getTransport());
    if (position < punchCapture->range.getStart()) return "pre_roll";
    if (position < punchCapture->range.getEnd()) return "capturing";
    return "post_roll";
}

var Session::punchSnapshot() const {
    const auto p = punchSettings();
    return object({{"enabled", p.enabled}, {"startBeat", p.startBeat}, {"endBeat", p.endBeat},
        {"preRollBars", p.preRollBars}, {"postRollBars", p.postRollBars}, {"countIn", p.countIn},
        {"midiMode", p.layerMidi ? "layer" : "replace"}, {"phase", punchPhase()}});
}

var Session::setPunch(const var& p) {
    auto& transport = edit->getTransport();
    require(!transport.isRecording(), "Stop recording before changing the punch range");
    auto config = punchSettings();
    if (p.hasProperty("enabled")) config.enabled = boolField(p, "enabled");
    if (p.hasProperty("startBeat")) config.startBeat = numberField(p, "startBeat", 0, 1000000);
    if (p.hasProperty("endBeat")) config.endBeat = numberField(p, "endBeat", 0, 1000000);
    if (p.hasProperty("preRollBars")) config.preRollBars = integerField(p, "preRollBars", 0, 8);
    if (p.hasProperty("postRollBars")) config.postRollBars = integerField(p, "postRollBars", 0, 8);
    if (p.hasProperty("countIn")) config.countIn = boolField(p, "countIn");
    if (p.hasProperty("midiMode")) {
        const auto mode = stringField(p, "midiMode");
        require(mode == "replace" || mode == "layer", "MIDI punch mode must be replace or layer");
        config.layerMidi = mode == "layer";
    }
    const auto start = beatTime(*edit, config.startBeat), end = beatTime(*edit, config.endBeat);
    if (config.enabled || p.hasProperty("startBeat") || p.hasProperty("endBeat")) {
        require(end > start && (end - start).inSeconds() >= minPunchSeconds, "Punch range must be at least 20 milliseconds");
        require(end < te::Edit::getMaximumEditEnd(), "Punch range exceeds the project time limit");
    }
    auto* undo = &edit->getUndoManager();
    auto state = edit->state.getOrCreateChildWithName(punchType, undo);
    state.setProperty("enabled", config.enabled, undo);
    state.setProperty("startBeat", config.startBeat, undo);
    state.setProperty("endBeat", config.endBeat, undo);
    state.setProperty("preRollBars", config.preRollBars, undo);
    state.setProperty("postRollBars", config.postRollBars, undo);
    state.setProperty("countIn", config.countIn, undo);
    state.setProperty("midiMode", config.layerMidi ? "layer" : "replace", undo);
    if (config.enabled) transport.looping.setValue(false, undo);
    return punchSnapshot();
}

var Session::executeRecording(const String& method, const var& p) {
    auto& transport = edit->getTransport();
    if (method == "transport.punch") return setPunch(p);
    if (method == "transport.midi_cycle") {
        require(!transport.isRecording(), "Stop recording before changing the MIDI cycle mode");
        const auto mode = stringField(p, "mode");
        require(mode == "takes" || mode == "overdub", "MIDI cycle mode must be takes or overdub");
        edit->state.setProperty("AFM_MIDI_CYCLE", mode, &edit->getUndoManager());
        return object({{"mode", mode}});
    }
    if (method == "transport.record") {
        if (transport.isRecording()) { stopRecordingPass(); return true; }
        const auto punch = punchSettings();
        bool armed = false, audioArmed = false, midiArmed = false;
        const auto inputs = availableInputs();
        for (auto* t : te::getAudioTracks(*edit)) if ((bool)t->state["AFM_ARMED"]) {
            armed = true;
            auto id = t->state["AFM_INPUT"].toString();
            te::InputDevice* input = nullptr;
            for (auto* device : inputs) if (device->getDeviceID() == id) input = device;
            require(input != nullptr, "Armed track '" + t->getName() + "' has no available "
                + (isInstrumentTrack(*t) ? String("MIDI") : String("audio")) + " input device. Connect and assign an input before recording.");
            require(input->isMidi() == isInstrumentTrack(*t), "Assigned input type no longer matches track '" + t->getName() + "'");
            audioArmed |= !input->isMidi();
            midiArmed |= input->isMidi();
            if (punch.enabled && !input->isMidi()) {
                auto* wave = dynamic_cast<te::WaveInputDevice*>(input);
                require(wave && wave->getMergeMode() == te::WaveInputDevice::getMergeModes()[0],
                    "Punch recording requires the audio input's keep existing clips mode");
            }
        }
        require(armed, "No armed tracks. Arm a track with an input device before recording.");
        auto* device = engine.getDeviceManager().deviceManager.getCurrentAudioDevice();
        require(device != nullptr, "Cannot record: no audio device is available");
        const auto loop = transport.getLoopRange();
        const bool cycle = transport.looping.get();
        const auto minimumMidi = std::max(0.1, 2.0 * device->getCurrentBufferSizeSamples() / std::max(1.0, device->getCurrentSampleRate()));
        if (cycle && audioArmed) require(loop.getLength().inSeconds() >= 2.0, "Audio cycle recording requires a loop of at least 2 seconds");
        if (cycle && midiArmed) require(loop.getLength().inSeconds() >= minimumMidi, "The MIDI cycle is too short for the current audio buffer");
        auto preRollStart = transport.getPosition();
        te::TimeRange punchRange;
        if (punch.enabled) {
            require(!cycle, "Turn off looping to start punch recording");
            const auto start = beatTime(*edit, punch.startBeat), end = beatTime(*edit, punch.endBeat);
            require(end < te::Edit::getMaximumEditEnd() && (end - start).inSeconds() >= minPunchSeconds,
                "Punch range must be at least 20 milliseconds and within the project");
            punchRange = {start, end};
            preRollStart = beatTime(*edit, offsetBars(*edit, punch.startBeat, -punch.preRollBars));
        }
        stopTakePreview();
        clearPunchPostRoll();
        if ((cycle || punch.enabled) && transport.isPlaying()) transport.stop(false, false);
        // Restore persisted assignments after device/context changes as needed.
        for (auto* t : te::getAudioTracks(*edit)) if ((bool)t->state["AFM_ARMED"])
            assignInput(*t, t->state["AFM_INPUT"].toString());
        recordingNotice.clear();
        clipsBeforeCycle.clear();
        recordingCycle = cycle ? std::optional(loop) : std::nullopt;
        if (cycle) for (auto* t : te::getAudioTracks(*edit))
            for (auto* clip : t->getClips()) clipsBeforeCycle.insert(clip->itemID);
        using Cycle = te::TransportControl::MidiCycleMode;
        transport.midiCycleMode = cycle && midiArmed
            ? (midiCycleMode() == "takes" ? Cycle::takes : Cycle::overdub) : Cycle::deviceDefault;
        if (punch.enabled) {
            const auto stop = jmin(te::Edit::getMaximumEditEnd(), beatTime(*edit, offsetBars(*edit, punch.endBeat, punch.postRollBars)));
            // Let the native input and graph latency drain before closing the
            // file. The visible clip is cropped to the exact markers below.
            const auto* context = transport.getCurrentPlaybackContext();
            const double latency = (2.0 * device->getCurrentBufferSizeSamples() + (context ? context->getLatencySamples() : 0))
                / jmax(1.0, device->getCurrentSampleRate());
            const auto flush = jmin(te::Edit::getMaximumEditEnd(), punchRange.getEnd() + te::TimeDuration::fromSeconds(jmax(0.04, latency)));
            punchCapture.emplace(PunchCapture{punchRange, stop, flush, punch.layerMidi, {}});
            if (midiArmed) transport.midiPunchRange = punchRange;
            transport.setPosition(preRollStart);
        }
        transport.record(false);
        if (punch.enabled) {
            auto* context = transport.getCurrentPlaybackContext();
            if (!transport.isRecording() || !context || context->getNumActivelyRecordingDevices() == 0) {
                if (transport.isPlaying() || transport.isRecording()) transport.stop(true, false);
                punchCapture.reset();
                transport.midiPunchRange.reset();
                throw std::runtime_error("Could not start punch recording on the assigned inputs");
            }
            if (punch.countIn && preRollStart < punchCapture->range.getStart())
                edit->setClickTrackRange({preRollStart, punchCapture->range.getStart()});
            startTimer(25);
        }
        if (!transport.isRecording()) {
            transport.midiCycleMode = Cycle::deviceDefault;
            recordingCycle.reset();
            clipsBeforeCycle.clear();
        }
        require(transport.isRecording(), "Could not start recording; check the assigned input devices and recording range");
        return true;
    }
    auto* t = track(stringField(p, "trackId"));
    require(!isMixerTrack(*t), "Assign recording inputs to an audio or instrument track");
    require(!isFrozenTrack(*t), "Unfreeze the track before assigning inputs or arming it");
    if (method == "track.input") {
        require(p.hasProperty("inputId") && (p["inputId"].isVoid() || p["inputId"].isUndefined()
            || (p["inputId"].isString() && p["inputId"].toString().isNotEmpty())), "inputId must be a device ID or null");
        assignInput(*t, p["inputId"].toString());
        return true;
    }
    require(method == "track.arm", "Unknown recording method");
    require(!punchCapture, "Stop recording before changing armed tracks during a punch");
    auto enabled = boolField(p, "enabled");
    auto inputId = t->state["AFM_INPUT"].toString();
    if (enabled && inputId.isEmpty())
        for (auto* device : availableInputs()) if (device->isMidi() == isInstrumentTrack(*t)) { inputId = device->getDeviceID(); break; }
    if (enabled && !transport.isRecording() && inputId.isNotEmpty()) assignInput(*t, inputId);
    if (enabled && transport.isRecording()) {
        bool assigned = false;
        for (auto* instance : edit->getAllInputDevices())
            assigned |= instance->getInputDevice().getDeviceID() == inputId && te::getDestination(*instance, *t, 0) != nullptr;
        require(assigned, "Assign this track's input before arming it during recording");
    }
    t->state.setProperty("AFM_ARMED", enabled, &edit->getUndoManager());
    for (auto* instance : edit->getAllInputDevices())
        if (auto* destination = te::getDestination(*instance, *t, 0))
            destination->recordEnabled.setValue(enabled, &edit->getUndoManager());
    return true;
}

void Session::stopRecordingPass() {
    auto& transport = edit->getTransport();
    const bool tooEarly = punchCapture && recordingPosition(transport) <= punchCapture->range.getStart();
    transport.stop(tooEarly, false);
}

void Session::updatePunch() {
    if (!punchCapture && !punchPostRollEnd) return;
    auto& transport = edit->getTransport();
    if (punchPostRollEnd) {
        const auto end = *punchPostRollEnd;
        if (!transport.isPlaying()) clearPunchPostRoll();
        else if (recordingPosition(transport) >= end) {
            clearPunchPostRoll();
            transport.stop(false, false);
            transport.setPosition(end);
        }
        return;
    }
    if (!punchCapture || !transport.isRecording()) return;
    const auto position = recordingPosition(transport);
    if (position < punchCapture->flushAt) return;
    const auto stop = punchCapture->stopAt;
    const bool keepPlaying = position < stop;
    if (keepPlaying) punchPostRollEnd = stop;
    finishRecording(keepPlaying);
    if (!keepPlaying) transport.setPosition(stop);
    ++revision;
}

void Session::clearPunchPostRoll() {
    if (punchPostRollEnd) {
        punchPostRollEnd.reset();
        startTimer(100);
    }
}

void Session::recordingFinished(te::InputDeviceInstance&, te::EditItemID, const te::Clip::Array& clips) {
    if (punchCapture) punchCapture->clips.addArray(clips);
}

void Session::recordingStopped(te::SyncPoint, bool discard) {
    if (auto punch = std::exchange(punchCapture, std::nullopt)) {
        edit->setClickTrackRange({});
        if (!punchPostRollEnd) startTimer(100);
        if (!discard) for (auto* clip : punch->clips) {
            try {
                if (auto* wave = dynamic_cast<te::WaveAudioClip*>(clip)) applyAudioPunch(*wave, punch->range);
                else if (auto* midi = dynamic_cast<te::MidiClip*>(clip)) applyMidiPunch(*midi, punch->layerMidi);
            }
            catch (const std::exception& e) {
                clip->setMuted(true);
                recordingNotice = "Punch recording kept muted: " + String(e.what());
            }
        }
    }
    const auto cycle = std::exchange(recordingCycle, std::nullopt);
    if (cycle && !discard) {
        for (auto* track : te::getAudioTracks(*edit)) {
            const auto clips = track->getClips();
            for (auto* clip : clips) if (!clipsBeforeCycle.contains(clip->itemID)) {
                if (auto* wave = dynamic_cast<te::WaveAudioClip*>(clip)) {
                    try { adoptAudioTakes(*track, *wave, cycle->getLength().inSeconds()); }
                    catch (const std::exception& e) { recordingNotice = "Recorded media kept. Could not organise takes: " + String(e.what()); }
                } else if (auto* midi = dynamic_cast<te::MidiClip*>(clip)) {
                    adoptMidiTakes(*midi);
                }
            }
        }
    }
    clipsBeforeCycle.clear();
    edit->getTransport().midiCycleMode = te::TransportControl::MidiCycleMode::deviceDefault;
    edit->getTransport().midiPunchRange.reset();
}
}
