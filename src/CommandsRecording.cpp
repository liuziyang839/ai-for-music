#include "Commands.h"

namespace afm {
using namespace juce;

bool isInstrumentTrack(te::AudioTrack& track) {
    if (track.state["AFM_KIND"].toString() == "instrument") return true;
    if (auto source = frozenSource(track); source.isValid()) return (bool)source["instrument"];
    auto plugins = userPlugins(track.pluginList);
    if (!plugins.isEmpty() && plugins[0]->isSynth()) return true;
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

var Session::executeRecording(const String& method, const var& p) {
    auto& transport = edit->getTransport();
    if (method == "transport.record") {
        if (transport.isRecording()) { transport.stop(false, false); return true; }
        bool armed = false;
        for (auto* t : te::getAudioTracks(*edit)) if ((bool)t->state["AFM_ARMED"]) {
            armed = true;
            auto id = t->state["AFM_INPUT"].toString();
            te::InputDevice* input = nullptr;
            for (auto* device : availableInputs()) if (device->getDeviceID() == id) input = device;
            require(input != nullptr, "Armed track '" + t->getName() + "' has no available "
                + (isInstrumentTrack(*t) ? String("MIDI") : String("audio")) + " input device. Connect and assign an input before recording.");
            require(input->isMidi() == isInstrumentTrack(*t), "Assigned input type no longer matches track '" + t->getName() + "'");
        }
        require(armed, "No armed tracks. Arm a track with an input device before recording.");
        require(engine.getDeviceManager().deviceManager.getCurrentAudioDevice() != nullptr,
            "Cannot record: no audio device is available");
        const auto loop = transport.getLoopRange();
        const bool cycle = transport.looping.get();
        require(!cycle || loop.getLength().inSeconds() >= 2.0, "Cycle recording requires a loop of at least 2 seconds");
        stopTakePreview();
        if (cycle && transport.isPlaying()) transport.stop(false, false);
        // Restore persisted assignments after device/context changes as needed.
        for (auto* t : te::getAudioTracks(*edit)) if ((bool)t->state["AFM_ARMED"])
            assignInput(*t, t->state["AFM_INPUT"].toString());
        recordingNotice.clear();
        clipsBeforeCycle.clear();
        recordingCycle = cycle ? std::optional(loop) : std::nullopt;
        if (cycle) for (auto* t : te::getAudioTracks(*edit))
            for (auto* clip : t->getClips()) clipsBeforeCycle.insert(clip->itemID);
        transport.record(false);
        if (!transport.isRecording()) { recordingCycle.reset(); clipsBeforeCycle.clear(); }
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

void Session::recordingStopped(te::SyncPoint, bool discard) {
    const auto cycle = std::exchange(recordingCycle, std::nullopt);
    if (cycle && !discard) {
        for (auto* track : te::getAudioTracks(*edit)) {
            const auto clips = track->getClips();
            for (auto* clip : clips) if (!clipsBeforeCycle.contains(clip->itemID)) {
                if (auto* wave = dynamic_cast<te::WaveAudioClip*>(clip)) {
                    try { adoptAudioTakes(*track, *wave, cycle->getLength().inSeconds()); }
                    catch (const std::exception& e) { recordingNotice = "Recorded media kept. Could not organise takes: " + String(e.what()); }
                }
            }
        }
    }
    clipsBeforeCycle.clear();
}
}
