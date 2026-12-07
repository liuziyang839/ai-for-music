#include "RecordingInput.h"
#include "Commands.h"
#include "ParallelRacks.h"
#include "AudioDevices.h"
#include "AudioDriverProbe.h"
#include "RemotePluginInstance.h"
#include "ChordPads.h"
#include "TrackMonitoring.h"
#include <tracktion_engine/playback/graph/tracktion_WaveInputDeviceNode.h>
#include <tracktion_engine/playback/graph/tracktion_MidiInputDeviceNode.h>
#include <tracktion_graph/tracktion_graph/tracktion_TestUtilities.h>
#include <tracktion_graph/tracktion_graph/tracktion_TestNodes.h>

namespace afm {
using namespace juce;

void Session::refreshAudioDevices() {
    auto& manager = engine.getDeviceManager();
    manager.deviceManager.dispatchPendingMessages();
    manager.rescanWaveDeviceList();
    manager.dispatchPendingUpdates();
    if (manager.getNumWaveOutDevices() > 0
        && (!manager.getDefaultWaveOutDevice() || !manager.getDefaultWaveOutDevice()->isEnabled())) {
        auto* output = manager.getWaveOutDevice(0);
        if (!output->isEnabled()) manager.setDeviceEnabled(*output, true);
        manager.dispatchPendingUpdates();
        manager.checkDefaultDevicesAreValid();
    }
    if (edit) {
        // Routing uses the stable default-output alias; refresh its cached WaveOutputDevice too.
        syncTrackOutputs(*edit);
        for (auto* track : te::getAudioTracks(*edit)) track->getOutput().updateOutput();
        enableMidiInputs();
        inputRestorePending = true;
        restoreInputAssignments();
        edit->restartPlayback();
        edit->dispatchPendingUpdatesSynchronously();
    }
}

var Session::executeAudioDevice(const String& method, const var& p) {
    auto& tracktion = engine.getDeviceManager();
    auto& manager = tracktion.deviceManager;
    if (method == "audio.devices") {
        Array<var> types;
        for (auto* type : manager.getAvailableDeviceTypes()) {
            type->scanForDevices();
            Array<var> outputs, inputs;
            for (const auto& name : type->getDeviceNames(false)) outputs.add(name);
            for (const auto& name : type->getDeviceNames(true)) inputs.add(name);
            types.add(object({{"name", type->getTypeName()}, {"outputs", outputs}, {"inputs", inputs}}));
        }
        int hardwareInputs = 0, hardwareOutputs = 0, virtualInputs = 0, virtualOutputs = 0;
        Array<var> midiInputs, midiOutputs;
        // Count every physical object, even disabled ones. Only known internal
        // types are virtual; names and the hardware policy do not classify ports.
        for (auto input : tracktion.getMidiInDevices()) {
            const bool physical = input->getDeviceType() == te::InputDevice::physicalMidiDevice;
            if (physical) ++hardwareInputs; else ++virtualInputs;
            const auto* kind = physical ? "physical"
                : te::HostedAudioDeviceInterface::isHostedMidiInputDevice(*input) ? "hosted" : "virtual";
            midiInputs.add(object({{"id", input->getDeviceID()}, {"name", input->getName()},
                {"kind", kind}, {"enabled", input->isEnabled()}}));
        }
        for (int i = 0; i < tracktion.getNumMidiOutDevices(); ++i) {
            auto* output = tracktion.getMidiOutDevice(i);
            const bool hosted = te::HostedAudioDeviceInterface::isHostedMidiOutputDevice(*output);
            const bool software = dynamic_cast<te::SoftwareMidiOutputDevice*>(output) != nullptr;
            if (hosted || software) ++virtualOutputs; else ++hardwareOutputs;
            midiOutputs.add(object({{"id", output->getDeviceID()}, {"name", output->getName()},
                {"kind", hosted ? "hosted" : software ? "software" : "physical"},
                {"enabled", output->isEnabled()}}));
        }
        auto result = object({{"types", types}, {"current", currentAudioDevice(manager)},
            {"hardwareMidiAllowed", SystemStats::getEnvironmentVariable("AFM_DISABLE_HARDWARE_MIDI", {}).trim() != "1"},
            {"hardwareMidiInputs", hardwareInputs}, {"hardwareMidiOutputs", hardwareOutputs},
            {"virtualMidiInputs", virtualInputs}, {"virtualMidiOutputs", virtualOutputs},
            {"midiInputs", midiInputs}, {"midiOutputs", midiOutputs}});
        const auto savedError = engine.getPropertyStorage().getPropertiesFile().getValue("AFM_AUDIO_ERROR");
        if (savedError.isNotEmpty()) result.getDynamicObject()->setProperty("error", savedError);
        auto* device = manager.getCurrentAudioDevice();
        if (!device || !device->isOpen() || !device->isPlaying() || device->getActiveOutputChannels().isZero())
            result.getDynamicObject()->setProperty("error", "No audio output is open; the device may be disconnected or in exclusive use. Select Windows Audio (WASAPI shared) with audio.set to recover.");
        return result;
    }
    if (method == "audio.test_tone") {
        const double seconds = p.hasProperty("seconds") ? numberField(p, "seconds", 0.2, 3.0) : 1.0;
        const double frequency = p.hasProperty("frequency") ? numberField(p, "frequency", 20.0, 20000.0) : 440.0;
        auto* device = manager.getCurrentAudioDevice();
        require(device && device->isOpen() && device->isPlaying() && !device->getActiveOutputChannels().isZero(),
            "No audio output is open; select an available device with audio.set before playing a test tone");
        require(frequency < device->getCurrentSampleRate() / 2, "Test tone frequency must be below the Nyquist frequency");
        audioTestTone.reset();
        audioTestTone = std::make_unique<AudioTestTone>(manager, seconds, frequency);
        return object({{"played", true}, {"device", manager.getAudioDeviceSetup().outputDeviceName}});
    }
    require(!edit || !edit->getTransport().isRecording(), "Stop recording before changing the audio device");
    if (method == "audio.control_panel") {
        auto* device = manager.getCurrentAudioDevice();
        require(device && device->isOpen(), "No audio device is open");
        require(device->hasControlPanel(), "This audio driver has no control panel");
        audioTestTone.reset();
        require(device->showControlPanel(), "Audio driver control panel could not open");
        refreshAudioDevices();
        if (auto* current = manager.getCurrentAudioDevice(); current && current->isOpen()) {
            auto actual = audioSetupXml(manager);
            engine.getPropertyStorage().setXmlProperty(te::SettingID::audio_device_setup, *actual);
            engine.getPropertyStorage().flushSettingsToDisk();
        }
        return currentAudioDevice(manager);
    }
    require(!tracktion.isHostedAudioDeviceInterfaceInUse(), "Audio device selection is unavailable in hosted test-input mode");
    require(p.hasProperty("type") || p.hasProperty("output") || p.hasProperty("input")
        || p.hasProperty("sampleRate") || p.hasProperty("bufferSize"), "Supply at least one audio device setting");
    const auto before = manager.getAudioDeviceSetup();
    const String typeName = p.hasProperty("type") ? stringField(p, "type") : manager.getCurrentAudioDeviceType();
    AudioIODeviceType* selected = nullptr;
    for (auto* type : manager.getAvailableDeviceTypes()) if (type->getTypeName() == typeName) selected = type;
    require(selected != nullptr, "Unknown audio device type: " + typeName);
    require(typeName != "Hosted Device", "Hosted Device is reserved for isolated recording tests");
    selected->scanForDevices();
    const bool changeType = typeName != manager.getCurrentAudioDeviceType();
    auto setup = before;
    if (changeType) {
        setup.outputDeviceName = selected->getDeviceNames(false)[selected->getDefaultDeviceIndex(false)];
        setup.inputDeviceName = selected->getDeviceNames(true)[selected->getDefaultDeviceIndex(true)];
    }
    if (p.hasProperty("output")) setup.outputDeviceName = stringField(p, "output");
    if (p.hasProperty("input")) {
        require(p["input"].isString(), "input must be a device name or an empty string to disable capture");
        setup.inputDeviceName = p["input"].toString();
    }
    if (typeName == "ASIO") {
        if (!p.hasProperty("input")) setup.inputDeviceName = setup.outputDeviceName;
        require(setup.inputDeviceName.isEmpty() || setup.inputDeviceName == setup.outputDeviceName,
            "ASIO input and output must use the same driver");
    }
    require(setup.outputDeviceName.isNotEmpty() && selected->getDeviceNames(false).contains(setup.outputDeviceName),
        "Audio output device not found for " + typeName + ": " + setup.outputDeviceName);
    require(setup.inputDeviceName.isEmpty() || selected->getDeviceNames(true).contains(setup.inputDeviceName),
        "Audio input device not found for " + typeName + ": " + setup.inputDeviceName);
    const bool changeOutput = changeType || setup.outputDeviceName != before.outputDeviceName;
    const bool changeInput = changeType || setup.inputDeviceName != before.inputDeviceName;
    if (changeOutput || changeInput) { setup.sampleRate = 0; setup.bufferSize = 0; }
    if (changeOutput) setup.useDefaultOutputChannels = true;
    if (changeInput) setup.useDefaultInputChannels = true;
    if (p.hasProperty("sampleRate")) setup.sampleRate = numberField(p, "sampleRate", 8000, 768000);
    if (p.hasProperty("bufferSize")) setup.bufferSize = integerField(p, "bufferSize", 1, 1048576);
    auto previous = audioSetupXml(manager);
    const bool hadDevice = manager.getCurrentAudioDevice() && manager.getCurrentAudioDevice()->isOpen();
    audioTestTone.reset();
    String error;
    if (typeName == "ASIO") {
        // Release our own exclusive handle before probing the requested setup.
        auto probe = std::make_unique<XmlElement>(*previous);
        probe->setAttribute("deviceType", typeName);
        probe->setAttribute("audioOutputDeviceName", setup.outputDeviceName);
        probe->setAttribute("audioInputDeviceName", setup.inputDeviceName);
        probe->setAttribute("audioDeviceRate", setup.sampleRate);
        probe->setAttribute("audioDeviceBufferSize", setup.bufferSize);
        probe->removeAttribute("audioDeviceInChans");
        probe->removeAttribute("audioDeviceOutChans");
        manager.closeAudioDevice();
        error = preflightAsio(root.getChildFile(".runtime"), *probe);
    }
    if (error.isEmpty() && changeType) {
        auto candidate = std::make_unique<XmlElement>(*previous);
        candidate->setAttribute("deviceType", typeName);
        candidate->setAttribute("audioOutputDeviceName", setup.outputDeviceName);
        candidate->setAttribute("audioInputDeviceName", setup.inputDeviceName);
        candidate->setAttribute("audioDeviceRate", setup.sampleRate);
        candidate->setAttribute("audioDeviceBufferSize", setup.bufferSize);
        candidate->removeAttribute("audioDeviceInChans");
        candidate->removeAttribute("audioDeviceOutChans");
        manager.closeAudioDevice(); // Different backends can expose identical device names.
        error = manager.initialise(te::DeviceManager::defaultNumChannelsToOpen,
            te::DeviceManager::defaultNumChannelsToOpen, candidate.get(), false);
    } else if (error.isEmpty()) {
        error = manager.setAudioDeviceSetup(setup, true);
    }
    auto* device = manager.getCurrentAudioDevice();
    if (error.isEmpty() && (!device || !device->isOpen() || !device->isPlaying()
        || device->getActiveOutputChannels().isZero())) error = "Device did not start an audio output";
    if (error.isEmpty() && p.hasProperty("sampleRate") && std::abs(device->getCurrentSampleRate() - setup.sampleRate) > 0.01)
        error = "Requested sampleRate is not supported by this device";
    if (error.isEmpty() && p.hasProperty("bufferSize") && device->getCurrentBufferSizeSamples() != setup.bufferSize)
        error = "Requested bufferSize is not supported by this device";
    if (error.isNotEmpty()) {
        manager.closeAudioDevice();
        auto restoreError = hadDevice ? manager.initialise(te::DeviceManager::defaultNumChannelsToOpen,
            te::DeviceManager::defaultNumChannelsToOpen, previous.get(), false) : String();
        String fallback;
        if (hadDevice && restoreError.isNotEmpty()) {
            XmlElement shared("DEVICESETUP");
            shared.setAttribute("deviceType", "Windows Audio");
            manager.closeAudioDevice();
            const auto fallbackError = manager.initialise(2, 2, &shared, true);
            fallback = fallbackError.isEmpty() ? "; switched to WASAPI shared" : "; WASAPI fallback failed: " + fallbackError;
        }
        refreshAudioDevices();
        if (hadDevice) {
            tracktion.saveSettings();
            engine.getPropertyStorage().flushSettingsToDisk();
        } else {
            engine.getPropertyStorage().removeProperty(te::SettingID::audio_device_setup);
        }
        throw std::runtime_error(("Could not open audio device '" + setup.outputDeviceName + "' (" + typeName + "): "
            + error + (!hadDevice ? "; no previous audio output was open" : restoreError.isEmpty()
                ? "; previous setup restored" : "; restoring previous setup failed: " + restoreError)
            + fallback + "; ASIO may be disconnected or in exclusive use. Select Windows Audio (WASAPI shared) to continue.").toStdString());
    }
    if (!audioDevicesInitialised) {
        // A headless process may select hardware later through the bridge. Register
        // Tracktion's callback as well, so project playback works alongside the tone.
        auto actual = audioSetupXml(manager);
        engine.getPropertyStorage().setXmlProperty(te::SettingID::audio_device_setup, *actual);
        tracktion.initialise();
        audioDevicesInitialised = true;
    }
    refreshAudioDevices();
    // Save the actual setup even if JUCE returned early for an unchanged selection.
    auto actual = audioSetupXml(manager);
    engine.getPropertyStorage().setXmlProperty(te::SettingID::audio_device_setup, *actual);
    engine.getPropertyStorage().getPropertiesFile().removeValue("AFM_AUDIO_ERROR");
    require(engine.getPropertyStorage().getPropertiesFile().saveIfNeeded(), "Audio device opened but settings could not be saved");
    return currentAudioDevice(manager);
}

namespace {
class MonitorAnchor final : public te::Plugin {
public:
    explicit MonitorAnchor(te::PluginCreationInfo info) : Plugin(info) {}
    ~MonitorAnchor() override { notifyListenersOfDeletion(); }
    static constexpr auto xmlTypeName = monitorAnchorType;
    String getName() const override { return "Input Monitor"; }
    String getPluginType() override { return xmlTypeName; }
    String getSelectableDescription() override { return getName(); }
    bool takesMidiInput() override { return true; }
    bool takesAudioInput() override { return true; }
    bool producesAudioWhenNoAudioInput() override { return true; }
    bool shouldMeasureCpuUsage() const noexcept override { return false; }
    int getNumOutputChannelsGivenInputs(int channels) override { return channels; }
    double getLatencySeconds() override { return 0.0; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    void initialise(const te::PluginInitialisationInfo&) override {}
    void deinitialise() override {}
    void applyToBuffer(const te::PluginRenderContext&) override {}
};


const Identifier punchType("AFM_PUNCH");
constexpr double minPunchSeconds = 0.02;
constexpr auto countInBarsProperty = "AFM_COUNT_IN_BARS";

double measureBeats(const te::Edit& edit) {
    const auto* sig = edit.tempoSequence.getTimeSig(0);
    return 4.0 * sig->numerator.get() / sig->denominator.get();
}

te::TimePosition recordingPosition(te::TransportControl& transport) {
    if (auto* context = transport.getCurrentPlaybackContext()) return context->getUnloopedPosition();
    return transport.getPosition();
}

te::TransportControl::RecordingCountIn makeCountIn(te::Edit& edit, te::TimePosition start, int bars) {
    auto& tempo = edit.tempoSequence;
    auto cursor = te::createPosition(tempo);
    cursor.set(start);
    const auto meter = cursor.getTimeSignature();
    const auto beat = cursor.getBeats();
    te::TransportControl::RecordingCountIn result {};
    result.captureStart = start;
    result.beatsPerBar = meter.numerator;
    result.numBeats = bars * meter.numerator;
    require(result.numBeats > 0 && result.numBeats <= (int)result.clicks.size(), "Unsupported count-in time signature");
    const double unit = 4.0 / meter.denominator;
    const double secondsPerBeatAtZero = 60.0 / tempo.getTempo(0)->getBpm();
    for (int i = 0; i < result.numBeats; ++i) {
        const auto clickBeat = beat - te::BeatDuration::fromBeats((result.numBeats - i) * unit);
        result.clicks[(size_t)i] = clickBeat.inBeats() < 0.0
            ? te::TimePosition::fromSeconds(clickBeat.inBeats() * secondsPerBeatAtZero)
            : tempo.toTime(clickBeat);
    }
    return result;
}
}

void registerTrackMonitoring(te::Engine& engine) {
    engine.getPluginManager().createBuiltInType<MonitorAnchor>();
}

int repairEffectsAheadOfMonitor(te::AudioTrack& track) {
    auto& list = track.pluginList;
    auto* anchor = list.findFirstPluginOfType<MonitorAnchor>();
    if (anchor == nullptr) return 0;
    juce::Array<te::Plugin::Ptr> stray;
    for (int i = 0, end = list.indexOf(anchor); i < end; ++i)
        if (auto* p = list[i]; isUserPlugin(p) && !p->isSynth() && !isInstrumentSlot(*p)) stray.add(p);
    for (auto& p : stray) {
        auto parent = p->state.getParent();
        const int tail = pluginTailIndex(list);
        int target = tail < list.size() ? parent.indexOf(list[tail]->state) : parent.getNumChildren();
        const int old = parent.indexOf(p->state);
        if (target > old) --target;
        parent.moveChild(old, target, nullptr);
    }
    return stray.size();
}

void ensureMonitorAnchor(te::AudioTrack& track, UndoManager* undo) {
    if (track.pluginList.findFirstPluginOfType<MonitorAnchor>()) return;
    auto plugin = track.edit.getPluginCache().createNewPlugin(MonitorAnchor::xmlTypeName, {});
    require(plugin != nullptr, "Cannot create track input monitor");
    track.pluginList.insertPlugin(plugin, 0, nullptr);
}

std::unique_ptr<te::graph::Node> addTrackMonitoring(te::AudioTrack& track, std::unique_ptr<te::graph::Node> node,
    te::graph::PlayHeadState& playHead, const te::CreateNodeParams& params) {
    if (params.forRendering || params.midiTakeAuditionIndex >= 0) return node;
    const auto mode = track.state.getProperty("AFM_INPUT_MONITOR", "auto").toString();
    if (mode == "off") return node;
    auto* context = track.edit.getCurrentPlaybackContext();
    if (!context) return node;
    std::vector<std::unique_ptr<te::graph::Node>> inputs;
    for (auto* instance : context->getAllInputs()) {
        auto& device = instance->getInputDevice();
        if (device.isTrackDevice() || device.getMonitorMode() != te::InputDevice::MonitorMode::off
            || !instance->getTargets().contains(track.itemID)
            || (mode != "in" && !instance->isRecordingEnabled(track.itemID))) continue;
        if (auto* wave = dynamic_cast<te::WaveInputDevice*>(&device))
            inputs.push_back(te::graph::makeNode<te::WaveInputDeviceNode>(*instance, *wave, wave->getChannelSet()));
        else if (auto* midi = dynamic_cast<te::MidiInputDevice*>(&device))
            inputs.push_back(te::graph::makeNode<te::MidiInputDeviceNode>(*instance, *midi, midi->getMPESourceID(),
                playHead, track.itemID, te::HostedAudioDeviceInterface::isHostedMidiInputDevice(*midi)));
    }
    if (inputs.empty()) return node;
    if (node) inputs.insert(inputs.begin(), std::move(node));
    return std::make_unique<te::graph::SummingNode>(std::move(inputs));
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
    const auto* hardware = manager.deviceManager.getCurrentAudioDevice();
    const auto activeChannels = hardware ? hardware->getActiveInputChannels() : BigInteger();
    Array<te::InputDevice*> inputs;
    for (int i = 0; i < manager.getNumInputDevices(); ++i) {
        auto* device = manager.getInputDevice(i);
        if (!device || device->isTrackDevice()) continue;
        if (auto* wave = dynamic_cast<te::WaveInputDevice*>(device)) {
            const auto& channels = wave->getChannels();
            if (std::any_of(channels.begin(), channels.end(), [&](const auto& channel) {
                return channel.indexInDevice < 0 || !activeChannels[channel.indexInDevice];
            })) continue;
        }
        if (auto* virtualMidi = dynamic_cast<te::VirtualMidiInputDevice*>(device)) {
            // The aggregate anchors built-in chord recording even without an external keyboard.
            if (virtualMidi->useAllInputs) {
                if (device->isAvailableToEdit()) inputs.add(device);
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

static te::InputDevice* recordingInput(const Array<te::InputDevice*>& inputs, const String& id) {
    if (id == allMidiInputId) {
        // Hosted test MIDI goes straight to its own instance, bypassing physical fanout.
        for (auto* input : inputs)
            if (input->getDeviceID() == "MIDI Input" && input->getDeviceType() == te::InputDevice::virtualMidiDevice)
                return input;
    }
    for (auto* input : inputs) if (input->getDeviceID() == id) return input;
    return nullptr;
}

/** Global (application) recording preferences, kept outside any project (recording.settings / _set).
 *  - return to start: after a take the playhead goes back to where Record was pressed (default on);
 *  - bit depth: 24-bit integer WAV by default, 32-bit float for headroom, or 16-bit;
 *  - offset: manual record offset in ms on top of the driver's reported latency (a loopback-measured correction);
 *  - audio folder: takes go to "<project>/Audio Files/" (Logic's name) instead of the project root (default on). */
static constexpr auto returnAfterRecordingSetting = "AFM_RECORD_RETURN_TO_START";
static constexpr auto recordBitDepthSetting = "AFM_RECORD_BIT_DEPTH";
static constexpr auto recordOffsetSetting = "AFM_RECORD_OFFSET_MS";
static constexpr auto recordFolderSetting = "AFM_RECORD_AUDIO_FOLDER";
static constexpr auto recordFolderMask = "%projectdir%/Audio Files/%track%_Take_%take%";

var Session::recordingSettingsSnapshot() const {
    auto& properties = engine.getPropertyStorage().getPropertiesFile();
    return object({{"returnToStart", properties.getBoolValue(returnAfterRecordingSetting, true)},
        {"bitDepth", properties.getIntValue(recordBitDepthSetting, 24)},
        {"offsetMs", properties.getDoubleValue(recordOffsetSetting, 0.0)},
        {"audioFolder", properties.getBoolValue(recordFolderSetting, true)}});
}

/** Puts the global recording preferences on every audio input device (each device keeps its own copy in the engine
 *  settings, so they are reapplied before each take: a new interface or a new mono input follows them too). */
void Session::applyRecordingSettings() {
    auto& properties = engine.getPropertyStorage().getPropertiesFile();
    const int bits = properties.getIntValue(recordBitDepthSetting, 24);
    const double offset = properties.getDoubleValue(recordOffsetSetting, 0.0);
    const bool folder = properties.getBoolValue(recordFolderSetting, true);
    auto& manager = engine.getDeviceManager();
    for (int i = 0; i < manager.getNumInputDevices(); ++i)
        if (auto* wave = dynamic_cast<te::WaveInputDevice*>(manager.getInputDevice(i)); wave && !wave->isTrackDevice()) {
            if (wave->getAvailableBitDepths().contains(bits) && wave->getBitDepth() != bits) wave->setBitDepth(bits);
            if (std::abs(wave->getRecordAdjustmentMs() - offset) > 1e-6) wave->setRecordAdjustmentMs(offset);
            if (folder && wave->getFilenameMask() != recordFolderMask) wave->setFilenameMask(recordFolderMask);
            else if (!folder && wave->getFilenameMask() == recordFolderMask) wave->setFilenameMaskToDefault();
        }
}

// Default input when an audio track is armed or monitored without one: the first mono input. A microphone or a guitar
// sits on one channel, so recording the stereo pair 1+2 gives a take with sound on the left only (and the other side
// silent), which reads as an empty waveform; Logic and Cubase default a new audio track to input 1 mono too.
// A stereo pair is used only when the device offers no mono inputs.
static String defaultAudioInput(const Array<te::InputDevice*>& inputs) {
    String stereo;
    for (auto* device : inputs) {
        if (device->isMidi()) continue;
        if (auto* wave = dynamic_cast<te::WaveInputDevice*>(device); wave && wave->getChannels().size() == 1) return device->getDeviceID();
        if (stereo.isEmpty()) stereo = device->getDeviceID();
    }
    return stereo;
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
        if (!recordingInput(availableInputs(), id)) { inputRestorePending = true; continue; }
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
        selected = recordingInput(availableInputs(), inputId);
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
        // The device is shared by all its destinations. The graph applies
        // each track's policy before its plug-ins, with recording still armed independently.
        selected->setMonitorMode(te::InputDevice::MonitorMode::off);
        ensureMonitorAnchor(track, undoable ? &edit->getUndoManager() : nullptr);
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
    track.state.setProperty("AFM_INPUT", inputId, undo);
    edit->restartPlayback();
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

int Session::countInBars() const {
    return (int)edit->state.getProperty(countInBarsProperty, 0);
}

bool Session::countInActive() const {
    auto& transport = edit->getTransport();
    const auto plan = transport.getRecordingCountIn();
    return plan && transport.isRecording() && recordingPosition(transport) < plan->captureStart;
}

var Session::countInSnapshot() const {
    auto& transport = edit->getTransport();
    const auto plan = transport.getRecordingCountIn();
    const auto position = recordingPosition(transport);
    const bool active = plan && transport.isRecording() && position < plan->captureStart;
    int remainingBeats = 0, currentBeat = 0;
    if (active) {
        const auto first = plan->clicks.begin();
        const int ticks = (int)(std::upper_bound(first, first + plan->numBeats, position) - first);
        const int elapsed = jmax(0, ticks - 1);
        remainingBeats = plan->numBeats - elapsed;
        currentBeat = elapsed % plan->beatsPerBar + 1;
    }
    return object({{"bars", countInBars()}, {"active", active}, {"remainingBeats", remainingBeats},
        {"currentBeat", currentBeat}});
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
    if (method == "transport.count_in") {
        require(!transport.isRecording(), "Stop recording before changing the count-in");
        const auto bars = integerField(p, "bars", 0, 4);
        require(bars != 3, "Count-in bars must be 0, 1, 2 or 4");
        if (bars != countInBars()) edit->state.setProperty(countInBarsProperty, bars, &edit->getUndoManager());
        return countInSnapshot();
    }
    if (method == "transport.midi_cycle") {
        require(!transport.isRecording(), "Stop recording before changing the MIDI cycle mode");
        const auto mode = stringField(p, "mode");
        require(mode == "takes" || mode == "overdub", "MIDI cycle mode must be takes or overdub");
        edit->state.setProperty("AFM_MIDI_CYCLE", mode, &edit->getUndoManager());
        return object({{"mode", mode}});
    }
    if (method == "recording.settings" || method == "recording.settings_set") {
        auto& properties = engine.getPropertyStorage().getPropertiesFile();
        if (method == "recording.settings_set") {
            require(!transport.isRecording(), "Stop recording before changing the recording settings");
            if (p.hasProperty("returnToStart")) properties.setValue(returnAfterRecordingSetting, boolField(p, "returnToStart"));
            if (p.hasProperty("bitDepth")) {
                const auto bits = integerField(p, "bitDepth", 16, 32);
                require(bits == 16 || bits == 24 || bits == 32, "bitDepth must be 16, 24 or 32");
                properties.setValue(recordBitDepthSetting, bits);
            }
            if (p.hasProperty("offsetMs")) properties.setValue(recordOffsetSetting, numberField(p, "offsetMs", -200, 200));
            if (p.hasProperty("audioFolder")) properties.setValue(recordFolderSetting, boolField(p, "audioFolder"));
            properties.saveIfNeeded();
            applyRecordingSettings();
        }
        return recordingSettingsSnapshot();
    }
    if (method == "transport.record") {
        if (transport.isRecording()) { stopRecordingPass(); return true; }
        // Where Record was pressed: the playhead returns here after the take (set only once recording has started).
        const auto pressedAt = timeBeat(*edit, transport.getPosition());
        applyRecordingSettings();
        // Logic-style: with nothing armed, record on the selected track. It is armed for this pass only, with its
        // own input or the default one (first audio input, or all MIDI inputs), outside undo; the timer disarms it.
        bool anyArmed = false;
        for (auto* t : te::getAudioTracks(*edit)) anyArmed |= (bool)t->state["AFM_ARMED"];
        if (!anyArmed && p.hasProperty("trackId") && p["trackId"].isString()) {
            te::AudioTrack* chosen = nullptr;
            for (auto* t : te::getAudioTracks(*edit)) if (t->itemID.toString() == p["trackId"].toString()) chosen = t;
            if (chosen && !isMixerTrack(*chosen) && !isFrozenTrack(*chosen)) {
                auto inputId = chosen->state["AFM_INPUT"].toString();
                if (inputId.isEmpty() && !chosen->state.hasProperty("AFM_INPUT")) {
                    if (isInstrumentTrack(*chosen)) inputId = allMidiInputId;
                    else inputId = defaultAudioInput(availableInputs());
                }
                if (recordingInput(availableInputs(), inputId)) assignInput(*chosen, inputId, false);
                chosen->state.setProperty("AFM_ARMED", true, nullptr);
                for (auto* instance : edit->getAllInputDevices())
                    if (auto* destination = te::getDestination(*instance, *chosen, 0)) destination->recordEnabled.setValue(true, nullptr);
                autoArmedTrackId = chosen->itemID.toString();
                edit->restartPlayback();
            }
        }
        const auto punch = punchSettings();
        bool armed = false, audioArmed = false, midiArmed = false;
        const auto inputs = availableInputs();
        for (auto* t : te::getAudioTracks(*edit)) if ((bool)t->state["AFM_ARMED"]) {
            armed = true;
            auto id = t->state["AFM_INPUT"].toString();
            auto* input = recordingInput(inputs, id);
            if (!input && isInstrumentTrack(*t)) throw NoMidiInput("no_midi_input");
            require(input != nullptr, "Armed track '" + t->getName() + "' has no available audio input device. Connect and assign an input before recording.");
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
        std::optional<te::TransportControl::RecordingCountIn> countIn;
        if (!punch.enabled && countInBars() > 0)
            countIn = makeCountIn(*edit, cycle ? loop.getStart() : preRollStart, countInBars());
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
        if ((cycle || punch.enabled || countIn) && transport.isPlaying()) transport.stop(false, false);
        // Restore persisted assignments after device/context changes as needed.
        for (auto* t : te::getAudioTracks(*edit)) if ((bool)t->state["AFM_ARMED"])
            assignInput(*t, t->state["AFM_INPUT"].toString(), false);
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
        transport.setRecordingCountIn(countIn);
        remotePlugin::setRecording(true);
        try { transport.record(false); }
        catch (...) {
            if (countIn && transport.isRecording()) transport.stop(true, false);
            transport.setRecordingCountIn(std::nullopt);
            remotePlugin::setRecording(transport.isRecording());
            throw;
        }
        remotePlugin::setRecording(transport.isRecording());
        if (countIn) {
            const auto* context = transport.getCurrentPlaybackContext();
            if (!transport.isRecording() || !context || context->getNumActivelyRecordingDevices() == 0) {
                if (transport.isPlaying() || transport.isRecording()) transport.stop(true, false);
                transport.setRecordingCountIn(std::nullopt);
                throw std::runtime_error("Could not start count-in recording on the assigned inputs");
            }
        }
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
        recordReturnBeat = pressedAt;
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
    if (method == "track.monitor") {
        const auto mode = stringField(p, "mode");
        require(mode == "in" || mode == "auto" || mode == "off", "Monitor mode must be in, auto or off");
        if (!transport.isRecording() && mode == "in") {
            auto id = t->state["AFM_INPUT"].toString();
            const auto inputs = availableInputs();
            if (id.isEmpty() && !t->state.hasProperty("AFM_INPUT")) {
                if (isInstrumentTrack(*t)) id = allMidiInputId;
                else id = defaultAudioInput(inputs);
            }
            if (recordingInput(inputs, id)) assignInput(*t, id);
        }
        t->state.setProperty("AFM_INPUT_MONITOR", mode, &edit->getUndoManager());
        edit->restartPlayback();
        return object({{"mode", mode}});
    }
    require(method == "track.arm", "Unknown recording method");
    require(!punchCapture, "Stop recording before changing armed tracks during a punch");
    require(!countInActive(), "Stop recording before changing armed tracks during count-in");
    auto enabled = boolField(p, "enabled");
    auto inputId = t->state["AFM_INPUT"].toString();
    if (enabled && inputId.isEmpty() && !t->state.hasProperty("AFM_INPUT")) {
        if (isInstrumentTrack(*t)) inputId = allMidiInputId;
        else inputId = defaultAudioInput(availableInputs());
    }
    const auto inputs = availableInputs();
    auto* selected = recordingInput(inputs, inputId);
    if (enabled && !transport.isRecording() && selected) assignInput(*t, inputId);
    else if (enabled && !t->state.hasProperty("AFM_INPUT") && inputId.isNotEmpty())
        t->state.setProperty("AFM_INPUT", inputId, &edit->getUndoManager());
    if (enabled && transport.isRecording()) {
        bool assigned = false;
        for (auto* instance : edit->getAllInputDevices())
            assigned |= &instance->getInputDevice() == selected && te::getDestination(*instance, *t, 0) != nullptr;
        require(assigned, "Assign this track's input before arming it during recording");
    }
    t->state.setProperty("AFM_ARMED", enabled, &edit->getUndoManager());
    for (auto* instance : edit->getAllInputDevices())
        if (auto* destination = te::getDestination(*instance, *t, 0))
            destination->recordEnabled.setValue(enabled, &edit->getUndoManager());
    edit->restartPlayback();
    return true;
}

void Session::stopRecordingPass() {
    auto& transport = edit->getTransport();
    const auto position = recordingPosition(transport);
    const auto countIn = transport.getRecordingCountIn();
    const bool tooEarly = (punchCapture && position <= punchCapture->range.getStart())
        || (countIn && position <= countIn->captureStart);
    transport.stop(tooEarly, false);
    remotePlugin::setRecording(transport.isRecording());
    if (!tooEarly || !countIn) captureNativeParameterState();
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
    chordPadsRecordedClips.addArray(clips);
    if (engine.getPropertyStorage().getPropertiesFile().getBoolValue("AFM_SMART_TEMPO_AUTO", false))
        for (auto* clip : clips) pendingSmartTempo.emplace_back(edit->state, clip->itemID.toString());
}

void Session::returnAfterRecording() {
    // Runs on the session timer: the take has ended and the transport has come to rest (punch post-roll and
    // count-in included). A take stopped while playback continues returns when playback stops.
    if (recordReturnBeat < 0 || !edit) return;
    auto& transport = edit->getTransport();
    if (transport.isRecording() || transport.isPlaying() || countInActive() || punchCapture) return;
    const auto beat = std::exchange(recordReturnBeat, -1.0);
    if (engine.getPropertyStorage().getPropertiesFile().getBoolValue(returnAfterRecordingSetting, true))
        transport.setPosition(beatTime(*edit, beat));
}

void Session::releaseAutoArm() {
    if (autoArmedTrackId.isEmpty() || !edit) return;
    auto& transport = edit->getTransport();
    if (transport.isRecording() || countInActive() || punchCapture) return;
    for (auto* t : te::getAudioTracks(*edit)) if (t->itemID.toString() == autoArmedTrackId) {
        t->state.setProperty("AFM_ARMED", false, nullptr);
        for (auto* instance : edit->getAllInputDevices())
            if (auto* destination = te::getDestination(*instance, *t, 0)) destination->recordEnabled.setValue(false, nullptr);
        edit->restartPlayback();
        ++revision;
        syncHeaderDirty = true;
    }
    autoArmedTrackId.clear();
}

var Session::recordingMeters() {
    // Input peaks of every armed track (the level a take will have), whether or not it is monitored, so the
    // track header can show an input meter; while recording, also where the capture started and the notes
    // played into armed instrument tracks so far, so the arrangement draws the take as it grows.
    auto& edit = monitoredEdit();
    auto inputs = object({});
    juce::Array<te::AudioTrack*> armed;
    for (auto* t : te::getAudioTracks(edit)) if ((bool)t->state["AFM_ARMED"]) armed.add(t);
    if (armed.isEmpty()) return var();
    for (auto* t : armed) {
        float peak = 0;
        for (auto* instance : edit.getAllInputDevices())
            if (te::getDestination(*instance, *t, 0)) {
                auto& measurer = instance->getInputDevice().levelMeasurer;
                auto& tap = recordingInputClients[&measurer];
                if (!tap || tap->measurer.get() != &measurer) tap = std::make_unique<InputLevelTap>(measurer);
                for (int channel = 0; channel < std::max(1, tap->client.getNumChannelsUsed()); ++channel) {
                    const auto db = tap->client.getAndClearAudioLevel(channel).dB;
                    if (std::isfinite(db) && db > -100.0f) peak = std::max(peak, juce::Decibels::decibelsToGain(db));
                }
            }
        inputs.getDynamicObject()->setProperty(t->itemID.toString(), std::round(peak * 1000) / 1000.0);
    }
    auto result = object({{"inputs", inputs}});
    if (!edit.getTransport().isRecording() || recordStartBeat < 0) return result;
    result.getDynamicObject()->setProperty("startBeat", recordStartBeat);
    result.getDynamicObject()->setProperty("notes", liveRecordedNotes(armed, recordStartBeat, recordStartWall));
    return result;
}

void Session::recordingStarted(te::SyncPoint start, std::optional<te::TimeRange>) {
    recordStartBeat = timeBeat(*edit, start.time);
    if (auto countIn = edit->getTransport().getRecordingCountIn()) recordStartBeat = timeBeat(*edit, countIn->captureStart);
    if (punchCapture) recordStartBeat = timeBeat(*edit, punchCapture->range.getStart());
    recordStartWall = juce::Time::getMillisecondCounterHiRes() * 0.001;
    remotePlugin::setRecording(true);
    updateSeparationPolicy();
    chordPadsRecordStart = start.time;
    chordPadsRecordedClips.clear();
    beginChordPadsRecording(*edit, start.time);
}
void Session::recordingStopped(te::SyncPoint stop, bool discard) {
    recordStartBeat = -1;
    remotePlugin::setRecording(false);
    updateSeparationPolicy();
    const auto recordedForChordPads = std::exchange(chordPadsRecordedClips, {});
    edit->getTransport().setRecordingCountIn(std::nullopt);
    finalizeChordPadsRecording(*edit, chordPadsRecordStart, stop.time, recordedForChordPads, discard);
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
